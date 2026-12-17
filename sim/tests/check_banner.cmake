# check_banner.cmake — the firmware's banner says what `sys info` answers: "TelaOS v<OS_VERSION>".
#
#   cmake -DSIMULATOR=<telaos_sim> -DTELAOS_DIR=<checkout> -DOUT_DIR=<dir> -P check_banner.cmake
#
# The version lives in one place, Console::OS_VERSION (src/console/console.h): the banner at start
# (src/main.cpp) and the "os" of `sys info` both read it. Found by the number: the banner said
# "Evolution OS v1.0" while `sys info` answered "0.4.0".

execute_process(
  COMMAND "${SIMULATOR}" --headless --run "wait 1" --out "${OUT_DIR}"
  RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors
)
set(report "${output}${errors}")
if(NOT "${status}" STREQUAL "0")
  message(FATAL_ERROR "The simulator did not start (exit ${status}):\n${report}")
endif()

if("${report}" MATCHES "Evolution OS")
  message(FATAL_ERROR "The firmware still calls itself Evolution OS:\n${report}")
endif()

file(READ "${TELAOS_DIR}/src/console/console.h" header)
string(REGEX MATCH "OS_VERSION = \"[^\"]+\"" declared "${header}")
if(NOT declared)
  message(FATAL_ERROR "No OS_VERSION in ${TELAOS_DIR}/src/console/console.h")
endif()
string(REGEX REPLACE "^OS_VERSION = \"|\"$" "" version "${declared}")
string(REPLACE "." "\\." dots "${version}")
if(NOT "${report}" MATCHES "\n  TelaOS v${dots}\r?\n")
  message(FATAL_ERROR
    "Expected the banner \"  TelaOS v${version}\" at start, the version `sys info` gives as \"os\"; got:\n${report}")
endif()
