// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "config.hpp"
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>

// Minimal ARM64 inline hook. A 16-byte LDR-literal patch has no branch-range
// limit. Displaced instructions are relocated into an executable trampoline
// allocated near the original body, so PC-relative operands stay in range.
// Anything we cannot relocate exactly is refused rather than mis-executed.
namespace yy::hook {
inline std::atomic<int> lastFailure{0}; // 3=relocate, 2=protect, 1=alloc, 4=args
inline constexpr uint32_t ldrX16Lit8 = 0x58000050; // LDR X16, #8
inline constexpr uint32_t brX16 = 0xD61F0200;      // BR X16

inline int64_t sex(uint64_t value, int bits) {
  return int64_t(value << (64 - bits)) >> (64 - bits);
}
// Rewrite one PC-relative instruction for the same target at a new address.
inline bool relocate(uint32_t &ins, uint64_t from, uint64_t to) {
  auto patch = [&](int64_t delta, int bits, uint32_t keep, int shift) {
    if (delta % 4 || delta < -(1ll << (bits - 1)) ||
        delta >= (1ll << (bits - 1)))
      return false;
    ins = (ins & keep) | (uint32_t(delta / 4) & ((1u << bits) - 1)) << shift;
    return true;
  };
  if ((ins & 0x7C000000) == 0x14000000) { // B / BL
    auto target = from + sex(ins & 0x03ffffff, 26) * 4;
    return patch(int64_t(target) - int64_t(to), 26, 0xFC000000, 0);
  }
  if ((ins & 0x9F000000) == 0x90000000 || // ADRP
      (ins & 0x9F000000) == 0x10000000) { // ADR
    const bool page = (ins & 0x9F000000) == 0x90000000;
    uint64_t imm = (uint64_t(sex(((ins >> 5) & 0x7ffff) << 2 |
                                     ((ins >> 29) & 3),
                                 21)));
    auto target = page ? (from & ~uint64_t(0xfff)) + (imm << 12)
                       : from + imm;
    auto base = page ? (to & ~uint64_t(0xfff)) : to;
    auto delta = int64_t(target) - int64_t(base);
    if (page ? (delta % 4096 || delta < -(1ll << 32) || delta >= (1ll << 32))
             : (delta < -(1ll << 20) || delta >= (1ll << 20)))
      return false;
    auto value = uint32_t(page ? delta >> 12 : delta) & 0x1fffff;
    ins = (ins & 0x9F00001F) | ((value & 3) << 29) |
          ((value >> 2 & 0x7ffff) << 5);
    return true;
  }
  if ((ins & 0xFF000010) == 0x54000000 || // B.cond
      (ins & 0x7E000000) == 0x34000000 || // CBZ / CBNZ
      (ins & 0x3B000000) == 0x18000000) { // LDR literal / PRFM literal
    auto target = from + sex((ins >> 5) & 0x7ffff, 19) * 4;
    return patch(int64_t(target) - int64_t(to), 19, 0xFF00001F, 5);
  }
  if ((ins & 0x7E000000) == 0x36000000) { // TBZ / TBNZ
    auto target = from + sex((ins >> 5) & 0x3fff, 14) * 4;
    return patch(int64_t(target) - int64_t(to), 14, 0xFFF8001F, 5);
  }
  if ((ins & 0xFE000000) == 0xD6000000) // BR / BLR / RET / ERET
    return false; // never copy an indirect return into a trampoline
  return true;    // register-only instruction, PC-independent
}

// Windows system DLLs often export a one-instruction B thunk (ARM64X/EC
// jump pads). Patch the real body, not the thunk.
inline void *followBranch(void *address) {
  auto p = static_cast<BYTE *>(address);
  for (int i = 0; i < 8; ++i) {
    uint32_t ins[3]{};
    std::memcpy(ins, p, sizeof ins);
    if ((ins[0] & 0x7C000000) == 0x14000000) { // B imm26
      p += sex(ins[0] & 0x03ffffff, 26) * 4;
      continue;
    }
    // Import / forwarder thunk: adrp xN, page; ldr xN, [xN, #off]; br xN
    const uint32_t reg = ins[0] & 31;
    if ((ins[0] & 0x9F000000) == 0x90000000 && // ADRP
        (ins[1] & 0xFFC00000) == 0xF9400000 && // LDR Xt, [Xn, #uimm]
        ((ins[1] >> 5) & 31) == reg && (ins[1] & 31) == reg &&
        (ins[2] & 0xFFFFFC1F) == 0xD61F0000 && ((ins[2] >> 5) & 31) == reg) {
      const uint64_t imm = uint64_t(sex(((ins[0] >> 5) & 0x7ffff) << 2 |
                                        ((ins[0] >> 29) & 3),
                                        21));
      const uint64_t page =
          (reinterpret_cast<uint64_t>(p) & ~uint64_t(0xfff)) + (imm << 12);
      const uint64_t offset = uint64_t((ins[1] >> 10) & 0xfff) * 8;
      void *target = *reinterpret_cast<void *const *>(page + offset);
      if (!target)
        break;
      p = static_cast<BYTE *>(target);
      continue;
    }
    break;
  }
  return p;
}

// Keep the trampoline within +/-128 MB of the body so B/BL and ADRP remain
// representable after rewriting.
inline void *nearbyAlloc(void *target, size_t size) {
  auto base = reinterpret_cast<BYTE *>(target);
  constexpr SIZE_T step = 0x10000, span = 0x08000000;
  for (SIZE_T offset = step; offset <= span; offset += step)
    for (int side : {1, -1}) {
      auto candidate = side > 0 ? base + offset : base - offset;
      MEMORY_BASIC_INFORMATION region{};
      if (!VirtualQuery(candidate, &region, sizeof region) ||
          region.State != MEM_FREE)
        continue;
      auto aligned = reinterpret_cast<void *>(
          (reinterpret_cast<uintptr_t>(region.BaseAddress) + 0xffff) &
          ~uintptr_t(0xffff));
      if (auto p = VirtualAlloc(aligned, size, MEM_COMMIT | MEM_RESERVE,
                                PAGE_EXECUTE_READWRITE))
        return p;
    }
  return VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE,
                      PAGE_EXECUTE_READWRITE);
}

template <class Fn> struct Hook {
  Fn original = nullptr; // call through here to reach the untouched API
  bool installed = false;

  bool install(Fn target, Fn detour) {
    if (!target || !detour || installed) {
      lastFailure = 4;
      return false;
    }
    auto *body = reinterpret_cast<BYTE *>(target);
    std::array<uint32_t, 4> code{};
    std::memcpy(code.data(), body, sizeof code);
    void *trampoline = nearbyAlloc(body, 32);
    if (!trampoline) {
      lastFailure = 1;
      return false;
    }
    auto *bytes = static_cast<BYTE *>(trampoline);
    for (int i = 0; i < 4; ++i)
      if (!relocate(code[i], uint64_t(body + i * 4),
                    uint64_t(bytes + i * 4))) {
        VirtualFree(trampoline, 0, MEM_RELEASE);
        lastFailure = 3;
        return false;
      }
    std::memcpy(bytes, code.data(), 16);
    uint32_t tail[2]{ldrX16Lit8, brX16};
    std::memcpy(bytes + 16, tail, sizeof tail);
    void *resume = body + 16;
    std::memcpy(bytes + 24, &resume, sizeof resume);

    DWORD saved = 0;
    if (!VirtualProtect(body, 16, PAGE_EXECUTE_READWRITE, &saved)) {
      VirtualFree(trampoline, 0, MEM_RELEASE);
      lastFailure = 2;
      return false;
    }
    struct Patch {
      uint32_t ldr, br;
      void *address;
    } patch{ldrX16Lit8, brX16, reinterpret_cast<void *>(detour)};
    std::memcpy(body, &patch, sizeof patch);
    FlushInstructionCache(GetCurrentProcess(), body, 16);
    FlushInstructionCache(GetCurrentProcess(), trampoline, 32);
#if defined(__clang__) || defined(__GNUC__)
    __builtin___clear_cache(reinterpret_cast<char *>(body),
                            reinterpret_cast<char *>(body) + 16);
    __builtin___clear_cache(bytes, bytes + 32);
#endif
    DWORD ignored = 0;
    VirtualProtect(body, 16, saved, &ignored);
    original = reinterpret_cast<Fn>(trampoline);
    installed = true;
    return true;
  }
};
} // namespace yy::hook
