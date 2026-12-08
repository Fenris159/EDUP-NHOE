#pragma once

#include "edtrace/event_bridge.hpp"
#include <windows.h>

namespace edtrace {

DWORD EventBridgeStart() noexcept;
DWORD EventBridgeStartAtPath(const wchar_t* file_path) noexcept;
void EventBridgePublish(const TelemetryEvent& event) noexcept;
void EventBridgeHeartbeat() noexcept;
void EventBridgeSetError(DWORD error) noexcept;
void EventBridgeStop() noexcept;
EventBridgeStats EventBridgeGetStats() noexcept;

}  // namespace edtrace
