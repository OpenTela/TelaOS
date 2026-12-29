# TelaOS simulator: the firmware's own sources, LVGL, lv_conf.h, fonts and data/, built for PC.
# The firmware is only read, never written. See docs/SIMULATOR.md.
#
#   cmake -S sim -B build/sim && cmake --build build/sim -j
#   build/sim/telaos_sim                                                      # window, mouse = finger
#   build/sim/telaos_sim --headless --script sim/tests/tela_hello.sim --out shots
#
# TELAOS_DIR may point at another checkout: CI builds this simulator against the PR base
# and against the PR itself, to compare their screens.
cmake_minimum_required(VERSION 3.16)
project(telaos_sim C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_EXTENSIONS ON)  # gnu++2a, as in platformio.ini
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

get_filename_component(TELAOS_DEFAULT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
set(TELAOS_DIR "${TELAOS_DEFAULT}" CACHE PATH "TelaOS checkout to run (read-only)")
set(TELA_SCREEN_W 480 CACHE STRING "SCREEN_WIDTH (esp4848s040: 480)")
set(TELA_SCREEN_H 480 CACHE STRING "SCREEN_HEIGHT (esp4848s040: 480)")
# AddressSanitizer and UBSan over everything, LVGL and Lua too (sim/tools/sim_asan.py, CI's
# ASan job). The firmware's blocks go to the host's heap then, where ASan watches them:
# the watch's memory is not measured in such a build (sim_heap.cpp)
option(TELA_SIM_ASAN "Build with AddressSanitizer and UBSan" OFF)
option(TELA_SIM_NATIVE_RUNTIME "Use the host stack and allocator instead of the board's limits" ${APPLE})
option(TELA_SIM_32BPP "Support XRGB8888 in the simulator display" ON)
option(TELA_SUPPORT_JPEG "Decode JPEG in HTML and WebView" ON)
option(TELA_PROGRESSIVE_JPEG "Decode progressive JPEG in HTML and WebView" ON)
option(TELA_SIM_EMBEDDED_ICONS "Include the firmware's embedded RGB565 launcher icons" ON)
option(TELA_SUPPORT_JS "Run JavaScript in trusted local HTML documents using QuickJS-NG" OFF)
if(TELA_SIM_ASAN)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
  set(TELA_SIM_NATIVE_RUNTIME ON)
endif()
if(APPLE AND NOT TELA_SIM_NATIVE_RUNTIME)
  message(FATAL_ERROR "Board stack and heap diagnostics are not available on macOS")
endif()
if(NOT EXISTS "${TELAOS_DIR}/src/main.cpp")
  message(FATAL_ERROR "TelaOS not found at ${TELAOS_DIR}")
endif()

# Same defines as platformio.ini [common] for the firmware
set(TELA_DEFINES
  LV_CONF_INCLUDE_SIMPLE=1 LUA_32BITS=1 BOARD_HAS_PSRAM
  SCREEN_WIDTH=${TELA_SCREEN_W} SCREEN_HEIGHT=${TELA_SCREEN_H}
  TELAOS_SIM=1)

# --- LVGL exactly as vendored (lib/lvgl), configured by include/lv_conf.h.
# Drive "C:" (stdio under /littlefs on the watch) comes from sim_tela_fs.cpp instead of
# lv_fs_stdio.c: it reads the simulated LittleFS.
file(GLOB_RECURSE LVGL_SRC CONFIGURE_DEPENDS "${TELAOS_DIR}/lib/lvgl/src/*.c")
list(FILTER LVGL_SRC EXCLUDE REGEX "/libs/fsdrv/lv_fs_stdio\\.c$")
# The simulator can change the coverage of glyph pixels at draw time, after text layout.
set_source_files_properties("${TELAOS_DIR}/lib/lvgl/src/draw/lv_draw_label.c" PROPERTIES
  COMPILE_DEFINITIONS "lv_font_get_glyph_bitmap=sim_font_get_glyph_bitmap")
# Compile TinyTTF once, inside the simulator's missing-glyph adapter.
list(REMOVE_ITEM LVGL_SRC "${TELAOS_DIR}/lib/lvgl/src/libs/tiny_ttf/lv_tiny_ttf.c")
add_library(tela_lvgl STATIC ${LVGL_SRC} sim_tiny_ttf.c)
target_include_directories(tela_lvgl PUBLIC "${TELAOS_DIR}/include" "${TELAOS_DIR}/lib/lvgl")
target_compile_definitions(tela_lvgl PUBLIC ${TELA_DEFINES})
target_compile_options(tela_lvgl PRIVATE -w)

# --- Lua as vendored (lib/lua), 32-bit numbers like on the watch
file(GLOB LUA_SRC "${TELAOS_DIR}/lib/lua/src/*.c")
add_library(tela_lua STATIC ${LUA_SRC})
target_include_directories(tela_lua PUBLIC "${TELAOS_DIR}/lib/lua/src")
target_compile_definitions(tela_lua PUBLIC LUA_32BITS=1)
target_compile_options(tela_lua PRIVATE -w)

# --- Firmware sources: everything except the board layer
file(GLOB_RECURSE TELA_SRC CONFIGURE_DEPENDS "${TELAOS_DIR}/src/*.cpp" "${TELAOS_DIR}/src/*.c")
list(FILTER TELA_SRC EXCLUDE REGEX "/src/hal/boards/")
list(FILTER TELA_SRC EXCLUDE REGEX "/src/hal/device\\.cpp$")  # replaced by sim_tela_device.cpp
list(APPEND TELA_SRC "${TELAOS_DIR}/lib/blowfish/bf_blowfish.c" "${TELAOS_DIR}/lib/md4c/md4c.c")
# SD card: the firmware's own host (no-op) code path
set_source_files_properties("${TELAOS_DIR}/src/hal/sdcard.cpp" "${TELAOS_DIR}/src/hal/lv_fs_sd.cpp"
  PROPERTIES COMPILE_DEFINITIONS LVGL_MOCK_ENABLED=1)
# Firmware code builds with its own warnings off (they belong to the firmware build);
# C++ gets <cstring> pre-included like TelaCI
set(TELA_CPP ${TELA_SRC})
list(FILTER TELA_CPP INCLUDE REGEX "\\.cpp$")
set(TELA_C ${TELA_SRC})
list(FILTER TELA_C INCLUDE REGEX "\\.c$")
set_source_files_properties(${TELA_CPP} PROPERTIES COMPILE_OPTIONS "-w;-include;cstring")
set_source_files_properties(${TELA_C} PROPERTIES COMPILE_OPTIONS "-w")

find_package(SDL2 REQUIRED)
find_package(PNG REQUIRED)
find_path(MBEDTLS_INCLUDE_DIR mbedtls/gcm.h)
find_library(MBEDCRYPTO_LIBRARY mbedcrypto)
if(NOT MBEDTLS_INCLUDE_DIR OR NOT MBEDCRYPTO_LIBRARY)
  message(FATAL_ERROR "Mbed TLS headers and libmbedcrypto are required")
endif()

add_library(tela_sim_stack STATIC sim_stack.cpp)
# uxTaskGetStackHighWaterMark is defined in sim_stack.cpp, from the firmware's stack: its freertos/task.h
# is the shim, before TelaCI's stub of the same name, as with telaos_sim below
target_include_directories(tela_sim_stack PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/shim"
  "${TELAOS_DIR}/ci/stubs")
target_compile_options(tela_sim_stack PRIVATE -Werror=misleading-indentation)
if(TELA_SIM_NATIVE_RUNTIME)
  target_compile_definitions(tela_sim_stack PRIVATE SIM_NATIVE_RUNTIME=1)
else()
  find_package(Boost CONFIG REQUIRED COMPONENTS context)
  target_link_libraries(tela_sim_stack PUBLIC Boost::context)
  if(WIN32)
    target_sources(tela_sim_stack PRIVATE sim_stack_win.cpp)
    target_link_libraries(tela_sim_stack PRIVATE dbghelp)
  endif()
endif()

set(SIM_SRC
  sim_tela_main.cpp sim_tela_device.cpp sim_tela_shim.cpp sim_tela_fs.cpp sim_audio.cpp
  sim_panel.cpp sim_window.cpp sim_keyboard.cpp sim_scroll.cpp sim_sdl_menu.cpp sim_sdl_text.cpp sim_fs_viewer.cpp
  sim_robot.cpp sim_bounds.cpp sim_png.cpp sim_host_path.cpp
  sim_heap.cpp sim_timers.cpp sim_storage.cpp sim_font.cpp sim_preview.cpp sim_desktop.cpp)
# The simulator's own code: the body of `if` goes on its own line, braces optional (CONTRIBUTING
# «Код»), so a line indented as if `if` guarded it stops the build. TelaCI does the same for src/
set_source_files_properties(${SIM_SRC} PROPERTIES COMPILE_OPTIONS "-Werror=misleading-indentation")

add_executable(telaos_sim ${TELA_SRC} ${SIM_SRC} third_party/tlsf/tlsf.c)
if(EXISTS "${TELAOS_DIR}/src/core/http.h")
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  set(CURL_NO_CURL_CMAKE TRUE)
  find_package(CURL REQUIRED)
  target_sources(telaos_sim PRIVATE sim_http.cpp)
  target_link_libraries(telaos_sim PRIVATE CURL::libcurl)
  if(WIN32)
    target_link_libraries(telaos_sim PRIVATE ws2_32)
    if(MINGW AND NOT CMAKE_CROSSCOMPILING)
      # Use the same recursive import walk as the ZIP, including SDL's dynamic SDL3 load.
      get_filename_component(compiler_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
      get_filename_component(crypto_lib "${MBEDCRYPTO_LIBRARY}" DIRECTORY)
      get_filename_component(png_lib "${PNG_LIBRARY_RELEASE}" DIRECTORY)
      add_custom_command(TARGET telaos_sim POST_BUILD
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/package_windows.py"
          --exe "$<TARGET_FILE:telaos_sim>" --stage-runtime --objdump "${CMAKE_OBJDUMP}"
          --runtime-bin "${CURL_INCLUDE_DIR}/../bin" --runtime-bin "${SDL2_DIR}/../../../bin"
          --runtime-bin "${crypto_lib}/../bin" --runtime-bin "${png_lib}/../bin"
          --runtime-bin "${compiler_bin}"
        VERBATIM)
    endif()
  endif()
endif()
if(TELA_SUPPORT_JS AND EXISTS "${TELAOS_DIR}/src/engines/js/js_engine.h")
  include(javascript.cmake)
endif()

# Use the firmware checkout's flash layout in the statistics window.
set(TELA_PARTITION_FILE "${TELAOS_DIR}/partitions.csv")
set(TELA_PARTITION_ROWS "")
set(TELA_PARTITION_COUNT 0)
if(EXISTS "${TELA_PARTITION_FILE}")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${TELA_PARTITION_FILE}")
  file(STRINGS "${TELA_PARTITION_FILE}" TELA_PARTITIONS REGEX "^[ \t]*[^# \t]")
  foreach(partition IN LISTS TELA_PARTITIONS)
    if(partition MATCHES "^[ \t]*([A-Za-z0-9_-]+)[ \t]*,[^,]+,[ \t]*([A-Za-z0-9_-]+)[ \t]*,[^,]*,[ \t]*(0[xX][0-9a-fA-F]+|[0-9]+)[ \t]*(,|$)")
      string(APPEND TELA_PARTITION_ROWS "    {\"${CMAKE_MATCH_1}\", \"${CMAKE_MATCH_2}\", ${CMAKE_MATCH_3}},\n")
      math(EXPR TELA_PARTITION_COUNT "${TELA_PARTITION_COUNT} + 1")
    endif()
  endforeach()
endif()
configure_file(sim_flash_layout.h.in "${CMAKE_CURRENT_BINARY_DIR}/generated/sim_flash_layout.h" @ONLY)
set_property(SOURCE sim_fs_viewer.cpp APPEND PROPERTY INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}/generated")
if(NOT TELA_PROGRESSIVE_JPEG)
  set_property(SOURCE "${TELAOS_DIR}/src/ui/ui_jpeg.cpp" APPEND PROPERTY COMPILE_DEFINITIONS TELA_PROGRESSIVE_JPEG=0)
endif()
if(NOT TELA_SUPPORT_JPEG)
  set_property(SOURCE "${TELAOS_DIR}/src/ui/ui_jpeg.cpp" "${TELAOS_DIR}/src/ui/ui_jpeg_codec.c"
    APPEND PROPERTY COMPILE_DEFINITIONS TELA_SUPPORT_JPEG=0)
endif()
if(NOT TELA_SIM_EMBEDDED_ICONS)
  target_compile_definitions(telaos_sim PRIVATE NO_BUILTIN_ICONS=1)
endif()
file(STRINGS "${TELAOS_DIR}/src/hal/display_hal.h" runtime_color REGEX "^#define TELA_DISPLAY_CONFIGURE_COLOR ")
if(TELA_SIM_32BPP AND runtime_color)
  target_compile_definitions(telaos_sim PRIVATE TELA_SUPPORT_32BPP=1)
endif()
set_target_properties(telaos_sim PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}$<0:>")
set(resource_dir "${CMAKE_CURRENT_BINARY_DIR}")
if(APPLE)
  enable_language(OBJCXX)
  target_sources(telaos_sim PRIVATE sim_mac_dialog.mm)
  find_library(APPKIT_FRAMEWORK AppKit REQUIRED)
  target_link_libraries(telaos_sim PRIVATE "${APPKIT_FRAMEWORK}")
  set_target_properties(telaos_sim PROPERTIES
    OBJCXX_STANDARD 20 MACOSX_BUNDLE TRUE OUTPUT_NAME TelaOS
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/TelaOS-Info.plist.in"
    MACOSX_BUNDLE_BUNDLE_NAME TelaOS MACOSX_BUNDLE_GUI_IDENTIFIER org.opentela.simulator)
  set(resource_dir "${resource_dir}/TelaOS.app/Contents/Resources")
endif()
add_custom_target(tela_sim_data
  COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DATA=${TELAOS_DIR}/data"
    "-DBUILD_DIR=${resource_dir}" -P "${CMAKE_CURRENT_SOURCE_DIR}/stage_resources.cmake"
  VERBATIM)
add_dependencies(telaos_sim tela_sim_data)
foreach(face Regular Bold Italic BoldItalic)
  configure_file("${CMAKE_CURRENT_SOURCE_DIR}/../fonts/ubuntu/Ubuntu-${face}.ttf"
    "${resource_dir}/fonts/Ubuntu-${face}.ttf" COPYONLY)
  foreach(family Serif Sans Mono)
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/../fonts/liberation/Liberation${family}-${face}.ttf"
      "${resource_dir}/fonts/Liberation${family}-${face}.ttf" COPYONLY)
  endforeach()
endforeach()
foreach(face Regular Bold)
  configure_file("${CMAKE_CURRENT_SOURCE_DIR}/../fonts/dejavu/DejaVuSans-${face}.ttf"
    "${resource_dir}/fonts/DejaVuSans-${face}.ttf" COPYONLY)
endforeach()
# Order matters: sim shims first, real LVGL before TelaCI stubs (which carry a mock lvgl.h)
target_include_directories(telaos_sim PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/shim"
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/tlsf"
  "${TELAOS_DIR}/src"
  "${TELAOS_DIR}/include"
  "${TELAOS_DIR}/lib/lvgl"
  "${TELAOS_DIR}/lib/lua/src"
  "${TELAOS_DIR}/lib/blowfish"
  "${TELAOS_DIR}/lib/md4c"
  "${MBEDTLS_INCLUDE_DIR}"
  "${TELAOS_DIR}/ci/stubs")
target_compile_definitions(telaos_sim PRIVATE PROGMEM= SDL_MAIN_HANDLED)
execute_process(COMMAND git -C "${TELAOS_DIR}" rev-parse --short HEAD
  RESULT_VARIABLE revision_status OUTPUT_VARIABLE tela_revision ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)
if(NOT revision_status STREQUAL "0")
  set(tela_revision local)
else()
  execute_process(COMMAND git -C "${TELAOS_DIR}" diff --quiet HEAD
    RESULT_VARIABLE revision_dirty ERROR_QUIET)
  if(revision_dirty STREQUAL "1")
    string(APPEND tela_revision "-local")
  endif()
endif()
set_property(SOURCE sim_desktop.cpp APPEND PROPERTY COMPILE_DEFINITIONS "TELA_BUILD_REVISION=\"${tela_revision}\"")
# shim/freertos/timers.h comes before TelaCI's stub of the same name. A compiler cache that took the
# objects built against the stub would not see the new header: the flag changes every command line
target_compile_definitions(telaos_sim PRIVATE SIM_FREERTOS_TIMERS=1)
target_link_libraries(telaos_sim PRIVATE tela_lvgl tela_lua tela_sim_stack SDL2::SDL2 PNG::PNG "${MBEDCRYPTO_LIBRARY}" m)
if(TELA_SIM_NATIVE_RUNTIME)
  target_compile_definitions(telaos_sim PRIVATE SIM_NATIVE_RUNTIME=1)
else()
  target_link_options(telaos_sim PRIVATE -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free)
  target_compile_options(telaos_sim PRIVATE -fno-builtin-malloc -fno-builtin-calloc -fno-builtin-realloc -fno-builtin-free)
endif()

if(WIN32)
  enable_language(RC)
  target_sources(telaos_sim PRIVATE sim_windows.rc sim_win_menu.cpp)
  set_property(SOURCE sim_windows.rc PROPERTY OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/sim_windows.manifest")
  target_link_libraries(telaos_sim PRIVATE shell32 ole32 uuid comctl32 comdlg32)
  set(TELA_TIME_SYMBOL _time64)
else()
  set(TELA_TIME_SYMBOL time)
endif()
if(APPLE)
  # Mach-O has no --wrap. Redirect the firmware and Lua sources that read the clock.
  foreach(source src/console/console.cpp src/ui/ui_launcher.cpp src/core/system_clock.cpp
      lib/lua/src/lmathlib.c lib/lua/src/loslib.c lib/lua/src/lstate.c lib/lua/src/ltablib.c)
    set_property(SOURCE "${TELAOS_DIR}/${source}" APPEND PROPERTY COMPILE_OPTIONS
      -include "${CMAKE_CURRENT_SOURCE_DIR}/shim/sim_clock_redirect.h")
  endforeach()
  target_compile_definitions(telaos_sim PRIVATE TELA_TIME_WRAPPER=tela_sim_time)
  target_link_options(telaos_sim PRIVATE -Wl,-headerpad_max_install_names)
else()
  target_compile_definitions(telaos_sim PRIVATE TELA_TIME_WRAPPER=__wrap_${TELA_TIME_SYMBOL})
  target_link_options(telaos_sim PRIVATE -Wl,--wrap=${TELA_TIME_SYMBOL})
  # Lazy linking would save the CPU register state on the bounded firmware stack.
  target_link_options(telaos_sim PRIVATE -static-libstdc++ -static-libgcc)
  if(NOT WIN32)
    target_link_options(telaos_sim PRIVATE -Wl,-z,now)
  endif()
endif()

include(CTest)
if(BUILD_TESTING)
  if(EXISTS "${TELAOS_DIR}/src/audio/pcm_recorder.h")
    add_test(NAME simulator_audio COMMAND "${Python3_EXECUTABLE}" -B
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_audio.py" "$<TARGET_FILE:telaos_sim>" "${TELAOS_DIR}")
    set_tests_properties(simulator_audio PROPERTIES TIMEOUT 90)
  endif()
  # What the simulator says before any robot: an unknown key, and the firmware's banner
  foreach(check IN ITEMS usage banner)
    add_test(NAME "simulator_${check}" COMMAND "${CMAKE_COMMAND}"
      "-DSIMULATOR=$<TARGET_FILE:telaos_sim>" "-DTELAOS_DIR=${TELAOS_DIR}"
      "-DOUT_DIR=${CMAKE_CURRENT_BINARY_DIR}/shots/${check}"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_${check}.cmake")
    set_tests_properties("simulator_${check}" PROPERTIES TIMEOUT 30)
  endforeach()
  file(GLOB ROBOT_SCRIPTS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.sim")
  foreach(script IN LISTS ROBOT_SCRIPTS)
    get_filename_component(name "${script}" NAME_WE)
    add_test(NAME "${name}" COMMAND telaos_sim --headless --script "${script}"
      --extra-data "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
      --out "${CMAKE_CURRENT_BINARY_DIR}/shots/${name}")
    set_tests_properties("${name}" PROPERTIES TIMEOUT 120)
  endforeach()
  add_test(NAME simulator_storage COMMAND "${CMAKE_COMMAND}"
    "-DSIMULATOR=$<TARGET_FILE:telaos_sim>" "-DTEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}/storage-tests"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_storage.cmake")
  set_tests_properties(simulator_storage PROPERTIES TIMEOUT 60)
  file(STRINGS "${TELAOS_DIR}/src/hal/display_hal.h" runtime_resolution REGEX "^#define TELA_DISPLAY_CONFIGURE_RESOLUTION ")
  if(runtime_resolution)
    add_test(NAME simulator_resolution COMMAND "${CMAKE_COMMAND}"
      "-DSIMULATOR=$<TARGET_FILE:telaos_sim>" "-DTEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}/resolution-tests"
      "-DNATIVE_RUNTIME=${TELA_SIM_NATIVE_RUNTIME}"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_resolution.cmake")
    set_tests_properties(simulator_resolution PROPERTIES TIMEOUT 60)
  endif()
  file(STRINGS "${TELAOS_DIR}/src/core/app_manager.h" preview_support REGEX "^#define TELA_APP_PREVIEW ")
  if(runtime_resolution AND preview_support)
    add_test(NAME simulator_desktop COMMAND "${CMAKE_COMMAND}"
      "-DSIMULATOR=$<TARGET_FILE:telaos_sim>" "-DTEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}/desktop-tests"
      "-DNATIVE_RUNTIME=${TELA_SIM_NATIVE_RUNTIME}"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_desktop.cmake")
    set_tests_properties(simulator_desktop PROPERTIES TIMEOUT 60)
    if(TELAOS_DIR STREQUAL TELAOS_DEFAULT)
      add_test(NAME simulator_display_memory COMMAND "${CMAKE_COMMAND}"
        "-DSIMULATOR=$<TARGET_FILE:telaos_sim>" "-DTEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}/display-memory"
        "-DNATIVE_RUNTIME=${TELA_SIM_NATIVE_RUNTIME}" "-DCOLOR32=${TELA_SIM_32BPP}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_display_memory.cmake")
      set_tests_properties(simulator_display_memory PROPERTIES TIMEOUT 60)
      add_test(NAME simulator_html_document COMMAND "${CMAKE_COMMAND}"
        "-DSIMULATOR=$<TARGET_FILE:telaos_sim>" "-DTEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}/html-tests"
        "-DJAVASCRIPT=${TELA_SUPPORT_JS}"
        "-DPYTHON=${Python3_EXECUTABLE}"
        "-DNATIVE_RUNTIME=${TELA_SIM_NATIVE_RUNTIME}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_html_document.cmake")
      set_tests_properties(simulator_html_document PROPERTIES TIMEOUT 60)
      add_test(NAME simulator_webview COMMAND "${CMAKE_COMMAND}"
        "-DSIMULATOR=$<TARGET_FILE:telaos_sim>" "-DTEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}/webview-tests"
        "-DJAVASCRIPT=${TELA_SUPPORT_JS}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_webview.cmake")
      set_tests_properties(simulator_webview PROPERTIES TIMEOUT 60)
      add_test(NAME simulator_browser COMMAND "${CMAKE_COMMAND}"
        "-DSIMULATOR=$<TARGET_FILE:telaos_sim>" "-DTEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}/browser-tests"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_browser.cmake")
      set_tests_properties(simulator_browser PROPERTIES TIMEOUT 90)
      add_test(NAME simulator_svg COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_svg.py" "$<TARGET_FILE:telaos_sim>" "${TELA_SIM_32BPP}")
      set_tests_properties(simulator_svg PROPERTIES TIMEOUT 40)
      add_test(NAME simulator_glyphs COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_glyphs.py" "$<TARGET_FILE:telaos_sim>")
      set_tests_properties(simulator_glyphs PROPERTIES TIMEOUT 90)
      add_test(NAME simulator_font_files COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_font_files.py" "$<TARGET_FILE:telaos_sim>")
      set_tests_properties(simulator_font_files PROPERTIES TIMEOUT 60)
      add_test(NAME simulator_web_bounds COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_web_bounds.py" "$<TARGET_FILE:telaos_sim>")
      set_tests_properties(simulator_web_bounds PROPERTIES TIMEOUT 55)
      foreach(group IN ITEMS web_paint web_layout web_media http_images http browser_tasks browser_input)
        add_test(NAME simulator_${group} COMMAND "${Python3_EXECUTABLE}"
          "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_http.py" "$<TARGET_FILE:telaos_sim>" "${TELA_SUPPORT_JS}"
          "${TELA_SUPPORT_JPEG}" "${TELA_PROGRESSIVE_JPEG}" "${group}")
        set_tests_properties(simulator_${group} PROPERTIES TIMEOUT 55)
      endforeach()
      add_test(NAME simulator_keyboard COMMAND "${CMAKE_COMMAND}"
        "-DSIMULATOR=$<TARGET_FILE:telaos_sim>" "-DTEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}/keyboard-tests"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_keyboard.cmake")
      set_tests_properties(simulator_keyboard PROPERTIES TIMEOUT 30)
      if(EXISTS "${TELAOS_DIR}/src/ui/ui_clipboard.h")
        add_test(NAME simulator_clipboard COMMAND "${CMAKE_COMMAND}"
          "-DSIMULATOR=$<TARGET_FILE:telaos_sim>" "-DTEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}/clipboard-tests"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_clipboard.cmake")
        set_tests_properties(simulator_clipboard PROPERTIES TIMEOUT 45)
      endif()
      if(EXISTS "${TELAOS_DIR}/src/ui/ui_settings.cpp")
        add_test(NAME simulator_settings COMMAND "${Python3_EXECUTABLE}" -B
          "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_settings.py" "$<TARGET_FILE:telaos_sim>")
        set_tests_properties(simulator_settings PROPERTIES TIMEOUT 65)
      endif()
      if(EXISTS "${TELAOS_DIR}/src/ui/ui_system_controls.h")
        add_test(NAME simulator_shade COMMAND "${CMAKE_COMMAND}"
          "-DSIMULATOR=$<TARGET_FILE:telaos_sim>" "-DTEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}/shade-tests"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_shade.cmake")
        set_tests_properties(simulator_shade PROPERTIES TIMEOUT 60)
      endif()
      add_test(NAME simulator_pointer COMMAND "${CMAKE_COMMAND}"
        "-DSIMULATOR=$<TARGET_FILE:telaos_sim>" "-DTEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}/pointer-tests"
        "-DNATIVE_RUNTIME=${TELA_SIM_NATIVE_RUNTIME}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_pointer.cmake")
      set_tests_properties(simulator_pointer PROPERTIES TIMEOUT 60)
    endif()
  endif()
  file(STRINGS "${TELAOS_DIR}/src/ui/ui_launcher.h" launcher_icon_source REGEX "^#define TELA_LAUNCHER_ICON_SOURCE ")
  if(launcher_icon_source)
    add_test(NAME simulator_icons COMMAND "${CMAKE_COMMAND}"
      "-DSIMULATOR=$<TARGET_FILE:telaos_sim>" "-DTEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}/icon-tests"
      "-DEMBEDDED_ICONS=${TELA_SIM_EMBEDDED_ICONS}"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_icons.cmake")
    set_tests_properties(simulator_icons PROPERTIES TIMEOUT 60)
  endif()
  if(NOT TELA_SIM_NATIVE_RUNTIME)
    add_executable(tela_stack_probe tests/stack_probe.cpp)
    target_include_directories(tela_stack_probe PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_options(tela_stack_probe PRIVATE -g1)
    target_link_libraries(tela_stack_probe PRIVATE tela_sim_stack)
    target_link_options(tela_stack_probe PRIVATE -static-libstdc++ -static-libgcc)
    if(NOT WIN32)
      target_link_options(tela_stack_probe PRIVATE -Wl,-z,now)
    endif()
    add_test(NAME stack_overflow COMMAND "${CMAKE_COMMAND}"
      "-DSIMULATOR=$<TARGET_FILE:telaos_sim>" "-DPROBE=$<TARGET_FILE:tela_stack_probe>"
      "-DOUT_DIR=${CMAKE_CURRENT_BINARY_DIR}/shots/overflow"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_stack.cmake")
    set_tests_properties(stack_overflow PROPERTIES TIMEOUT 30)
  endif()
endif()
