set(build_identity unknown)
find_package(Git QUIET)
if(Git_FOUND)
  execute_process(
    COMMAND "${GIT_EXECUTABLE}" -C "${SOURCE_DIR}" describe
      --tags --match "v[0-9]*" --always --dirty --abbrev=12
    RESULT_VARIABLE result OUTPUT_VARIABLE description
    OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  # The value is embedded in both a C++ string literal and a JSON string.
  if(result STREQUAL "0" AND description MATCHES "^[A-Za-z0-9._+/-]+$")
    set(build_identity "${description}")
  endif()
endif()

file(CONFIGURE OUTPUT "${HEADER_FILE}" CONTENT [=[
#pragma once
#define EDUP_BUILD_IDENTITY "@build_identity@"
]=] @ONLY)
