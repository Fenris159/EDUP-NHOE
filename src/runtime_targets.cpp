#include "edtrace/runtime_targets.hpp"
#include "edtrace/authored_trigger_profile.hpp"
#include "edtrace/motor_sender_profile.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <limits>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace edtrace {
namespace {

constexpr std::uint16_t kDosMagic = 0x5a4du;
constexpr std::uint32_t kPeSignature = 0x00004550u;
constexpr std::uint16_t kMachineAmd64 = 0x8664u;
constexpr std::uint16_t kOptionalMagicPe64 = 0x020bu;
constexpr std::uint32_t kScnMemExecute = 0x20000000u;
constexpr std::uint32_t kScnMemRead = 0x40000000u;
constexpr std::uint32_t kScnMemWrite = 0x80000000u;

constexpr std::size_t kScanChunkBytes = 1024u * 1024u;
constexpr std::size_t kScanOverlapBytes = 128u;

struct PeDataDir {
  std::uint32_t rva = 0;
  std::uint32_t size = 0;
};

struct PeSection {
  std::uintptr_t vaddr = 0;
  std::size_t vsize = 0;
  std::size_t scan_size = 0;
  bool executable = false;
  bool readable = false;
  bool writable = false;
};

struct PeLayout {
  std::uintptr_t image_base = 0;
  std::size_t image_size = 0;
  PeDataDir export_dir{};
  PeDataDir import_dir{};
  PeDataDir exception_dir{};
  std::vector<PeSection> sections;

  bool ValidRange(std::uintptr_t rva, std::size_t len) const noexcept {
    return rva <= image_size && len <= image_size - rva;
  }

  bool InCode(std::uintptr_t rva, std::size_t len = 1) const noexcept {
    if (!ValidRange(rva, len)) return false;
    for (const auto& s : sections) {
      if (s.executable && rva >= s.vaddr && rva - s.vaddr <= s.scan_size &&
          len <= s.scan_size - (rva - s.vaddr)) {
        return true;
      }
    }
    return false;
  }

  bool InReadOnlyData(std::uintptr_t rva, std::size_t len = 1) const noexcept {
    if (!ValidRange(rva, len)) return false;
    for (const auto& s : sections) {
      if (s.readable && !s.executable && !s.writable && rva >= s.vaddr &&
          rva - s.vaddr <= s.scan_size && len <= s.scan_size - (rva - s.vaddr)) {
        return true;
      }
    }
    return false;
  }

  bool InWritableData(std::uintptr_t rva, std::size_t len = 1) const noexcept {
    if (!ValidRange(rva, len)) return false;
    for (const auto& s : sections) {
      if (s.readable && s.writable && !s.executable && rva >= s.vaddr &&
          rva - s.vaddr <= s.vsize && len <= s.vsize - (rva - s.vaddr)) {
        return true;
      }
    }
    return false;
  }
};

std::uint16_t ReadU16(const unsigned char* p) noexcept {
  std::uint16_t v = 0;
  std::memcpy(&v, p, sizeof(v));
  return v;
}
std::uint32_t ReadU32(const unsigned char* p) noexcept {
  std::uint32_t v = 0;
  std::memcpy(&v, p, sizeof(v));
  return v;
}
std::int32_t ReadI32(const unsigned char* p) noexcept {
  std::int32_t v = 0;
  std::memcpy(&v, p, sizeof(v));
  return v;
}
std::uint64_t ReadU64(const unsigned char* p) noexcept {
  std::uint64_t v = 0;
  std::memcpy(&v, p, sizeof(v));
  return v;
}

bool SafeAddOffset(std::uintptr_t base, std::uintptr_t off, std::uintptr_t& out) noexcept {
  if (base > std::numeric_limits<std::uintptr_t>::max() - off) return false;
  out = base + off;
  return true;
}

bool SafeRipTarget(std::uintptr_t instr_end_addr, std::int32_t disp, std::uintptr_t& out) noexcept {
  if (disp >= 0) {
    const auto delta = static_cast<std::uintptr_t>(disp);
    return SafeAddOffset(instr_end_addr, delta, out);
  }
  const auto mag = static_cast<std::uintptr_t>(-static_cast<std::int64_t>(disp));
  if (instr_end_addr < mag) return false;
  out = instr_end_addr - mag;
  return true;
}

bool SafeRipTargetRva(std::uintptr_t instr_end_rva, std::int32_t disp, std::size_t image_size,
                      std::uintptr_t& out_rva) noexcept {
  std::uintptr_t target = 0;
  if (!SafeRipTarget(instr_end_rva, disp, target) || target >= image_size) return false;
  out_rva = target;
  return true;
}

bool ReadRva(const PeLayout& pe, TargetMemoryReader reader, void* ctx, std::uintptr_t rva,
             void* out, std::size_t len) noexcept {
  std::uintptr_t addr = 0;
  if (!pe.ValidRange(rva, len) || !SafeAddOffset(pe.image_base, rva, addr)) return false;
  return reader(ctx, addr, out, len);
}

bool ReadCStringRva(const PeLayout& pe, TargetMemoryReader reader, void* ctx, std::uintptr_t rva,
                    char* out, std::size_t capacity) noexcept {
  if (!capacity || !pe.ValidRange(rva, 1)) return false;
  const std::size_t max_len = std::min(capacity - 1, pe.image_size - rva);
  std::size_t pos = 0;
  while (pos < max_len) {
    const std::size_t chunk = std::min<std::size_t>(64, max_len - pos);
    if (!ReadRva(pe, reader, ctx, rva + pos, out + pos, chunk)) return false;
    for (std::size_t i = 0; i < chunk; ++i) {
      if (out[pos + i] == '\0') return true;
    }
    pos += chunk;
  }
  out[max_len] = '\0';
  return false;
}

bool EqualsIgnoreCaseAscii(const char* a, const char* b) noexcept {
  for (; *a && *b; ++a, ++b) {
    if (std::tolower(static_cast<unsigned char>(*a)) !=
        std::tolower(static_cast<unsigned char>(*b))) {
      return false;
    }
  }
  return *a == '\0' && *b == '\0';
}

// Note: Allocating internal helpers are intentionally NOT noexcept so std::bad_alloc
// propagates cleanly to ResolveGameTargets's top-level try/catch boundary.
bool ParsePeLayout(std::uintptr_t image_base, TargetMemoryReader reader, void* ctx, PeLayout& pe) {
  pe = {};
  if (!image_base || !reader) return false;
  std::array<unsigned char, 64> dos{};
  if (!reader(ctx, image_base, dos.data(), dos.size())) return false;
  if (ReadU16(dos.data()) != kDosMagic) return false;
  const std::int32_t lfanew = ReadI32(dos.data() + 0x3c);
  if (lfanew <= 0 || lfanew > 0x100000) return false;

  std::uintptr_t nt_addr = 0;
  if (!SafeAddOffset(image_base, static_cast<std::uintptr_t>(lfanew), nt_addr)) return false;
  std::array<unsigned char, 264> nt{};
  if (!reader(ctx, nt_addr, nt.data(), nt.size())) return false;
  if (ReadU32(nt.data()) != kPeSignature) return false;
  if (ReadU16(nt.data() + 4) != kMachineAmd64) return false;
  const std::uint16_t num_sections = ReadU16(nt.data() + 6);
  const std::uint16_t opt_size = ReadU16(nt.data() + 20);
  if (!num_sections || num_sections > 96 || opt_size < 112 || opt_size > 0x1000) return false;
  if (ReadU16(nt.data() + 24) != kOptionalMagicPe64) return false;

  const std::uint32_t image_size = ReadU32(nt.data() + 24 + 56);
  if (image_size < 0x1000 || image_base > std::numeric_limits<std::uintptr_t>::max() - image_size) {
    return false;
  }
  const std::uint32_t num_dirs = ReadU32(nt.data() + 24 + 108);

  pe.image_base = image_base;
  pe.image_size = image_size;
  if (num_dirs > 0 && opt_size >= 120) {
    pe.export_dir = {ReadU32(nt.data() + 24 + 112), ReadU32(nt.data() + 24 + 116)};
  }
  if (num_dirs > 1 && opt_size >= 128) {
    pe.import_dir = {ReadU32(nt.data() + 24 + 120), ReadU32(nt.data() + 24 + 124)};
  }
  if (num_dirs > 3 && opt_size >= 144) {
    pe.exception_dir = {ReadU32(nt.data() + 24 + 136), ReadU32(nt.data() + 24 + 140)};
  }

  const std::uintptr_t sec_table_rva = static_cast<std::uintptr_t>(lfanew) + 24u + opt_size;
  const std::size_t sec_table_bytes = static_cast<std::size_t>(num_sections) * 40u;
  if (!pe.ValidRange(sec_table_rva, sec_table_bytes)) return false;

  std::vector<unsigned char> sec_raw(sec_table_bytes);
  if (!ReadRva(pe, reader, ctx, sec_table_rva, sec_raw.data(), sec_raw.size())) return false;

  pe.sections.reserve(num_sections);
  for (std::uint16_t i = 0; i < num_sections; ++i) {
    const unsigned char* s = sec_raw.data() + static_cast<std::size_t>(i) * 40u;
    const std::uint32_t vsize = ReadU32(s + 8);
    const std::uint32_t vaddr = ReadU32(s + 12);
    const std::uint32_t rsize = ReadU32(s + 16);
    const std::uint32_t chars = ReadU32(s + 36);
    if (!vaddr || vaddr >= image_size) continue;
    const std::size_t max_v = image_size - vaddr;
    const std::size_t eff_v = std::min<std::size_t>(vsize ? vsize : rsize, max_v);
    std::size_t scan = eff_v;
    if (rsize && rsize < scan) scan = rsize;
    if (!eff_v) continue;
    pe.sections.push_back(PeSection{
        vaddr, eff_v, scan,
        (chars & kScnMemExecute) != 0,
        (chars & kScnMemRead) != 0,
        (chars & kScnMemWrite) != 0});
  }
  return !pe.sections.empty();
}

bool FindExportRva(const PeLayout& pe, TargetMemoryReader reader, void* ctx,
                   const char* symbol_name, std::uintptr_t& out_rva) noexcept {
  out_rva = 0;
  if (!pe.export_dir.rva || pe.export_dir.size < 40 || !pe.ValidRange(pe.export_dir.rva, 40)) {
    return false;
  }
  std::array<unsigned char, 40> dir{};
  if (!ReadRva(pe, reader, ctx, pe.export_dir.rva, dir.data(), dir.size())) return false;
  const std::uint32_t num_funcs = ReadU32(dir.data() + 20);
  const std::uint32_t num_names = ReadU32(dir.data() + 24);
  const std::uint32_t addr_funcs = ReadU32(dir.data() + 28);
  const std::uint32_t addr_names = ReadU32(dir.data() + 32);
  const std::uint32_t addr_ords = ReadU32(dir.data() + 36);
  if (!num_funcs || !num_names || num_names > 65536 || num_funcs > 65536) return false;
  if (!pe.ValidRange(addr_funcs, static_cast<std::size_t>(num_funcs) * 4u) ||
      !pe.ValidRange(addr_names, static_cast<std::size_t>(num_names) * 4u) ||
      !pe.ValidRange(addr_ords, static_cast<std::size_t>(num_names) * 2u)) {
    return false;
  }

  auto lookup_ordinal_rva = [&](std::uint32_t name_index, std::uintptr_t& func_rva) noexcept -> bool {
    std::array<unsigned char, 2> ord_buf{};
    if (!ReadRva(pe, reader, ctx, addr_ords + static_cast<std::uintptr_t>(name_index) * 2u,
                 ord_buf.data(), 2)) {
      return false;
    }
    const std::uint16_t ord = ReadU16(ord_buf.data());
    if (ord >= num_funcs) return false;
    std::array<unsigned char, 4> fn_buf{};
    if (!ReadRva(pe, reader, ctx, addr_funcs + static_cast<std::uintptr_t>(ord) * 4u,
                 fn_buf.data(), 4)) {
      return false;
    }
    const std::uintptr_t rva = ReadU32(fn_buf.data());
    if (rva >= pe.export_dir.rva && rva - pe.export_dir.rva < pe.export_dir.size) return false;
    if (!pe.InCode(rva, 16)) return false;
    func_rva = rva;
    return true;
  };

  std::uint32_t lo = 0, hi = num_names;
  char name_buf[256]{};
  while (lo < hi) {
    const std::uint32_t mid = lo + (hi - lo) / 2u;
    std::array<unsigned char, 4> nrva_buf{};
    if (!ReadRva(pe, reader, ctx, addr_names + static_cast<std::uintptr_t>(mid) * 4u,
                 nrva_buf.data(), 4)) {
      return false;
    }
    if (!ReadCStringRva(pe, reader, ctx, ReadU32(nrva_buf.data()), name_buf, sizeof(name_buf))) {
      break;
    }
    const int cmp = std::strcmp(name_buf, symbol_name);
    if (cmp == 0) return lookup_ordinal_rva(mid, out_rva);
    if (cmp < 0) lo = mid + 1u;
    else hi = mid;
  }

  for (std::uint32_t i = 0; i < num_names; ++i) {
    std::array<unsigned char, 4> nrva_buf{};
    if (!ReadRva(pe, reader, ctx, addr_names + static_cast<std::uintptr_t>(i) * 4u,
                 nrva_buf.data(), 4)) {
      return false;
    }
    if (!ReadCStringRva(pe, reader, ctx, ReadU32(nrva_buf.data()), name_buf, sizeof(name_buf))) {
      continue;
    }
    if (std::strcmp(name_buf, symbol_name) == 0) return lookup_ordinal_rva(i, out_rva);
  }
  return false;
}

bool FindImportSlotRva(const PeLayout& pe, TargetMemoryReader reader, void* ctx,
                       const char* dll_name, const char* func_name,
                       std::uintptr_t& out_slot_rva,
                       ImportAddressLookup import_lookup = nullptr,
                       void* import_lookup_ctx = nullptr) noexcept {
  out_slot_rva = 0;
  if (!pe.import_dir.rva || pe.import_dir.size < 20) return false;
  const std::uintptr_t live_target =
      import_lookup ? import_lookup(import_lookup_ctx, dll_name, func_name) : 0;

  for (std::uint32_t d = 0; d < 1024; ++d) {
    const std::uintptr_t desc_rva = pe.import_dir.rva + static_cast<std::uintptr_t>(d) * 20u;
    std::array<unsigned char, 20> desc{};
    if (!ReadRva(pe, reader, ctx, desc_rva, desc.data(), desc.size())) return false;
    const std::uint32_t oft = ReadU32(desc.data() + 0);
    const std::uint32_t name_rva = ReadU32(desc.data() + 12);
    const std::uint32_t ft = ReadU32(desc.data() + 16);
    if (!name_rva && !ft && !oft) break;
    if (!name_rva || !ft) continue;
    char mod_name[128]{};
    if (!ReadCStringRva(pe, reader, ctx, name_rva, mod_name, sizeof(mod_name))) continue;
    if (!EqualsIgnoreCaseAscii(mod_name, dll_name)) continue;

    if (oft) {
      for (std::uint32_t idx = 0; idx < 4096; ++idx) {
        std::array<unsigned char, 8> thunk_buf{};
        if (!ReadRva(pe, reader, ctx, oft + static_cast<std::uintptr_t>(idx) * 8u,
                     thunk_buf.data(), 8)) {
          break;
        }
        const std::uint64_t entry = ReadU64(thunk_buf.data());
        if (!entry) break;
        if (entry & (std::uint64_t{1} << 63)) continue;
        const std::uintptr_t hint_name_rva = static_cast<std::uintptr_t>(entry & 0x7fffffffu);
        char imp_name[128]{};
        if (!ReadCStringRva(pe, reader, ctx, hint_name_rva + 2u, imp_name, sizeof(imp_name))) {
          continue;
        }
        if (std::strcmp(imp_name, func_name) == 0) {
          const std::uintptr_t slot_rva = ft + static_cast<std::uintptr_t>(idx) * 8u;
          if (!pe.ValidRange(slot_rva, 8)) return false;
          out_slot_rva = slot_rva;
          return true;
        }
      }
    } else {
      // No OriginalFirstThunk: in a loaded image, FirstThunk contains resolved live
      // pointers; in an unmapped/unbound image, it contains hint/name RVAs < image_size.
      std::uintptr_t matched_live_slot = 0;
      std::uint32_t live_matches = 0;
      for (std::uint32_t idx = 0; idx < 4096; ++idx) {
        const std::uintptr_t slot_rva = ft + static_cast<std::uintptr_t>(idx) * 8u;
        std::array<unsigned char, 8> thunk_buf{};
        if (!ReadRva(pe, reader, ctx, slot_rva, thunk_buf.data(), 8)) break;
        const std::uint64_t entry = ReadU64(thunk_buf.data());
        if (!entry) break;
        if (live_target && static_cast<std::uintptr_t>(entry) == live_target) {
          matched_live_slot = slot_rva;
          ++live_matches;
          continue;
        }
        if (!(entry & (std::uint64_t{1} << 63)) && entry < pe.image_size) {
          const std::uintptr_t hint_name_rva = static_cast<std::uintptr_t>(entry);
          char imp_name[128]{};
          if (ReadCStringRva(pe, reader, ctx, hint_name_rva + 2u, imp_name, sizeof(imp_name)) &&
              std::strcmp(imp_name, func_name) == 0) {
            out_slot_rva = slot_rva;
            return true;
          }
        }
      }
      if (live_matches == 1 && matched_live_slot && pe.ValidRange(matched_live_slot, 8)) {
        out_slot_rva = matched_live_slot;
        return true;
      }
    }
  }
  return false;
}

bool FindRuntimeFunctionEntry(const PeLayout& pe, TargetMemoryReader reader, void* ctx,
                              std::uintptr_t target_rva, std::uintptr_t& out_begin,
                              std::uintptr_t& out_end, std::uintptr_t& out_unwind) noexcept {
  out_begin = 0;
  out_end = 0;
  out_unwind = 0;
  if (!pe.exception_dir.rva || pe.exception_dir.size < 12) return false;
  const std::size_t count = pe.exception_dir.size / 12u;
  if (!count || count > 2000000u || !pe.ValidRange(pe.exception_dir.rva, count * 12u)) return false;

  std::size_t lo = 0, hi = count;
  while (lo < hi) {
    const std::size_t mid = lo + (hi - lo) / 2u;
    std::array<unsigned char, 12> entry{};
    if (!ReadRva(pe, reader, ctx, pe.exception_dir.rva + mid * 12u, entry.data(), 12)) return false;
    const std::uint32_t begin = ReadU32(entry.data() + 0);
    const std::uint32_t end = ReadU32(entry.data() + 4);
    const std::uint32_t unwind = ReadU32(entry.data() + 8);
    if (target_rva < begin) {
      hi = mid;
    } else if (target_rva >= end) {
      lo = mid + 1u;
    } else {
      if (end <= begin || end - begin > 0x4000u || !pe.InCode(begin, end - begin)) return false;
      out_begin = begin;
      out_end = end;
      out_unwind = unwind;
      return true;
    }
  }
  return false;
}

bool FindRuntimeFunctionBounds(const PeLayout& pe, TargetMemoryReader reader, void* ctx,
                               std::uintptr_t target_rva, std::uintptr_t& out_begin,
                               std::uintptr_t& out_end) noexcept {
  std::uintptr_t unwind = 0;
  return FindRuntimeFunctionEntry(pe, reader, ctx, target_rva, out_begin, out_end, unwind);
}

// Resolves a function's full contiguous extent across MSVC shrink-wrapped
// UNW_FLAG_CHAININFO runtime-function continuations.
bool FindFunctionExtentWithChains(const PeLayout& pe, TargetMemoryReader reader, void* ctx,
                                  std::uintptr_t fn_rva, std::uintptr_t& out_end) noexcept {
  out_end = 0;
  std::uintptr_t begin = 0, end = 0, unwind = 0;
  if (!FindRuntimeFunctionEntry(pe, reader, ctx, fn_rva, begin, end, unwind) || begin != fn_rva) {
    return false;
  }
  for (unsigned chain = 0; chain < 16u && end - fn_rva < 0x4000u; ++chain) {
    std::uintptr_t next_begin = 0, next_end = 0, next_unwind = 0;
    if (!FindRuntimeFunctionEntry(pe, reader, ctx, end, next_begin, next_end, next_unwind) ||
        next_begin != end || next_end <= next_begin || next_end - fn_rva > 0x4000u) {
      break;
    }
    std::array<unsigned char, 4> unw_hdr{};
    if (!next_unwind || !ReadRva(pe, reader, ctx, next_unwind, unw_hdr.data(), 4)) break;
    const unsigned flags = unw_hdr[0] >> 3;
    if ((flags & 0x04u) == 0) break;  // UNW_FLAG_CHAININFO
    const std::size_t code_count = unw_hdr[2];
    const std::size_t aligned_codes = (code_count + 1u) & ~std::size_t{1u};
    const std::uintptr_t chain_rf_rva = next_unwind + 4u + aligned_codes * 2u;
    std::array<unsigned char, 12> chain_rf{};
    if (!ReadRva(pe, reader, ctx, chain_rf_rva, chain_rf.data(), 12)) break;
    const std::uintptr_t parent_begin = ReadU32(chain_rf.data() + 0);
    if (parent_begin < fn_rva || parent_begin >= end) break;
    end = next_end;
  }
  out_end = end;
  return true;
}

struct X64Insn {
  std::size_t len = 0;
  unsigned char rex = 0;
  unsigned char op = 0;
  unsigned char op2 = 0;
  bool is_0f = false;
  bool p66 = false;
  bool p67 = false;
  bool lock = false;
  bool rep = false;
  bool has_modrm = false;
  bool has_sib = false;
  unsigned char modrm = 0;
  unsigned char sib = 0;
  std::size_t disp_size = 0;
  std::size_t imm_size = 0;
  std::int64_t disp = 0;
  std::int64_t imm = 0;

  bool RexW() const noexcept { return (rex & 0x08u) != 0; }
  bool RexR() const noexcept { return (rex & 0x04u) != 0; }
  bool RexX() const noexcept { return (rex & 0x02u) != 0; }
  bool RexB() const noexcept { return (rex & 0x01u) != 0; }
  unsigned Mod() const noexcept { return (modrm >> 6) & 3u; }
  unsigned RegField() const noexcept { return (RexR() ? 8u : 0u) | ((modrm >> 3) & 7u); }
  unsigned RmField() const noexcept { return (RexB() ? 8u : 0u) | (modrm & 7u); }
  unsigned SibScale() const noexcept { return (sib >> 6) & 3u; }
  unsigned SibIndex() const noexcept { return (RexX() ? 8u : 0u) | ((sib >> 3) & 7u); }
  unsigned SibBase() const noexcept { return (RexB() ? 8u : 0u) | (sib & 7u); }
  bool IsRipRel() const noexcept { return has_modrm && Mod() == 0 && (modrm & 7u) == 5u; }
  bool IsRspMem() const noexcept {
    return has_modrm && Mod() != 3 && has_sib && !RexB() && !RexX() &&
           (sib & 7u) == 4u && ((sib >> 3) & 7u) == 4u;
  }
  bool IsSimpleBaseMem(unsigned& base_reg) const noexcept {
    if (!has_modrm || Mod() == 3 || IsRipRel()) return false;
    if (!has_sib) {
      base_reg = RmField();
      return true;
    }
    if (!RexX() && ((sib >> 3) & 7u) == 4u && !(Mod() == 0 && (sib & 7u) == 5u)) {
      base_reg = SibBase();
      return true;
    }
    return false;
  }
};

// Bounded, self-contained x86-64 instruction decoder for standard MSVC/Clang
// codegen inside Wwise functions. Returns false on unknown or truncated opcodes.
bool DecodeX64(const unsigned char* data, std::size_t rem, X64Insn& out) noexcept {
  out = {};
  if (!data || !rem) return false;
  std::size_t p = 0;
  // Legacy prefixes (at most 4).
  for (int i = 0; i < 4 && p < rem; ++i) {
    const unsigned char b = data[p];
    if (b == 0x66u) { out.p66 = true; ++p; }
    else if (b == 0x67u) { out.p67 = true; ++p; }
    else if (b == 0xf0u) { out.lock = true; ++p; }
    else if (b == 0xf2u || b == 0xf3u) { out.rep = true; ++p; }
    else if (b == 0x26u || b == 0x2eu || b == 0x36u || b == 0x3eu || b == 0x64u || b == 0x65u) { ++p; }
    else break;
  }
  if (out.p67 || p >= rem) return false;
  if ((data[p] & 0xf0u) == 0x40u) {
    out.rex = data[p++];
    if (p >= rem) return false;
  }

  const unsigned char op = data[p++];
  out.op = op;
  bool need_modrm = false;
  std::size_t imm_size = 0;
  bool f6_f7_imm = false;

  if (op == 0x0fu) {
    if (p >= rem) return false;
    out.is_0f = true;
    const unsigned char op2 = data[p++];
    out.op2 = op2;
    if ((op2 >= 0x10u && op2 <= 0x17u) || op2 == 0x1fu ||
        (op2 >= 0x28u && op2 <= 0x2fu) || (op2 >= 0x40u && op2 <= 0x4fu) ||
        (op2 >= 0x50u && op2 <= 0x6fu) || op2 == 0x7eu || op2 == 0x7fu ||
        (op2 >= 0x90u && op2 <= 0x9fu) || op2 == 0xa3u || op2 == 0xabu ||
        op2 == 0xafu || op2 == 0xb0u || op2 == 0xb1u || op2 == 0xb6u ||
        op2 == 0xb7u || op2 == 0xbbu || op2 == 0xbcu || op2 == 0xbdu ||
        op2 == 0xbeu || op2 == 0xbfu || op2 == 0xc0u || op2 == 0xc1u) {
      need_modrm = true;
    } else if ((op2 >= 0x70u && op2 <= 0x73u) || op2 == 0xa4u || op2 == 0xacu ||
               op2 == 0xbau || op2 == 0xc2u || op2 == 0xc6u) {
      need_modrm = true;
      imm_size = 1;
    } else if (op2 >= 0x80u && op2 <= 0x8fu) {
      imm_size = 4;
    } else if (op2 >= 0xc8u && op2 <= 0xcfu) {
      // bswap r32/r64
    } else {
      return false;
    }
  } else {
    const unsigned char lo = op & 0x07u;
    if (op < 0x40u) {
      if (lo <= 3u) need_modrm = true;
      else if (lo == 4u) imm_size = 1;
      else if (lo == 5u) imm_size = (out.p66 && !out.RexW()) ? 2 : 4;
      else return false;
    } else if (op >= 0x50u && op <= 0x5fu) {
      // push / pop r64
    } else if (op == 0x63u || (op >= 0x84u && op <= 0x8bu) || op == 0x8du ||
               (op >= 0xd0u && op <= 0xd3u) || op == 0xfeu || op == 0xffu) {
      need_modrm = true;
    } else if (op == 0x68u) {
      imm_size = (out.p66 && !out.RexW()) ? 2 : 4;
    } else if (op == 0x69u || op == 0x81u || op == 0xc7u) {
      need_modrm = true;
      imm_size = (out.p66 && !out.RexW()) ? 2 : 4;
    } else if (op == 0x6au || (op >= 0x70u && op <= 0x7fu) || op == 0xa8u ||
               (op >= 0xb0u && op <= 0xb7u) || op == 0xebu) {
      imm_size = 1;
    } else if (op == 0x6bu || op == 0x80u || op == 0x82u || op == 0x83u ||
               op == 0xc0u || op == 0xc1u || op == 0xc6u) {
      need_modrm = true;
      imm_size = 1;
    } else if ((op >= 0x90u && op <= 0x99u) || op == 0xc3u || op == 0xc9u || op == 0xccu) {
      // nop / xchg / cdq / ret / leave / int3
    } else if (op == 0xa9u) {
      imm_size = (out.p66 && !out.RexW()) ? 2 : 4;
    } else if (op >= 0xb8u && op <= 0xbfu) {
      imm_size = out.RexW() ? 8 : (out.p66 ? 2 : 4);
    } else if (op == 0xc2u) {
      imm_size = 2;
    } else if (op == 0xe8u || op == 0xe9u) {
      imm_size = 4;
    } else if (op == 0xf6u || op == 0xf7u) {
      need_modrm = true;
      f6_f7_imm = true;
    } else {
      return false;
    }
  }

  if (need_modrm) {
    if (p >= rem) return false;
    out.has_modrm = true;
    out.modrm = data[p++];
    const unsigned mod = out.Mod();
    const unsigned rm = out.modrm & 7u;
    if (f6_f7_imm && ((out.modrm >> 3) & 7u) <= 1u) {
      imm_size = (op == 0xf6u) ? 1 : ((out.p66 && !out.RexW()) ? 2 : 4);
    }
    if (mod != 3u) {
      if (rm == 4u) {
        if (p >= rem) return false;
        out.has_sib = true;
        out.sib = data[p++];
        if (mod == 0u && (out.sib & 7u) == 5u) out.disp_size = 4;
      } else if (mod == 0u && rm == 5u) {
        out.disp_size = 4;
      }
      if (mod == 1u) out.disp_size = 1;
      else if (mod == 2u) out.disp_size = 4;
    }
  }

  if (out.disp_size) {
    if (p + out.disp_size > rem) return false;
    if (out.disp_size == 1) out.disp = static_cast<std::int8_t>(data[p]);
    else if (out.disp_size == 4) out.disp = ReadI32(data + p);
    p += out.disp_size;
  }

  out.imm_size = imm_size;
  if (imm_size) {
    if (p + imm_size > rem) return false;
    if (imm_size == 1) out.imm = static_cast<std::int8_t>(data[p]);
    else if (imm_size == 2) out.imm = static_cast<std::int16_t>(ReadU16(data + p));
    else if (imm_size == 4) out.imm = ReadI32(data + p);
    else if (imm_size == 8) out.imm = static_cast<std::int64_t>(ReadU64(data + p));
    p += imm_size;
  }

  if (p == 0 || p > 15u) return false;
  out.len = p;
  return true;
}

unsigned GprBit8(bool has_rex, unsigned reg) noexcept {
  if (!has_rex && reg >= 4u && reg < 8u) return 1u << (reg - 4u);
  return 1u << (reg & 15u);
}

// Conservative bitmask of GPRs (0..15) written by `insn` (Win64 ABI for calls).
unsigned GprWriteMask(const X64Insn& insn) noexcept {
  constexpr unsigned kWin64Volatile =
      (1u << 0) | (1u << 1) | (1u << 2) | (1u << 8) | (1u << 9) | (1u << 10) | (1u << 11);
  if (insn.is_0f) {
    const unsigned char op2 = insn.op2;
    if ((op2 >= 0x40u && op2 <= 0x4fu) || op2 == 0xafu || op2 == 0xb6u || op2 == 0xb7u ||
        op2 == 0xbcu || op2 == 0xbdu || op2 == 0xbeu || op2 == 0xbfu) {
      return 1u << insn.RegField();
    }
    if (op2 >= 0x90u && op2 <= 0x9fu) {
      return insn.Mod() == 3u ? GprBit8(insn.rex != 0, insn.RmField()) : 0u;
    }
    if (op2 == 0xb0u || op2 == 0xb1u) {
      unsigned mask = 1u << 0;
      if (insn.Mod() == 3u) mask |= (op2 == 0xb0u ? GprBit8(insn.rex != 0, insn.RmField()) : (1u << insn.RmField()));
      return mask;
    }
    if (op2 == 0xc0u || op2 == 0xc1u) {
      unsigned mask = (op2 == 0xc0u) ? GprBit8(insn.rex != 0, insn.RegField()) : (1u << insn.RegField());
      if (insn.Mod() == 3u) mask |= (op2 == 0xc0u ? GprBit8(insn.rex != 0, insn.RmField()) : (1u << insn.RmField()));
      return mask;
    }
    if (op2 >= 0xc8u && op2 <= 0xcfu) {
      return 1u << ((insn.RexB() ? 8u : 0u) | static_cast<unsigned>(op2 - 0xc8u));
    }
    if (op2 == 0x7eu && insn.Mod() == 3u) return 1u << insn.RmField();
    return 0u;
  }

  const unsigned char op = insn.op;
  if (op == 0xe8u) return kWin64Volatile;
  if (op == 0xffu) {
    const unsigned ext = (insn.modrm >> 3) & 7u;
    if (ext == 2u) return kWin64Volatile;  // call r/m64
    if (ext == 6u) return 1u << 4;         // push r/m64
    if (ext <= 1u && insn.Mod() == 3u) return 1u << insn.RmField();
    return 0u;
  }
  if (op == 0xfeu) {
    const unsigned ext = (insn.modrm >> 3) & 7u;
    return (ext <= 1u && insn.Mod() == 3u) ? GprBit8(insn.rex != 0, insn.RmField()) : 0u;
  }
  if (op >= 0x50u && op <= 0x57u) return 1u << 4;  // push
  if (op >= 0x58u && op <= 0x5fu) {
    return (1u << 4) | (1u << ((insn.RexB() ? 8u : 0u) | static_cast<unsigned>(op - 0x58u)));
  }
  if (op >= 0xb0u && op <= 0xb7u) {
    return GprBit8(insn.rex != 0, (insn.RexB() ? 8u : 0u) | static_cast<unsigned>(op - 0xb0u));
  }
  if (op >= 0xb8u && op <= 0xbfu) {
    return 1u << ((insn.RexB() ? 8u : 0u) | static_cast<unsigned>(op - 0xb8u));
  }
  if (op == 0x90u && !insn.RexB()) return 0u;  // nop
  if (op >= 0x90u && op <= 0x97u) {
    return (1u << 0) | (1u << ((insn.RexB() ? 8u : 0u) | static_cast<unsigned>(op - 0x90u)));
  }
  if (op == 0x98u) return 1u << 0;
  if (op == 0x99u) return 1u << 2;
  if (op == 0x63u || op == 0x69u || op == 0x6bu || op == 0x8bu || op == 0x8du) {
    return 1u << insn.RegField();
  }
  if (op == 0x8au) return GprBit8(insn.rex != 0, insn.RegField());
  if (op == 0x88u) return insn.Mod() == 3u ? GprBit8(insn.rex != 0, insn.RmField()) : 0u;
  if (op == 0x89u) return insn.Mod() == 3u ? (1u << insn.RmField()) : 0u;
  if (op == 0x86u) {
    unsigned mask = GprBit8(insn.rex != 0, insn.RegField());
    if (insn.Mod() == 3u) mask |= GprBit8(insn.rex != 0, insn.RmField());
    return mask;
  }
  if (op == 0x87u) {
    unsigned mask = 1u << insn.RegField();
    if (insn.Mod() == 3u) mask |= (1u << insn.RmField());
    return mask;
  }
  if (op < 0x38u) {
    const unsigned char lo = op & 0x07u;
    if (lo == 0u) return insn.Mod() == 3u ? GprBit8(insn.rex != 0, insn.RmField()) : 0u;
    if (lo == 1u) return insn.Mod() == 3u ? (1u << insn.RmField()) : 0u;
    if (lo == 2u) return GprBit8(insn.rex != 0, insn.RegField());
    if (lo == 3u) return 1u << insn.RegField();
    if (lo == 4u || lo == 5u) return 1u << 0;
  }
  if (op == 0x80u || op == 0x82u) {
    const unsigned ext = (insn.modrm >> 3) & 7u;
    return (ext != 7u && insn.Mod() == 3u) ? GprBit8(insn.rex != 0, insn.RmField()) : 0u;
  }
  if (op == 0x81u || op == 0x83u) {
    const unsigned ext = (insn.modrm >> 3) & 7u;
    return (ext != 7u && insn.Mod() == 3u) ? (1u << insn.RmField()) : 0u;
  }
  if (op == 0xc0u || op == 0xc6u || op == 0xd0u || op == 0xd2u) {
    return insn.Mod() == 3u ? GprBit8(insn.rex != 0, insn.RmField()) : 0u;
  }
  if (op == 0xc1u || op == 0xc7u || op == 0xd1u || op == 0xd3u) {
    return insn.Mod() == 3u ? (1u << insn.RmField()) : 0u;
  }
  if (op == 0xf6u || op == 0xf7u) {
    const unsigned ext = (insn.modrm >> 3) & 7u;
    if (ext <= 1u) return 0u;  // test
    if (ext <= 3u) {
      if (insn.Mod() != 3u) return 0u;
      return (op == 0xf6u) ? GprBit8(insn.rex != 0, insn.RmField()) : (1u << insn.RmField());
    }
    return (1u << 0) | (1u << 2);  // mul/imul/div/idiv
  }
  if (op == 0xc9u) return (1u << 4) | (1u << 5);  // leave
  return 0u;
}

bool MatchMasked(const unsigned char* actual, const unsigned char* pattern, std::size_t len,
                 const std::size_t* wild_ranges, std::size_t wild_count) noexcept {
  std::size_t w = 0;
  for (std::size_t i = 0; i < len; ++i) {
    while (w < wild_count && i >= wild_ranges[w * 2] + wild_ranges[w * 2 + 1]) ++w;
    if (w < wild_count && i >= wild_ranges[w * 2] &&
        i < wild_ranges[w * 2] + wild_ranges[w * 2 + 1]) {
      continue;
    }
    if (actual[i] != pattern[i]) return false;
  }
  return true;
}

bool MatchPattern(const unsigned char* actual, const std::int16_t* pattern,
                  std::size_t len) noexcept {
  for (std::size_t i = 0; i < len; ++i) {
    if (pattern[i] >= 0 && actual[i] != static_cast<unsigned char>(pattern[i])) return false;
  }
  return true;
}

struct SenderConstantSpec {
  std::size_t disp_offset;
  std::array<unsigned char, 8> bytes;
  std::size_t size;
};

constexpr std::array<SenderConstantSpec, 8> kSenderConstants{{
    {0x08, {{0x9a, 0x99, 0x99, 0x99, 0x99, 0x99, 0xa9, 0x3f}}, 8},  // 0.05 (double)
    {0x11, {{0xcd, 0xcc, 0xcc, 0x3e}}, 4},                           // 0.4f
    {0x1b, {{0xa0, 0x32, 0x93, 0x47}}, 4},                           // 75365.25f
    {0x23, {{0x00, 0x99, 0x19, 0x46}}, 4},                           // 9830.25f
    {0x43, {{0x81, 0x32, 0x33, 0x46}}, 4},                           // 11468.626f
    {0x4b, {{0x66, 0xd6, 0xa3, 0x45}}, 4},                           // 5242.8f
    {0x70, {{0x00, 0xff, 0x5f, 0x47}}, 4},                           // 57343.0f
    {0x78, {{0x00, 0x00, 0x00, 0x46}}, 4},                           // 8192.0f
}};

constexpr std::array<std::size_t, 18> kSenderWildRanges{{
    0x08, 4, 0x11, 4, 0x1b, 4, 0x23, 4, 0x43, 4, 0x4b, 4, 0x70, 4, 0x78, 4, 0x8f, 4}};

constexpr std::array<std::size_t, 20> kTermWildRanges{{
    0x1f, 4, 0x38, 4, 0x78, 4, 0x85, 4, 0x8e, 4, 0x94, 4, 0x9b, 4, 0xa2, 4, 0xa9, 4, 0xc6, 4}};

constexpr std::array<std::size_t, 2> kCommonInitWildRanges{{0x49, 4}};
constexpr std::array<std::size_t, 2> kFrameUpdateWildRanges{{0x14, 4}};

constexpr std::array<unsigned char, 32> kConsumeSignature{{
    0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c, 0x24, 0x20, 0x56, 0x57, 0x8b, 0x79, 0x0c, 0x33,
    0xed, 0x89, 0x69, 0x08, 0x48, 0x8b, 0xf2, 0x8b, 0x42, 0x08, 0x4c, 0x8b, 0xd9, 0x0f, 0xb6, 0xc0}};

constexpr std::array<unsigned char, 32> kMotionSourceInitSignature{{
    0x48, 0x8b, 0x54, 0x24, 0x28, 0x4c, 0x89, 0x41, 0x70, 0x4c, 0x89, 0x49, 0x68, 0x41, 0x0f, 0xb6,
    0x81, 0x90, 0x00, 0x00, 0x00, 0x88, 0x42, 0x04, 0x81, 0x62, 0x04, 0xff, 0x00, 0x00, 0x00, 0x8b}};

constexpr std::array<unsigned char, 32> kMotionSourceExecuteSignature{{
    0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xec, 0x78, 0xc7, 0x42, 0x0c, 0x2d, 0x00, 0x00, 0x00, 0x4c,
    0x8b, 0xf1, 0x48, 0x8b, 0x49, 0x68, 0x0f, 0x57, 0xc9, 0x4c, 0x89, 0x64, 0x24, 0x68, 0x4c, 0x8b}};

constexpr std::array<unsigned char, 32> kStateMgrApplySignature{{
    0x44, 0x89, 0x44, 0x24, 0x18, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8d,
    0x6c, 0x24, 0xd9, 0x48, 0x81, 0xec, 0xf8, 0x00, 0x00, 0x00, 0x48, 0x8b, 0x01, 0x45, 0x0f, 0xb6}};

// Complete 72-byte masked QueuePostEvent signature (proves 7-argument ABI,
// g_pIndex + 0xc0 event table, bucket count +0x30, and buckets ptr +0x28).
constexpr std::array<std::int16_t, 72> kQueuePostEventPattern{{
    0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48, 0x89, 0x7c, 0x24, 0x20, 0x41,
    0x54, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xec, 0x30, 0x48, 0x8b, 0x1d, -1,   -1,   -1,   -1,
    0x8b, 0xf1, 0x48, 0x81, 0xc3, 0xc0, 0x00, 0x00, 0x00, 0x4d, 0x8b, 0xf1, 0x48, 0x8b, 0xcb, 0x45,
    0x8b, 0xf8, 0x4c, 0x8b, 0xe2, 0xff, 0x15, -1,   -1,   -1,   -1,   0x8b, 0x4b, 0x30, 0x85, 0xc9,
    0x74, 0x21, 0x48, 0x8b, 0x7b, 0x28, 0x33, 0xd2}};

constexpr std::array<std::int16_t, 49> kBusCtorPattern{{
    0x33, 0xc0, 0x48, 0x8b, 0xcb, 0x48, 0x89, 0x83, 0xe0, 0x00, 0x00, 0x00, 0x48, 0x89, 0x83, 0xe8,
    0x00, 0x00, 0x00, 0x48, 0x8d, 0x05, -1,   -1,   -1,   -1,   0x48, 0x89, 0x03, 0x48, 0x8d, 0x05,
    -1,   -1,   -1,   -1,   0x48, 0x89, 0x43, 0x18, 0x48, 0x8d, 0x05, -1,   -1,   -1,   -1,   0x48,
    0x89}};

constexpr std::array<std::int16_t, 46> kMotionSourceCtorPattern{{
    0x48, 0x83, 0xec, 0x28, 0x48, 0x8b, 0x01, 0xba, 0x78, 0x00, 0x00, 0x00, 0xff, 0x50, 0x08, 0x48,
    0x85, 0xc0, 0x74, -1,   0x48, 0x8d, 0x0d, -1,   -1,   -1,   -1,   0x48, 0x89, 0x08, 0x33, 0xc9,
    0x48, 0x89, 0x48, 0x08, 0x33, 0xd2, 0x48, 0x89, 0x48, 0x70, 0x48, 0x89, 0x48, 0x68}};

constexpr std::array<std::int16_t, 64> kSourceContextCtorPattern{{
    0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0xd9, 0xe8, -1,   -1,   -1,   -1,   0x48, 0x8d,
    0x05, -1,   -1,   -1,   -1,   0x48, 0x89, 0x03, 0x48, 0x8d, 0x05, -1,   -1,   -1,   -1,   0x48,
    0x89, 0x43, 0x28, 0x48, 0x8d, 0x05, -1,   -1,   -1,   -1,   0x48, 0x89, 0x43, 0x30, 0x48, 0x8d,
    0x05, -1,   -1,   -1,   -1,   0xc6, 0x43, 0x3c, 0x00, 0x81, 0x63, 0x3c, 0xff, 0x00, 0x00, 0x00}};

constexpr std::array<std::int16_t, 58> kPbiCtorPattern{{
    0x48, 0x8d, 0x8f, 0xa8, 0x01, 0x00, 0x00, 0xe8, -1,   -1,   -1,   -1,   0x4c, 0x89, 0xb7, 0xd0,
    0x01, 0x00, 0x00, 0x48, 0x8d, 0x05, -1,   -1,   -1,   -1,   0x48, 0x89, 0x07, 0x48, 0x8d, 0x05,
    -1,   -1,   -1,   -1,   0x48, 0x89, 0x47, 0x10, 0x48, 0x8d, 0x05, -1,   -1,   -1,   -1,   0x48,
    0x89, 0x47, 0x18, 0x4c, 0x89, 0xb7, 0xd8, 0x01, 0x00, 0x00}};

constexpr std::array<std::int16_t, 78> kSoundDtorPattern{{
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8d, 0x05, -1,   -1,   -1,
    -1,   0x48, 0x8b, 0xf9, 0x48, 0x89, 0x01, 0x8b, 0xda, 0x48, 0x8d, 0x05, -1,   -1,   -1,   -1,
    0x48, 0x89, 0x41, 0x18, 0x48, 0x8d, 0x05, -1,   -1,   -1,   -1,   0x48, 0x89, 0x41, 0x30, 0x48,
    0x81, 0xc1, 0xd8, 0x00, 0x00, 0x00, 0xe8, -1,   -1,   -1,   -1,   0x48, 0x8b, 0xcf, 0xe8, -1,
    -1,   -1,   -1,   0xf6, 0xc3, 0x01, 0x74, 0x0d, 0xba, 0xf8, 0x00, 0x00, 0x00, 0x48}};

struct UniqueRva {
  std::uintptr_t value = 0;
  std::uint32_t count = 0;
  void Add(std::uintptr_t rva) noexcept {
    if (count == 0) {
      value = rva;
      count = 1;
    } else if (value != rva) {
      ++count;
    }
  }
  bool Unique() const noexcept { return count == 1 && value != 0; }
};

// Decodes ExecuteActionOnEvent instruction-by-instruction and proves the full
// register dataflow chain:
//   mov <reg>, [rip+g_pIndex] -> add/lea <map>, <reg>+0xc0 ->
//   mov r32, [<map>+0x30] (count) & mov <buckets>, [<map>+0x28] ->
//   mov <node>, [<buckets>+<idx>*8] -> cmp [<node>+0x10], r32 (key)
// without any intervening clobber of tracked registers.
bool FindIndexGlobalInExecuteAction(const PeLayout& pe, TargetMemoryReader reader, void* ctx,
                                    std::uintptr_t fn_rva, std::uintptr_t& out_global_rva) noexcept {
  out_global_rva = 0;
  std::size_t max_len = 0x70u;
  std::uintptr_t fn_end = 0;
  if (FindFunctionExtentWithChains(pe, reader, ctx, fn_rva, fn_end) && fn_end > fn_rva) {
    max_len = std::min<std::size_t>(fn_end - fn_rva, 0x90u);
  }
  std::array<unsigned char, 0x90> code{};
  const std::size_t len = std::min(max_len, pe.image_size - fn_rva);
  if (len < 0x38u || !ReadRva(pe, reader, ctx, fn_rva, code.data(), len)) return false;

  int loaded_reg = -1;
  std::uintptr_t loaded_global = 0;
  int map_reg = -1;
  std::uintptr_t map_global = 0;
  bool saw_count_30 = false;
  bool saw_buckets_28 = false;
  int buckets_reg = -1;
  int node_reg = -1;
  bool saw_key_10 = false;

  UniqueRva found{};
  std::size_t pos = 0;
  while (pos < len) {
    X64Insn insn{};
    if (!DecodeX64(code.data() + pos, len - pos, insn)) break;
    const std::size_t next_pos = pos + insn.len;
    if (!insn.is_0f && (insn.op == 0xc3u || insn.op == 0xccu)) break;

    bool set_loaded = false;
    bool set_map = false;
    bool set_buckets = false;
    bool set_node = false;

    // 1. `mov r64, qword ptr [rip+disp32]` targeting writable .data.
    if (!insn.is_0f && insn.op == 0x8bu && insn.RexW() && insn.IsRipRel()) {
      std::uintptr_t target_rva = 0;
      if (SafeRipTargetRva(fn_rva + next_pos, static_cast<std::int32_t>(insn.disp), pe.image_size,
                           target_rva) &&
          pe.InWritableData(target_rva, 8)) {
        loaded_reg = static_cast<int>(insn.RegField());
        loaded_global = target_rva;
        set_loaded = true;
      }
    }

    // 2. `add <loaded_reg>, 0xc0` or `lea <dst>, [<loaded_reg>+0xc0]`.
    if (loaded_reg >= 0) {
      if (!insn.is_0f && insn.op == 0x81u && insn.RexW() && insn.Mod() == 3u &&
          ((insn.modrm >> 3) & 7u) == 0u && static_cast<int>(insn.RmField()) == loaded_reg &&
          insn.imm == 0xc0) {
        map_reg = loaded_reg;
        map_global = loaded_global;
        saw_count_30 = false;
        saw_buckets_28 = false;
        buckets_reg = -1;
        node_reg = -1;
        saw_key_10 = false;
        set_map = true;
      } else if (!insn.is_0f && insn.op == 0x8du && insn.RexW() && insn.disp == 0xc0) {
        unsigned base = 0;
        if (insn.IsSimpleBaseMem(base) && static_cast<int>(base) == loaded_reg) {
          map_reg = static_cast<int>(insn.RegField());
          map_global = loaded_global;
          saw_count_30 = false;
          saw_buckets_28 = false;
          buckets_reg = -1;
          node_reg = -1;
          saw_key_10 = false;
          set_map = true;
        }
      }
    }

    // 3. Reads bound strictly to `map_reg`, `buckets_reg`, and `node_reg`.
    if (map_reg >= 0 && !set_map) {
      unsigned base = 0;
      if (!insn.is_0f && insn.op == 0x8bu && !insn.RexW() && !insn.p66 &&
          insn.IsSimpleBaseMem(base) && static_cast<int>(base) == map_reg && insn.disp == 0x30) {
        saw_count_30 = true;
      } else if (!insn.is_0f && insn.op == 0x8bu && insn.RexW() &&
                 insn.IsSimpleBaseMem(base) && static_cast<int>(base) == map_reg &&
                 insn.disp == 0x28) {
        saw_buckets_28 = true;
        buckets_reg = static_cast<int>(insn.RegField());
        node_reg = -1;
        set_buckets = true;
      }
    }
    if (buckets_reg >= 0 && !set_buckets && !insn.is_0f && insn.op == 0x8bu && insn.RexW() &&
        insn.Mod() == 0u && insn.has_sib && insn.SibScale() == 3u &&
        static_cast<int>(insn.SibBase()) == buckets_reg && insn.SibIndex() != 4u) {
      node_reg = static_cast<int>(insn.RegField());
      set_node = true;
    }
    if (node_reg >= 0 && !set_node && !insn.is_0f && (insn.op == 0x39u || insn.op == 0x3bu) &&
        !insn.RexW() && !insn.p66) {
      unsigned base = 0;
      if (insn.IsSimpleBaseMem(base) && static_cast<int>(base) == node_reg && insn.disp == 0x10) {
        saw_key_10 = true;
      }
    }

    if (map_reg >= 0 && saw_count_30 && saw_buckets_28 && saw_key_10) {
      found.Add(map_global);
      map_reg = -1;
      buckets_reg = -1;
      node_reg = -1;
      saw_count_30 = saw_buckets_28 = saw_key_10 = false;
    }

    // 4. Invalidate any tracked register overwritten by this instruction.
    const unsigned written = GprWriteMask(insn);
    if (!set_loaded && loaded_reg >= 0 && (written & (1u << static_cast<unsigned>(loaded_reg)))) {
      loaded_reg = -1;
      loaded_global = 0;
    }
    if (!set_map && map_reg >= 0 && (written & (1u << static_cast<unsigned>(map_reg)))) {
      map_reg = -1;
      map_global = 0;
      saw_count_30 = saw_buckets_28 = saw_key_10 = false;
      buckets_reg = -1;
      node_reg = -1;
    }
    if (!set_buckets && buckets_reg >= 0 && (written & (1u << static_cast<unsigned>(buckets_reg)))) {
      buckets_reg = -1;
    }
    if (!set_node && node_reg >= 0 && (written & (1u << static_cast<unsigned>(node_reg)))) {
      node_reg = -1;
    }

    pos = next_pos;
  }

  if (!found.Unique()) return false;
  out_global_rva = found.value;
  return true;
}

// Updates `this_mask` and `zero_mask` register sets across a single x64 instruction.
void StepCtorRegMasks(const X64Insn& insn, unsigned& this_mask, unsigned& zero_mask) noexcept {
  // Check `xor r32, r32` / `xor r64, r64` (self-zeroing) or `mov r, 0`.
  if (!insn.is_0f && (insn.op == 0x31u || insn.op == 0x33u) && !insn.p66 && insn.Mod() == 3u &&
      insn.RegField() == insn.RmField()) {
    const unsigned dst = 1u << insn.RmField();
    zero_mask |= dst;
    this_mask &= ~dst;
    return;
  }
  if (!insn.is_0f && insn.op >= 0xb8u && insn.op <= 0xbfu && !insn.p66 && insn.imm == 0) {
    const unsigned dst = 1u << ((insn.RexB() ? 8u : 0u) | static_cast<unsigned>(insn.op - 0xb8u));
    zero_mask |= dst;
    this_mask &= ~dst;
    return;
  }
  if (!insn.is_0f && insn.op == 0xc7u && !insn.p66 && insn.Mod() == 3u &&
      ((insn.modrm >> 3) & 7u) == 0u && insn.imm == 0) {
    const unsigned dst = 1u << insn.RmField();
    zero_mask |= dst;
    this_mask &= ~dst;
    return;
  }
  // Propagate `mov r64, r64`.
  if (!insn.is_0f && (insn.op == 0x89u || insn.op == 0x8bu) && insn.RexW() && insn.Mod() == 3u) {
    const unsigned src = (insn.op == 0x89u) ? insn.RegField() : insn.RmField();
    const unsigned dst = (insn.op == 0x89u) ? insn.RmField() : insn.RegField();
    const unsigned dst_bit = 1u << dst;
    if (this_mask & (1u << src)) this_mask |= dst_bit;
    else this_mask &= ~dst_bit;
    if (zero_mask & (1u << src)) zero_mask |= dst_bit;
    else zero_mask &= ~dst_bit;
    return;
  }
  const unsigned written = GprWriteMask(insn);
  this_mask &= ~written;
  zero_mask &= ~written;
}

bool IsZeroStoreToThisOffset(const X64Insn& insn, unsigned this_mask, unsigned zero_mask,
                             std::int64_t& out_offset) noexcept {
  unsigned base = 0;
  if (insn.is_0f || !insn.RexW() || !insn.IsSimpleBaseMem(base)) return false;
  if (!(this_mask & (1u << base))) return false;
  if (insn.op == 0x89u && (zero_mask & (1u << insn.RegField()))) {
    out_offset = insn.disp;
    return true;
  }
  if (insn.op == 0xc7u && ((insn.modrm >> 3) & 7u) == 0u && insn.imm == 0) {
    out_offset = insn.disp;
    return true;
  }
  return false;
}

// Verifies a subobject constructor zeroes qword `[this + field_offset]`.
bool VerifyCtorZeroesField(const PeLayout& pe, TargetMemoryReader reader, void* ctx,
                           std::uintptr_t ctor_rva, std::int64_t field_offset) noexcept {
  if (!pe.InCode(ctor_rva, 8)) return false;
  std::array<unsigned char, 0x40> code{};
  const std::size_t len = std::min(code.size(), pe.image_size - ctor_rva);
  if (len < 8 || !ReadRva(pe, reader, ctx, ctor_rva, code.data(), len)) return false;

  unsigned this_mask = 1u << 1;  // rcx
  unsigned zero_mask = 0u;
  std::size_t pos = 0;
  while (pos < len) {
    X64Insn insn{};
    if (!DecodeX64(code.data() + pos, len - pos, insn)) break;
    if (!insn.is_0f && (insn.op == 0xc3u || insn.op == 0xccu)) break;
    std::int64_t off = 0;
    if (IsZeroStoreToThisOffset(insn, this_mask, zero_mask, off) && off == field_offset) {
      return true;
    }
    StepCtorRegMasks(insn, this_mask, zero_mask);
    pos += insn.len;
  }
  return false;
}

// Verifies that the CAkBus ctor match is preceded by `call CAkBusBase::ctor`
// forwarding `this` unchanged into `CAkParameterNodeBase::ctor`, and proves
// all four fields read by natural_probe are zero-initialized on `this`:
//   +0x28 (states, via sub-ctor at [this+0x18] zeroing +0x10, or direct)
//   +0x38 (rtpc, via sub-ctor at [this+0x30] zeroing +0x08, or direct)
//   +0x68 (sis, direct zero store on `this`)
//   +0xa8 (authored, direct zero store on `this`)
bool VerifyBusBasePropertyLayout(const PeLayout& pe, TargetMemoryReader reader, void* ctx,
                                 std::uintptr_t bus_ctor_match_rva) noexcept {
  if (bus_ctor_match_rva < 5) return false;
  std::array<unsigned char, 5> call_bytes{};
  if (!ReadRva(pe, reader, ctx, bus_ctor_match_rva - 5u, call_bytes.data(), 5) ||
      call_bytes[0] != 0xe8u) {
    return false;
  }
  std::uintptr_t bus_base_rva = 0;
  if (!SafeRipTargetRva(bus_ctor_match_rva, ReadI32(call_bytes.data() + 1u), pe.image_size,
                        bus_base_rva) ||
      !pe.InCode(bus_base_rva, 0x10)) {
    return false;
  }
  std::array<unsigned char, 0x30> base_code{};
  const std::size_t base_len = std::min(base_code.size(), pe.image_size - bus_base_rva);
  if (base_len < 0x10 || !ReadRva(pe, reader, ctx, bus_base_rva, base_code.data(), base_len)) {
    return false;
  }

  // Decode CAkBusBase::ctor to its first `call rel32`, requiring `rcx` to still hold `this`.
  std::uintptr_t param_base_rva = 0;
  unsigned base_this = 1u << 1;  // rcx
  unsigned base_zero = 0u;
  std::size_t pos = 0;
  while (pos < base_len) {
    X64Insn insn{};
    if (!DecodeX64(base_code.data() + pos, base_len - pos, insn)) break;
    const std::size_t next_pos = pos + insn.len;
    if (!insn.is_0f && (insn.op == 0xc3u || insn.op == 0xccu)) break;
    if (!insn.is_0f && insn.op == 0xe8u) {
      if (!(base_this & (1u << 1))) return false;
      std::uintptr_t callee = 0;
      if (!SafeRipTargetRva(bus_base_rva + next_pos, static_cast<std::int32_t>(insn.imm),
                            pe.image_size, callee) ||
          !pe.InCode(callee, 0x20)) {
        return false;
      }
      param_base_rva = callee;
      break;
    }
    StepCtorRegMasks(insn, base_this, base_zero);
    pos = next_pos;
  }
  if (!param_base_rva) return false;

  std::array<unsigned char, 0x100> param_code{};
  const std::size_t param_len = std::min(param_code.size(), pe.image_size - param_base_rva);
  if (param_len < 0x20 || !ReadRva(pe, reader, ctx, param_base_rva, param_code.data(), param_len)) {
    return false;
  }

  unsigned this_mask = 1u << 1;  // rcx
  unsigned zero_mask = 0u;
  bool rcx_is_subobj = false;
  std::int64_t rcx_subobj_offset = 0;
  bool saw_states_28 = false;
  bool saw_rtpc_38 = false;
  bool saw_sis_68 = false;
  bool saw_authored_a8 = false;

  pos = 0;
  while (pos < param_len) {
    X64Insn insn{};
    if (!DecodeX64(param_code.data() + pos, param_len - pos, insn)) break;
    const std::size_t next_pos = pos + insn.len;
    if (!insn.is_0f && (insn.op == 0xc3u || insn.op == 0xccu)) break;

    std::int64_t off = 0;
    if (IsZeroStoreToThisOffset(insn, this_mask, zero_mask, off)) {
      if (off == 0x28) saw_states_28 = true;
      else if (off == 0x38) saw_rtpc_38 = true;
      else if (off == 0x68) saw_sis_68 = true;
      else if (off == 0xa8) saw_authored_a8 = true;
    }

    bool set_subobj = false;
    if (!insn.is_0f && insn.op == 0x8du && insn.RexW() && insn.RegField() == 1u) {
      unsigned base = 0;
      if (insn.IsSimpleBaseMem(base) && (this_mask & (1u << base))) {
        rcx_is_subobj = true;
        rcx_subobj_offset = insn.disp;
        set_subobj = true;
      }
    }

    if (!insn.is_0f && insn.op == 0xe8u && rcx_is_subobj) {
      std::uintptr_t sub_ctor = 0;
      if (SafeRipTargetRva(param_base_rva + next_pos, static_cast<std::int32_t>(insn.imm),
                           pe.image_size, sub_ctor)) {
        if (rcx_subobj_offset == 0x18 && VerifyCtorZeroesField(pe, reader, ctx, sub_ctor, 0x10)) {
          saw_states_28 = true;
        } else if (rcx_subobj_offset == 0x30 &&
                   VerifyCtorZeroesField(pe, reader, ctx, sub_ctor, 0x08)) {
          saw_rtpc_38 = true;
        }
      }
    }

    StepCtorRegMasks(insn, this_mask, zero_mask);
    if (!set_subobj && (GprWriteMask(insn) & (1u << 1))) {
      rcx_is_subobj = false;
      rcx_subobj_offset = 0;
    }
    pos = next_pos;
  }

  return saw_states_28 && saw_rtpc_38 && saw_sis_68 && saw_authored_a8;
}

bool ValidateVtablePointers(const PeLayout& pe, TargetMemoryReader reader, void* ctx,
                            std::uintptr_t vtable_rva, std::size_t count) noexcept {
  if (!pe.InReadOnlyData(vtable_rva, count * 8u)) return false;
  for (std::size_t i = 0; i < count; ++i) {
    std::array<unsigned char, 8> slot_buf{};
    if (!ReadRva(pe, reader, ctx, vtable_rva + i * 8u, slot_buf.data(), 8)) return false;
    const std::uintptr_t ptr = static_cast<std::uintptr_t>(ReadU64(slot_buf.data()));
    if (ptr < pe.image_base || ptr - pe.image_base >= pe.image_size) return false;
    if (!pe.InCode(ptr - pe.image_base, 1)) return false;
  }
  return true;
}

// Tracks scan coverage strictly: sets `complete = false` if any range remains
// unreadable after 1 MiB -> 64 KiB -> 4 KiB fallback reads.
template <typename Callback>
void ScanSectionChunks(const PeLayout& pe, TargetMemoryReader reader, void* ctx,
                       const PeSection& sec, std::size_t overlap, std::vector<unsigned char>& buf,
                       bool& complete, Callback&& on_chunk) {
  if (sec.scan_size == 0) return;
  const std::size_t step = kScanChunkBytes > overlap ? kScanChunkBytes - overlap : kScanChunkBytes;
  std::size_t offset = 0;
  while (offset < sec.scan_size) {
    const std::size_t read_len = std::min(kScanChunkBytes, sec.scan_size - offset);
    if (buf.size() < read_len) buf.resize(read_len);
    const std::size_t unique_limit =
        (offset + read_len < sec.scan_size) ? std::min(step, read_len) : read_len;
    if (ReadRva(pe, reader, ctx, sec.vaddr + offset, buf.data(), read_len)) {
      on_chunk(sec.vaddr + offset, buf.data(), read_len, unique_limit);
    } else if (read_len > 4096u) {
      constexpr std::size_t kSubChunk = 65536u;
      const std::size_t sub_step = kSubChunk > overlap ? kSubChunk - overlap : kSubChunk;
      std::size_t sub_off = 0;
      while (sub_off < unique_limit) {
        const std::size_t sub_len = std::min(kSubChunk, read_len - sub_off);
        const std::size_t sub_unique = std::min(sub_step, unique_limit - sub_off);
        if (ReadRva(pe, reader, ctx, sec.vaddr + offset + sub_off, buf.data(), sub_len)) {
          on_chunk(sec.vaddr + offset + sub_off, buf.data(), sub_len, sub_unique);
        } else {
          constexpr std::size_t kPageChunk = 4096u;
          const std::size_t page_step = kPageChunk > overlap ? kPageChunk - overlap : kPageChunk;
          std::size_t p_off = 0;
          while (p_off < sub_unique) {
            const std::size_t p_len = std::min(kPageChunk, sub_len - p_off);
            const std::size_t p_unique = std::min(page_step, sub_unique - p_off);
            if (ReadRva(pe, reader, ctx, sec.vaddr + offset + sub_off + p_off, buf.data(), p_len)) {
              on_chunk(sec.vaddr + offset + sub_off + p_off, buf.data(), p_len, p_unique);
            } else {
              complete = false;
            }
            if (p_off + p_len >= sub_len) break;
            p_off += page_step;
          }
        }
        if (sub_off + sub_len >= read_len) break;
        sub_off += sub_step;
      }
    } else {
      complete = false;
    }
    if (offset + read_len >= sec.scan_size) break;
    offset += step;
  }
}

struct UniqueSourceContext {
  std::uintptr_t primary = 0;
  std::uintptr_t context = 0;
  std::uintptr_t companion = 0;
  std::uint32_t count = 0;
  void Add(std::uintptr_t p, std::uintptr_t c, std::uintptr_t comp) noexcept {
    if (count == 0) {
      primary = p;
      context = c;
      companion = comp;
      count = 1;
    } else if (primary != p || context != c || companion != comp) {
      ++count;
    }
  }
  bool Unique() const noexcept { return count == 1 && primary && context && companion; }
};

template <typename Fn>
void ForEachByte(const unsigned char* data, std::size_t limit, unsigned char needle,
                 Fn&& fn) {
  std::size_t pos = 0;
  while (pos < limit) {
    const void* hit = std::memchr(data + pos, needle, limit - pos);
    if (!hit) break;
    const std::size_t idx = static_cast<const unsigned char*>(hit) - data;
    fn(idx);
    pos = idx + 1u;
  }
}

bool ResolveMotionSinkFromXref(const PeLayout& pe, TargetMemoryReader reader, void* ctx,
                               std::uintptr_t xref_rva, std::uintptr_t getproc_iat_rva,
                               MotionSinkTargets& sink, MotorReturnRvas& returns,
                               const char*& fail_stage) {
  std::uintptr_t init_begin = 0, init_end = 0;
  if (!FindRuntimeFunctionBounds(pe, reader, ctx, xref_rva, init_begin, init_end)) {
    fail_stage = "motion_sink_pdata";
    return false;
  }

  const std::size_t tail_len = init_end - xref_rva;
  if (tail_len < 32 || tail_len > 0x2000) {
    fail_stage = "motion_sink_init_tail";
    return false;
  }
  std::vector<unsigned char> tail(tail_len);
  if (!ReadRva(pe, reader, ctx, xref_rva, tail.data(), tail.size())) {
    fail_stage = "motion_sink_init_read";
    return false;
  }

  std::uintptr_t wwise_slot_rva = 0;
  for (std::size_t i = 7; i + 13 <= tail.size(); ++i) {
    if (tail[i] != 0xffu || tail[i + 1] != 0x15u) continue;
    std::uintptr_t iat_target = 0;
    if (!SafeRipTargetRva(xref_rva + i + 6u, ReadI32(tail.data() + i + 2u), pe.image_size,
                          iat_target)) {
      continue;
    }
    if (getproc_iat_rva && iat_target != getproc_iat_rva) continue;
    const std::size_t store_end = std::min(tail.size(), i + 6u + 8u + 7u);
    for (std::size_t j = i + 6u; j + 7u <= store_end; ++j) {
      if (tail[j] == 0x48u && tail[j + 1] == 0x89u && tail[j + 2] == 0x05u) {
        std::uintptr_t slot = 0;
        if (SafeRipTargetRva(xref_rva + j + 7u, ReadI32(tail.data() + j + 3u), pe.image_size,
                             slot) &&
            pe.InWritableData(slot, 8)) {
          wwise_slot_rva = slot;
          break;
        }
      }
    }
    if (wwise_slot_rva) break;
  }
  if (!wwise_slot_rva) {
    fail_stage = "motion_wwise_slot";
    return false;
  }

  constexpr std::array<unsigned char, 12> kFmtCallPrefix{{
      0xc6, 0x40, 0x04, 0x02, 0x81, 0x60, 0x04, 0xff, 0x00, 0x00, 0x00, 0xe8}};
  std::uintptr_t fmt_call_rva = 0, common_init_rva = 0, init_return_rva = 0;
  for (std::size_t i = 7; i + 16u <= tail.size(); ++i) {
    if (std::memcmp(tail.data() + i, kFmtCallPrefix.data(), kFmtCallPrefix.size()) != 0) continue;
    std::uintptr_t callee = 0;
    if (!SafeRipTargetRva(xref_rva + i + 16u, ReadI32(tail.data() + i + 12u), pe.image_size,
                          callee) ||
        !pe.InCode(callee, authored_trigger_profile::common_init.size())) {
      continue;
    }
    fmt_call_rva = xref_rva + i;
    common_init_rva = callee;
    init_return_rva = xref_rva + i + 16u;
    break;
  }
  if (!fmt_call_rva || !common_init_rva) {
    fail_stage = "motion_sink_common_init_call";
    return false;
  }

  const std::uint64_t expected_init_ptr = static_cast<std::uint64_t>(pe.image_base + init_begin);
  std::array<unsigned char, 8> needle{};
  std::memcpy(needle.data(), &expected_init_ptr, 8);
  UniqueRva vtable_candidate{};
  bool vtable_scan_complete = true;
  std::vector<unsigned char> chunk;
  for (const auto& sec : pe.sections) {
    if (!sec.readable || sec.executable || sec.writable) continue;
    ScanSectionChunks(pe, reader, ctx, sec, 64, chunk, vtable_scan_complete,
                      [&](std::uintptr_t chunk_rva, const unsigned char* data,
                          std::size_t read_len, std::size_t unique_limit) {
                        const std::size_t limit =
                            std::min(unique_limit, read_len >= 8 ? read_len - 7u : 0u);
                        for (std::size_t off = (8u - (chunk_rva & 7u)) & 7u; off < limit;
                             off += 8u) {
                          if (std::memcmp(data + off, needle.data(), 8) != 0) continue;
                          const std::uintptr_t slot1_rva = chunk_rva + off;
                          if (slot1_rva < 8) continue;
                          const std::uintptr_t vt_rva = slot1_rva - 8u;
                          if (ValidateVtablePointers(pe, reader, ctx, vt_rva, 7)) {
                            vtable_candidate.Add(vt_rva);
                          }
                        }
                      });
  }
  if (!vtable_scan_complete) {
    fail_stage = "section_read_incomplete";
    return false;
  }
  if (!vtable_candidate.Unique()) {
    fail_stage = "motion_sink_vtable";
    return false;
  }

  std::array<unsigned char, 7 * 8> vt_raw{};
  if (!ReadRva(pe, reader, ctx, vtable_candidate.value, vt_raw.data(), vt_raw.size())) {
    fail_stage = "motion_sink_vtable_read";
    return false;
  }
  std::array<std::uintptr_t, 7> methods{};
  for (std::size_t i = 0; i < 7; ++i) {
    const std::uintptr_t ptr = static_cast<std::uintptr_t>(ReadU64(vt_raw.data() + i * 8u));
    if (ptr < pe.image_base || ptr - pe.image_base >= pe.image_size) {
      fail_stage = "motion_sink_vtable_bounds";
      return false;
    }
    methods[i] = ptr - pe.image_base;
  }
  if (methods[1] != init_begin) {
    fail_stage = "motion_sink_vtable_init";
    return false;
  }

  std::uintptr_t sender_addr = 0;
  if (!VerifyMotionSinkFrameUpdate(pe.image_base + methods[6], reader, ctx, &sender_addr) ||
      sender_addr < pe.image_base || sender_addr - pe.image_base >= pe.image_size) {
    fail_stage = "motion_sink_frame_update";
    return false;
  }
  const std::uintptr_t sender_rva = sender_addr - pe.image_base;

  if (!VerifyMotorSender(pe.image_base + sender_rva, pe.image_base + wwise_slot_rva, reader, ctx)) {
    fail_stage = "motion_sender";
    return false;
  }
  if (!VerifyMotionSinkTerm(pe.image_base + methods[2], pe.image_base + sender_rva,
                            pe.image_base + wwise_slot_rva, reader, ctx)) {
    fail_stage = "motion_sink_term";
    return false;
  }
  if (!VerifyMotionSinkCommonInit(pe.image_base + common_init_rva, reader, ctx)) {
    fail_stage = "motion_sink_common_init";
    return false;
  }
  if (!VerifyMotionSinkConsume(pe.image_base + methods[4], reader, ctx)) {
    fail_stage = "motion_sink_consume";
    return false;
  }
  if (!VerifyMotionSinkFrameEnd(pe.image_base + methods[5], reader, ctx)) {
    fail_stage = "motion_sink_frame_end";
    return false;
  }

  sink.vtable_rva = vtable_candidate.value;
  sink.vtable_method_rvas = methods;
  sink.common_init_rva = common_init_rva;
  sink.init_format_call_rva = fmt_call_rva;
  sink.init_return_rva = init_return_rva;
  sink.term_rva = methods[2];
  sink.consume_rva = methods[4];
  sink.frame_end_rva = methods[5];
  sink.frame_update_rva = methods[6];
  sink.motor_sender_rva = sender_rva;
  sink.motor_wwise_slot_rva = wwise_slot_rva;

  returns.wwise_return = sender_rva + 0xa2u;
  returns.wwise_retry_return = methods[2] + 0x55u;
  returns.termination_initial = methods[2] + 0x23u;
  returns.render_or_idle = methods[5] + 0x18u;
  return true;
}

bool ResolveQueuePostEvent(const PeLayout& pe, TargetMemoryReader reader, void* ctx,
                           std::uintptr_t post_event_rva, std::uintptr_t expected_index_rva,
                           std::uintptr_t& out_queue_rva) {
  out_queue_rva = 0;
  // Require verified .pdata bounds so scanning can never bleed past PostEvent.
  std::uintptr_t fn_end = 0;
  if (!FindFunctionExtentWithChains(pe, reader, ctx, post_event_rva, fn_end) ||
      fn_end <= post_event_rva) {
    return false;
  }
  const std::size_t len = std::min<std::size_t>(fn_end - post_event_rva, 0x200u);
  if (len < 16) return false;
  std::vector<unsigned char> code(len);
  if (!ReadRva(pe, reader, ctx, post_event_rva, code.data(), code.size())) return false;

  // Decode PostEvent instruction-by-instruction and require all three outgoing
  // Win64 stack arguments for QueuePostEvent ([rsp+0x20] qword cookie,
  // [rsp+0x28] qword external_sources, [rsp+0x30] dword playing_id, and NO
  // [rsp+0x38] 8th-argument store) immediately preceding `call rel32`.
  const std::uintptr_t expected_index_addr = pe.image_base + expected_index_rva;
  UniqueRva candidate{};
  bool stored_arg5 = false;
  bool stored_arg6 = false;
  bool stored_arg7 = false;
  bool stored_arg8 = false;
  std::size_t pos = 0;
  while (pos < code.size()) {
    X64Insn insn{};
    if (!DecodeX64(code.data() + pos, code.size() - pos, insn)) break;
    const std::size_t next_pos = pos + insn.len;
    if (!insn.is_0f && (insn.op == 0xc3u || insn.op == 0xccu)) break;

    if (!insn.is_0f && (insn.op == 0x89u || insn.op == 0xc7u) && insn.IsRspMem()) {
      if (insn.RexW() && insn.disp == 0x20) stored_arg5 = true;
      else if (insn.RexW() && insn.disp == 0x28) stored_arg6 = true;
      else if (!insn.RexW() && !insn.p66 && insn.disp == 0x30) stored_arg7 = true;
      else if (insn.disp == 0x38) stored_arg8 = true;
    } else if (!insn.is_0f && insn.op == 0xe8u) {
      if (stored_arg5 && stored_arg6 && stored_arg7 && !stored_arg8) {
        std::uintptr_t callee = 0;
        std::uintptr_t callee_end = 0;
        if (SafeRipTargetRva(post_event_rva + next_pos, static_cast<std::int32_t>(insn.imm),
                             pe.image_size, callee) &&
            pe.InCode(callee, kQueuePostEventPattern.size()) &&
            FindFunctionExtentWithChains(pe, reader, ctx, callee, callee_end) &&
            callee_end > callee &&
            VerifyQueuePostEvent(pe.image_base + callee, expected_index_addr, reader, ctx,
                                 callee_end - callee)) {
          candidate.Add(callee);
        }
      }
      stored_arg5 = stored_arg6 = stored_arg7 = stored_arg8 = false;
    } else if (!insn.is_0f && (insn.op == 0xe9u || insn.op == 0xebu)) {
      stored_arg5 = stored_arg6 = stored_arg7 = stored_arg8 = false;
    }

    pos = next_pos;
  }
  if (!candidate.Unique()) return false;
  out_queue_rva = candidate.value;
  return true;
}

#ifdef _WIN32
struct LiveReaderContext {
  HANDLE process = nullptr;
};

bool ReadLiveMemory(void* ctx, std::uintptr_t address, void* out, std::size_t size) noexcept {
  if (!address || !size || address > std::numeric_limits<std::uintptr_t>::max() - size) {
    return false;
  }
  const auto* live = static_cast<const LiveReaderContext*>(ctx);
  SIZE_T copied = 0;
  return ReadProcessMemory(live->process, reinterpret_cast<const void*>(address), out, size,
                           &copied) &&
         copied == size;
}

std::uintptr_t LookupLiveImportAddress(void*, const char* dll_name,
                                       const char* func_name) noexcept {
  if (!dll_name || !func_name) return 0;
  const HMODULE mod = GetModuleHandleA(dll_name);
  if (!mod) return 0;
  const auto proc = GetProcAddress(mod, func_name);
  std::uintptr_t addr = 0;
  static_assert(sizeof(addr) == sizeof(proc));
  std::memcpy(&addr, &proc, sizeof(addr));
  return addr;
}
#endif

}  // namespace

bool VerifyMotorSender(std::uintptr_t sender_addr, std::uintptr_t expected_wwise_slot_addr,
                       TargetMemoryReader reader, void* reader_context,
                       std::uintptr_t* decoded_wwise_slot_addr) noexcept {
  if (!sender_addr || !reader) return false;
  std::array<unsigned char, motor_profile::sender_bytes.size()> actual{};
  if (!reader(reader_context, sender_addr, actual.data(), actual.size())) return false;
  if (!MatchMasked(actual.data(), motor_profile::sender_bytes.data(), actual.size(),
                   kSenderWildRanges.data(), kSenderWildRanges.size() / 2u)) {
    return false;
  }
  for (const auto& spec : kSenderConstants) {
    std::uintptr_t instr_end = 0, target = 0;
    if (!SafeAddOffset(sender_addr, spec.disp_offset + 4u, instr_end) ||
        !SafeRipTarget(instr_end, ReadI32(actual.data() + spec.disp_offset), target)) {
      return false;
    }
    std::array<unsigned char, 8> val{};
    if (!reader(reader_context, target, val.data(), spec.size)) return false;
    if (std::memcmp(val.data(), spec.bytes.data(), spec.size) != 0) return false;
  }
  std::uintptr_t slot_instr_end = 0, slot_target = 0;
  if (!SafeAddOffset(sender_addr, 0x8fu + 4u, slot_instr_end) ||
      !SafeRipTarget(slot_instr_end, ReadI32(actual.data() + 0x8fu), slot_target)) {
    return false;
  }
  if (expected_wwise_slot_addr && slot_target != expected_wwise_slot_addr) return false;
  if (decoded_wwise_slot_addr) *decoded_wwise_slot_addr = slot_target;
  return true;
}

bool VerifyMotionSinkCommonInit(std::uintptr_t addr, TargetMemoryReader reader,
                                void* reader_context) noexcept {
  if (!addr || !reader) return false;
  std::array<unsigned char, authored_trigger_profile::common_init.size()> actual{};
  return reader(reader_context, addr, actual.data(), actual.size()) &&
         MatchMasked(actual.data(), authored_trigger_profile::common_init.data(), actual.size(),
                     kCommonInitWildRanges.data(), kCommonInitWildRanges.size() / 2u);
}

bool VerifyMotionSinkFrameUpdate(std::uintptr_t addr, TargetMemoryReader reader,
                                 void* reader_context,
                                 std::uintptr_t* decoded_sender_addr) noexcept {
  if (!addr || !reader) return false;
  std::array<unsigned char, authored_trigger_profile::frame_update.size()> actual{};
  if (!reader(reader_context, addr, actual.data(), actual.size())) return false;
  if (!MatchMasked(actual.data(), authored_trigger_profile::frame_update.data(), actual.size(),
                   kFrameUpdateWildRanges.data(), kFrameUpdateWildRanges.size() / 2u)) {
    return false;
  }
  std::uintptr_t jmp_end = 0, sender = 0;
  if (!SafeAddOffset(addr, 0x18u, jmp_end) ||
      !SafeRipTarget(jmp_end, ReadI32(actual.data() + 0x14u), sender)) {
    return false;
  }
  if (decoded_sender_addr) *decoded_sender_addr = sender;
  return true;
}

bool VerifyMotionSinkTerm(std::uintptr_t addr, std::uintptr_t expected_sender_addr,
                          std::uintptr_t expected_wwise_slot_addr, TargetMemoryReader reader,
                          void* reader_context) noexcept {
  if (!addr || !reader) return false;
  std::array<unsigned char, authored_trigger_profile::term.size()> actual{};
  if (!reader(reader_context, addr, actual.data(), actual.size())) return false;
  if (!MatchMasked(actual.data(), authored_trigger_profile::term.data(), actual.size(),
                   kTermWildRanges.data(), kTermWildRanges.size() / 2u)) {
    return false;
  }
  if (expected_sender_addr) {
    std::uintptr_t call_end = 0, callee = 0;
    if (!SafeAddOffset(addr, 0x23u, call_end) ||
        !SafeRipTarget(call_end, ReadI32(actual.data() + 0x1fu), callee) ||
        callee != expected_sender_addr) {
      return false;
    }
  }
  if (expected_wwise_slot_addr) {
    std::uintptr_t load_end = 0, load_target = 0;
    std::uintptr_t clear_end = 0, clear_target = 0;
    if (!SafeAddOffset(addr, 0x3cu, load_end) ||
        !SafeRipTarget(load_end, ReadI32(actual.data() + 0x38u), load_target) ||
        load_target != expected_wwise_slot_addr ||
        !SafeAddOffset(addr, 0xadu, clear_end) ||
        !SafeRipTarget(clear_end, ReadI32(actual.data() + 0xa9u), clear_target) ||
        clear_target != expected_wwise_slot_addr) {
      return false;
    }
  }
  return true;
}

bool VerifyMotionSinkConsume(std::uintptr_t addr, TargetMemoryReader reader,
                             void* reader_context) noexcept {
  if (!addr || !reader) return false;
  std::array<unsigned char, kConsumeSignature.size()> actual{};
  return reader(reader_context, addr, actual.data(), actual.size()) &&
         actual == kConsumeSignature;
}

bool VerifyMotionSinkFrameEnd(std::uintptr_t addr, TargetMemoryReader reader,
                              void* reader_context) noexcept {
  if (!addr || !reader) return false;
  std::array<unsigned char, authored_trigger_profile::frame_end.size()> actual{};
  return reader(reader_context, addr, actual.data(), actual.size()) &&
         actual == authored_trigger_profile::frame_end;
}

bool VerifyMotionSinkInitFormatCall(std::uintptr_t addr, std::uintptr_t expected_common_init_addr,
                                    TargetMemoryReader reader, void* reader_context) noexcept {
  if (!addr || !reader) return false;
  constexpr std::array<unsigned char, 12> kFmtCallPrefix{{
      0xc6, 0x40, 0x04, 0x02, 0x81, 0x60, 0x04, 0xff, 0x00, 0x00, 0x00, 0xe8}};
  std::array<unsigned char, 16> actual{};
  if (!reader(reader_context, addr, actual.data(), actual.size())) return false;
  if (std::memcmp(actual.data(), kFmtCallPrefix.data(), kFmtCallPrefix.size()) != 0) return false;
  if (expected_common_init_addr) {
    std::uintptr_t call_end = 0, callee = 0;
    if (!SafeAddOffset(addr, 16u, call_end) ||
        !SafeRipTarget(call_end, ReadI32(actual.data() + 12u), callee) ||
        callee != expected_common_init_addr) {
      return false;
    }
  }
  return true;
}

bool VerifyMotionSourceInit(std::uintptr_t addr, TargetMemoryReader reader,
                            void* reader_context) noexcept {
  if (!addr || !reader) return false;
  std::array<unsigned char, kMotionSourceInitSignature.size()> actual{};
  return reader(reader_context, addr, actual.data(), actual.size()) &&
         actual == kMotionSourceInitSignature;
}

bool VerifyMotionSourceExecute(std::uintptr_t addr, TargetMemoryReader reader,
                               void* reader_context) noexcept {
  if (!addr || !reader) return false;
  std::array<unsigned char, kMotionSourceExecuteSignature.size()> actual{};
  return reader(reader_context, addr, actual.data(), actual.size()) &&
         actual == kMotionSourceExecuteSignature;
}

bool VerifyStateMgrApply(std::uintptr_t addr, TargetMemoryReader reader,
                         void* reader_context) noexcept {
  if (!addr || !reader) return false;
  std::array<unsigned char, kStateMgrApplySignature.size()> actual{};
  return reader(reader_context, addr, actual.data(), actual.size()) &&
         actual == kStateMgrApplySignature;
}

bool VerifyQueuePostEvent(std::uintptr_t addr, std::uintptr_t expected_index_addr,
                          TargetMemoryReader reader, void* reader_context,
                          std::size_t max_scan_bytes) noexcept {
  if (!addr || !reader) return false;
  const std::size_t target_len =
      std::min<std::size_t>(std::max<std::size_t>(max_scan_bytes, kQueuePostEventPattern.size()),
                            0x240u);
  std::array<unsigned char, 0x240> actual{};
  std::size_t len = 0;
  if (reader(reader_context, addr, actual.data(), target_len)) {
    len = target_len;
  } else {
    if (!reader(reader_context, addr, actual.data(), kQueuePostEventPattern.size())) return false;
    len = kQueuePostEventPattern.size();
    while (len < target_len) {
      const std::size_t step = std::min<std::size_t>(16u, target_len - len);
      std::uintptr_t next_addr = 0;
      if (!SafeAddOffset(addr, len, next_addr) ||
          !reader(reader_context, next_addr, actual.data() + len, step)) {
        break;
      }
      len += step;
    }
  }

  if (!MatchPattern(actual.data(), kQueuePostEventPattern.data(), kQueuePostEventPattern.size())) {
    return false;
  }
  if (expected_index_addr) {
    std::uintptr_t load_end = 0, target = 0;
    if (!SafeAddOffset(addr, 0x1cu + 4u, load_end) ||
        !SafeRipTarget(load_end, ReadI32(actual.data() + 0x1cu), target) ||
        target != expected_index_addr) {
      return false;
    }
  }

  // Decode the prologue to compute the exact Win64 stack frame shift (pushes +
  // `sub rsp, imm`), then walk the body instruction-by-instruction to prove
  // QueuePostEvent consumes exactly the three stack arguments our 7-parameter
  // ObservePost detour forwards:
  //   arg5 (void* cookie, qword)           = [rsp + frame_delta + 0x28]
  //   arg6 (void* external_sources, qword) = [rsp + frame_delta + 0x30]
  //   arg7 (uint32_t playing_id, dword)    = [rsp + frame_delta + 0x38]
  // and reads no 8th+ stack argument ([rsp + frame_delta + 0x40] or higher).
  std::int64_t frame_delta = 0;
  std::int64_t sub_imm = 0;
  bool prologue_done = false;
  bool in_epilogue = false;
  bool saw_arg5 = false;
  bool saw_arg6 = false;
  bool saw_arg7 = false;
  bool saw_extra_arg = false;

  std::size_t pos = 0;
  while (pos < len) {
    X64Insn insn{};
    if (!DecodeX64(actual.data() + pos, len - pos, insn)) break;
    const std::size_t next_pos = pos + insn.len;
    if (!insn.is_0f && insn.op == 0xccu) break;  // int3 end-of-function padding

    if (!prologue_done) {
      if (!insn.is_0f && insn.op >= 0x50u && insn.op <= 0x57u) {
        frame_delta += 8;
      } else if (!insn.is_0f && (insn.op == 0x83u || insn.op == 0x81u) && insn.RexW() &&
                 insn.Mod() == 3u && ((insn.modrm >> 3) & 7u) == 5u && insn.RmField() == 4u &&
                 insn.imm > 0) {
        sub_imm = insn.imm;
        frame_delta += sub_imm;
        prologue_done = true;
      }
      pos = next_pos;
      continue;
    }

    if (!insn.is_0f && (insn.op == 0x83u || insn.op == 0x81u) && insn.RexW() &&
        insn.Mod() == 3u && ((insn.modrm >> 3) & 7u) == 0u && insn.RmField() == 4u &&
        insn.imm == sub_imm) {
      in_epilogue = true;
      pos = next_pos;
      continue;
    }
    if (!insn.is_0f && insn.op == 0xc3u) {
      in_epilogue = false;
      pos = next_pos;
      continue;
    }

    if (!in_epilogue && insn.IsRspMem()) {
      const std::int64_t arg5_off = frame_delta + 0x28;
      const std::int64_t arg6_off = frame_delta + 0x30;
      const std::int64_t arg7_off = frame_delta + 0x38;
      const std::int64_t extra_off = frame_delta + 0x40;
      if (insn.disp >= extra_off) {
        saw_extra_arg = true;
      } else if (!insn.is_0f && insn.op == 0x8bu) {
        if (insn.RexW() && insn.disp == arg5_off) saw_arg5 = true;
        else if (insn.RexW() && insn.disp == arg6_off) saw_arg6 = true;
        else if (!insn.RexW() && !insn.p66 && insn.disp == arg7_off) saw_arg7 = true;
      }
    }

    pos = next_pos;
  }

  return prologue_done && frame_delta >= 0x20 && saw_arg5 && saw_arg6 && saw_arg7 && !saw_extra_arg;
}

bool ResolveGameTargets(std::uintptr_t image_base, TargetMemoryReader reader, void* reader_context,
                        GameTargets& out, ImportAddressLookup import_lookup,
                        void* import_lookup_context) noexcept {
  out = {};
  out.motor_returns = {};
  out.motor_returns.engine_returns = {};
  out.motor_returns.engine_return_count = 0;
  out.motor_returns.wwise_return = 0;
  out.motor_returns.wwise_retry_return = 0;
  out.motor_returns.termination_initial = 0;
  out.motor_returns.render_or_idle = 0;
  out.sink = {};
  out.sink.vtable_rva = 0;
  out.sink.vtable_method_rvas = {};
  out.sink.common_init_rva = 0;
  out.sink.init_format_call_rva = 0;
  out.sink.init_return_rva = 0;
  out.sink.term_rva = 0;
  out.sink.consume_rva = 0;
  out.sink.frame_end_rva = 0;
  out.sink.frame_update_rva = 0;
  out.sink.motor_sender_rva = 0;
  out.sink.motor_wwise_slot_rva = 0;
  out.wwise_events = {};
  out.wwise_events.post_event = 0;
  out.wwise_events.queue_post_event = 0;
  out.wwise_events.wwise_index_global = 0;
  out.wwise_events.execute_action_on_event = 0;
  out.wwise_events.set_rtpc = 0;
  out.wwise_events.set_switch = 0;
  out.wwise_events.register_obj = 0;
  out.wwise_events.unregister_obj = 0;
  out.wwise_events.set_position_internal = 0;
  out.wwise_events.set_multiple_positions = 0;
  out.wwise_events.set_state = 0;
  out.wwise_events.get_id_from_string = 0;
  out.source_identity = {};
  out.source_identity.primary = 0;
  out.source_identity.context = 0;
  out.source_identity.companion = 0;
  out.source_identity.source = 0;
  out.source_identity.pbi_context = 0;
  out.source_identity.sound = 0;

  try {
    PeLayout pe{};
    if (!ParsePeLayout(image_base, reader, reader_context, pe)) {
      out.failure_stage = "pe_header";
      return false;
    }
    out.image_size = pe.image_size;

    // 1. Resolve XInputSetState IAT slot (preferring xinput9_1_0.dll, then 1_4 / 1_3).
    constexpr std::array<const char*, 3> kXInputDlls{{
        "xinput9_1_0.dll", "xinput1_4.dll", "xinput1_3.dll"}};
    for (const char* dll : kXInputDlls) {
      if (FindImportSlotRva(pe, reader, reader_context, dll, "XInputSetState",
                            out.motor_import_slot_rva, import_lookup, import_lookup_context)) {
        const std::size_t n = std::min(std::strlen(dll), out.xinput_dll_name.size() - 1u);
        std::memcpy(out.xinput_dll_name.data(), dll, n);
        out.xinput_dll_name[n] = '\0';
        break;
      }
    }
    if (!out.motor_import_slot_rva) {
      out.failure_stage = "xinput_iat";
      return false;
    }

    std::uintptr_t getproc_iat_rva = 0;
    FindImportSlotRva(pe, reader, reader_context, "kernel32.dll", "GetProcAddress",
                      getproc_iat_rva, import_lookup, import_lookup_context);

    // 2. Resolve direct Wwise C++ mangled PE exports.
    constexpr const char* kSymPostEvent =
        "?PostEvent@SoundEngine@AK@@YAKK_KKP6AXW4AkCallbackType@@PEAUAkCallbackInfo@@@ZPEAXKPEAUAkExternalSourceInfo@@K@Z";
    constexpr const char* kSymExecuteAction =
        "?ExecuteActionOnEvent@SoundEngine@AK@@YA?AW4AKRESULT@@KW4AkActionOnEventType@12@_KJW4AkCurveInterpolation@@K@Z";
    constexpr const char* kSymSetRtpc =
        "?SetRTPCValue@SoundEngine@AK@@YA?AW4AKRESULT@@KM_KJW4AkCurveInterpolation@@_N@Z";
    constexpr const char* kSymSetSwitch =
        "?SetSwitch@SoundEngine@AK@@YA?AW4AKRESULT@@KK_K@Z";
    constexpr const char* kSymRegisterObj =
        "?RegisterGameObj@SoundEngine@AK@@YA?AW4AKRESULT@@_K@Z";
    constexpr const char* kSymUnregisterObj =
        "?UnregisterGameObj@SoundEngine@AK@@YA?AW4AKRESULT@@_K@Z";
    constexpr const char* kSymSetPosition =
        "?SetPositionInternal@SoundEngine@AK@@YA?AW4AKRESULT@@_KAEBVAkTransform@@@Z";
    constexpr const char* kSymSetMultiPosition =
        "?SetMultiplePositions@SoundEngine@AK@@YA?AW4AKRESULT@@_KPEBVAkTransform@@GW4MultiPositionType@12@@Z";
    constexpr const char* kSymSetState =
        "?SetState@SoundEngine@AK@@YA?AW4AKRESULT@@KK@Z";
    constexpr const char* kSymGetIdFromString =
        "?GetIDFromString@SoundEngine@AK@@YAKPEBD@Z";

    FindExportRva(pe, reader, reader_context, kSymPostEvent, out.wwise_events.post_event);
    FindExportRva(pe, reader, reader_context, kSymExecuteAction,
                  out.wwise_events.execute_action_on_event);
    FindExportRva(pe, reader, reader_context, kSymSetRtpc, out.wwise_events.set_rtpc);
    FindExportRva(pe, reader, reader_context, kSymSetSwitch, out.wwise_events.set_switch);
    FindExportRva(pe, reader, reader_context, kSymRegisterObj, out.wwise_events.register_obj);
    FindExportRva(pe, reader, reader_context, kSymUnregisterObj, out.wwise_events.unregister_obj);
    FindExportRva(pe, reader, reader_context, kSymSetPosition,
                  out.wwise_events.set_position_internal);
    FindExportRva(pe, reader, reader_context, kSymSetMultiPosition,
                  out.wwise_events.set_multiple_positions);
    FindExportRva(pe, reader, reader_context, kSymSetState, out.wwise_events.set_state);
    FindExportRva(pe, reader, reader_context, kSymGetIdFromString,
                  out.wwise_events.get_id_from_string);

    if (!out.wwise_events.execute_action_on_event || !out.wwise_events.post_event) {
      out.failure_stage = "wwise_exports";
      return false;
    }

    // 3. Resolve g_pIndex + verify map bucket (+0x28/+0x30) and node key (+0x10) layout.
    if (!FindIndexGlobalInExecuteAction(pe, reader, reader_context,
                                        out.wwise_events.execute_action_on_event,
                                        out.wwise_index_global_rva)) {
      out.failure_stage = "wwise_index_global";
      return false;
    }
    out.wwise_events.wwise_index_global = out.wwise_index_global_rva;
    ResolveQueuePostEvent(pe, reader, reader_context, out.wwise_events.post_event,
                          out.wwise_index_global_rva, out.wwise_events.queue_post_event);

    // 4. Scan read-only data sections for "XInputSetState\0" string anchors.
    constexpr char kXInputStr[] = "XInputSetState";
    constexpr std::size_t kXInputStrLen = sizeof(kXInputStr);
    std::vector<std::uintptr_t> xinput_str_rvas;
    std::vector<unsigned char> chunk;
    bool rdata_scan_complete = true;
    for (const auto& sec : pe.sections) {
      if (!sec.readable || sec.executable || sec.writable) continue;
      ScanSectionChunks(pe, reader, reader_context, sec, kXInputStrLen, chunk, rdata_scan_complete,
                        [&](std::uintptr_t chunk_rva, const unsigned char* data,
                            std::size_t read_len, std::size_t unique_limit) {
                          const std::size_t limit = std::min(
                              unique_limit, read_len >= kXInputStrLen ? read_len - kXInputStrLen + 1u : 0u);
                          ForEachByte(data, limit, static_cast<unsigned char>('X'), [&](std::size_t i) {
                            if (std::memcmp(data + i, kXInputStr, kXInputStrLen) != 0) return;
                            const std::uintptr_t rva = chunk_rva + i;
                            if (pe.import_dir.rva && rva >= pe.import_dir.rva &&
                                rva - pe.import_dir.rva < pe.import_dir.size) {
                              return;
                            }
                            if (xinput_str_rvas.size() < 16) xinput_str_rvas.push_back(rva);
                          });
                        });
    }
    if (!rdata_scan_complete) {
      out.failure_stage = "section_read_incomplete";
      return false;
    }
    if (xinput_str_rvas.empty()) {
      out.failure_stage = "wwise_xinput_string";
      return false;
    }

    // 5. Single-pass executable-section scan for all code anchors & masked signatures.
    std::vector<std::uintptr_t> xinput_thunks;
    std::vector<std::uintptr_t> engine_direct_returns;
    UniqueRva xinput_str_xref{};
    UniqueRva bus_vtable{};
    UniqueRva motion_source_vtable{};
    UniqueSourceContext source_ctx{};
    UniqueRva pbi_context_vtable{};
    UniqueRva sound_vtable{};
    UniqueRva state_mgr_apply{};
    bool text_scan_complete = true;

    for (const auto& sec : pe.sections) {
      if (!sec.executable) continue;
      ScanSectionChunks(pe, reader, reader_context, sec, kScanOverlapBytes, chunk, text_scan_complete,
                        [&](std::uintptr_t chunk_rva, const unsigned char* data,
                            std::size_t read_len, std::size_t unique_limit) {
                          const std::size_t ff_limit =
                              std::min(unique_limit, read_len >= 6 ? read_len - 5u : 0u);
                          ForEachByte(data, ff_limit, 0xffu, [&](std::size_t i) {
                            const unsigned char op = data[i + 1u];
                            if (op != 0x25u && op != 0x15u) return;
                            std::uintptr_t target = 0;
                            if (!SafeRipTargetRva(chunk_rva + i + 6u, ReadI32(data + i + 2u),
                                                  pe.image_size, target) ||
                                target != out.motor_import_slot_rva) {
                              return;
                            }
                            if (op == 0x25u && xinput_thunks.size() < 8) {
                              xinput_thunks.push_back(chunk_rva + i);
                            } else if (op == 0x15u && engine_direct_returns.size() < 8) {
                              engine_direct_returns.push_back(chunk_rva + i + 6u);
                            }
                          });

                          if (read_len >= 7) {
                            const std::size_t lea_end =
                                std::min(unique_limit + 1u, read_len - 5u);
                            ForEachByte(data + 1u, lea_end > 1u ? lea_end - 1u : 0u, 0x8du,
                                        [&](std::size_t rel) {
                                          const std::size_t i = rel;
                                          if (i >= unique_limit) return;
                                          if (data[i] != 0x48u && data[i] != 0x4cu) return;
                                          if ((data[i + 2u] & 0xc7u) != 0x05u) return;
                                          std::uintptr_t target = 0;
                                          if (!SafeRipTargetRva(chunk_rva + i + 7u,
                                                                ReadI32(data + i + 3u),
                                                                pe.image_size, target)) {
                                            return;
                                          }
                                          for (const auto s : xinput_str_rvas) {
                                            if (target == s) xinput_str_xref.Add(chunk_rva + i);
                                          }
                                        });
                          }

                          if (read_len >= kBusCtorPattern.size()) {
                            const std::size_t start_limit =
                                std::min(unique_limit, read_len - kBusCtorPattern.size() + 1u);
                            ForEachByte(data + 8u, start_limit, 0xe0u, [&](std::size_t rel) {
                              const std::size_t i = rel;
                              if (data[i] != 0x33u || data[i + 1u] != 0xc0u) return;
                              if (!MatchPattern(data + i, kBusCtorPattern.data(),
                                                kBusCtorPattern.size())) {
                                return;
                              }
                              std::uintptr_t vt = 0;
                              if (SafeRipTargetRva(chunk_rva + i + 0x16u + 4u,
                                                   ReadI32(data + i + 0x16u), pe.image_size, vt) &&
                                  ValidateVtablePointers(pe, reader, reader_context, vt, 4) &&
                                  VerifyBusBasePropertyLayout(pe, reader, reader_context,
                                                              chunk_rva + i)) {
                                bus_vtable.Add(vt);
                              }
                            });
                          }

                          if (read_len >= kMotionSourceCtorPattern.size()) {
                            const std::size_t start_limit = std::min(
                                unique_limit, read_len - kMotionSourceCtorPattern.size() + 1u);
                            ForEachByte(data + 7u, start_limit, 0xbau, [&](std::size_t rel) {
                              const std::size_t i = rel;
                              if (data[i + 8u] != 0x78u || data[i] != 0x48u) return;
                              if (!MatchPattern(data + i, kMotionSourceCtorPattern.data(),
                                                kMotionSourceCtorPattern.size())) {
                                return;
                              }
                              std::uintptr_t vt = 0;
                              if (SafeRipTargetRva(chunk_rva + i + 0x17u + 4u,
                                                   ReadI32(data + i + 0x17u), pe.image_size, vt) &&
                                  ValidateVtablePointers(pe, reader, reader_context, vt, 13)) {
                                motion_source_vtable.Add(vt);
                              }
                            });
                          }

                          if (read_len >= kSourceContextCtorPattern.size()) {
                            const std::size_t start_limit = std::min(
                                unique_limit, read_len - kSourceContextCtorPattern.size() + 1u);
                            ForEachByte(data + 53u, start_limit, 0xc6u, [&](std::size_t rel) {
                              const std::size_t i = rel;
                              if (data[i] != 0x40u || data[i + 54u] != 0x43u) return;
                              if (!MatchPattern(data + i, kSourceContextCtorPattern.data(),
                                                kSourceContextCtorPattern.size())) {
                                return;
                              }
                              std::uintptr_t p = 0, c = 0, comp = 0;
                              if (SafeRipTargetRva(chunk_rva + i + 0x11u + 4u,
                                                   ReadI32(data + i + 0x11u), pe.image_size, p) &&
                                  SafeRipTargetRva(chunk_rva + i + 0x1bu + 4u,
                                                   ReadI32(data + i + 0x1bu), pe.image_size, c) &&
                                  SafeRipTargetRva(chunk_rva + i + 0x26u + 4u,
                                                   ReadI32(data + i + 0x26u), pe.image_size, comp) &&
                                  ValidateVtablePointers(pe, reader, reader_context, p, 2) &&
                                  ValidateVtablePointers(pe, reader, reader_context, c, 2) &&
                                  ValidateVtablePointers(pe, reader, reader_context, comp, 2)) {
                                source_ctx.Add(p, c, comp);
                              }
                            });
                          }

                          if (read_len >= kPbiCtorPattern.size()) {
                            const std::size_t start_limit =
                                std::min(unique_limit, read_len - kPbiCtorPattern.size() + 1u);
                            ForEachByte(data + 2u, start_limit, 0x8fu, [&](std::size_t rel) {
                              const std::size_t i = rel;
                              if (data[i] != 0x48u || data[i + 3u] != 0xa8u) return;
                              if (!MatchPattern(data + i, kPbiCtorPattern.data(),
                                                kPbiCtorPattern.size())) {
                                return;
                              }
                              std::uintptr_t vt = 0;
                              if (SafeRipTargetRva(chunk_rva + i + 0x2bu + 4u,
                                                   ReadI32(data + i + 0x2bu), pe.image_size, vt) &&
                                  ValidateVtablePointers(pe, reader, reader_context, vt, 2)) {
                                pbi_context_vtable.Add(vt);
                              }
                            });
                          }

                          if (read_len >= kSoundDtorPattern.size()) {
                            const std::size_t start_limit =
                                std::min(unique_limit, read_len - kSoundDtorPattern.size() + 1u);
                            ForEachByte(data + 50u, start_limit, 0xd8u, [&](std::size_t rel) {
                              const std::size_t i = rel;
                              if (data[i] != 0x48u || data[i + 49u] != 0xc1u) return;
                              if (!MatchPattern(data + i, kSoundDtorPattern.data(),
                                                kSoundDtorPattern.size())) {
                                return;
                              }
                              std::uintptr_t vt = 0;
                              if (SafeRipTargetRva(chunk_rva + i + 0x0du + 4u,
                                                   ReadI32(data + i + 0x0du), pe.image_size, vt) &&
                                  ValidateVtablePointers(pe, reader, reader_context, vt, 2)) {
                                sound_vtable.Add(vt);
                              }
                            });
                          }

                          if (read_len >= kStateMgrApplySignature.size()) {
                            const std::size_t start_limit = std::min(
                                unique_limit, read_len - kStateMgrApplySignature.size() + 1u);
                            ForEachByte(data + 18u, start_limit, 0xd9u, [&](std::size_t rel) {
                              const std::size_t i = rel;
                              if (std::memcmp(data + i, kStateMgrApplySignature.data(),
                                              kStateMgrApplySignature.size()) == 0) {
                                state_mgr_apply.Add(chunk_rva + i);
                              }
                            });
                          }
                        });
    }
    if (!text_scan_complete) {
      out.failure_stage = "section_read_incomplete";
      return false;
    }

    // 6. Resolve engine XInputSetState callers (direct FF 15 + E8 callers of FF 25 thunks).
    std::vector<std::uintptr_t> engine_returns = engine_direct_returns;
    if (!xinput_thunks.empty()) {
      bool caller_scan_complete = true;
      for (const auto& sec : pe.sections) {
        if (!sec.executable) continue;
        ScanSectionChunks(pe, reader, reader_context, sec, 8, chunk, caller_scan_complete,
                          [&](std::uintptr_t chunk_rva, const unsigned char* data,
                              std::size_t read_len, std::size_t unique_limit) {
                            const std::size_t limit =
                                std::min(unique_limit, read_len >= 5 ? read_len - 4u : 0u);
                            ForEachByte(data, limit, 0xe8u, [&](std::size_t i) {
                              std::uintptr_t target = 0;
                              if (!SafeRipTargetRva(chunk_rva + i + 5u, ReadI32(data + i + 1u),
                                                    pe.image_size, target)) {
                                return;
                              }
                              for (const auto thunk : xinput_thunks) {
                                if (target == thunk) {
                                  const std::uintptr_t ret = chunk_rva + i + 5u;
                                  if (std::find(engine_returns.begin(), engine_returns.end(), ret) ==
                                          engine_returns.end() &&
                                      engine_returns.size() <= MotorReturnRvas::kMaxEngineCallers) {
                                    engine_returns.push_back(ret);
                                  }
                                }
                              }
                            });
                          });
      }
      if (!caller_scan_complete) {
        out.failure_stage = "section_read_incomplete";
        return false;
      }
    }
    if (engine_returns.empty() || engine_returns.size() > MotorReturnRvas::kMaxEngineCallers) {
      out.failure_stage = "engine_xinput_caller";
      return false;
    }
    out.motor_returns.engine_return_count = engine_returns.size();
    for (std::size_t i = 0; i < engine_returns.size(); ++i) {
      out.motor_returns.engine_returns[i] = engine_returns[i];
    }

    // 7. Resolve MotionSink cluster from the unique "XInputSetState" string xref.
    if (!xinput_str_xref.Unique()) {
      out.failure_stage = "wwise_xinput_xref";
      return false;
    }
    const char* sink_fail = nullptr;
    if (!ResolveMotionSinkFromXref(pe, reader, reader_context, xinput_str_xref.value,
                                   getproc_iat_rva, out.sink, out.motor_returns, sink_fail)) {
      out.failure_stage = sink_fail ? sink_fail : "motion_sink";
      return false;
    }

    // 8. Require unique Bus vtable with verified base property offsets.
    if (!bus_vtable.Unique()) {
      out.failure_stage = "wwise_bus_vtable";
      return false;
    }
    out.wwise_bus_vtable_rva = bus_vtable.value;

    out.core_ready = true;
    out.target_mask |= kTargetGroupCore;
    out.failure_stage = "ok";

    // 9. Optional group: Wwise event / supplemental haptics targets.
    if (out.wwise_events.CoreFiveReady() && out.wwise_events.ExtendedReady() &&
        out.wwise_events.execute_action_on_event) {
      out.wwise_events_ready = true;
      out.target_mask |= kTargetGroupWwiseEvents;
    }

    // 10. Optional group: Motion195 Source + SourceIdentity vtables.
    if (motion_source_vtable.Unique() && source_ctx.Unique() && pbi_context_vtable.Unique() &&
        sound_vtable.Unique()) {
      std::array<unsigned char, 8> init_slot{}, exec_slot{};
      if (ReadRva(pe, reader, reader_context, motion_source_vtable.value + 6u * 8u,
                  init_slot.data(), 8) &&
          ReadRva(pe, reader, reader_context, motion_source_vtable.value + 12u * 8u,
                  exec_slot.data(), 8)) {
        const std::uintptr_t init_ptr = static_cast<std::uintptr_t>(ReadU64(init_slot.data()));
        const std::uintptr_t exec_ptr = static_cast<std::uintptr_t>(ReadU64(exec_slot.data()));
        if (init_ptr >= pe.image_base && init_ptr - pe.image_base < pe.image_size &&
            exec_ptr >= pe.image_base && exec_ptr - pe.image_base < pe.image_size &&
            VerifyMotionSourceInit(init_ptr, reader, reader_context) &&
            VerifyMotionSourceExecute(exec_ptr, reader, reader_context)) {
          out.motion_source_init_rva = init_ptr - pe.image_base;
          out.motion_source_execute_rva = exec_ptr - pe.image_base;
          out.source_identity.primary = source_ctx.primary;
          out.source_identity.context = source_ctx.context;
          out.source_identity.companion = source_ctx.companion;
          out.source_identity.source = motion_source_vtable.value;
          out.source_identity.pbi_context = pbi_context_vtable.value;
          out.source_identity.sound = sound_vtable.value;
          out.motion_source_ready = true;
          out.target_mask |= kTargetGroupMotionSource;
        }
      }
    }

    // 11. Optional group: StateMgrApply (opt-in authored trigger trace only).
    if (state_mgr_apply.Unique()) {
      out.state_mgr_apply_rva = state_mgr_apply.value;
      out.state_mgr_ready = true;
      out.target_mask |= kTargetGroupStateMgr;
    }

    return true;
  } catch (...) {
    out.core_ready = false;
    out.failure_stage = "exception";
    return false;
  }
}

#ifdef _WIN32
bool ResolveLiveGameTargets(std::uintptr_t image_base, GameTargets& out) noexcept {
  LiveReaderContext ctx{GetCurrentProcess()};
  return ResolveGameTargets(image_base, &ReadLiveMemory, &ctx, out, &LookupLiveImportAddress,
                            nullptr);
}
#endif

}  // namespace edtrace
