cmake_minimum_required(VERSION 3.16)

string(RANDOM LENGTH 12 ALPHABET "0123456789abcdef" run_id)
set(root "${TEST_ROOT}/${run_id}")
set(dir "${root}/Мои страницы")
file(MAKE_DIRECTORY "${dir}/images")
if(NOT NATIVE_RUNTIME)
  set(memory_options --dram-kb 1024)
endif()

function(check_document output path scenario)
  execute_process(
    COMMAND "${SIMULATOR}" --headless --ephemeral --open "${path}" --screen 480x480
      --run "wait 500; ${scenario}; shot page" --out "${root}/${output}" ${ARGN}
    RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE err TIMEOUT 15
  )
  if(NOT status STREQUAL "0")
    message(FATAL_ERROR "${output} (${status})\n${log}\n${err}")
  endif()
endfunction()

check_document(sample "${CMAKE_CURRENT_LIST_DIR}/standalone.html"
  "expect @heading \"К гранитным скалам\"; expect @heading :w 432")

configure_file("${CMAKE_CURRENT_LIST_DIR}/../../data/apps/calculator/icon.png" "${dir}/images/Icon.png" COPYONLY)
file(WRITE "${dir}/theme.css" "#external { display: none; }")
file(WRITE "${root}/outside.css" "#safe { display: none; }")
file(WRITE "${dir}/Проба.HTML" [=[
<!DOCTYPE html>
<HTML><HEAD><TITLE>Metadata</TITLE>
<LINK REL=stylesheet HREF="./theme.css?v=1">
<link rel="stylesheet" href="../outside.css">
<style>#inline { display: none; }</style>
<script>error('not Lua')</script></HEAD>
<BODY><H1 ID=title>HTML &amp; CSS</H1>
<p id=external>External</p><p id=inline>Inline</p><p id=safe>{literal}</p>
<img id="icon" src="images/Icon.png#test" alt="missing">
<input id=field value="Hello"></BODY></HTML>
]=])
check_document(board "${dir}/Проба.HTML"
  "expect @title \"HTML & CSS\"; expect @external :hidden; expect @inline :hidden; expect @safe :visible; expect @safe \"{literal}\"; expect @icon :w 64; expect @field \"Hello\"")

file(WRITE "${dir}/fragment.HtM" "<title>Hidden</title><p id='text'>Привет</p>")
check_document(desktop "${dir}/fragment.HtM" "expect @text \"Привет\"" --desktop-scale 150 ${memory_options})
