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
<script type="text/lua">error('not Lua')</script></HEAD>
<BODY><H1 ID=title>HTML &amp; CSS</H1>
<p id=external>External</p><p id=inline>Inline</p><p id=safe>{literal}</p>
<img id="icon" src="images/Icon.png#test" alt="missing">
<input id=field value="Hello"></BODY></HTML>
]=])
check_document(board "${dir}/Проба.HTML"
  "expect @title \"HTML & CSS\"; expect @external :hidden; expect @inline :hidden; expect @safe :visible; expect @safe \"{literal}\"; expect @icon :w 64; expect @field \"Hello\"")

file(WRITE "${dir}/fragment.HtM" "<title>Hidden</title><p id='text'>Привет</p>")
check_document(desktop "${dir}/fragment.HtM" "expect @text \"Привет\"" --desktop-scale 150 ${memory_options})

set(counter "${CMAKE_CURRENT_LIST_DIR}/counter.html")
if(NOT JAVASCRIPT)
  check_document(static "${counter}" "expect @status \"JavaScript отключён\"; tap @plus; expect @count 0")
  return()
endif()
check_document(counter "${counter}" [=[
expect @status "JavaScript работает"
tap @plus; tap @plus; expect @count 2; tap @reset; expect @count 0
> app launch dom_tags
wait 800; scroll @btn; tap @btn; wait 200
expect @btn Tapped; expect @readTap "read: BUTTON tap"]=]
  --extra-data "${CMAKE_CURRENT_LIST_DIR}/fixtures")
file(WRITE "${dir}/local.js" "order += 'B';")
file(WRITE "${root}/outside.js" "order += 'outside';")
file(WRITE "${dir}/events.htm" [=[
<!doctype html>
<script>let order = 'A';</script>
<SCRIPT SRC="local.js?v=3">order += 'ignored';</SCRIPT>
<script src="../outside.js"></script>
<script type="application/json">order += 'json';</script>
<script language="lua">order += 'lua';</script>
<script type="module">order += 'module';</script>
<template><script>order += 'template';</script></template>
<noscript><script>order += 'noscript';</script></noscript>
<p id="result">initial</p>
<button id="test">Click</button>
<script type="text/javascript">
  const result = document.getElementById('result');
  document.addEventListener('DOMContentLoaded', () => {
    result.textContent = order + 'C';
    const button = document.querySelectorAll('button')[0];
    button.addEventListener('click', event => {
      if (event.currentTarget !== button) throw Error('unstable element');
      result.classList.add('done');
      result.style.color = 'red';
      result.setAttribute('data-ok', 'yes');
      if (result.getAttribute('data-ok') === 'yes' && result.classList.contains('done'))
        result.textContent += 'D';
    }, {once: true});
  });
</script>
]=])
check_document(events "${dir}/events.htm" "expect @result ABC; tap @test; tap @test; expect @result ABCD")

file(WRITE "${dir}/inline.html" [=[
<input id="field" value="hello" oninput="this.value = 'recursive'">
<button id="submit" onclick="const field = document.getElementById('field'); field.value += '!'; this.textContent = field.value">Click</button>
]=])
check_document(inline "${dir}/inline.html" "tap @submit; expect @submit hello!")

file(WRITE "${dir}/interrupt.html" [=[
<p id="result">initial</p>
<script>throw Error('test');</script>
<script>while (true) {}</script>
<script>document.getElementById('result').textContent = 'recovered';</script>
]=])
check_document(interrupt "${dir}/interrupt.html" "expect @result recovered")
