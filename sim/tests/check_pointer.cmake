cmake_minimum_required(VERSION 3.16)

string(RANDOM LENGTH 12 ALPHABET "0123456789abcdef" run_id)
set(root "${TEST_ROOT}/${run_id}")
file(MAKE_DIRECTORY "${root}")

function(probe name)
  execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env SDL_VIDEODRIVER=dummy SDL_RENDER_DRIVER=software
      "${SIMULATOR}" --ephemeral ${ARGN} --script "${root}/${name}.sim" --out "${root}/${name}"
    RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE err TIMEOUT 18)
  if(NOT status STREQUAL "0")
    file(WRITE "${root}/${name}.log" "${log}\n${err}")
    string(REGEX MATCHALL "\\[robot[^\n]*" summary "${log}")
    string(REPLACE ";" "\n" summary "${summary}")
    message(FATAL_ERROR "${name} failed (${status}), see ${root}/${name}.log\n${summary}\n${err}")
  endif()
endfunction()

# Both edges of click/finger arrive in one poll, unlike a robot tap.
file(WRITE "${root}/device.sim" [=[
wait 500
expect "Anki" :visible
click 240,452
expect "Anki" :hidden
finger 222,452
expect "Anki" :visible
wheel 240,240 0 1
expect "Anki" :hidden
wheel 240,240 -1 0
expect "Anki" :visible
drag 400,190 70,190 160
wait 300
expect "Anki" :hidden
click 222,452
expect "Anki" :visible
click "Calculator"
wait 400
expect "7" :visible
click "7"
expect $display "7"
doubleclick "8"
expect $display "788"
mousedown "9"
focusout
mouseup "9"
focusin
expect $display "788"
click "1"
expect $display "7881"
> app launch timers
wait 500
click 240,459
expect "ТАЙМЕР" :visible
finger 256,459
expect "ИНТЕРВАЛЫ" :visible
wheel 200,130 -1 0
expect "ТАЙМЕР" :visible
key Ctrl+Shift+Tab
expect "СЕКУНДОМЕР" :visible
wheel 220,160 0.6 0
wheel 220,160 0.6 0
expect "ТАЙМЕР" :visible
wheel 220,160 0.6 0
wheel 220,160 0.6 0
expect "ТАЙМЕР" :visible
wheel 220,160 -1 0
expect "СЕКУНДОМЕР" :visible
> app launch word
wait 500
click "Preview"
expect @text :hidden
finger "Edit"
expect @text :visible
wheel 360,62 1 0
wait 500
expect @text :hidden
key Ctrl+Shift+Tab
wait 500
expect @text :visible
quit
]=])
probe(device)

file(WRITE "${root}/desktop.sim" [=[
wait 500
finger 480,907
expect "Anki" :hidden
click 444,907
expect "Anki" :visible
wheel 480,400 0.5 0
expect "Anki" :visible
wheel 480,400 0.5 0
expect "Anki" :hidden
wheel 480,400 -1 0
expect "Anki" :visible
> app launch timers
wait 500
finger 480,918
expect "ТАЙМЕР" :visible
click 448,918
expect "СЕКУНДОМЕР" :visible
quit
]=])
if(NOT NATIVE_RUNTIME)
  set(memory_options --dram-kb 2048)
endif()
probe(desktop --desktop-scale 200 ${memory_options})

file(WRITE "${root}/editing.sim" [=[
wait 350
> app launch word
wait 600
click @text
key Shortcut+A
type "Alpha"
expect $text "Alpha"
key Ctrl+Tab
wait 500
expect @text :hidden
type "Beta"
expect $text "Alpha"
key Ctrl+Shift+Tab
wait 500
click @text
key End
type "2"
expect $text "Alpha2"
wheel 360,62 1 0
wait 500
expect @text :hidden
key Backspace
type "Gamma"
expect $text "Alpha2"
wheel 360,62 -1 0
wait 500
click @text
key End
type "3"
expect $text "Alpha23"
wheel 360,62 1 0
wait 500
mode desktop
wait 500
expect @text :hidden
expect "Preview" :visible
mode device
wait 500
expect @text :hidden
expect "Preview" :visible
click "Edit"
wait 400
expect @text "Alpha23"
click @text
key End
type "!"
expect $text "Alpha23!"
click "Preview"
wait 400
type "Delta"
expect $text "Alpha23!"
quit
]=])
probe(editing)

file(WRITE "${root}/vertical.bax" [=[
<app title="Pointer" os="1.0" version="1">
  <ui default="/pages">
    <group id="pages" orientation="vertical" default="first" indicator="dots">
      <page id="first">
        <div x="10" y="10" w="300" h="120" overflow="scroll">
          <label id="top" x="0" y="0">Top</label>
          <label id="bottom" x="0" y="225">Bottom</label>
        </div>
        <input id="note" bind="note" x="10" y="145" w="180" h="34"/>
      </page>
      <page id="second"><label id="secondLabel" x="10" y="10">Second</label></page>
    </group>
  </ui>
  <state><string name="note" default=""/></state>
</app>
]=])
file(WRITE "${root}/vertical.sim" [=[
wait 500
expect @top :visible
expect @bottom :hidden
wheel 55,55 0 5
expect @bottom :visible
wheel 55,55 0 5
expect @bottom :visible
expect @secondLabel :hidden
wheel 55,55 0 -5
expect @top :visible
wheel 55,55 0 5
click 466,248
expect @secondLabel :visible
finger 466,232
expect @bottom :visible
mousedown 466,248
mode desktop
mouseup 466,248
expect @top :visible
expect @secondLabel :hidden
mode device
click @note
type "A"
expect $note "A"
key Ctrl+Tab
expect @secondLabel :visible
type "B"
expect $note "A"
mode desktop
expect @secondLabel :visible
mode device
expect @secondLabel :visible
key Ctrl+Shift+Tab
expect @note "A"
click 466,248
expect @secondLabel :visible
quit
]=])
probe(vertical --open "${root}/vertical.bax")
