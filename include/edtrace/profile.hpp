#pragma once

#include "edtrace/runtime_targets.hpp"
#include <cstddef>
#include <cstdint>

namespace edtrace {

inline constexpr char kGameSha256[] = "ed5a8f8cd10f9a80d3bda5badd7ba1d4fcfc15996c8c7e018852cb170e264b63";
inline constexpr std::uintptr_t kEngineReturnRva = 0x5c8535;
inline constexpr std::uintptr_t kWwiseReturnRva = 0x4d05312;
inline constexpr std::uintptr_t kWwiseRetryReturnRva = 0x4d05395;

enum class Writer { UnknownBuild, UnknownCaller, Engine, WwiseShared, WwiseTerminationRetry, DiagnosticPreflight, OnFoot };

constexpr unsigned long RoutedIndex(bool enabled, Writer writer, unsigned long original) noexcept {
  return enabled && original == 1 && (writer == Writer::WwiseShared || writer == Writer::WwiseTerminationRetry) ? 0 : original;
}

constexpr Writer Classify(bool profile_matches, bool inside_main_image, std::uintptr_t return_rva,
                          const MotorReturnRvas& rvas) noexcept {
  if (!inside_main_image) return Writer::UnknownCaller;
  if (!profile_matches) return Writer::UnknownBuild;
  if (rvas.IsEngineReturn(return_rva)) return Writer::Engine;
  if (rvas.wwise_return && return_rva == rvas.wwise_return) return Writer::WwiseShared;
  if (rvas.wwise_retry_return && return_rva == rvas.wwise_retry_return) return Writer::WwiseTerminationRetry;
  return Writer::UnknownCaller;
}

constexpr Writer Classify(bool profile_matches, bool inside_main_image, std::uintptr_t return_rva) noexcept {
  return Classify(profile_matches, inside_main_image, return_rva, MotorReturnRvas{});
}

constexpr const char* WriterName(Writer writer) noexcept {
  switch (writer) {
    case Writer::Engine: return "engine";
    case Writer::WwiseShared: return "wwise_shared";
    case Writer::WwiseTerminationRetry: return "wwise_termination_retry";
    case Writer::DiagnosticPreflight: return "diagnostic_preflight";
    case Writer::OnFoot: return "onfoot";
    case Writer::UnknownBuild: return "unknown_build";
    default: return "unknown_caller";
  }
}

inline const char* Phase(Writer writer, const std::uintptr_t* ancestors, std::size_t count,
                         const MotorReturnRvas& rvas = {}) noexcept {
  if (writer == Writer::DiagnosticPreflight) return "diagnostic_pulse_or_stop";
  if (writer == Writer::WwiseTerminationRetry) return "termination_retry";
  if (writer == Writer::Engine) return "engine_update";
  if (writer != Writer::WwiseShared) return "unknown";
  for (std::size_t i = 0; i < count; ++i) {
    if (rvas.termination_initial && ancestors[i] == rvas.termination_initial) return "termination_initial";
    if (rvas.render_or_idle && ancestors[i] == rvas.render_or_idle) return "render_or_idle";
  }
  return "shared_sender";
}

}  // namespace edtrace
