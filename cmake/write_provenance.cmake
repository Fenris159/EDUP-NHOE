if(NOT DEFINED BINARY_FILE OR NOT EXISTS "${BINARY_FILE}")
  message(FATAL_ERROR "write_provenance.cmake requires an existing BINARY_FILE")
endif()
execute_process(
  COMMAND git rev-parse HEAD
  WORKING_DIRECTORY "${SOURCE_DIR}"
  OUTPUT_VARIABLE GIT_HEAD
  OUTPUT_STRIP_TRAILING_WHITESPACE
  RESULT_VARIABLE HEAD_RC
  ERROR_QUIET
)
execute_process(
  COMMAND git status --porcelain --untracked-files=no
  WORKING_DIRECTORY "${SOURCE_DIR}"
  OUTPUT_VARIABLE GIT_STATUS
  OUTPUT_STRIP_TRAILING_WHITESPACE
  RESULT_VARIABLE STATUS_RC
  ERROR_QUIET
)
if(NOT HEAD_RC EQUAL 0 OR "${GIT_HEAD}" STREQUAL "")
  set(GIT_HEAD "unknown")
endif()
if(NOT STATUS_RC EQUAL 0 OR NOT "${GIT_STATUS}" STREQUAL "")
  set(GIT_DIRTY "true")
else()
  set(GIT_DIRTY "false")
endif()
file(SHA256 "${BINARY_FILE}" BINARY_SHA256)
set(CONTENT "{\n  \"source_commit\": \"${GIT_HEAD}\",\n  \"source_dirty\": ${GIT_DIRTY},\n  \"binary_sha256\": \"${BINARY_SHA256}\"\n}\n")
if(EDUP_NEXT_DEV_ENABLED)
  string(JSON CONTENT SET "${CONTENT}" edup_next_dev true)
endif()
file(WRITE "${OUTPUT_FILE}" "${CONTENT}")
