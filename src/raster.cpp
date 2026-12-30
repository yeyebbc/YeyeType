// SPDX-License-Identifier: GPL-3.0-only
#include "raster.hpp"
#include FT_LCD_FILTER_H
#include FT_MODULE_H
#include FT_OUTLINE_H
#include FT_MULTIPLE_MASTERS_H
#include <climits>

namespace yy::detail {
namespace {
// DWrite stores axis tags in OpenType byte order on little-endian Windows.
// FreeType stores the first character in the high byte of an FT_ULong.
UINT32 dwriteTag(FT_ULong tag) {
  return ((tag & 0xff) << 24) | ((tag & 0xff00) << 8) |
         ((tag & 0xff0000) >> 8) | (tag >> 24);
}

bool setAxes(FT_Face face, IDWriteFontFace *source, FT_Library lib) {
  if (!FT_HAS_MULTIPLE_MASTERS(face))
    return true;
  Com<IDWriteFontFace5> variable;
  if (FAILED(source->QueryInterface(IID_PPV_ARGS(&variable.p))))
    return false;
  const auto count = variable->GetFontAxisValueCount();
  if (!count)
    return !variable->HasVariations();
  std::vector<DWRITE_FONT_AXIS_VALUE> values(count);
  if (FAILED(variable->GetFontAxisValues(values.data(), count)))
    return false;
  struct Axes {
    FT_Library lib;
    FT_MM_Var *data{};
    ~Axes() {
      if (data)
        FT_Done_MM_Var(lib, data);
    }
  } axes{lib};
  if (FT_Get_MM_Var(face, &axes.data))
    return false;
  std::vector<FT_Fixed> coords;
  for (FT_UInt i = 0; i < axes.data->num_axis; ++i) {
    const auto &axis = axes.data->axis[i];
    auto it = std::find_if(values.begin(), values.end(), [&](auto v) {
      return UINT32(v.axisTag) == dwriteTag(axis.tag);
    });
    if (it == values.end())
      coords.push_back(axis.def);
    else
      coords.push_back(FT_Fixed(
          std::lround(std::clamp(double(it->value) * 65536.,
                                 double(axis.minimum), double(axis.maximum)))));
  }
  return FT_Set_Var_Design_Coordinates(face, FT_UInt(coords.size()),
                                       coords.data()) == 0;
}

int option(const Ini &ini, const wchar_t *key, int fallback, int low,
           int high) {
  auto v = ini.number(L"General", key, fallback);
  return v >= low && v <= high ? static_cast<int>(v) : fallback;
}
} // namespace

struct Raster::Font {
  Com<IDWriteFontFace> source;
  Com<IDWriteFontFileStream> stream;
  const void *bytes = nullptr;
  void *context = nullptr;
  FT_Face handle = nullptr;
  FT_F26Dot6 size = 0;
  font::Options options{};
  FT_Render_Mode mode = FT_RENDER_MODE_NORMAL;
  int flags = FT_LOAD_NO_BITMAP;
  int strength = 0, shear = 0;
  bool bgr = false;
  Names families() const {
    Names names;
    if (handle->family_name) {
      auto str = handle->family_name;
      auto n = MultiByteToWideChar(CP_UTF8, 0, str, -1, nullptr, 0);
      if (n > 1 && n < 1024) {
        S name(n, 0);
        MultiByteToWideChar(CP_UTF8, 0, str, -1, name.data(), n);
        name.pop_back();
        names.insert(font::familyName(name));
      }
    }
    Com<IDWriteFontFace3> v3;
    Com<IDWriteLocalizedStrings> labels;
    if (SUCCEEDED(source->QueryInterface(IID_PPV_ARGS(&v3.p))) &&
        SUCCEEDED(v3->GetFamilyNames(&labels.p))) {
      for (UINT32 i = 0; i < labels->GetCount(); ++i) {
        UINT32 n = 0;
        if (FAILED(labels->GetStringLength(i, &n)) || !n || n >= 1024)
          continue;
        S label(n + 1, 0);
        if (SUCCEEDED(labels->GetString(i, label.data(), n + 1))) {
          label.resize(n);
          names.insert(font::familyName(label));
        }
      }
    }
    return names;
  }
  ~Font() {
    if (handle)
      FT_Done_Face(handle);
    if (bytes)
      stream->ReleaseFileFragment(context);
  }
  bool open(IDWriteFontFace *font, FT_Library lib) {
    font->AddRef();
    source.p = font;
    UINT32 n = 0;
    if (FAILED(font->GetFiles(&n, nullptr)) || n != 1)
      return false;
    Com<IDWriteFontFile> file;
    Com<IDWriteFontFileLoader> loader;
    Com<IDWriteLocalFontFileLoader> local;
    const void *key = nullptr;
    UINT32 keySize = 0;
    UINT64 len = 0;
    if (FAILED(font->GetFiles(&n, &file.p)) ||
        FAILED(file->GetReferenceKey(&key, &keySize)) ||
        FAILED(file->GetLoader(&loader.p)) ||
        FAILED(loader->QueryInterface(IID_PPV_ARGS(&local.p))) ||
        FAILED(loader->CreateStreamFromKey(key, keySize, &stream.p)) ||
        FAILED(stream->GetFileSize(&len)) || !len || len > LONG_MAX ||
        FAILED(stream->ReadFileFragment(&bytes, 0, len, &context)))
      return false;
    if (FT_New_Memory_Face(lib, static_cast<const FT_Byte *>(bytes),
                           FT_Long(len), font->GetIndex(), &handle))
      return false;
    return FT_IS_SCALABLE(handle) && setAxes(handle, font, lib);
  }
};

Raster::~Raster() = default;
Raster::Raster(const Ini &ini, unsigned foreground)
    : profile(ini), shadow(font::shadowFor(ini, foreground)), ink(foreground) {
  if (FT_Init_FreeType(&library.p))
    throw std::runtime_error("FreeType initialization failed");
  maxHeight = option(ini, L"MaxHeight", 0, 0, INT_MAX);
  bolder = option(ini, L"BolderMode", 0, 0, 2);
  hintSmall = option(ini, L"HintSmallFont", 0, 0, 1) != 0;
  for (auto &name : ini.names(L"Exclude"))
    excluded.insert(font::familyName(name));
  for (auto &name : ini.names(L"Include"))
    included.insert(font::familyName(name));
  for (auto row : ini.rows(L"Individual")) {
    auto entry = clean(ini.lines[row]);
    auto pos = entry.find(L'=');
    if (pos != S::npos)
      individual[font::familyName(entry.substr(0, pos))] =
          entry.substr(pos + 1);
  }
  geometry = font::tuple<6>(ini.get(L"General", L"PixelLayout"), -64, 64);
  weights = font::tuple<5>(ini.get(L"General", L"LcdFilterWeight"), 0, 255);
  // Table order is BGRA storage order, followed by grayscale. MacType
  // InitTuneTable is applied to coverage BEFORE RenderWeight/Contrast.
  const wchar_t *fields[] = {L"TextTuningB", L"TextTuningG", L"TextTuningR",
                             L"TextTuning"};
  for (int channel = 0; channel < 4; ++channel) {
    auto v = std::clamp(ini.number(L"General", fields[channel], 0), 0., 12.);
    for (int i = 0; i < 256; ++i)
      tune[channel][255 - i] =
          BYTE(255 - std::lround(std::pow(i / 255., 10. / (10. + v)) * 255));
  }
  // MacType 05052e8 ft.cpp CAlphaBlend::init, adapted for opaque BGRA.
  const double gamma =
      std::clamp(ini.number(L"General", L"GammaValue", 1.5), 0.1, 5.);
  const double contrast =
      std::clamp(ini.number(L"General", L"Contrast", 1.), 0., 5.);
  const double weight =
      std::clamp(ini.number(L"General", L"RenderWeight", 1.), 0.1, 5.);
  const int gammaMode = option(ini, L"GammaMode", 0, -1, 2);
  for (int i = 0; i < 256; i++) {
    const double c = i / 255., t = std::pow(c, 1. / weight);
    const double a = t < .5 ? std::pow(t * 2, contrast) / 2
                            : 1. - std::pow((1. - t) * 2, contrast) / 2;
    alpha[i] = int(a * base);
    const double srgb = i <= 10 ? c / 12.92 : std::pow((c + .055) / 1.055, 2.4);
    linear[i] = int(base * (gammaMode < 0    ? c
                            : gammaMode == 1 ? srgb
                            : gammaMode == 2 ? (srgb + c) / 2
                                             : std::pow(c, gamma)));
  }
  // Always preserve empty and fully covered pixels, including at contrast 0.
  alpha[0] = 0;
  alpha[255] = base;
  int code = 0;
  for (int i = 1; i <= base; ++i) {
    while (code < 255 && linear[code + 1] <= i)
      ++code;
    encoded[i] = BYTE(code);
  }
}
Raster::Font *Raster::face(IDWriteFontFace *source, float em) {
  if (!source || !std::isfinite(em) || em < 1 || em > 1024 ||
      (maxHeight && em > maxHeight))
    return nullptr;
  Font *found = nullptr;
  for (const auto &f : faces)
    if (f->source.p == source) {
      found = f.get();
      break;
    }
  if (!found) {
    auto f = std::make_unique<Font>();
    if (!f->open(source, library.p))
      return nullptr;
    S overrideFields;
    bool allowed = included.empty();
    for (auto &name : f->families()) {
      if (excluded.contains(name))
        return nullptr;
      allowed |= included.contains(name);
      if (auto it = individual.find(name); it != individual.end())
        overrideFields = it->second;
    }
    if (!allowed)
      return nullptr;
    f->options = font::Options::read(profile, overrideFields);
    if (faces.size() >= 32)
      faces.erase(faces.begin());
    found = f.get();
    faces.push_back(std::move(f));
  }
  const auto size = FT_F26Dot6(std::lround(em * 64.));
  if (found->size != size) {
    if (FT_Set_Char_Size(found->handle, 0, size, 72, 72))
      return nullptr;
    found->size = size;
  }
  // MacType settings.cpp: Harmony is the default unless custom five-tap
  // weights are supplied. Geometry belongs to the library, not to a face.
  const auto &o = found->options;
  const bool harmony = geometry || !weights || o.aa == 6;
  const bool reverse = o.aa == 3 || o.aa == 5;
  found->bgr = reverse && !harmony;
  if (o.aa >= 2) {
    FT_LCDMode_Set(library.p, harmony ? 1 : 0);
    if (harmony) {
      FT_Pos offset = reverse ? -21 : 21;
      FT_Vector sub[3] = {{-offset, 0}, {0, 0}, {offset, 0}};
      if (geometry) {
        for (size_t i = 0; i < 3; i++)
          sub[i] = {(*geometry)[2 * i], (*geometry)[2 * i + 1]};
      } else if (o.aa == 6) {
        sub[0] = {-11, 16};
        sub[1] = {-11, -16};
        sub[2] = {22, 0};
      }
      if (FT_Library_SetLcdGeometry(library.p, sub))
        return nullptr;
    } else {
      auto filter = option(profile, L"LcdFilter", 1, 0, 16);
      FT_Byte taps[5];
      std::copy(weights->begin(), weights->end(), taps);
      auto selected = filter == 16  ? FT_LCD_FILTER_LEGACY
                      : filter == 2 ? FT_LCD_FILTER_LIGHT
                      : filter == 0 ? FT_LCD_FILTER_NONE
                                    : FT_LCD_FILTER_DEFAULT;
      if (FT_Library_SetLcdFilter(library.p, selected) ||
          FT_Library_SetLcdFilterWeights(library.p, taps))
        return nullptr;
    }
  }
  const int aa = harmony && o.aa > 2 ? 2 : o.aa;
  found->flags = FT_LOAD_NO_BITMAP;
  if (o.hint == 1 && !(hintSmall && em < 12))
    found->flags |= FT_LOAD_NO_HINTING;
  if (o.hint == 2 || o.hint == 3)
    found->flags |= FT_LOAD_FORCE_AUTOHINT;
  found->mode = aa < 0    ? FT_RENDER_MODE_MONO
                : aa >= 2 ? FT_RENDER_MODE_LCD
                : aa == 1 ? FT_RENDER_MODE_LIGHT
                          : FT_RENDER_MODE_NORMAL;
  if (aa < 0)
    found->flags |= FT_LOAD_TARGET_MONO;
  else if (o.hint == 3 || aa == 1 || aa >= 4)
    found->flags |= FT_LOAD_TARGET_LIGHT;
  else if (aa >= 2)
    found->flags |= FT_LOAD_TARGET_LCD;
  auto simulations = source->GetSimulations();
  const bool bold = found->handle->style_flags & FT_STYLE_FLAG_BOLD;
  found->strength = bold ? o.bold * 4 : o.normal;
  if (!bold && (simulations & DWRITE_FONT_SIMULATIONS_BOLD)) {
    found->strength += (26 + o.bold * 4) * std::max(24, int(em)) / 24;
  }
  found->shear = (simulations & DWRITE_FONT_SIMULATIONS_OBLIQUE) &&
                         !(found->handle->style_flags & FT_STYLE_FLAG_ITALIC)
                     ? (5 + o.italic) * 4096
                     : 0;
  return found;
}
void Raster::blend(Pixels dest, const FT_Bitmap &bm, int left, int top,
                   RenderStats &stats, bool shade, bool bgr) const {
  const bool lcd = bm.pixel_mode == FT_PIXEL_MODE_LCD;
  const int w = int(bm.width) / (lcd ? 3 : 1), h = int(bm.rows);
  if (!w || !h)
    return;
  const int firstX = std::max(-left, 0), lastX = std::min(w, dest.width - left);
  const int firstY = std::max(-top, 0), lastY = std::min(h, dest.height - top);
  if (firstX > 0 || firstY > 0 || lastX < w || lastY < h)
    stats.clipped = true;
  if (firstX >= lastX || firstY >= lastY)
    return;
  for (int y = firstY; y < lastY; ++y) {
    const BYTE *row = bm.buffer + (bm.pitch < 0 ? y + 1 - h : y) * bm.pitch;
    BYTE *pixel = dest.data + (top + y) * dest.pitch + (left + firstX) * 4;
    for (int x = firstX; x < lastX; ++x, pixel += 4) {
      for (int k = 0; k < 3; k++) {
        const BYTE mask = lcd ? row[3 * x + (bgr ? k : 2 - k)]
                          : bm.pixel_mode == FT_PIXEL_MODE_MONO
                              ? ((row[x / 8] & (0x80 >> (x % 8))) ? 255 : 0)
                              : row[x];
        if (!mask)
          continue;
        const BYTE color = BYTE((shade ? shadow.color : ink) >> (8 * k));
        int coverage = tune[lcd ? k : 3][shade ? mask / shadow.divisor : mask];
        int mix = alpha[shade ? coverage * shadow.opacity / 100 : coverage];
        if (!mix)
          continue;
        if (mix == base)
          pixel[k] = color;
        else if (pixel[k] != color)
          pixel[k] =
              encoded[(linear[pixel[k]] * (base - mix) + linear[color] * mix) /
                      base];
      }
    }
  }
}
bool Raster::draw(Pixels dest, Font &font, UINT16 glyph, float x, float y,
                  RenderStats &stats, bool shade) const {
  FT_Face f = font.handle;
  if (!std::isfinite(x) || !std::isfinite(y) || std::abs(x) > 1e7f ||
      std::abs(y) > 1e7f)
    return false;
  const int left = int(std::floor(x)), top = int(std::floor(y));
  FT_Vector delta{FT_Pos(std::lround((x - left) * 64)),
                  FT_Pos(std::lround((top - y) * 64))};
  FT_Set_Transform(f, nullptr, &delta);
  if (FT_Load_Glyph(f, glyph, font.flags))
    return false;
  if (f->glyph->format == FT_GLYPH_FORMAT_OUTLINE &&
      f->glyph->outline.n_points) {
    auto &outline = f->glyph->outline;
    const int strength = font.strength;
    if (strength) {
      const auto vertical = bolder == 1 ? 0
                            : bolder == 0 && font.size < 15 * 64
                                ? std::min(strength, 32)
                                : strength;
      if (FT_Outline_EmboldenXY(&outline, strength, vertical))
        return false;
    }
    if (font.shear) {
      FT_Matrix matrix{65536, font.shear, 0, 65536};
      FT_Outline_Transform(&outline, &matrix);
    }
  }
  if (FT_Render_Glyph(f->glyph, font.mode))
    return false;
  auto &bitmap = f->glyph->bitmap;
  if (bitmap.pixel_mode != FT_PIXEL_MODE_GRAY &&
      bitmap.pixel_mode != FT_PIXEL_MODE_LCD &&
      bitmap.pixel_mode != FT_PIXEL_MODE_MONO)
    return false;
  blend(dest, bitmap, left + f->glyph->bitmap_left + (shade ? shadow.x : 0),
        top - f->glyph->bitmap_top + (shade ? shadow.y : 0), stats, shade,
        font.bgr);
  if (!shade)
    ++stats.freeTypeGlyphs;
  return true;
}
float Raster::kern(Font &font, UINT16 left, UINT16 right) const {
  FT_Vector v{};
  if (!font.options.kerning || !FT_HAS_KERNING(font.handle) ||
      FT_Get_Kerning(font.handle, left, right, FT_KERNING_DEFAULT, &v))
    return 0;
  return v.x / 64.f;
}

bool Raster::run(Pixels dest, Font &font, const UINT16 *glyphs,
                 const D2D1_POINT_2F *points, size_t count, float scale,
                 RenderStats &stats) const {
  // Finish the shadow layer before applying ink so overlapping glyphs
  // in the same run never darken their neighbours.
  for (int layer = shadow.opacity ? 1 : 0; layer >= 0; --layer)
    for (size_t i = 0; i < count; ++i)
      if (!draw(dest, font, glyphs[i], points[i].x * scale, points[i].y * scale,
                stats, layer != 0))
        return false;
  return true;
}
} // namespace yy::detail
