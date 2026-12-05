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
set(CONTENT "{\n  \"source_commit\": \"${GIT_HEAD}\",\n  \"source_dirty\": ${GIT_DIRTY}\n}\n")
if(EXISTS "${OUTPUT_FILE}")
  file(READ "${OUTPUT_FILE}" EXISTING)
  if("${EXISTING}" STREQUAL "${CONTENT}")
    return()
  endif()
endif()
file(WRITE "${OUTPUT_FILE}" "${CONTENT}")
