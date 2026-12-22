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

file(WRITE "${dir}/percent.html" [=[
<body style="margin:0">
<div style="padding:5px"><div id="auto" style="min-height:100%;margin-bottom:10px">
<div style="height:25px"></div></div></div>
<div style="height:100px"><div id="fixed" style="min-height:50%">OK</div></div>
</body>
]=])
check_document(percent "${dir}/percent.html" "expect @auto :h 25; expect @fixed :h 50")

file(WRITE "${dir}/leading.html" [=[
<html style="padding:0 10%;padding-left:5%"><body style="margin:0;font:16px/1.5 sans-serif">
<div></div><p id="first">First</p>
<p id="later" style="line-height:20px;font:16px / 2 sans-serif">Second</p>
<p id="last" style="font:16px/2 sans-serif;line-height:25px">Third</p></body></html>
]=])
check_document(leading "${dir}/leading.html"
  "expect @first :w 408; expect @first :y 0; expect @first :h 24; expect @later :h 32; expect @last :h 25")
file(WRITE "${dir}/standard.html" "<!DOCTYPE html><body style='margin:0;padding:1px'><p id='p'>Standard</p></body>")
check_document(standard "${dir}/standard.html" "expect @p :y 16")
file(WRITE "${dir}/explicit.html" "<body style='margin:0;padding:1px'><p id='p' style='margin-top:7px'>Custom</p></body>")
check_document(explicit "${dir}/explicit.html" "expect @p :y 7")

file(WRITE "${dir}/empty-block.html" [=[
<body style="margin:0"><button id="regular">Go</button>
<div><p></p><p>  </p><div id="next" style="height:10px"></div></div>
<p style="margin:0"></p><div id="zero" style="height:10px"></div></body>
]=])
check_document(empty-block "${dir}/empty-block.html"
  "expect @next :y 16; expect @zero :y 47")
file(WRITE "${dir}/table-break.html" [=[
<body style="margin:0;line-height:24px"><table id="table" style="border-spacing:0">
<tr><td><span>A<br>B</span></td><br><td><div id="cell">X</div></td></tr></table>
<table style="line-height:30px"><tr><td><div id="custom">X</div></td></tr></table></body>
]=])
check_document(table-break "${dir}/table-break.html"
  "expect @table :y 24; expect @cell :h 18; expect @custom :h 30")

file(WRITE "${dir}/nested.html" [=[
<body style="margin:0"><div><div id="empty"><a style="position:absolute;left:-600px">Skip</a></div>
<div><h1 id="heading">Heading</h1></div></div>
<div id="small" style="font-size:12px">Small</div>
<div id="exact" style="font-size:12px;line-height:13px">Exact</div></body>
]=])
check_document(nested "${dir}/nested.html"
  "expect @empty :h 0; expect @heading :y 0; expect @small :h 15; expect @exact :h 13")

file(WRITE "${dir}/center.html" [=[
<body style="margin:0"><hr id="rule" style="width:118px">
<p id="half" style="width:50%;margin:0 auto">Centered</p>
<p id="right" style="width:80px;margin-left:auto">Right</p></body>
]=])
check_document(center "${dir}/center.html"
  "expect @rule :x 179..181; expect @half :w 240; expect @half :x 120; expect @right :x 400")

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
# The firmware path: no host preview. A BAX with an adjacent HTML file must
# still run Lua. Both languages then take turns on the very same device.
set(apps "${root}/flash/apps")
file(MAKE_DIRECTORY "${apps}/counterjs" "${apps}/capability")
configure_file("${counter}" "${apps}/counterjs/index.html" COPYONLY)
configure_file("${counter}" "${apps}/capability/index.html" COPYONLY)
file(WRITE "${apps}/capability/capability.bax" [=[
<app title="Lua"><ui default="/main"><page id="main">
  <p id="cap">pending</p>
  <button id="open" onclick="showCounter">Open</button>
</page></ui>
<script>
document.getElementById("cap").textContent = "Lua " .. tostring(app.supportsJavaScript)
function showCounter() app.launch("counterjs") end
</script>
</app>
]=])
if(JAVASCRIPT)
  set(cap "Lua true")
  set(clicks 1)
else()
  set(cap "Lua false")
  set(clicks 0)
endif()
file(WRITE "${root}/launch.sim" "wait 500
> app launch capability
wait 500
expect @cap \"${cap}\"
tap @open
wait 500
tap @plus
expect @count ${clicks}
tree html1
> app launch capability
wait 500
expect @cap \"${cap}\"
tree lua
> app launch counterjs
wait 500
expect @count 0
tap @plus
expect @count ${clicks}
tree html2
")
execute_process(
  COMMAND "${SIMULATOR}" --headless --ephemeral --extra-data "${root}/flash"
    --script "${root}/launch.sim" --out "${root}/installed"
  RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE err TIMEOUT 15
)
if(NOT status STREQUAL "0")
  message(FATAL_ERROR "LittleFS HTML launch (${status})\n${log}\n${err}")
endif()

if(JAVASCRIPT AND NOT NATIVE_RUNTIME)
  if(NOT PYTHON)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(PYTHON "${Python3_EXECUTABLE}")
  endif()
  execute_process(
    COMMAND "${PYTHON}" "${CMAKE_CURRENT_LIST_DIR}/../tools/check_js_memory.py" "${root}/installed"
    RESULT_VARIABLE status
  )
  if(NOT status STREQUAL "0")
    message(FATAL_ERROR "JS memory accounting failed")
  endif()
endif()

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

file(WRITE "${dir}/memory.html" [=[
<p id="result">initial</p>
<script>
  // QuickJS can abort this entire evaluation on OOM, bypassing catch.
  document.getElementById('result').textContent = 'started';
  new Uint8Array(2 * 1024 * 1024);
  document.getElementById('result').textContent = 'unbounded';
</script>
<script>document.getElementById('result').textContent += '-alive';</script>
]=])
check_document(memory "${dir}/memory.html" "expect @result started-alive")

file(WRITE "${dir}/tree.html" [=[
<html><body><div id="box"></div><p id="result">start</p>
<script>
const box = document.getElementById('box'), result = document.getElementById('result');
const a = document.createElement('button'), b = document.createElement('button');
a.id = 'created';
a.textContent = 'test';
a.style.cssText = 'color:red';
a.onclick = e => { result.textContent += 'A'; };
box.appendChild(b);
box.insertBefore(a, b);
if (box.children[0] === a && a.nextSibling === b && a.parentNode === box)
  result.textContent = 'ok';
b.remove();
try { box.appendChild(box); } catch (e) { result.textContent += 'C'; }
box.removeChild(a);
box.appendChild(a);
box.onclick = e => { result.textContent += 'B'; };
document.addEventListener('click', () => result.textContent += 'D');
</script></body></html>
]=])
check_document(tree "${dir}/tree.html" "expect @result okC; tap @created; expect @result okCABD")

file(WRITE "${dir}/async.html" [=[
<p id="result">start</p><script>
const out = document.getElementById('result');
const skip = () => out.textContent = 'wrong';
clearTimeout(setTimeout(skip, 1));
cancelAnimationFrame(requestAnimationFrame(skip));
queueMicrotask(() => out.textContent = 'micro');
let count = 0;
const interval = setInterval(async () => {
    if (++count < 2) return;
    clearInterval(interval);
    out.textContent += await Promise.resolve('task');
    setTimeout(s => requestAnimationFrame(t => {
        if (t <= performance.now()) out.textContent += s;
    }), 10, 'frame');
}, 20);
</script>
]=])
check_document(async "${dir}/async.html" "wait 500; expect @result microtaskframe")

file(WRITE "${dir}/fragments.html" [=[
<body><p id="a">A</p><p id="d">D</p><script>
const body = document.body, first = body.firstChild;
first.insertAdjacentHTML('afterend', '<p id="b" lang="fr">B</p><p id="c" lang="en">C</p>');
first.insertAdjacentHTML('beforebegin', '<p id="start">Start</p>');
body.insertAdjacentHTML('beforeend', '<p id="end">End</p>');
body.insertAdjacentHTML('afterbegin', '<p id="before">Before</p>');
const order = body.children.map(node => node.id).join('-');
const chosen = body.querySelectorAll('p').find(node => node.lang === navigator.language);
body.prepend(chosen);
if (first === document.getElementById('a') && chosen === body.firstChild)
    first.textContent = order;
</script></body>
]=])
check_document(fragments "${dir}/fragments.html"
  "expect @a before-start-a-b-c-d-end; expect @b B; expect @c C; expect @start Start; expect @before Before")
