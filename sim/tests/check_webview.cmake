cmake_minimum_required(VERSION 3.16)
string(RANDOM LENGTH 12 ALPHABET "0123456789abcdef" run)
set(root "${TEST_ROOT}/${run}")
set(app "${root}/flash/apps/browser")
file(MAKE_DIRECTORY "${app}/resources/sub")

function(scenario name size steps)
  file(WRITE "${root}/${name}.sim" "${steps}\nquit\n")
  execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env SDL_VIDEODRIVER=dummy SDL_RENDER_DRIVER=software
      "${SIMULATOR}" --ephemeral --screen "${size}" ${ARGN}
      --script "${root}/${name}.sim" --out "${root}/${name}"
    RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE err TIMEOUT 25
  )
  if(NOT status STREQUAL "0")
    message(FATAL_ERROR "${name} (${status})\n${log}\n${err}")
  endif()
endfunction()

if(JAVASCRIPT)
  set(save "tap @reader::save; wait 250; expect @heading \"Маршрут добавлен\"; expect @reader::save \"В избранном\"")
  set(saved "expect @reader::save \"В избранном\"")
  set(count 1)
  set(reply "JS:Привет")
else()
  set(save "expect @reader::save :hidden")
  set(saved "${save}")
  set(count 0)
  set(reply "load")
endif()
scenario(guide 480x480 "wait 500
expect @heading \"Урал   /   Путеводитель\"
expect @reader::heading \"Чёртово городище\"
${save}
tap @reader::route
wait 250
expect @reader::heading \"От станции к скалам\"
tap @back
wait 250
${saved}
tap @forward
wait 250
expect @reader::heading \"От станции к скалам\"
tap @reader::return
wait 250
expect @reader::heading \"Чёртово городище\"
tap @reload
wait 250
${saved}
" --open "${CMAKE_CURRENT_LIST_DIR}/../examples/webview/webview.bax")

# The link scrolls to the very bottom of the viewport, inside the larger
# touch target of the BAX toolbar. A visible link must win that hit test.
scenario(watch 240x240 "wait 500
expect @reader :w 240
scroll @reader::route
tap @reader::route
wait 250
expect @reader::heading \"От станции к скалам\"
tap @back
wait 250
expect @reader::heading \"Чёртово городище\"
" --open "${CMAKE_CURRENT_LIST_DIR}/../examples/webview/webview.bax")

file(WRITE "${app}/browser.bax" [=[
<app title="Two views"><ui default="/main"><page id="main">
  <label id="count" x="0" y="0" w="100%" h="8%">Lua</label>
  <webview id="a" x="0" y="9%" w="49%" h="69%" src="sub/a.html"/>
  <webview id="b" x="50%" y="9%" w="50%" h="69%" src="sub/a.html"/>
  <button id="fail" x="0" y="80%" w="19%" h="15%" onclick="missing">404</button>
  <button id="escape" x="20%" y="80%" w="19%" h="15%" onclick="escape">Path</button>
  <button id="inline" x="40%" y="80%" w="19%" h="15%" onclick="replace">HTML</button>
  <button id="back" x="60%" y="80%" w="19%" h="15%" onclick="back">Back</button>
  <button id="stop" x="80%" y="80%" w="19%" h="15%" onclick="stop">Stop</button>
</page></ui>
<script>
local label = document.getElementById("count")
webview.on("a", function(kind, data)
    if kind == "load" then
        local info = webview.info("a")
        label.textContent = info.title
        if info.title == "Inline" and not info.canGoBack then label.textContent = "bad history" end
    else
        label.textContent = data
    end
end)
function missing() webview.load("a", "missing.html") end
function escape() webview.load("a", "../escape.html") end
function replace() webview.loadHTML("a", "<title>Inline</title><p id='count'>New</p>") end
function back() webview.back("a") end
function stop()
    webview.loadHTML("a", "Cancelled")
    if webview.stop("a") and not webview.info("a").loading then label.textContent = "Stopped" end
end
</script></app>
]=])
file(WRITE "${app}/escape.html" "<p id='count'>Escaped</p>")
file(WRITE "${app}/resources/sub/a.html" [=[
<title>load</title>
<link rel="stylesheet" href="../a.css">
<p id="count">0</p>
<button id="plus">+</button>
<input id="field" type="text">
<p id="remote"><a href="https://example.org/">External</a></p>
<button id="hidden">hidden</button>
<script src="../a.js"></script>
]=])
file(WRITE "${app}/resources/a.css" [=[
body { margin: 10px; }
@media (max-width: 236px) { #hidden { display:none; } }
]=])
file(WRITE "${app}/resources/a.js" [=[
let count = 0;
document.getElementById('plus').onclick = () => document.getElementById('count').textContent = ++count;
document.getElementById('field').oninput = function () { TelaOS.postMessage('JS:' + this.value); };
]=])

scenario(pair 480x480 "wait 500
> app launch browser
wait 500
expect @a::hidden :hidden
expect @b::hidden :visible
expect @count load
tap @a::plus
expect @a::count ${count}
expect @b::count 0
tap @b::plus
expect @b::count ${count}
tap @a::field
type Привет
wait 250
expect @a::field Привет
expect @count ${reply}
key Tab
type Second
expect @b::field Second
key Shift+Tab
type X
expect @a::field ПриветX
key Return
tap @a::remote
wait 250
expect @count https://example.org/
tap @fail
wait 250
expect @count not-found
expect @a::count ${count}
tap @escape
wait 250
expect @count invalid-path
expect @a::count ${count}
tap @stop
wait 250
expect @count Stopped
expect @a::count ${count}
tap @inline
wait 250
expect @count Inline
expect @a::count New
expect @b::count ${count}
tap @back
wait 250
expect @a::count 0
expect @a::field ПриветX
expect @b::field Second
expect @b::count ${count}
> app launch calculator
wait 500
> app launch browser
wait 500
expect @a::count 0
expect @b::count 0
" --extra-data "${root}/flash")

# Identical names and ids in two live documents must belong to separate groups.
file(WRITE "${app}/resources/sub/a.html" [=[
<input id="first" name="choice" type="radio" checked>
<input id="second" name="choice" type="radio">
<label id="pick" for="second">Second</label>
]=])
scenario(radios 480x480 "wait 500
> app launch browser
wait 500
expect @a::first on
expect @b::first on
tap @a::pick
expect @a::first off
expect @a::second on
expect @b::first on
expect @b::second off
tap @inline
wait 250
tap @back
wait 250
expect @a::first off
expect @a::second on
expect @b::first on
tap @a::first
expect @a::first on
expect @a::second off
" --extra-data "${root}/flash")

file(WRITE "${app}/browser.bax" [=[
<app title="Form"><ui default="/main"><page id="main">
  <webview id="a" w="100%" h="75%" src="form.html"/>
  <button id="back" y="77%" w="50%" h="20%" onclick="back">Back</button>
</page></ui>
<script>function back() webview.back("a") end</script></app>
]=])
file(WRITE "${app}/resources/form.html" [=[
<input id="normal" type="text"><input id="secret" type="password">
<input id="once" autocomplete="off" type="text">
<p id="open"><a href="other.html">Open</a></p>
]=])
file(WRITE "${app}/resources/other.html" "<p id='text'>Other</p>")
scenario(resize 480x480 "wait 500
> app launch browser
wait 500
text @a::normal Keeps
text @a::secret Private
text @a::once Forget
tap @a::open
wait 200
mode device
wait 200
expect @a::text Other
tap @back
wait 200
expect @a::normal Keeps
expect @a::secret \"\"
expect @a::once \"\"
mode desktop
wait 200
expect @a::normal Keeps
" --extra-data "${root}/flash" --desktop-scale 125)

# A local script can navigate only its own view. A neighbour can opt out
# even when the binary has JavaScript support. Escaped srcdoc stays out of BAX.
file(WRITE "${app}/browser.bax" [=[
<app title="Isolation"><ui default="/main"><page id="main">
 <webview id="a" x="0" y="0" w="49%" h="70%" src="start.html"/>
 <webview id="b" x="50%" y="0" w="50%" h="70%" src="start.html" javascript="false"/>
 <webview id="c" x="0" y="70%" w="50%" h="29%" srcdoc="&lt;p id='text'&gt;Inline&lt;/p&gt;"/>
 <button id="replace" x="53%" y="75%" w="40%" h="20%" onclick="replace">Replace</button>
</page></ui>
<script>
  function replace()
    document.getElementById("c"):setAttribute("src", "start.html")
  end
</script></app>
]=])
file(WRITE "${app}/resources/start.html" [=[
<p id="text">Static</p>
<button id="go" onclick="location.href = 'sub/end.HTML?v=1#text'">Go</button>
<p id="link" onclick="event.preventDefault()"><a href="sub/end.HTML">Stay</a></p>
<button id="next" onclick="history.forward()">Next</button>
<script>document.getElementById('text').textContent = 'Script';</script>
]=])
file(WRITE "${app}/resources/sub/end.HTML" [=[
<p id="text">...</p>
<button id="prev" onclick="history.back()">Back</button>
<script>document.getElementById('text').textContent = location.href;</script>
]=])
if(JAVASCRIPT)
  set(result Script)
  set(navigation "tap @a::link; wait 150; expect @a::text Script
tap @a::go; wait 150; expect @a::text sub/end.HTML?v=1#text
tap @a::prev; wait 150; expect @a::text Script
tap @a::next; wait 150; expect @a::text sub/end.HTML?v=1#text")
else()
  set(result Static)
  set(navigation "tap @a::go; wait 150; expect @a::text Static")
endif()
scenario(isolation 480x480 "wait 500
> app launch browser
wait 500
expect @a::text ${result}
expect @b::text Static
expect @c::text Inline
${navigation}
tap @b::go
wait 150
expect @b::text Static
tap @replace
wait 150
expect @c::text ${result}
" --extra-data "${root}/flash")

# A script can add a history entry before the first load notification.
if(JAVASCRIPT)
  file(WRITE "${app}/browser.bax" [=[
<app title="Startup fragment"><ui default="/main"><page id="main">
 <label id="loaded" y="0" w="100%" h="10%">Waiting</label>
 <webview id="a" y="10%" w="100%" h="70%" src="start.html"/>
 <button id="back" y="80%" w="50%" h="20%" onclick="back">Back</button>
</page></ui>
<script>
  local label = document.getElementById("loaded")
  webview.on("a", function(kind, data)
    if kind == "load" then label.textContent = data end
  end)
  function back() webview.back("a") end
</script></app>
]=])
  file(WRITE "${app}/resources/start.html" [=[
<p id="before">Before</p><div style="height:600px"></div>
<p id="target">Here</p><script>location.assign('#target')</script>
]=])
  scenario(startup_fragment 480x480 "wait 500
> app launch browser
wait 500
expect @loaded start.html#target
expect @a::target :visible
tap @back
wait 200
expect @a::before :visible
" --extra-data "${root}/flash")
endif()
