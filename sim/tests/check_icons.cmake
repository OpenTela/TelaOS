cmake_minimum_required(VERSION 3.16)

string(RANDOM LENGTH 12 ALPHABET "0123456789abcdef" run_id)
set(root "${TEST_ROOT}/${run_id}")

function(check_launcher output source)
  execute_process(
    COMMAND "${SIMULATOR}" --headless --screen board
      --run "wait 700; shot launcher; tree launcher" --out "${root}/${output}" ${ARGN}
    RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE err TIMEOUT 20
  )
  if(NOT status STREQUAL "0")
    message(FATAL_ERROR "${output} (${status})\n${log}\n${err}")
  endif()
  if(NOT log MATCHES "calculator +\"Calculator\" icon.png [[]${source}[]]"
     OR NOT log MATCHES "anki +\"Anki\" puzzle-game.png [[]${source}[]]")
    message(FATAL_ERROR "Expected [${source}] for both app and system icons\n${log}\n${err}")
  endif()
  file(READ "${root}/${output}/launcher.json" tree)
  if(NOT tree MATCHES "\"type\": \"image\"[^\n]*\n[^\n]*\"value\": \"Calculator\"")
    message(FATAL_ERROR "The Calculator tile needs an image in ${output}")
  endif()
  file(SHA256 "${root}/${output}/launcher.png" digest)
  set("${output}_digest" "${digest}" PARENT_SCOPE)
endfunction()

if(EMBEDDED_ICONS)
  check_launcher(default embed)
else()
  check_launcher(default fs)
endif()
check_launcher(png fs --no-embedded-icons)
check_launcher(desktop fs --desktop-scale 100)

if(EMBEDDED_ICONS AND default_digest STREQUAL png_digest)
  message(FATAL_ERROR "The PNG override should change the launcher pixels")
elseif(NOT EMBEDDED_ICONS AND NOT default_digest STREQUAL png_digest)
  message(FATAL_ERROR "Both runs of a PNG-only build should produce identical pixels")
endif()
