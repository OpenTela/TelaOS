# check_usage.cmake — an unknown key: the usage line, exit code 2, and nothing from LVGL.
#
#   cmake -DSIMULATOR=<telaos_sim> -P check_usage.cmake
#
# The firmware never ran there, but C++ still destroys its static objects at exit, and one of them
# asked LVGL for a screen: LVGL warned of a display it never had (src/ui/dynamic_app.cpp).

execute_process(
  COMMAND "${SIMULATOR}" --no-such-key
  RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors
)
set(report "${output}${errors}")
if(NOT "${status}" STREQUAL "2" OR NOT "${report}" MATCHES "TelaOS simulator: --headless"
    OR "${report}" MATCHES "lv_[a-z_]+")
  message(FATAL_ERROR
    "Expected the usage line and exit code 2, with LVGL silent; got exit ${status}:\n${report}")
endif()
