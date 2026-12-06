#pragma once

#include <windows.h>
#include <string>
#include <string_view>

namespace edtrace {
// Formats a chronologically sortable local-time session folder name:
// YYYY-MM-DD_HH-MM-SS_pid<PID> (with optional _<sequence> when sequence >= 2).
std::wstring FormatDiagnosticSessionName(DWORD pid, const SYSTEMTIME& local_time, unsigned sequence = 0);
void PruneDiagnosticSessions(const std::wstring& root, std::wstring_view current_session) noexcept;
}
