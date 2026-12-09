#include "edtrace/authored_trigger_profile.hpp"
#include "edtrace/motor_sender_profile.hpp"
#include "edtrace/profile.hpp"
#include "edtrace/runtime_targets.hpp"
#include "edtrace/source_identity.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace {

void Check(bool cond, const char* msg) {
  if (!cond) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    std::exit(1);
  }
}

struct ImageBuf {
  std::uintptr_t base = 0x00007ff712340000ULL;
  std::vector<unsigned char> mem;
  std::uintptr_t fail_read_rva_start = 0;
  std::uintptr_t fail_read_rva_end = 0;

  void WriteBytes(std::uintptr_t rva, const void* src, std::size_t n) {
    Check(rva <= mem.size() && n <= mem.size() - rva, "synthetic image write in bounds");
    std::memcpy(mem.data() + rva, src, n);
  }
  void WriteU16(std::uintptr_t rva, std::uint16_t v) { WriteBytes(rva, &v, 2); }
  void WriteU32(std::uintptr_t rva, std::uint32_t v) { WriteBytes(rva, &v, 4); }
  void WriteI32(std::uintptr_t rva, std::int32_t v) { WriteBytes(rva, &v, 4); }
  void WriteU64(std::uintptr_t rva, std::uint64_t v) { WriteBytes(rva, &v, 8); }
  void PatchRip32(std::uintptr_t disp_rva, std::uintptr_t target_rva) {
    const auto delta = static_cast<std::int64_t>(target_rva) -
                       static_cast<std::int64_t>(disp_rva + 4u);
    WriteI32(disp_rva, static_cast<std::int32_t>(delta));
  }
};

bool ReadImageBuf(void* ctx, std::uintptr_t addr, void* out, std::size_t n) noexcept {
  const auto* img = static_cast<const ImageBuf*>(ctx);
  if (addr < img->base || addr - img->base > img->mem.size() ||
      n > img->mem.size() - (addr - img->base)) {
    return false;
  }
  const std::uintptr_t rva = addr - img->base;
  if (img->fail_read_rva_start < img->fail_read_rva_end &&
      rva < img->fail_read_rva_end && rva + n > img->fail_read_rva_start) {
    return false;
  }
  std::memcpy(out, img->mem.data() + rva, n);
  return true;
}

struct SyntheticOpts {
  std::string xinput_dll = "xinput9_1_0.dll";
  bool include_getproc_import = true;
  bool zero_original_first_thunk = false;
  bool direct_ff15_engine_call = false;
  bool second_engine_caller = false;
  bool straddle_1mib_chunk = false;
  bool mutate_sender_constant = false;
  bool mismatch_sender_slot = false;
  bool duplicate_xinput_xref = false;
  bool corrupt_sink_vtable = false;
  bool omit_set_state_export = false;
  bool wrong_queue_post_abi = false;
  bool queue_post_missing_arg7 = false;
  bool queue_post_extra_arg8 = false;
  bool decoy_g_pindex_clobbered = false;
  bool break_bus_base_layout = false;
  bool bus_spill_instead_of_this = false;
  bool bus_nonzero_store = false;
  bool bus_missing_rtpc_38 = false;
  bool break_sound_dtor = false;
  bool duplicate_bus_ctor = false;
};

constexpr std::uintptr_t kMockLiveXInputAddr = 0x00007ff988776655ULL;
constexpr std::uintptr_t kMockLiveGetProcAddr = 0x00007ff944332211ULL;

std::uintptr_t MockLiveImportLookup(void*, const char* dll, const char* fn) noexcept {
  if (std::strcmp(fn, "XInputSetState") == 0 &&
      (std::strcmp(dll, "xinput9_1_0.dll") == 0 || std::strcmp(dll, "xinput1_4.dll") == 0)) {
    return kMockLiveXInputAddr;
  }
  if (std::strcmp(dll, "kernel32.dll") == 0 && std::strcmp(fn, "GetProcAddress") == 0) {
    return kMockLiveGetProcAddr;
  }
  return 0;
}

struct SyntheticLayout {
  ImageBuf img;
  std::uintptr_t motor_import_slot = 0;
  std::uintptr_t engine_ret_0 = 0;
  std::uintptr_t engine_ret_1 = 0;
  std::uintptr_t wwise_slot = 0;
  std::uintptr_t g_pindex = 0;
  std::uintptr_t sink_vtable = 0;
  std::uintptr_t sink_init = 0;
  std::uintptr_t sink_common_init = 0;
  std::uintptr_t sink_init_fmt_call = 0;
  std::uintptr_t sink_init_ret = 0;
  std::uintptr_t sink_term = 0;
  std::uintptr_t sink_consume = 0;
  std::uintptr_t sink_frame_end = 0;
  std::uintptr_t sink_frame_update = 0;
  std::uintptr_t motor_sender = 0;
  std::uintptr_t bus_vtable = 0;
  std::uintptr_t post_event = 0;
  std::uintptr_t queue_post_event = 0;
  std::uintptr_t execute_action = 0;
  std::uintptr_t set_rtpc = 0;
  std::uintptr_t set_switch = 0;
  std::uintptr_t register_obj = 0;
  std::uintptr_t unregister_obj = 0;
  std::uintptr_t set_pos = 0;
  std::uintptr_t set_multi_pos = 0;
  std::uintptr_t set_state = 0;
  std::uintptr_t get_id_from_string = 0;
  std::uintptr_t motion_src_vtable = 0;
  std::uintptr_t motion_src_init = 0;
  std::uintptr_t motion_src_exec = 0;
  std::uintptr_t ctx_primary = 0;
  std::uintptr_t ctx_vtable = 0;
  std::uintptr_t ctx_companion = 0;
  std::uintptr_t pbi_ctx_vtable = 0;
  std::uintptr_t sound_vtable = 0;
  std::uintptr_t state_mgr_apply = 0;
};

SyntheticLayout BuildSyntheticGamePe(const SyntheticOpts& opts) {
  SyntheticLayout s{};
  const std::size_t text_vaddr = 0x1000;
  const std::size_t text_size = opts.straddle_1mib_chunk ? 0x120000 : 0x20000;
  const std::size_t rdata_vaddr = text_vaddr + text_size;
  const std::size_t rdata_size = 0x20000;
  const std::size_t data_vaddr = rdata_vaddr + rdata_size;
  const std::size_t data_raw = 0x4000;
  const std::size_t data_vsize = 0x10000;
  const std::size_t pdata_vaddr = data_vaddr + data_vsize;
  const std::size_t pdata_size = 0x2000;
  const std::size_t image_size = pdata_vaddr + pdata_size;

  s.img.base = 0x00007ff712340000ULL;
  s.img.mem.assign(image_size, 0xcc);
  std::memset(s.img.mem.data(), 0, text_vaddr);
  std::memset(s.img.mem.data() + rdata_vaddr, 0, image_size - rdata_vaddr);

  std::uintptr_t tc = text_vaddr + 0x100;
  std::uintptr_t rc = rdata_vaddr + 0x100;
  auto alloc_t = [&](std::size_t n) {
    tc = (tc + 15u) & ~std::uintptr_t{15};
    const auto r = tc;
    tc += n;
    return r;
  };
  auto alloc_r = [&](std::size_t n) {
    rc = (rc + 15u) & ~std::uintptr_t{15};
    const auto r = rc;
    rc += n;
    return r;
  };

  s.g_pindex = data_vaddr + 0x8020;
  s.wwise_slot = data_vaddr + 0x9040;
  const std::uintptr_t wwise_hmod = data_vaddr + 0x9048;
  const std::uintptr_t wwise_refcnt = data_vaddr + 0x9050;
  const std::uintptr_t wwise_getstate = data_vaddr + 0x9038;

  const std::uintptr_t dummy_fn = alloc_t(16);
  s.img.WriteBytes(dummy_fn, "\xc3", 1);

  auto make_dummy_vtable = [&](std::size_t count) {
    const auto vt = alloc_r(count * 8u);
    for (std::size_t i = 0; i < count; ++i) s.img.WriteU64(vt + i * 8u, s.img.base + dummy_fn);
    return vt;
  };

  s.bus_vtable = make_dummy_vtable(6);
  const std::uintptr_t bus_vtable_alt = make_dummy_vtable(6);
  s.ctx_primary = make_dummy_vtable(4);
  s.ctx_vtable = make_dummy_vtable(4);
  s.ctx_companion = make_dummy_vtable(4);
  const std::uintptr_t ctx_extra = make_dummy_vtable(4);
  const std::uintptr_t pbi_v0 = make_dummy_vtable(4);
  const std::uintptr_t pbi_v1 = make_dummy_vtable(4);
  s.pbi_ctx_vtable = make_dummy_vtable(4);
  s.sound_vtable = make_dummy_vtable(4);
  const std::uintptr_t sound_v1 = make_dummy_vtable(4);
  const std::uintptr_t sound_v2 = make_dummy_vtable(4);

  // Import directory in .rdata.
  const std::uintptr_t imp_dir = alloc_r(0x200);
  const std::uintptr_t iat_xinput = alloc_r(24);
  const std::uintptr_t oft_xinput = alloc_r(24);
  const std::uintptr_t hn_xinput_get = alloc_r(32);
  const std::uintptr_t hn_xinput = alloc_r(32);
  const std::uintptr_t dll_xinput = alloc_r(32);
  s.motor_import_slot = iat_xinput + 8;  // Slot [1] after XInputGetState.
  s.img.WriteBytes(dll_xinput, opts.xinput_dll.c_str(), opts.xinput_dll.size() + 1u);
  s.img.WriteU16(hn_xinput_get, 0);
  s.img.WriteBytes(hn_xinput_get + 2, "XInputGetState", 15);
  s.img.WriteU16(hn_xinput, 0);
  s.img.WriteBytes(hn_xinput + 2, "XInputSetState", 15);
  s.img.WriteU64(oft_xinput, hn_xinput_get);
  s.img.WriteU64(oft_xinput + 8, hn_xinput);
  s.img.WriteU64(iat_xinput, 0x00007ff911111111ULL);
  s.img.WriteU64(iat_xinput + 8, kMockLiveXInputAddr);

  s.img.WriteU32(imp_dir + 0,
                 opts.zero_original_first_thunk ? 0u : static_cast<std::uint32_t>(oft_xinput));
  s.img.WriteU32(imp_dir + 12, static_cast<std::uint32_t>(dll_xinput));
  s.img.WriteU32(imp_dir + 16, static_cast<std::uint32_t>(iat_xinput));

  std::uintptr_t iat_getproc = 0;
  if (opts.include_getproc_import) {
    iat_getproc = alloc_r(16);
    const std::uintptr_t oft_k32 = alloc_r(16);
    const std::uintptr_t hn_gp = alloc_r(32);
    const std::uintptr_t dll_k32 = alloc_r(32);
    s.img.WriteBytes(dll_k32, "KERNEL32.dll", 13);
    s.img.WriteBytes(hn_gp + 2, "GetProcAddress", 15);
    s.img.WriteU64(oft_k32, hn_gp);
    s.img.WriteU64(iat_getproc, kMockLiveGetProcAddr);
    s.img.WriteU32(imp_dir + 20 + 0,
                   opts.zero_original_first_thunk ? 0u : static_cast<std::uint32_t>(oft_k32));
    s.img.WriteU32(imp_dir + 20 + 12, static_cast<std::uint32_t>(dll_k32));
    s.img.WriteU32(imp_dir + 20 + 16, static_cast<std::uint32_t>(iat_getproc));
  } else {
    iat_getproc = alloc_r(16);
    s.img.WriteU64(iat_getproc, kMockLiveGetProcAddr);
  }
  const std::uintptr_t iat_freelib = alloc_r(8);
  const std::uintptr_t iat_enter_cs = alloc_r(8);

  if (opts.direct_ff15_engine_call) {
    const auto fn = alloc_t(32);
    const unsigned char ff15[] = {0xff, 0x15, 0, 0, 0, 0, 0xc3};
    s.img.WriteBytes(fn, ff15, sizeof(ff15));
    s.img.PatchRip32(fn + 2, s.motor_import_slot);
    s.engine_ret_0 = fn + 6;
    if (opts.second_engine_caller) {
      const auto fn2 = alloc_t(32);
      s.img.WriteBytes(fn2, ff15, sizeof(ff15));
      s.img.PatchRip32(fn2 + 2, s.motor_import_slot);
      s.engine_ret_1 = fn2 + 6;
    }
  } else {
    const auto thunk = alloc_t(16);
    const unsigned char ff25[] = {0xff, 0x25, 0, 0, 0, 0};
    s.img.WriteBytes(thunk, ff25, sizeof(ff25));
    s.img.PatchRip32(thunk + 2, s.motor_import_slot);
    const auto caller0 = alloc_t(32);
    const unsigned char e8[] = {0x90, 0xe8, 0, 0, 0, 0, 0xc3};
    s.img.WriteBytes(caller0, e8, sizeof(e8));
    s.img.PatchRip32(caller0 + 2, thunk);
    s.engine_ret_0 = caller0 + 6;
    if (opts.second_engine_caller) {
      const auto caller1 = alloc_t(32);
      s.img.WriteBytes(caller1, e8, sizeof(e8));
      s.img.PatchRip32(caller1 + 2, thunk);
      s.engine_ret_1 = caller1 + 6;
    }
  }

  const std::array<std::pair<std::size_t, std::vector<unsigned char>>, 8> kConsts{{
      {0x08, {0x9a, 0x99, 0x99, 0x99, 0x99, 0x99, 0xa9, 0x3f}},
      {0x11, {0xcd, 0xcc, 0xcc, 0x3e}},
      {0x1b, {0xa0, 0x32, 0x93, 0x47}},
      {0x23, {0x00, 0x99, 0x19, 0x46}},
      {0x43, {0x81, 0x32, 0x33, 0x46}},
      {0x4b, {0x66, 0xd6, 0xa3, 0x45}},
      {0x70, {0x00, 0xff, 0x5f, 0x47}},
      {0x78, {0x00, 0x00, 0x00, 0x46}},
  }};

  s.motor_sender = alloc_t(edtrace::motor_profile::sender_bytes.size() + 16);
  s.img.WriteBytes(s.motor_sender, edtrace::motor_profile::sender_bytes.data(),
                   edtrace::motor_profile::sender_bytes.size());
  for (std::size_t ci = 0; ci < kConsts.size(); ++ci) {
    const auto crva = alloc_r(16);
    auto bytes = kConsts[ci].second;
    if (opts.mutate_sender_constant && ci == 4) bytes[0] ^= 0x01u;
    s.img.WriteBytes(crva, bytes.data(), bytes.size());
    s.img.PatchRip32(s.motor_sender + kConsts[ci].first, crva);
  }
  s.img.PatchRip32(s.motor_sender + 0x8fu,
                   opts.mismatch_sender_slot ? wwise_getstate : s.wwise_slot);

  s.sink_common_init = alloc_t(edtrace::authored_trigger_profile::common_init.size() + 16);
  s.img.WriteBytes(s.sink_common_init, edtrace::authored_trigger_profile::common_init.data(),
                   edtrace::authored_trigger_profile::common_init.size());
  s.img.PatchRip32(s.sink_common_init + 0x49u, dummy_fn);

  s.sink_frame_update = alloc_t(edtrace::authored_trigger_profile::frame_update.size() + 16);
  s.img.WriteBytes(s.sink_frame_update, edtrace::authored_trigger_profile::frame_update.data(),
                   edtrace::authored_trigger_profile::frame_update.size());
  s.img.PatchRip32(s.sink_frame_update + 0x14u, s.motor_sender);

  s.sink_term = alloc_t(edtrace::authored_trigger_profile::term.size() + 16);
  s.img.WriteBytes(s.sink_term, edtrace::authored_trigger_profile::term.data(),
                   edtrace::authored_trigger_profile::term.size());
  s.img.PatchRip32(s.sink_term + 0x1fu, s.motor_sender);
  s.img.PatchRip32(s.sink_term + 0x38u, s.wwise_slot);
  s.img.PatchRip32(s.sink_term + 0x78u, wwise_refcnt);
  s.img.PatchRip32(s.sink_term + 0x85u, wwise_refcnt);
  s.img.PatchRip32(s.sink_term + 0x8eu, wwise_hmod);
  s.img.PatchRip32(s.sink_term + 0x94u, iat_freelib);
  s.img.PatchRip32(s.sink_term + 0x9bu, wwise_hmod);
  s.img.PatchRip32(s.sink_term + 0xa2u, wwise_getstate);
  s.img.PatchRip32(s.sink_term + 0xa9u, s.wwise_slot);
  s.img.PatchRip32(s.sink_term + 0xc6u, dummy_fn);

  s.sink_consume = alloc_t(48);
  const unsigned char consume_sig[32] = {
      0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c, 0x24, 0x20, 0x56, 0x57, 0x8b, 0x79, 0x0c, 0x33,
      0xed, 0x89, 0x69, 0x08, 0x48, 0x8b, 0xf2, 0x8b, 0x42, 0x08, 0x4c, 0x8b, 0xd9, 0x0f, 0xb6, 0xc0};
  s.img.WriteBytes(s.sink_consume, consume_sig, 32);

  s.sink_frame_end = alloc_t(edtrace::authored_trigger_profile::frame_end.size() + 16);
  s.img.WriteBytes(s.sink_frame_end, edtrace::authored_trigger_profile::frame_end.data(),
                   edtrace::authored_trigger_profile::frame_end.size());

  const std::uintptr_t str_xinput = alloc_r(32);
  s.img.WriteBytes(str_xinput, "XInputSetState", 15);
  s.sink_init = alloc_t(0x80);
  const unsigned char init_code[] = {
      0x48, 0x83, 0xec, 0x28,
      0x48, 0x8d, 0x15, 0, 0, 0, 0,
      0x48, 0x89, 0x05, 0, 0, 0, 0,
      0xff, 0x15, 0, 0, 0, 0,
      0x48, 0x89, 0x05, 0, 0, 0, 0,
      0x48, 0x8b, 0x44, 0x24, 0x30,
      0xc6, 0x40, 0x04, 0x02, 0x81, 0x60, 0x04, 0xff, 0x00, 0x00, 0x00, 0xe8, 0, 0, 0, 0,
      0x48, 0x83, 0xc4, 0x28, 0xc3};
  s.img.WriteBytes(s.sink_init, init_code, sizeof(init_code));
  s.img.PatchRip32(s.sink_init + 0x07, str_xinput);
  s.img.PatchRip32(s.sink_init + 0x0e, wwise_getstate);
  s.img.PatchRip32(s.sink_init + 0x14, iat_getproc);
  s.img.PatchRip32(s.sink_init + 0x1b, s.wwise_slot);
  s.img.PatchRip32(s.sink_init + 0x30, s.sink_common_init);
  s.sink_init_fmt_call = s.sink_init + 0x24;
  s.sink_init_ret = s.sink_init + 0x34;

  if (opts.duplicate_xinput_xref) {
    const auto dup = alloc_t(16);
    const unsigned char lea_dup[] = {0x48, 0x8d, 0x05, 0, 0, 0, 0, 0xc3};
    s.img.WriteBytes(dup, lea_dup, sizeof(lea_dup));
    s.img.PatchRip32(dup + 3, str_xinput);
  }

  s.sink_vtable = alloc_r(7 * 8u);
  const std::array<std::uintptr_t, 7> sink_methods{{
      dummy_fn, s.sink_init, s.sink_term, dummy_fn, s.sink_consume, s.sink_frame_end, s.sink_frame_update}};
  for (std::size_t i = 0; i < 7; ++i) {
    std::uintptr_t ptr = s.img.base + sink_methods[i];
    if (opts.corrupt_sink_vtable && i == 3) ptr = s.img.base + rdata_vaddr + 8;
    s.img.WriteU64(s.sink_vtable + i * 8u, ptr);
  }

  // ExecuteActionOnEvent: loads g_pIndex into rsi, adds 0xc0, reads [rsi+0x30], [rsi+0x28],
  // indexes bucket [rbx+rdx*8], and compares node key at [rbx+0x10].
  const std::uintptr_t decoy_global = data_vaddr + 0x8028;
  s.execute_action = alloc_t(0x90);
  if (opts.decoy_g_pindex_clobbered) {
    // Earlier bogus `mov rsi, [rip+decoy]; add rsi, 0xc0` overwritten before real g_pIndex!
    const unsigned char exec_with_decoy[] = {
        0x48, 0x83, 0xec, 0x20,
        0x48, 0x8b, 0x35, 0, 0, 0, 0,              // +0x04: mov rsi, [rip+decoy_global]
        0x48, 0x81, 0xc6, 0xc0, 0x00, 0x00, 0x00,  // add rsi, 0xc0 (decoy!)
        0x48, 0x8b, 0x35, 0, 0, 0, 0,              // +0x12: mov rsi, [rip+g_pindex] (clobbers decoy)
        0x8b, 0xf9,
        0x48, 0x81, 0xc6, 0xc0, 0x00, 0x00, 0x00,  // add rsi, 0xc0 (real)
        0xff, 0x15, 0, 0, 0, 0,                    // +0x22: call [EnterCriticalSection]
        0x8b, 0x4e, 0x30,                          // mov ecx, [rsi+0x30]
        0x85, 0xc9, 0x74, 0x21,
        0x48, 0x8b, 0x5e, 0x28,                    // mov rbx, [rsi+0x28]
        0x33, 0xd2, 0x8b, 0xc7, 0xf7, 0xf1, 0x48, 0x8b, 0x1c, 0xd3, 0x48, 0x85, 0xdb, 0x74, 0x0e,
        0x39, 0x7b, 0x10,                          // cmp [rbx+0x10], edi
        0xc3};
    s.img.WriteBytes(s.execute_action, exec_with_decoy, sizeof(exec_with_decoy));
    s.img.PatchRip32(s.execute_action + 0x07, decoy_global);
    s.img.PatchRip32(s.execute_action + 0x15, s.g_pindex);
    s.img.PatchRip32(s.execute_action + 0x24, iat_enter_cs);
  } else {
    const unsigned char exec_act_real[] = {
        0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57,
        0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xec, 0x20,
        0x48, 0x8b, 0x35, 0, 0, 0, 0,              // +0x18: mov rsi, [rip+g_pindex]
        0x8b, 0xf9,
        0x48, 0x81, 0xc6, 0xc0, 0x00, 0x00, 0x00,  // add rsi, 0xc0
        0x41, 0x8b, 0xe9, 0x48, 0x8b, 0xce, 0x4d, 0x8b, 0xf0, 0x44, 0x8b, 0xfa,
        0xff, 0x15, 0, 0, 0, 0,                    // call [EnterCriticalSection]
        0x8b, 0x4e, 0x30,                          // mov ecx, [rsi+0x30]
        0x85, 0xc9, 0x74, 0x21,
        0x48, 0x8b, 0x5e, 0x28,                    // mov rbx, [rsi+0x28]
        0x33, 0xd2, 0x8b, 0xc7, 0xf7, 0xf1, 0x48, 0x8b, 0x1c, 0xd3, 0x48, 0x85, 0xdb, 0x74, 0x0e,
        0x39, 0x7b, 0x10,                          // cmp [rbx+0x10], edi
        0xc3};
    s.img.WriteBytes(s.execute_action, exec_act_real, sizeof(exec_act_real));
    s.img.PatchRip32(s.execute_action + 0x1b, s.g_pindex);
    s.img.PatchRip32(s.execute_action + 0x36, iat_enter_cs);
  }

  // Full QueuePostEvent function: 72-byte prologue + stack reads of arg5 ([rsp+0x70]),
  // arg6 ([rsp+0x78]), arg7 ([rsp+0x80]), plus .pdata entry.
  s.queue_post_event = alloc_t(0x90);
  std::vector<unsigned char> queue_code{
      0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48, 0x89, 0x7c, 0x24, 0x20, 0x41,
      0x54, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xec, 0x30, 0x48, 0x8b, 0x1d, 0,    0,    0,    0,
      0x8b, 0xf1, 0x48, 0x81, 0xc3, 0xc0, 0x00, 0x00, 0x00, 0x4d, 0x8b, 0xf1, 0x48, 0x8b, 0xcb, 0x45,
      0x8b, 0xf8, 0x4c, 0x8b, 0xe2, 0xff, 0x15, 0,    0,    0,    0,    0x8b, 0x4b, 0x30, 0x85, 0xc9,
      0x74, 0x21, 0x48, 0x8b, 0x7b, 0x28, 0x33, 0xd2,
      0x48, 0x8b, 0x44, 0x24, 0x78,              // mov rax, [rsp+0x78] (arg6)
      0x4c, 0x8b, 0x4c, 0x24, 0x70,              // mov r9,  [rsp+0x70] (arg5)
  };
  if (!opts.queue_post_missing_arg7) {
    const unsigned char load_arg7[] = {0x8b, 0x84, 0x24, 0x80, 0x00, 0x00, 0x00};  // mov eax, [rsp+0x80]
    queue_code.insert(queue_code.end(), std::begin(load_arg7), std::end(load_arg7));
  }
  if (opts.queue_post_extra_arg8) {
    const unsigned char load_arg8[] = {0x48, 0x8b, 0x84, 0x24, 0x88, 0x00, 0x00, 0x00};  // mov rax, [rsp+0x88]
    queue_code.insert(queue_code.end(), std::begin(load_arg8), std::end(load_arg8));
  }
  const unsigned char queue_epi[] = {0x48, 0x83, 0xc4, 0x30, 0x41, 0x5f, 0x41, 0x5e, 0x41, 0x5c, 0xc3};
  queue_code.insert(queue_code.end(), std::begin(queue_epi), std::end(queue_epi));
  if (opts.wrong_queue_post_abi) queue_code[0] = 0x55;  // Different prologue/ABI!
  s.img.WriteBytes(s.queue_post_event, queue_code.data(), queue_code.size());
  s.img.PatchRip32(s.queue_post_event + 0x1c, s.g_pindex);
  s.img.PatchRip32(s.queue_post_event + 0x37, iat_enter_cs);

  // PostEvent storing all three outgoing stack args ([rsp+0x30] dword, [rsp+0x28] qword,
  // [rsp+0x20] qword) immediately before `call QueuePostEvent`.
  s.post_event = alloc_t(64);
  const unsigned char post_code[] = {
      0x48, 0x83, 0xec, 0x60,
      0xe8, 0, 0, 0, 0,
      0x89, 0x44, 0x24, 0x30,                    // mov dword ptr [rsp+0x30], eax (arg7)
      0x4c, 0x89, 0x54, 0x24, 0x28,              // mov qword ptr [rsp+0x28], r10 (arg6)
      0x48, 0x89, 0x44, 0x24, 0x20,              // mov qword ptr [rsp+0x20], rax (arg5)
      0xe8, 0, 0, 0, 0,
      0x48, 0x83, 0xc4, 0x60, 0xc3};
  s.img.WriteBytes(s.post_event, post_code, sizeof(post_code));
  s.img.PatchRip32(s.post_event + 5, dummy_fn);
  s.img.PatchRip32(s.post_event + 24, s.queue_post_event);

  auto make_stub = [&]() {
    const auto fn = alloc_t(32);
    const unsigned char stub[32] = {0x48, 0x83, 0xec, 0x28, 0x31, 0xc0, 0x48, 0x83, 0xc4, 0x28, 0xc3};
    s.img.WriteBytes(fn, stub, sizeof(stub));
    return fn;
  };
  s.set_rtpc = make_stub();
  s.set_switch = make_stub();
  s.register_obj = make_stub();
  s.unregister_obj = make_stub();
  s.set_pos = make_stub();
  s.set_multi_pos = make_stub();
  s.set_state = make_stub();
  s.get_id_from_string = make_stub();

  s.motion_src_init = alloc_t(48);
  const unsigned char msi[32] = {
      0x48, 0x8b, 0x54, 0x24, 0x28, 0x4c, 0x89, 0x41, 0x70, 0x4c, 0x89, 0x49, 0x68, 0x41, 0x0f, 0xb6,
      0x81, 0x90, 0x00, 0x00, 0x00, 0x88, 0x42, 0x04, 0x81, 0x62, 0x04, 0xff, 0x00, 0x00, 0x00, 0x8b};
  s.img.WriteBytes(s.motion_src_init, msi, 32);

  s.motion_src_exec = alloc_t(48);
  const unsigned char mse[32] = {
      0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xec, 0x78, 0xc7, 0x42, 0x0c, 0x2d, 0x00, 0x00, 0x00, 0x4c,
      0x8b, 0xf1, 0x48, 0x8b, 0x49, 0x68, 0x0f, 0x57, 0xc9, 0x4c, 0x89, 0x64, 0x24, 0x68, 0x4c, 0x8b};
  s.img.WriteBytes(s.motion_src_exec, mse, 32);

  s.motion_src_vtable = make_dummy_vtable(14);
  s.img.WriteU64(s.motion_src_vtable + 6 * 8u, s.img.base + s.motion_src_init);
  s.img.WriteU64(s.motion_src_vtable + 12 * 8u, s.img.base + s.motion_src_exec);

  // Sub-constructors: CAkStateAware::ctor (zeroes [this+0x10] -> +0x28) & CAkRTPC::ctor (zeroes [this+0x08] -> +0x38).
  const auto state_aware_ctor = alloc_t(0x30);
  const unsigned char state_aware_code[] = {
      0x40, 0x53, 0x48, 0x83, 0xec, 0x20,
      0x48, 0x8b, 0xd9,                          // mov rbx, rcx
      0x48, 0xc7, 0x43, 0x10, 0x00, 0x00, 0x00, 0x00,  // mov qword ptr [rbx+0x10], 0
      0x48, 0x83, 0xc4, 0x20, 0x5b, 0xc3};
  s.img.WriteBytes(state_aware_ctor, state_aware_code, sizeof(state_aware_code));

  const auto rtpc_ctor = alloc_t(0x20);
  unsigned char rtpc_code[] = {
      0x48, 0xc7, 0x41, 0x08, 0x00, 0x00, 0x00, 0x00,  // mov qword ptr [rcx+0x08], 0
      0xc3};
  if (opts.bus_missing_rtpc_38) rtpc_code[3] = 0x10;
  s.img.WriteBytes(rtpc_ctor, rtpc_code, sizeof(rtpc_code));

  // CAkParameterNodeBase ctor -> CAkBusBase ctor -> CAkBus ctor chain!
  const auto param_node_base_ctor = alloc_t(0x100);
  unsigned char pnb_code[] = {
      0x41, 0x56, 0x48, 0x83, 0xec, 0x20,
      0x4c, 0x8b, 0xf1,                          // mov r14, rcx (this)
      0x49, 0x8d, 0x4e, 0x18,                    // lea rcx, [r14+0x18]
      0xe8, 0, 0, 0, 0,                          // +0x0e: call CAkStateAware::ctor
      0x49, 0x8d, 0x4e, 0x30,                    // lea rcx, [r14+0x30]
      0xe8, 0, 0, 0, 0,                          // +0x17: call CAkRTPC::ctor
      0x33, 0xdb,                                // +0x1b: xor ebx, ebx
      0x49, 0x89, 0x5e, 0x68,                    // +0x1d: mov [r14+0x68], rbx (sis)
      0x49, 0x89, 0x9e, 0xa8, 0x00, 0x00, 0x00,  // +0x21: mov [r14+0xa8], rbx (authored)
      0x48, 0x83, 0xc4, 0x20, 0x41, 0x5e, 0xc3};
  if (opts.break_bus_base_layout) pnb_code[0x24] = 0xb0;  // Shifted authored offset!
  if (opts.bus_spill_instead_of_this) {
    // Store to [rbp+0x68] and [rbp+0xa8] instead of [r14+...] (stack spill decoy!)
    pnb_code[0x1d] = 0x48; pnb_code[0x1f] = 0x5d;
    pnb_code[0x21] = 0x48; pnb_code[0x23] = 0x9d;
  }
  if (opts.bus_nonzero_store) {
    // Replace `xor ebx, ebx` with `nop; nop` so rbx is not proven zero!
    pnb_code[0x1b] = 0x90; pnb_code[0x1c] = 0x90;
  }
  s.img.WriteBytes(param_node_base_ctor, pnb_code, sizeof(pnb_code));
  s.img.PatchRip32(param_node_base_ctor + 0x0e, state_aware_ctor);
  s.img.PatchRip32(param_node_base_ctor + 0x17, rtpc_ctor);

  const auto bus_base_ctor = alloc_t(0x30);
  unsigned char bb_code[0x20]{};
  const unsigned char bb_head[] = {0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0xd9, 0xe8, 0, 0, 0, 0, 0xc3};
  std::memcpy(bb_code, bb_head, sizeof(bb_head));
  s.img.WriteBytes(bus_base_ctor, bb_code, sizeof(bb_code));
  s.img.PatchRip32(bus_base_ctor + 10, param_node_base_ctor);

  const auto write_bus_ctor = [&](std::uintptr_t at, std::uintptr_t vt) {
    const unsigned char call_base[5] = {0xe8, 0, 0, 0, 0};
    s.img.WriteBytes(at - 5, call_base, 5);
    s.img.PatchRip32(at - 4, bus_base_ctor);
    const unsigned char code[49] = {
        0x33, 0xc0, 0x48, 0x8b, 0xcb, 0x48, 0x89, 0x83, 0xe0, 0x00, 0x00, 0x00, 0x48, 0x89, 0x83, 0xe8,
        0x00, 0x00, 0x00, 0x48, 0x8d, 0x05, 0,    0,    0,    0,    0x48, 0x89, 0x03, 0x48, 0x8d, 0x05,
        0,    0,    0,    0,    0x48, 0x89, 0x43, 0x18, 0x48, 0x8d, 0x05, 0,    0,    0,    0,    0x48,
        0x89};
    s.img.WriteBytes(at, code, sizeof(code));
    s.img.PatchRip32(at + 0x16, vt);
    s.img.PatchRip32(at + 0x20, bus_vtable_alt);
    s.img.PatchRip32(at + 0x2b, bus_vtable_alt);
  };
  const std::uintptr_t bus_ctor = opts.straddle_1mib_chunk
      ? (text_vaddr + (1024u * 1024u - 128u) - 16u)
      : (alloc_t(80) + 16u);
  write_bus_ctor(bus_ctor, s.bus_vtable);
  if (opts.duplicate_bus_ctor) write_bus_ctor(alloc_t(80) + 16u, bus_vtable_alt);

  const auto msrc_ctor = alloc_t(64);
  const unsigned char msrc_code[46] = {
      0x48, 0x83, 0xec, 0x28, 0x48, 0x8b, 0x01, 0xba, 0x78, 0x00, 0x00, 0x00, 0xff, 0x50, 0x08, 0x48,
      0x85, 0xc0, 0x74, 0x51, 0x48, 0x8d, 0x0d, 0,    0,    0,    0,    0x48, 0x89, 0x08, 0x33, 0xc9,
      0x48, 0x89, 0x48, 0x08, 0x33, 0xd2, 0x48, 0x89, 0x48, 0x70, 0x48, 0x89, 0x48, 0x68};
  s.img.WriteBytes(msrc_ctor, msrc_code, sizeof(msrc_code));
  s.img.PatchRip32(msrc_ctor + 0x17, s.motion_src_vtable);

  const auto sctx_ctor = alloc_t(80);
  const unsigned char sctx_code[64] = {
      0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0xd9, 0xe8, 0,    0,    0,    0,    0x48, 0x8d,
      0x05, 0,    0,    0,    0,    0x48, 0x89, 0x03, 0x48, 0x8d, 0x05, 0,    0,    0,    0,    0x48,
      0x89, 0x43, 0x28, 0x48, 0x8d, 0x05, 0,    0,    0,    0,    0x48, 0x89, 0x43, 0x30, 0x48, 0x8d,
      0x05, 0,    0,    0,    0,    0xc6, 0x43, 0x3c, 0x00, 0x81, 0x63, 0x3c, 0xff, 0x00, 0x00, 0x00};
  s.img.WriteBytes(sctx_ctor, sctx_code, sizeof(sctx_code));
  s.img.PatchRip32(sctx_ctor + 0x0a, dummy_fn);
  s.img.PatchRip32(sctx_ctor + 0x11, s.ctx_primary);
  s.img.PatchRip32(sctx_ctor + 0x1b, s.ctx_vtable);
  s.img.PatchRip32(sctx_ctor + 0x26, s.ctx_companion);
  s.img.PatchRip32(sctx_ctor + 0x31, ctx_extra);

  const auto pbi_ctor = alloc_t(80);
  const unsigned char pbi_code[58] = {
      0x48, 0x8d, 0x8f, 0xa8, 0x01, 0x00, 0x00, 0xe8, 0,    0,    0,    0,    0x4c, 0x89, 0xb7, 0xd0,
      0x01, 0x00, 0x00, 0x48, 0x8d, 0x05, 0,    0,    0,    0,    0x48, 0x89, 0x07, 0x48, 0x8d, 0x05,
      0,    0,    0,    0,    0x48, 0x89, 0x47, 0x10, 0x48, 0x8d, 0x05, 0,    0,    0,    0,    0x48,
      0x89, 0x47, 0x18, 0x4c, 0x89, 0xb7, 0xd8, 0x01, 0x00, 0x00};
  s.img.WriteBytes(pbi_ctor, pbi_code, sizeof(pbi_code));
  s.img.PatchRip32(pbi_ctor + 0x08, dummy_fn);
  s.img.PatchRip32(pbi_ctor + 0x16, pbi_v0);
  s.img.PatchRip32(pbi_ctor + 0x20, pbi_v1);
  s.img.PatchRip32(pbi_ctor + 0x2b, s.pbi_ctx_vtable);

  const auto snd_dtor = alloc_t(96);
  unsigned char snd_code[78] = {
      0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8d, 0x05, 0,    0,    0,
      0,    0x48, 0x8b, 0xf9, 0x48, 0x89, 0x01, 0x8b, 0xda, 0x48, 0x8d, 0x05, 0,    0,    0,    0,
      0x48, 0x89, 0x41, 0x18, 0x48, 0x8d, 0x05, 0,    0,    0,    0,    0x48, 0x89, 0x41, 0x30, 0x48,
      0x81, 0xc1, 0xd8, 0x00, 0x00, 0x00, 0xe8, 0,    0,    0,    0,    0x48, 0x8b, 0xcf, 0xe8, 0,
      0,    0,    0,    0xf6, 0xc3, 0x01, 0x74, 0x0d, 0xba, 0xf8, 0x00, 0x00, 0x00, 0x48};
  if (opts.break_sound_dtor) snd_code[73] = 0x28;
  s.img.WriteBytes(snd_dtor, snd_code, sizeof(snd_code));
  s.img.PatchRip32(snd_dtor + 0x0d, s.sound_vtable);
  s.img.PatchRip32(snd_dtor + 0x1c, sound_v1);
  s.img.PatchRip32(snd_dtor + 0x27, sound_v2);
  s.img.PatchRip32(snd_dtor + 0x37, dummy_fn);
  s.img.PatchRip32(snd_dtor + 0x3f, dummy_fn);

  s.state_mgr_apply = alloc_t(48);
  const unsigned char sma[32] = {
      0x44, 0x89, 0x44, 0x24, 0x18, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8d,
      0x6c, 0x24, 0xd9, 0x48, 0x81, 0xec, 0xf8, 0x00, 0x00, 0x00, 0x48, 0x8b, 0x01, 0x45, 0x0f, 0xb6};
  s.img.WriteBytes(s.state_mgr_apply, sma, 32);

  std::vector<std::pair<std::string, std::uintptr_t>> exports{
      {"?ExecuteActionOnEvent@SoundEngine@AK@@YA?AW4AKRESULT@@KW4AkActionOnEventType@12@_KJW4AkCurveInterpolation@@K@Z", s.execute_action},
      {"?GetIDFromString@SoundEngine@AK@@YAKPEBD@Z", s.get_id_from_string},
      {"?PostEvent@SoundEngine@AK@@YAKK_KKP6AXW4AkCallbackType@@PEAUAkCallbackInfo@@@ZPEAXKPEAUAkExternalSourceInfo@@K@Z", s.post_event},
      {"?RegisterGameObj@SoundEngine@AK@@YA?AW4AKRESULT@@_K@Z", s.register_obj},
      {"?SetMultiplePositions@SoundEngine@AK@@YA?AW4AKRESULT@@_KPEBVAkTransform@@GW4MultiPositionType@12@@Z", s.set_multi_pos},
      {"?SetPositionInternal@SoundEngine@AK@@YA?AW4AKRESULT@@_KAEBVAkTransform@@@Z", s.set_pos},
      {"?SetRTPCValue@SoundEngine@AK@@YA?AW4AKRESULT@@KM_KJW4AkCurveInterpolation@@_N@Z", s.set_rtpc},
      {"?SetSwitch@SoundEngine@AK@@YA?AW4AKRESULT@@KK_K@Z", s.set_switch},
      {"?UnregisterGameObj@SoundEngine@AK@@YA?AW4AKRESULT@@_K@Z", s.unregister_obj},
  };
  if (!opts.omit_set_state_export) {
    exports.push_back({"?SetState@SoundEngine@AK@@YA?AW4AKRESULT@@KK@Z", s.set_state});
  }
  std::sort(exports.begin(), exports.end());

  const std::uintptr_t exp_dir = alloc_r(40);
  const std::uintptr_t exp_funcs = alloc_r(exports.size() * 4u);
  const std::uintptr_t exp_names = alloc_r(exports.size() * 4u);
  const std::uintptr_t exp_ords = alloc_r(exports.size() * 2u);
  for (std::size_t i = 0; i < exports.size(); ++i) {
    const auto nrva = alloc_r(exports[i].first.size() + 1u);
    s.img.WriteBytes(nrva, exports[i].first.c_str(), exports[i].first.size() + 1u);
    s.img.WriteU32(exp_funcs + i * 4u, static_cast<std::uint32_t>(exports[i].second));
    s.img.WriteU32(exp_names + i * 4u, static_cast<std::uint32_t>(nrva));
    s.img.WriteU16(exp_ords + i * 2u, static_cast<std::uint16_t>(i));
  }
  s.img.WriteU32(exp_dir + 20, static_cast<std::uint32_t>(exports.size()));
  s.img.WriteU32(exp_dir + 24, static_cast<std::uint32_t>(exports.size()));
  s.img.WriteU32(exp_dir + 28, static_cast<std::uint32_t>(exp_funcs));
  s.img.WriteU32(exp_dir + 32, static_cast<std::uint32_t>(exp_names));
  s.img.WriteU32(exp_dir + 36, static_cast<std::uint32_t>(exp_ords));
  const std::uint32_t exp_dir_size = static_cast<std::uint32_t>(rc - exp_dir);

  std::vector<std::pair<std::uintptr_t, std::uintptr_t>> pdata_entries{
      {s.sink_init, s.sink_init + sizeof(init_code)},
      {s.post_event, s.post_event + sizeof(post_code)},
      {s.queue_post_event, s.queue_post_event + queue_code.size()},
  };
  std::sort(pdata_entries.begin(), pdata_entries.end());
  for (std::size_t i = 0; i < pdata_entries.size(); ++i) {
    s.img.WriteU32(pdata_vaddr + i * 12u + 0, static_cast<std::uint32_t>(pdata_entries[i].first));
    s.img.WriteU32(pdata_vaddr + i * 12u + 4, static_cast<std::uint32_t>(pdata_entries[i].second));
    s.img.WriteU32(pdata_vaddr + i * 12u + 8, 0);
  }
  const std::uint32_t pdata_used = static_cast<std::uint32_t>(pdata_entries.size() * 12u);

  constexpr std::uint32_t kLfanew = 0x80;
  s.img.WriteU16(0, 0x5a4du);
  s.img.WriteU32(0x3c, kLfanew);
  s.img.WriteU32(kLfanew, 0x00004550u);
  s.img.WriteU16(kLfanew + 4, 0x8664u);
  s.img.WriteU16(kLfanew + 6, 4);
  s.img.WriteU16(kLfanew + 20, 240);
  s.img.WriteU16(kLfanew + 24, 0x020bu);
  s.img.WriteU64(kLfanew + 24 + 24, s.img.base);
  s.img.WriteU32(kLfanew + 24 + 56, static_cast<std::uint32_t>(image_size));
  s.img.WriteU32(kLfanew + 24 + 108, 16);
  s.img.WriteU32(kLfanew + 24 + 112, static_cast<std::uint32_t>(exp_dir));
  s.img.WriteU32(kLfanew + 24 + 116, exp_dir_size);
  s.img.WriteU32(kLfanew + 24 + 120, static_cast<std::uint32_t>(imp_dir));
  s.img.WriteU32(kLfanew + 24 + 124, 0x200);
  s.img.WriteU32(kLfanew + 24 + 136, static_cast<std::uint32_t>(pdata_vaddr));
  s.img.WriteU32(kLfanew + 24 + 140, pdata_used);

  const std::uintptr_t sh = kLfanew + 24u + 240u;
  auto write_sec = [&](std::size_t idx, const char* name, std::size_t vs, std::size_t va,
                       std::size_t rs, std::uint32_t chars) {
    const auto o = sh + idx * 40u;
    s.img.WriteBytes(o, name, std::min<std::size_t>(8, std::strlen(name)));
    s.img.WriteU32(o + 8, static_cast<std::uint32_t>(vs));
    s.img.WriteU32(o + 12, static_cast<std::uint32_t>(va));
    s.img.WriteU32(o + 16, static_cast<std::uint32_t>(rs));
    s.img.WriteU32(o + 36, chars);
  };
  write_sec(0, ".text", text_size, text_vaddr, text_size, 0x60000020u);
  write_sec(1, ".rdata", rdata_size, rdata_vaddr, rdata_size, 0x40000040u);
  write_sec(2, ".data", data_vsize, data_vaddr, data_raw, 0xc0000040u);
  write_sec(3, ".pdata", pdata_size, pdata_vaddr, pdata_size, 0x40000040u);

  return s;
}

void TestFullShiftedResolution() {
  const auto s = BuildSyntheticGamePe({});
  edtrace::GameTargets t{};
  Check(edtrace::ResolveGameTargets(s.img.base, &ReadImageBuf, const_cast<ImageBuf*>(&s.img), t),
        "shifted PE64 resolves cleanly");
  Check(t.core_ready && t.wwise_events_ready && t.motion_source_ready && t.state_mgr_ready,
        "all 4 target groups ready");
  Check(t.target_mask == 0xfu, "all 4 group mask bits set");
  Check(std::strcmp(t.failure_stage, "ok") == 0, "failure_stage is ok");
  Check(std::strcmp(t.xinput_dll_name.data(), "xinput9_1_0.dll") == 0, "xinput dll name");
  Check(t.motor_import_slot_rva == s.motor_import_slot, "motor_import_slot_rva");
  Check(t.motor_returns.engine_return_count == 1 && t.motor_returns.engine_returns[0] == s.engine_ret_0,
        "engine_return_rva");
  Check(t.sink.motor_wwise_slot_rva == s.wwise_slot, "motor_wwise_slot_rva");
  Check(t.sink.motor_sender_rva == s.motor_sender, "motor_sender_rva");
  Check(t.motor_returns.wwise_return == s.motor_sender + 0xa2u, "wwise_return");
  Check(t.motor_returns.wwise_retry_return == s.sink_term + 0x55u, "wwise_retry_return");
  Check(t.motor_returns.termination_initial == s.sink_term + 0x23u, "termination_initial");
  Check(t.motor_returns.render_or_idle == s.sink_frame_end + 0x18u, "render_or_idle");
  Check(t.sink.vtable_rva == s.sink_vtable, "sink.vtable_rva");
  Check(t.sink.common_init_rva == s.sink_common_init, "sink.common_init_rva");
  Check(t.sink.init_format_call_rva == s.sink_init_fmt_call, "sink.init_format_call_rva");
  Check(t.sink.init_return_rva == s.sink_init_ret, "sink.init_return_rva");
  Check(t.sink.term_rva == s.sink_term, "sink.term_rva");
  Check(t.sink.consume_rva == s.sink_consume, "sink.consume_rva");
  Check(t.sink.frame_end_rva == s.sink_frame_end, "sink.frame_end_rva");
  Check(t.sink.frame_update_rva == s.sink_frame_update, "sink.frame_update_rva");
  Check(t.wwise_index_global_rva == s.g_pindex, "wwise_index_global_rva");
  Check(t.wwise_bus_vtable_rva == s.bus_vtable, "wwise_bus_vtable_rva");
  Check(t.wwise_events.post_event == s.post_event && t.wwise_events.queue_post_event == s.queue_post_event &&
        t.wwise_events.execute_action_on_event == s.execute_action &&
        t.wwise_events.set_rtpc == s.set_rtpc && t.wwise_events.set_switch == s.set_switch &&
        t.wwise_events.register_obj == s.register_obj && t.wwise_events.unregister_obj == s.unregister_obj &&
        t.wwise_events.set_position_internal == s.set_pos &&
        t.wwise_events.set_multiple_positions == s.set_multi_pos &&
        t.wwise_events.set_state == s.set_state &&
        t.wwise_events.get_id_from_string == s.get_id_from_string, "all 11 wwise event RVAs");
  Check(t.motion_source_init_rva == s.motion_src_init && t.motion_source_execute_rva == s.motion_src_exec,
        "motion source init/execute RVAs");
  Check(t.source_identity.primary == s.ctx_primary && t.source_identity.context == s.ctx_vtable &&
        t.source_identity.companion == s.ctx_companion && t.source_identity.source == s.motion_src_vtable &&
        t.source_identity.pbi_context == s.pbi_ctx_vtable && t.source_identity.sound == s.sound_vtable,
        "all 6 source_identity vtables");
  Check(t.state_mgr_apply_rva == s.state_mgr_apply, "state_mgr_apply_rva");
  Check(edtrace::VerifyStateMgrApply(s.img.base + s.state_mgr_apply, &ReadImageBuf,
                                     const_cast<ImageBuf*>(&s.img)),
        "VerifyStateMgrApply matches resolved state_mgr_apply");
  Check(!edtrace::VerifyStateMgrApply(s.img.base + s.motion_src_exec, &ReadImageBuf,
                                      const_cast<ImageBuf*>(&s.img)),
        "VerifyStateMgrApply rejects non-matching function");

  Check(edtrace::Classify(true, true, s.engine_ret_0, t.motor_returns) == edtrace::Writer::Engine,
        "Classify matches shifted engine return");
  Check(edtrace::Classify(true, true, edtrace::kEngineReturnRva, t.motor_returns) == edtrace::Writer::UnknownCaller,
        "Classify rejects unshifted legacy engine return");
  Check(edtrace::Classify(true, true, s.motor_sender + 0xa2u, t.motor_returns) == edtrace::Writer::WwiseShared,
        "Classify matches shifted wwise return");
  Check(edtrace::Classify(true, true, s.sink_term + 0x55u, t.motor_returns) == edtrace::Writer::WwiseTerminationRetry,
        "Classify matches shifted wwise retry return");
  const std::uintptr_t anc_term[1] = {s.sink_term + 0x23u};
  const std::uintptr_t anc_idle[1] = {s.sink_frame_end + 0x18u};
  Check(std::strcmp(edtrace::Phase(edtrace::Writer::WwiseShared, anc_term, 1, t.motor_returns),
                    "termination_initial") == 0, "Phase shifted termination_initial");
  Check(std::strcmp(edtrace::Phase(edtrace::Writer::WwiseShared, anc_idle, 1, t.motor_returns),
                    "render_or_idle") == 0, "Phase shifted render_or_idle");

  alignas(8) std::array<unsigned char, 0x400> obj_mem{};
  const auto base_obj = reinterpret_cast<std::uintptr_t>(obj_mem.data());
  const auto inst = base_obj + 0x000;
  const auto wrap = base_obj + 0x080;
  const auto pbi = base_obj + 0x160;
  const auto snd = base_obj + 0x300;
  const auto gobj = base_obj + 0x380;
  auto put = [](std::uintptr_t a, auto v) { std::memcpy(reinterpret_cast<void*>(a), &v, sizeof(v)); };
  put(inst + 0x00, s.img.base + t.source_identity.source);
  put(inst + 0x70, wrap + 0x28);
  put(wrap + 0x00, s.img.base + t.source_identity.primary);
  put(wrap + 0x18, pbi);
  put(wrap + 0x28, s.img.base + t.source_identity.context);
  put(wrap + 0x30, s.img.base + t.source_identity.companion);
  put(wrap + 0xc0, inst);
  put(pbi + 0x18, s.img.base + t.source_identity.pbi_context);
  put(pbi + 0x28, gobj);
  put(pbi + 0x78, -6.0f);
  put(pbi + 0xe0, 1.0f);
  put(pbi + 0x180, snd);
  put(snd + 0x00, s.img.base + t.source_identity.sound);
  put(snd + 0x10, std::uint32_t{786626383u});
  put(gobj + 0x48, std::uint64_t{0x11223344ULL});
  auto local_read = [](std::uintptr_t a, void* out, std::size_t n) noexcept {
    std::memcpy(out, reinterpret_cast<const void*>(a), n);
    return true;
  };
  const auto id = edtrace::ObserveSourceIdentity(inst, s.img.base, local_read, t.source_identity);
  Check(id.status == edtrace::SourceIdentityStatus::Known && id.sound_id == 786626383u &&
        id.game_object_id == 0x11223344ULL, "ObserveSourceIdentity works with shifted vtables");
  const auto legacy_id = edtrace::ObserveSourceIdentity(inst, s.img.base, local_read);
  Check(legacy_id.status == edtrace::SourceIdentityStatus::UnsupportedContext,
        "ObserveSourceIdentity with unshifted defaults rejects shifted vtables");
}

void TestResilienceVariants() {
  // Direct FF 15 IAT call + 2nd engine caller + xinput1_4.dll + API-set GetProcAddress.
  SyntheticOpts opts{};
  opts.xinput_dll = "xinput1_4.dll";
  opts.include_getproc_import = false;
  opts.direct_ff15_engine_call = true;
  opts.second_engine_caller = true;
  const auto s = BuildSyntheticGamePe(opts);
  edtrace::GameTargets t{};
  Check(edtrace::ResolveGameTargets(s.img.base, &ReadImageBuf, const_cast<ImageBuf*>(&s.img), t),
        "direct FF 15 + 2 engine callers + xinput1_4 + API-set GetProcAddress resolves");
  Check(std::strcmp(t.xinput_dll_name.data(), "xinput1_4.dll") == 0, "xinput1_4.dll detected");
  Check(t.motor_returns.engine_return_count == 2 &&
        edtrace::Classify(true, true, s.engine_ret_0, t.motor_returns) == edtrace::Writer::Engine &&
        edtrace::Classify(true, true, s.engine_ret_1, t.motor_returns) == edtrace::Writer::Engine,
        "both engine callsites classified as Engine");

  // Loaded PE image with OriginalFirstThunk == 0 (resolved live pointers in FirstThunk).
  SyntheticOpts oft0{};
  oft0.zero_original_first_thunk = true;
  const auto os = BuildSyntheticGamePe(oft0);
  edtrace::GameTargets ot{};
  Check(!edtrace::ResolveGameTargets(os.img.base, &ReadImageBuf, const_cast<ImageBuf*>(&os.img), ot),
        "OFT=0 loaded image without live lookup fails closed");
  Check(edtrace::ResolveGameTargets(os.img.base, &ReadImageBuf, const_cast<ImageBuf*>(&os.img), ot,
                                    &MockLiveImportLookup, nullptr),
        "OFT=0 loaded image resolves via live export-address matching");
  Check(ot.motor_import_slot_rva == os.motor_import_slot, "OFT=0 resolved exact IAT slot");

  // Chunk-boundary straddling at 1 MiB.
  SyntheticOpts chunk_opts{};
  chunk_opts.straddle_1mib_chunk = true;
  const auto cs = BuildSyntheticGamePe(chunk_opts);
  edtrace::GameTargets ct{};
  Check(edtrace::ResolveGameTargets(cs.img.base, &ReadImageBuf, const_cast<ImageBuf*>(&cs.img), ct),
        "1 MiB chunk-boundary straddling pattern resolves uniquely");
  Check(ct.wwise_bus_vtable_rva == cs.bus_vtable, "chunk-straddling bus vtable exact match");
}

void TestFailClosedAndGracefulDegradation() {
  {
    SyntheticOpts opts{};
    opts.mutate_sender_constant = true;
    const auto s = BuildSyntheticGamePe(opts);
    edtrace::GameTargets t{};
    Check(!edtrace::ResolveGameTargets(s.img.base, &ReadImageBuf, const_cast<ImageBuf*>(&s.img), t),
          "mutated MotionSender constant fails closed");
    Check(!t.core_ready && std::strcmp(t.failure_stage, "motion_sender") == 0, "stage=motion_sender");
  }
  {
    SyntheticOpts opts{};
    opts.mismatch_sender_slot = true;
    const auto s = BuildSyntheticGamePe(opts);
    edtrace::GameTargets t{};
    Check(!edtrace::ResolveGameTargets(s.img.base, &ReadImageBuf, const_cast<ImageBuf*>(&s.img), t),
          "mismatched wwise slot between Init and MotionSender fails closed");
    Check(!t.core_ready && std::strcmp(t.failure_stage, "motion_sender") == 0, "slot mismatch stage=motion_sender");
  }
  {
    SyntheticOpts opts{};
    opts.duplicate_xinput_xref = true;
    const auto s = BuildSyntheticGamePe(opts);
    edtrace::GameTargets t{};
    Check(!edtrace::ResolveGameTargets(s.img.base, &ReadImageBuf, const_cast<ImageBuf*>(&s.img), t),
          "ambiguous XInputSetState string xref fails closed");
    Check(!t.core_ready && std::strcmp(t.failure_stage, "wwise_xinput_xref") == 0, "stage=wwise_xinput_xref");
  }
  {
    SyntheticOpts opts{};
    opts.corrupt_sink_vtable = true;
    const auto s = BuildSyntheticGamePe(opts);
    edtrace::GameTargets t{};
    Check(!edtrace::ResolveGameTargets(s.img.base, &ReadImageBuf, const_cast<ImageBuf*>(&s.img), t),
          "corrupt sink vtable fails closed");
    Check(!t.core_ready && std::strcmp(t.failure_stage, "motion_sink_vtable") == 0, "stage=motion_sink_vtable");
  }
  {
    SyntheticOpts opts{};
    opts.duplicate_bus_ctor = true;
    const auto s = BuildSyntheticGamePe(opts);
    edtrace::GameTargets t{};
    Check(!edtrace::ResolveGameTargets(s.img.base, &ReadImageBuf, const_cast<ImageBuf*>(&s.img), t),
          "ambiguous Bus vtable fails closed");
    Check(!t.core_ready && std::strcmp(t.failure_stage, "wwise_bus_vtable") == 0, "stage=wwise_bus_vtable");
  }
  {
    SyntheticOpts opts{};
    opts.decoy_g_pindex_clobbered = true;
    const auto s = BuildSyntheticGamePe(opts);
    edtrace::GameTargets t{};
    Check(edtrace::ResolveGameTargets(s.img.base, &ReadImageBuf, const_cast<ImageBuf*>(&s.img), t),
          "earlier clobbered decoy global before real g_pIndex resolves real global");
    Check(t.wwise_index_global_rva == s.g_pindex, "decoy g_pIndex ignored after register clobber");
  }
  {
    SyntheticOpts opts{};
    opts.break_bus_base_layout = true;
    const auto s = BuildSyntheticGamePe(opts);
    edtrace::GameTargets t{};
    Check(!edtrace::ResolveGameTargets(s.img.base, &ReadImageBuf, const_cast<ImageBuf*>(&s.img), t),
          "shifted CAkParameterNodeBase property offset fails closed");
    Check(!t.core_ready && std::strcmp(t.failure_stage, "wwise_bus_vtable") == 0, "bus base layout stage");
  }
  {
    SyntheticOpts opts{};
    opts.bus_spill_instead_of_this = true;
    const auto s = BuildSyntheticGamePe(opts);
    edtrace::GameTargets t{};
    Check(!edtrace::ResolveGameTargets(s.img.base, &ReadImageBuf, const_cast<ImageBuf*>(&s.img), t),
          "stack spill at +0x68/+0xa8 instead of this-register fails closed");
    Check(!t.core_ready && std::strcmp(t.failure_stage, "wwise_bus_vtable") == 0, "bus spill stage");
  }
  {
    SyntheticOpts opts{};
    opts.bus_nonzero_store = true;
    const auto s = BuildSyntheticGamePe(opts);
    edtrace::GameTargets t{};
    Check(!edtrace::ResolveGameTargets(s.img.base, &ReadImageBuf, const_cast<ImageBuf*>(&s.img), t),
          "non-zero store to +0x68/+0xa8 fails closed");
    Check(!t.core_ready && std::strcmp(t.failure_stage, "wwise_bus_vtable") == 0, "bus nonzero stage");
  }
  {
    SyntheticOpts opts{};
    opts.bus_missing_rtpc_38 = true;
    const auto s = BuildSyntheticGamePe(opts);
    edtrace::GameTargets t{};
    Check(!edtrace::ResolveGameTargets(s.img.base, &ReadImageBuf, const_cast<ImageBuf*>(&s.img), t),
          "shifted RTPC +0x38 subobject offset fails closed");
    Check(!t.core_ready && std::strcmp(t.failure_stage, "wwise_bus_vtable") == 0, "bus rtpc stage");
  }
  {
    // Unreadable page in .text must fail closed instead of accepting partial-scan uniqueness.
    auto s = BuildSyntheticGamePe({});
    s.img.fail_read_rva_start = 0x18000;
    s.img.fail_read_rva_end = 0x19000;
    edtrace::GameTargets t{};
    Check(!edtrace::ResolveGameTargets(s.img.base, &ReadImageBuf, &s.img, t),
          "incomplete section scan fails closed");
    Check(!t.core_ready && std::strcmp(t.failure_stage, "section_read_incomplete") == 0,
          "stage=section_read_incomplete");
  }
  {
    SyntheticOpts opts{};
    opts.wrong_queue_post_abi = true;
    const auto s = BuildSyntheticGamePe(opts);
    edtrace::GameTargets t{};
    Check(edtrace::ResolveGameTargets(s.img.base, &ReadImageBuf, const_cast<ImageBuf*>(&s.img), t),
          "wrong QueuePostEvent ABI degrades wwise_events gracefully without hooking wrong function");
    Check(t.core_ready && !t.wwise_events_ready && t.wwise_events.queue_post_event == 0,
          "QueuePostEvent rejected on ABI mismatch");
  }
  {
    SyntheticOpts opts{};
    opts.queue_post_missing_arg7 = true;
    const auto s = BuildSyntheticGamePe(opts);
    edtrace::GameTargets t{};
    Check(edtrace::ResolveGameTargets(s.img.base, &ReadImageBuf, const_cast<ImageBuf*>(&s.img), t),
          "QueuePostEvent missing 7th stack argument degrades wwise_events safely");
    Check(t.core_ready && !t.wwise_events_ready && t.wwise_events.queue_post_event == 0,
          "QueuePostEvent rejected without arg7 stack load");
  }
  {
    SyntheticOpts opts{};
    opts.queue_post_extra_arg8 = true;
    const auto s = BuildSyntheticGamePe(opts);
    edtrace::GameTargets t{};
    Check(edtrace::ResolveGameTargets(s.img.base, &ReadImageBuf, const_cast<ImageBuf*>(&s.img), t),
          "QueuePostEvent reading unexpected 8th stack argument degrades wwise_events safely");
    Check(t.core_ready && !t.wwise_events_ready && t.wwise_events.queue_post_event == 0,
          "QueuePostEvent rejected on unexpected arg8 stack load");
  }
  {
    SyntheticOpts opts{};
    opts.omit_set_state_export = true;
    const auto s = BuildSyntheticGamePe(opts);
    edtrace::GameTargets t{};
    Check(edtrace::ResolveGameTargets(s.img.base, &ReadImageBuf, const_cast<ImageBuf*>(&s.img), t),
          "missing optional SetState export degrades gracefully while keeping core active");
    Check(t.core_ready && !t.wwise_events_ready && t.motion_source_ready && t.state_mgr_ready,
          "wwise_events degraded, core+motion_source+state_mgr intact");
  }
  {
    SyntheticOpts opts{};
    opts.break_sound_dtor = true;
    const auto s = BuildSyntheticGamePe(opts);
    edtrace::GameTargets t{};
    Check(edtrace::ResolveGameTargets(s.img.base, &ReadImageBuf, const_cast<ImageBuf*>(&s.img), t),
          "changed CAkSound dtor degrades motion_source gracefully while keeping core+events active");
    Check(t.core_ready && t.wwise_events_ready && !t.motion_source_ready && t.state_mgr_ready,
          "motion_source degraded, core+events+state_mgr intact");
  }
}

void TestRealExeIfRequested(const char* path) {
  std::ifstream f(path, std::ios::binary | std::ios::ate);
  Check(static_cast<bool>(f), "real exe opens");
  const auto end_pos = f.tellg();
  Check(end_pos >= 0x40 && end_pos <= 512LL * 1024 * 1024, "real exe file size valid");
  const auto file_size = static_cast<std::size_t>(end_pos);
  std::vector<unsigned char> disk(file_size);
  f.seekg(0);
  f.read(reinterpret_cast<char*>(disk.data()), static_cast<std::streamsize>(disk.size()));
  Check(static_cast<std::size_t>(f.gcount()) == disk.size(), "real exe fully read");

  std::uint16_t mz = 0;
  std::uint32_t lfanew = 0;
  std::memcpy(&mz, disk.data(), 2);
  std::memcpy(&lfanew, disk.data() + 0x3c, 4);
  Check(mz == 0x5a4du && lfanew <= disk.size() && disk.size() - lfanew >= 264u, "DOS/NT headers in bounds");
  std::uint32_t pe_sig = 0;
  std::uint16_t nsec = 0, optsz = 0;
  std::memcpy(&pe_sig, disk.data() + lfanew, 4);
  std::memcpy(&nsec, disk.data() + lfanew + 6, 2);
  std::memcpy(&optsz, disk.data() + lfanew + 20, 2);
  Check(pe_sig == 0x00004550u && nsec > 0 && nsec <= 96 && optsz >= 160u && optsz <= 0x1000u,
        "NT header counts valid");
  const std::size_t sec_table_off = static_cast<std::size_t>(lfanew) + 24u + optsz;
  const std::size_t sec_table_bytes = static_cast<std::size_t>(nsec) * 40u;
  Check(sec_table_off <= disk.size() && sec_table_bytes <= disk.size() - sec_table_off,
        "section headers in bounds");

  std::uint64_t imgbase = 0;
  std::uint32_t imgsize = 0, hdrsize = 0;
  std::memcpy(&imgbase, disk.data() + lfanew + 24 + 24, 8);
  std::memcpy(&imgsize, disk.data() + lfanew + 24 + 56, 4);
  std::memcpy(&hdrsize, disk.data() + lfanew + 24 + 60, 4);
  Check(imgsize >= 0x1000u && imgsize <= 512u * 1024u * 1024u && hdrsize <= disk.size() && hdrsize <= imgsize,
        "image size and header size valid");

  ImageBuf mapped{static_cast<std::uintptr_t>(imgbase), std::vector<unsigned char>(imgsize, 0), 0, 0};
  std::memcpy(mapped.mem.data(), disk.data(), hdrsize);
  for (std::uint16_t i = 0; i < nsec; ++i) {
    const std::size_t o = sec_table_off + static_cast<std::size_t>(i) * 40u;
    std::uint32_t vaddr = 0, rsize = 0, roff = 0;
    std::memcpy(&vaddr, disk.data() + o + 12, 4);
    std::memcpy(&rsize, disk.data() + o + 16, 4);
    std::memcpy(&roff, disk.data() + o + 20, 4);
    if (rsize) {
      Check(roff <= disk.size() && rsize <= disk.size() - roff &&
            vaddr <= mapped.mem.size() && rsize <= mapped.mem.size() - vaddr,
            "section copy in bounds");
      std::memcpy(mapped.mem.data() + vaddr, disk.data() + roff, rsize);
    }
  }

  edtrace::GameTargets t{};
  const auto t0 = std::chrono::steady_clock::now();
  const bool ok = edtrace::ResolveGameTargets(mapped.base, &ReadImageBuf, &mapped, t);
  const auto t1 = std::chrono::steady_clock::now();
  const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
  Check(ok && t.target_mask == 0xfu, "real exe resolves all 4 target groups");
  Check(t.motor_import_slot_rva == 0x4e64c60, "real exe motor_import_slot_rva");
  Check(t.motor_returns.engine_return_count == 1 && t.motor_returns.engine_returns[0] == 0x5cac35,
        "real exe engine_return_rva");
  Check(t.sink.motor_wwise_slot_rva == 0x611d9d0, "real exe motor_wwise_slot_rva");
  Check(t.sink.motor_sender_rva == 0x4db2990, "real exe motor_sender_rva");
  Check(t.motor_returns.wwise_return == 0x4db2a32 && t.motor_returns.wwise_retry_return == 0x4db2ab5,
        "real exe wwise return RVAs");
  Check(t.sink.vtable_rva == 0x5b413f0 && t.sink.common_init_rva == 0x4db3370 &&
        t.sink.init_return_rva == 0x4db2971 && t.sink.term_rva == 0x4db2a60 &&
        t.sink.consume_rva == 0x4db31f0 && t.sink.frame_end_rva == 0x4db33d0 &&
        t.sink.frame_update_rva == 0x4db2b80, "real exe sink RVAs");
  Check(t.wwise_index_global_rva == 0x6115698 && t.wwise_bus_vtable_rva == 0x58a4320,
        "real exe wwise index + bus vtable");
  Check(t.wwise_events.post_event == 0x4ad0f40 && t.wwise_events.queue_post_event == 0x4ad1010 &&
        t.wwise_events.execute_action_on_event == 0x4ace8b0 &&
        t.wwise_events.set_rtpc == 0x4ad6360 && t.wwise_events.set_switch == 0x4ad69d0 &&
        t.wwise_events.register_obj == 0x4ad3800 && t.wwise_events.unregister_obj == 0x4ad7c70 &&
        t.wwise_events.set_position_internal == 0x4ad61c0 &&
        t.wwise_events.set_multiple_positions == 0x4ad5d50 &&
        t.wwise_events.set_state == 0x4ad6850 &&
        t.wwise_events.get_id_from_string == 0x4acf520, "real exe all 11 wwise event RVAs");
  Check(t.motion_source_init_rva == 0x4db1070 && t.motion_source_execute_rva == 0x4db0d10 &&
        t.source_identity.primary == 0x58a6668 && t.source_identity.context == 0x58a6770 &&
        t.source_identity.companion == 0x58a6810 && t.source_identity.source == 0x5b41310 &&
        t.source_identity.pbi_context == 0x58a28b8 && t.source_identity.sound == 0x58a2cc0 &&
        t.state_mgr_apply_rva == 0x4aeaf10, "real exe motion source + source identity + state mgr");
  Check(edtrace::VerifyStateMgrApply(mapped.base + t.state_mgr_apply_rva, &ReadImageBuf, &mapped),
        "real exe VerifyStateMgrApply");
  std::printf("PASS real exe verification (%.2f ms, mask=0x%x)\n", ms, t.target_mask);

  std::uint32_t reloc_rva = 0, reloc_sz = 0;
  std::memcpy(&reloc_rva, disk.data() + lfanew + 24 + 152, 4);
  std::memcpy(&reloc_sz, disk.data() + lfanew + 24 + 156, 4);
  if (reloc_rva && reloc_sz && reloc_rva <= mapped.mem.size() &&
      reloc_sz <= mapped.mem.size() - reloc_rva) {
    constexpr std::uintptr_t kAslrBase = 0x00007ff640000000ULL;
    const std::int64_t delta = static_cast<std::int64_t>(kAslrBase) - static_cast<std::int64_t>(imgbase);
    std::size_t off = reloc_rva;
    const std::size_t end = reloc_rva + reloc_sz;
    while (off <= end && end - off >= 8u) {
      std::uint32_t page = 0, block_sz = 0;
      std::memcpy(&page, mapped.mem.data() + off, 4);
      std::memcpy(&block_sz, mapped.mem.data() + off + 4, 4);
      if (block_sz < 8u || block_sz > end - off) break;
      for (std::size_t e = off + 8u; e <= off + block_sz - 2u; e += 2u) {
        std::uint16_t rec = 0;
        std::memcpy(&rec, mapped.mem.data() + e, 2);
        if ((rec >> 12) == 10u) {
          const std::size_t fix = static_cast<std::size_t>(page) + (rec & 0x0fffu);
          if (fix <= mapped.mem.size() && mapped.mem.size() - fix >= 8u) {
            std::uint64_t val = 0;
            std::memcpy(&val, mapped.mem.data() + fix, 8);
            val = static_cast<std::uint64_t>(static_cast<std::int64_t>(val) + delta);
            std::memcpy(mapped.mem.data() + fix, &val, 8);
          }
        }
      }
      off += block_sz;
    }
    mapped.base = kAslrBase;
    edtrace::GameTargets aslr{};
    Check(edtrace::ResolveGameTargets(mapped.base, &ReadImageBuf, &mapped, aslr) &&
          aslr.target_mask == 0xfu && aslr.sink.vtable_rva == 0x5b413f0 &&
          aslr.wwise_bus_vtable_rva == 0x58a4320 && aslr.source_identity.source == 0x5b41310 &&
          aslr.sink.motor_sender_rva == 0x4db2990 && aslr.wwise_events.queue_post_event == 0x4ad1010,
          "real exe relocated under ASLR resolves identically");
    std::puts("PASS real exe ASLR-relocated verification");
  }
}

}  // namespace

int main(int argc, char** argv) {
  TestFullShiftedResolution();
  TestResilienceVariants();
  TestFailClosedAndGracefulDegradation();
  if (argc >= 3 && std::strcmp(argv[1], "--real-exe") == 0) {
    TestRealExeIfRequested(argv[2]);
  }
  std::puts("PASS runtime target resolution (shifted PE64, OFT=0, coverage, fail-closed, graceful degradation)");
  return 0;
}
