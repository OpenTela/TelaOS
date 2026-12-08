execute_process(
  COMMAND "${SIMULATOR}" --headless --stack 1024 --run "wait 100" --out "${OUT_DIR}"
  RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors
)
if(NOT "${status}" STREQUAL "3" OR NOT "${output}${errors}" MATCHES "STACK OVERFLOW")
  message(FATAL_ERROR "Expected stack overflow with exit code 3, got ${status}\n${output}${errors}")
endif()

execute_process(COMMAND "${PROBE}"
  RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors
)
set(report "${output}${errors}")
if(NOT "${status}" STREQUAL "3" OR NOT "${report}" MATCHES "STACK OVERFLOW"
    OR NOT "${report}" MATCHES "scenario: stack_probe:1 descend"
    OR NOT "${report}" MATCHES "\n\\[sim\\] +[0-9]+ +[^\n]*descend"
    OR "${report}" MATCHES "firmware continued")
  message(FATAL_ERROR "Expected an immediate overflow with a named frame, got ${status}\n${report}")
endif()
