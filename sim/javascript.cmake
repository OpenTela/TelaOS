# Only the embedded engine. No command-line interpreter, libc bindings or module loader.
include(FetchContent)
if(POLICY CMP0135)
  cmake_policy(SET CMP0135 NEW)
endif()
FetchContent_Declare(quickjs
  URL https://codeload.github.com/quickjs-ng/quickjs/tar.gz/refs/tags/v0.18.0
  URL_HASH SHA256=28bcd89aa3683fd2a946537e5ce3f11cc46b5cbf3383c7561aaef3df5ff9f1dd
  SOURCE_SUBDIR telaos-no-subproject)
if(CMAKE_VERSION VERSION_LESS 3.18)
  FetchContent_Populate(quickjs)
else()
  FetchContent_MakeAvailable(quickjs)
endif()
add_library(tela_quickjs STATIC
  "${quickjs_SOURCE_DIR}/dtoa.c" "${quickjs_SOURCE_DIR}/libregexp.c"
  "${quickjs_SOURCE_DIR}/libunicode.c" "${quickjs_SOURCE_DIR}/quickjs.c")
target_include_directories(tela_quickjs SYSTEM PUBLIC "${quickjs_SOURCE_DIR}")
target_compile_definitions(tela_quickjs PRIVATE _GNU_SOURCE)
if(WIN32)
  target_compile_definitions(tela_quickjs PRIVATE WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0601)
endif()
find_package(Threads REQUIRED)
target_link_libraries(tela_quickjs PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
target_link_libraries(telaos_sim PRIVATE tela_quickjs)
target_compile_definitions(telaos_sim PRIVATE TELA_HTML_JS=1)
target_sources(telaos_sim PRIVATE sim_js_host.cpp)
configure_file("${quickjs_SOURCE_DIR}/LICENSE" "${CMAKE_CURRENT_BINARY_DIR}/QuickJS-LICENSE.txt" COPYONLY)
