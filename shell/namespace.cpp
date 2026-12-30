// SPDX-License-Identifier: GPL-3.0-only
// Explorer requests this view only for the dedicated YeyeType shell namespace.
// No existing file type, handler, or system class is replaced.
#include "file_list.hpp"
#include <atomic>
#include <shlobj.h>
#include <shlwapi.h>
#include <wrl/client.h>

namespace yy::shell {
using Microsoft::WRL::ComPtr;
namespace {
std::atomic<long> outstanding{};
struct Lifetime {
  std::atomic<ULONG> refs{1};
  Lifetime() { ++outstanding; }
  ~Lifetime() { --outstanding; }
};
#define YY_REFS                                                                \
  ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }                 \
  ULONG STDMETHODCALLTYPE Release() override {                                 \
    auto n = --refs;                                                           \
    if (!n)                                                                    \
      delete this;                                                             \
    return n;                                                                  \
  }

HRESULT unsupported(void **out) {
  if (!out)
    return E_POINTER;
  *out = nullptr;
  return E_NOINTERFACE;
}
template <class I> HRESULT give(I *ptr, void **out) {
  if (!out)
    return E_POINTER;
  *out = ptr;
  ptr->AddRef();
  return S_OK;
}
struct Pidl {
  PIDLIST_ABSOLUTE value = nullptr;
  ~Pidl() { CoTaskMemFree(value); }
};
fs::path configuredFolder() {
  std::vector<wchar_t> buffer(32768);
  DWORD cb = DWORD(buffer.size() * sizeof(wchar_t));
  auto status = RegGetValueW(HKEY_CURRENT_USER, viewKey, L"SourceFolder",
                             RRF_RT_REG_SZ, nullptr, buffer.data(), &cb);
  if (status != ERROR_SUCCESS || !buffer.front())
    return {};
  fs::path root(buffer.data());
  return localFolder(root) ? root.lexically_normal() : fs::path{};
}
class FolderView final : public IShellView,
                         public IFolderView,
                         private SelectionEvents,
                         private Lifetime {
  ComPtr<IShellFolder> owner;
  ComPtr<ICommDlgBrowser> dialog;
  FileList contents;
  FOLDERSETTINGS options{FVM_DETAILS, FWF_SINGLESEL};

public:
  FolderView(const fs::path &p, IShellFolder *host)
      : owner(host), contents(p, folder(), this) {}
  void selectionChanged() noexcept override {
    if (!dialog)
      return;
    ComPtr<IShellView> hold(this);
    auto client = dialog;
    client->OnStateChange(this, CDBOSC_SELCHANGE);
  }
  void activateSelection() noexcept override {
    if (!dialog)
      return;
    ComPtr<IShellView> hold(this);
    auto client = dialog;
    client->OnDefaultCommand(this);
  }
  YY_REFS
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
    if (id == IID_IUnknown || id == IID_IOleWindow || id == IID_IShellView)
      return give(static_cast<IShellView *>(this), out);
    if (id == IID_IFolderView)
      return give(static_cast<IFolderView *>(this), out);
    return unsupported(out);
  }
  HRESULT STDMETHODCALLTYPE GetCurrentViewMode(UINT *mode) override {
    if (!mode)
      return E_POINTER;
    *mode = FVM_DETAILS;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE SetCurrentViewMode(UINT mode) override {
    return mode == FVM_DETAILS ? S_OK : E_NOTIMPL;
  }
  HRESULT STDMETHODCALLTYPE GetFolder(REFIID iid, void **out) override {
    if (!out)
      return E_POINTER;
    return owner->QueryInterface(iid, out);
  }
  HRESULT STDMETHODCALLTYPE Item(int index, PITEMID_CHILD *result) override
      try {
    if (!result)
      return E_POINTER;
    *result = nullptr;
    const auto &entries = contents.entries();
    if (index < 0 || size_t(index) >= entries.size())
      return E_INVALIDARG;
    auto name = entries[index].name;
    PIDLIST_RELATIVE item = nullptr;
    auto hr = owner->ParseDisplayName(contents.window(), nullptr, name.data(),
                                      nullptr, &item, nullptr);
    if (SUCCEEDED(hr))
      *result = reinterpret_cast<PITEMID_CHILD>(item);
    return hr;
  } catch (...) {
    return E_FAIL;
  }
  HRESULT STDMETHODCALLTYPE ItemCount(UINT what, int *count) override {
    if (!count)
      return E_POINTER;
    *count = 0;
    if (!contents.items())
      return E_UNEXPECTED;
    if ((what & SVGIO_TYPE_MASK) == SVGIO_SELECTION)
      *count = int(ListView_GetSelectedCount(contents.items()));
    else if ((what & SVGIO_TYPE_MASK) == SVGIO_ALLVIEW)
      *count = static_cast<int>(contents.entries().size());
    else
      return E_NOTIMPL;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE Items(UINT flags, REFIID iid, void **out) override {
    return GetItemObject(flags, iid, out);
  }
  HRESULT STDMETHODCALLTYPE GetSelectionMarkedItem(int *index) override {
    if (!index)
      return E_POINTER;
    *index =
        contents.items() ? ListView_GetSelectionMark(contents.items()) : -1;
    return *index < 0 ? S_FALSE : S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetFocusedItem(int *index) override {
    if (!index)
      return E_POINTER;
    *index = contents.items()
                 ? ListView_GetNextItem(contents.items(), -1, LVNI_FOCUSED)
                 : -1;
    return *index < 0 ? S_FALSE : S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetItemPosition(PCUITEMID_CHILD, POINT *) override {
    return E_NOTIMPL;
  }
  HRESULT STDMETHODCALLTYPE GetSpacing(POINT *) override { return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE GetDefaultSpacing(POINT *) override {
    return E_NOTIMPL;
  }
  HRESULT STDMETHODCALLTYPE GetAutoArrange() override { return S_OK; }
  HRESULT STDMETHODCALLTYPE SelectItem(int index, DWORD flags) override {
    auto list = contents.items();
    if (!list || index < -1 || index >= ListView_GetItemCount(list))
      return E_INVALIDARG;
    if (flags & SVSI_DESELECTOTHERS)
      ListView_SetItemState(list, -1, 0, LVIS_SELECTED);
    if (index < 0)
      return S_OK;
    UINT state = flags & SVSI_SELECT ? LVIS_SELECTED : 0;
    if (flags & SVSI_FOCUSED)
      state |= LVIS_FOCUSED;
    ListView_SetItemState(list, index, state, LVIS_SELECTED | LVIS_FOCUSED);
    if (flags & SVSI_SELECT)
      ListView_SetSelectionMark(list, index);
    if (flags & SVSI_ENSUREVISIBLE)
      ListView_EnsureVisible(list, index, FALSE);
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE SelectAndPositionItems(UINT n,
                                                   PCUITEMID_CHILD_ARRAY ids,
                                                   POINT *,
                                                   DWORD flags) override {
    return n == 1 && ids ? SelectItem(ids[0], SVSIF(flags)) : E_NOTIMPL;
  }
  HRESULT STDMETHODCALLTYPE GetWindow(HWND *out) override {
    if (!out)
      return E_POINTER;
    *out = contents.window();
    return *out ? S_OK : E_FAIL;
  }
  HRESULT STDMETHODCALLTYPE ContextSensitiveHelp(BOOL) override {
    return E_NOTIMPL;
  }
  HRESULT STDMETHODCALLTYPE TranslateAccelerator(MSG *msg) override {
    if (!msg)
      return E_POINTER;
    if (msg->message == WM_KEYDOWN && msg->wParam == VK_F5 && contents.window())
      return Refresh();
    return S_FALSE;
  }
  HRESULT STDMETHODCALLTYPE EnableModeless(BOOL) override { return S_OK; }
  HRESULT STDMETHODCALLTYPE UIActivate(UINT state) override {
    if (state == SVUIA_ACTIVATE_FOCUS && contents.items())
      SetFocus(contents.items());
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE Refresh() override try {
    if (!contents.window())
      return E_UNEXPECTED;
    contents.refresh();
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
  HRESULT STDMETHODCALLTYPE CreateViewWindow(IShellView *,
                                             LPCFOLDERSETTINGS settings,
                                             IShellBrowser *browser, RECT *rc,
                                             HWND *out) override {
    if (!out)
      return E_POINTER;
    *out = nullptr;
    if (!browser || !rc)
      return E_INVALIDARG;
    if (settings)
      options.fFlags = settings->fFlags | FWF_SINGLESEL;
    HWND parent = nullptr;
    auto hr = browser->GetWindow(&parent);
    if (FAILED(hr) || !parent)
      return E_FAIL;
    browser->QueryInterface(IID_PPV_ARGS(dialog.ReleaseAndGetAddressOf()));
    hr = contents.create(parent, *rc);
    if (FAILED(hr))
      dialog.Reset();
    if (SUCCEEDED(hr))
      *out = contents.window();
    return hr;
  }
  HRESULT STDMETHODCALLTYPE DestroyViewWindow() override {
    dialog.Reset();
    contents.close();
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetCurrentInfo(LPFOLDERSETTINGS settings) override {
    if (!settings)
      return E_POINTER;
    *settings = options;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE AddPropertySheetPages(DWORD, LPFNSVADDPROPSHEETPAGE,
                                                  LPARAM) override {
    return E_NOTIMPL;
  }
  HRESULT STDMETHODCALLTYPE SaveViewState() override { return S_OK; }
  HRESULT STDMETHODCALLTYPE SelectItem(PCUITEMID_CHILD item,
                                       SVSIF flags) override {
    if (!item)
      return SelectItem(-1, DWORD(flags));
    STRRET name{};
    if (FAILED(owner->GetDisplayNameOf(item, SHGDN_INFOLDER | SHGDN_FORPARSING,
                                       &name)))
      return E_INVALIDARG;
    wchar_t text[512]{};
    if (FAILED(StrRetToBufW(&name, item, text, ARRAYSIZE(text))))
      return E_INVALIDARG;
    const auto &list = contents.entries();
    for (size_t index = 0; index < list.size(); index++)
      if (!lstrcmpiW(text, list[index].name.c_str()))
        return SelectItem(int(index), DWORD(flags));
    return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
  }
  HRESULT STDMETHODCALLTYPE GetItemObject(UINT what, REFIID id,
                                          void **out) override try {
    if (!out)
      return E_POINTER;
    *out = nullptr;
    if ((what & SVGIO_TYPE_MASK) != SVGIO_SELECTION)
      return E_NOINTERFACE;
    auto p = contents.selection();
    if (!p)
      return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    if (id == IID_IShellItem || id == IID_IShellItem2)
      return SHCreateItemFromParsingName(p->c_str(), nullptr, id, out);
    if (id != IID_IDataObject && id != IID_IShellItemArray)
      return E_NOINTERFACE;
    Pidl item;
    auto hr = SHParseDisplayName(p->c_str(), nullptr, &item.value, 0, nullptr);
    if (FAILED(hr))
      return hr;
    PCIDLIST_ABSOLUTE selected[]{item.value};
    ComPtr<IShellItemArray> items;
    hr = SHCreateShellItemArrayFromIDLists(1, selected, items.GetAddressOf());
    if (FAILED(hr))
      return hr;
    if (id == IID_IShellItemArray)
      return items.CopyTo(id, out);
    return items->BindToHandler(nullptr, BHID_DataObject, id, out);
  } catch (...) {
    return E_FAIL;
  }
};
class Folder final : public IShellFolder,
                     public IPersistFolder2,
                     public IExplorerPaneVisibility,
                     private Lifetime {
  Pidl location;
  fs::path root;
  ComPtr<IShellFolder> filesystem;

public:
  YY_REFS
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
    if (id == IID_IUnknown || id == IID_IShellFolder)
      return give(static_cast<IShellFolder *>(this), out);
    if (id == __uuidof(IExplorerPaneVisibility))
      return give(static_cast<IExplorerPaneVisibility *>(this), out);
    if (id == IID_IPersist || id == IID_IPersistFolder ||
        id == IID_IPersistFolder2)
      return give(static_cast<IPersistFolder2 *>(this), out);
    return unsupported(out);
  }
  HRESULT STDMETHODCALLTYPE GetPaneState(REFEXPLORERPANE pane,
                                         EXPLORERPANESTATE *state) override {
    if (!state)
      return E_POINTER;
    *state =
        (pane == EP_Commands || pane == EP_Commands_Organize ||
         pane == EP_Commands_View)
            ? EXPLORERPANESTATE(EPS_DEFAULT_OFF | EPS_INITIALSTATE | EPS_FORCE)
            : EPS_DONTCARE;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetClassID(CLSID *out) override {
    if (!out)
      return E_POINTER;
    *out = classId;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE Initialize(PCIDLIST_ABSOLUTE pidl) override try {
    if (!pidl)
      return E_INVALIDARG;
    if (location.value)
      return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
    // Stop recursive resolution, including alternate names or a desktop.ini
    // that sends the backing directory back to this same namespace.
    static thread_local bool resolving = false;
    if (resolving)
      return HRESULT_FROM_WIN32(ERROR_CIRCULAR_DEPENDENCY);
    struct Guard {
      bool &busy;
      explicit Guard(bool &b) : busy(b) { busy = true; }
      ~Guard() { busy = false; }
    } guard(resolving);
    root = configuredFolder();
    if (root.empty())
      return HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
    Pidl physical;
    auto hr =
        SHParseDisplayName(root.c_str(), nullptr, &physical.value, 0, nullptr);
    if (FAILED(hr))
      return hr;
    hr = SHBindToObject(nullptr, physical.value, nullptr,
                        IID_PPV_ARGS(filesystem.GetAddressOf()));
    if (FAILED(hr))
      return hr;
    location.value = ILCloneFull(pidl);
    return location.value ? S_OK : E_OUTOFMEMORY;
  } catch (...) {
    return E_FAIL;
  }
  HRESULT STDMETHODCALLTYPE GetCurFolder(PIDLIST_ABSOLUTE *out) override {
    if (!out)
      return E_POINTER;
    *out = location.value ? ILCloneFull(location.value) : nullptr;
    return *out ? S_OK : E_UNEXPECTED;
  }
  HRESULT STDMETHODCALLTYPE ParseDisplayName(HWND w, IBindCtx *b, LPWSTR name,
                                             ULONG *eaten,
                                             PIDLIST_RELATIVE *out,
                                             ULONG *attrs) override {
    if (!out)
      return E_POINTER;
    *out = nullptr;
    if (!filesystem || !name || !*name || wcspbrk(name, L"\\/:") ||
        !wcscmp(name, L"..") || !wcscmp(name, L"."))
      return E_INVALIDARG;
    return filesystem->ParseDisplayName(w, b, name, eaten, out, attrs);
  }
  HRESULT STDMETHODCALLTYPE EnumObjects(HWND w, SHCONTF flags,
                                        IEnumIDList **out) override {
    if (!out)
      return E_POINTER;
    *out = nullptr;
    return filesystem ? filesystem->EnumObjects(w, flags, out) : S_FALSE;
  }
  HRESULT STDMETHODCALLTYPE BindToObject(PCUIDLIST_RELATIVE item, IBindCtx *b,
                                         REFIID id, void **out) override {
    if (!item || ILIsEmpty(item) || !filesystem)
      return unsupported(out);
    return filesystem->BindToObject(item, b, id, out);
  }
  HRESULT STDMETHODCALLTYPE BindToStorage(PCUIDLIST_RELATIVE, IBindCtx *,
                                          REFIID, void **out) override {
    return unsupported(out);
  }
  HRESULT STDMETHODCALLTYPE CompareIDs(LPARAM flags, PCUIDLIST_RELATIVE a,
                                       PCUIDLIST_RELATIVE b) override {
    return filesystem ? filesystem->CompareIDs(flags, a, b) : E_UNEXPECTED;
  }
  HRESULT STDMETHODCALLTYPE CreateViewObject(HWND, REFIID id,
                                             void **out) override try {
    if (!out)
      return E_POINTER;
    *out = nullptr;
    if (id != IID_IShellView)
      return E_NOINTERFACE;
    if (!filesystem || !location.value)
      return E_UNEXPECTED;
    *out = static_cast<IShellView *>(new FolderView(root, this));
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
  HRESULT STDMETHODCALLTYPE GetAttributesOf(UINT count,
                                            PCUITEMID_CHILD_ARRAY children,
                                            SFGAOF *mask) override {
    if (!mask)
      return E_POINTER;
    if (!count) {
      *mask &= SFGAO_FOLDER | SFGAO_BROWSABLE | SFGAO_FILESYSANCESTOR;
      return S_OK;
    }
    if (!filesystem || !children)
      return E_INVALIDARG;
    *mask &=
        ~(SFGAO_CANDELETE | SFGAO_CANRENAME | SFGAO_CANMOVE | SFGAO_DROPTARGET);
    return filesystem->GetAttributesOf(count, children, mask);
  }
  HRESULT STDMETHODCALLTYPE GetUIObjectOf(HWND w, UINT n,
                                          PCUITEMID_CHILD_ARRAY items,
                                          REFIID id, UINT *flags,
                                          void **out) override {
    if (!filesystem || !n || !items || id != IID_IDataObject)
      return unsupported(out);
    return filesystem->GetUIObjectOf(w, n, items, id, flags, out);
  }
  HRESULT STDMETHODCALLTYPE GetDisplayNameOf(PCUITEMID_CHILD pidl, SHGDNF flags,
                                             STRRET *name) override {
    if (!name)
      return E_POINTER;
    if (!pidl || ILIsEmpty(pidl)) {
      name->uType = STRRET_WSTR;
      return SHStrDupW((flags & SHGDN_FORPARSING)
                           ? L"::{D783DD8D-DBD1-4F4B-A9B4-A0117427E1B5}"
                           : L"YeyeType",
                       &name->pOleStr);
    }
    return filesystem ? filesystem->GetDisplayNameOf(pidl, flags, name)
                      : E_UNEXPECTED;
  }
  HRESULT STDMETHODCALLTYPE SetNameOf(HWND, PCUITEMID_CHILD, LPCWSTR, SHGDNF,
                                      PITEMID_CHILD *out) override {
    if (out)
      *out = nullptr;
    return E_ACCESSDENIED;
  }
};
class Factory final : public IClassFactory, private Lifetime {
public:
  YY_REFS
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
    if (id == IID_IUnknown || id == IID_IClassFactory)
      return give(static_cast<IClassFactory *>(this), out);
    return unsupported(out);
  }
  HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown *outer, REFIID id,
                                           void **out) override try {
    if (!out)
      return E_POINTER;
    *out = nullptr;
    if (outer)
      return CLASS_E_NOAGGREGATION;
    auto instance = new Folder;
    const auto result = instance->QueryInterface(id, out);
    instance->Release();
    return result;
  } catch (...) {
    return E_OUTOFMEMORY;
  }
  HRESULT STDMETHODCALLTYPE LockServer(BOOL lock) override {
    if (lock)
      ++outstanding;
    else
      --outstanding;
    return S_OK;
  }
};
#undef YY_REFS
} // namespace
} // namespace yy::shell
STDAPI DllGetClassObject(REFCLSID cls, REFIID id, void **out) try {
  if (!out)
    return E_POINTER;
  *out = nullptr;
  if (cls != yy::shell::classId)
    return CLASS_E_CLASSNOTAVAILABLE;
  auto factory = new yy::shell::Factory;
  auto hr = factory->QueryInterface(id, out);
  factory->Release();
  return hr;
} catch (...) {
  return E_OUTOFMEMORY;
}
STDAPI DllCanUnloadNow() {
  return yy::shell::outstanding.load() == 0 ? S_OK : S_FALSE;
}
