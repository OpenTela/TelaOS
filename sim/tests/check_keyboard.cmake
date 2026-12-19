cmake_minimum_required(VERSION 3.16)

string(RANDOM LENGTH 12 ALPHABET "0123456789abcdef" run_id)
set(root "${TEST_ROOT}/${run_id}")
file(MAKE_DIRECTORY "${root}")
file(WRITE "${root}/keyboard.bax" [=[
<app os="1.0" title="Keyboard probe" version="1.0">
  <ui default="/main"><page id="main">
    <input id="first" x="8" y="12" w="90%" h="32" bind="value" oninput="changed" onenter="submit"/>
    <input id="locked" x="8" y="56" w="90%" h="32" readonly="true" placeholder="Read only"/>
    <input id="notes" x="8" y="100" w="90%" h="72" bind="notes" multiline="true" onenter="submitNotes"/>
    <input id="limited" x="8" y="180" w="90%" h="32" maxlength="3"/>
    <input id="secret" x="8" y="220" w="60%" h="32" password="true"/>
    <button id="activate" x="65%" y="220" w="32%" h="32" onclick="focusOffscreen">Edit</button>
    <input id="offscreen" x="200%" y="0" w="1" h="1" bind="offscreen" onenter="submitOffscreen"/>
  </page></ui>
  <state>
    <string name="value" default=""/><string name="typed" default=""/>
    <string name="submitted" default=""/><string name="notes" default=""/>
    <string name="notes_result" default=""/><string name="offscreen" default=""/>
    <string name="offscreen_result" default=""/>
  </state>
  <script language="lua">
    function changed() state.typed = state.value end
    function submit() state.submitted = state.value end
    function submitNotes()
      state.notes_result = state.notes == "one\ntwo" and "Multiline" or "Wrong"
    end
    function focusOffscreen() focus("offscreen") end
    function submitOffscreen() state.offscreen_result = state.offscreen end
  </script>
</app>
]=])

file(WRITE "${root}/keyboard.sim" [=[
wait 800
key Tab
type "абв"
key Left
key Backspace
type "Б"
key Delete
expect @first "аБ"
key Shift+Left
key Shortcut+C
key End
key Shortcut+V
expect @first "аББ"
key Shortcut+A
type "Привет"
expect $typed "Привет"
key Return
expect $submitted "Привет"

key Tab
key Tab
type "one"
key Return
type "two"
key Shortcut+Return
expect $notes_result "Multiline"

tap @limited
type "абвг"
expect @limited "абв"
key Shortcut+A
type "ёж"
expect @limited "ёж"
key Escape
click @limited
key End
type "и"
expect @limited "ёжи"

tap @secret
type "secret"
key Shortcut+A
key Shortcut+C
key Shift+Tab
key Shortcut+A
key Shortcut+V
expect @limited "Б"
key Escape

tap @activate
type "=2+3"
key Return
expect $offscreen_result "=2+3"

> app launch excel
wait 1000
tap @A1
type "=2+3"
key Return
expect @A1 "5"
> app launch calculator
wait 600
type "7"
type "7"
type "+"
type "2"
key Return
expect $display "79"
key Delete
type "4"
type "2"
key Backspace
type "*"
type "5"
type "="
expect $display "20"
quit
]=])

execute_process(
  COMMAND "${CMAKE_COMMAND}" -E env SDL_VIDEODRIVER=dummy SDL_RENDER_DRIVER=software
    "${SIMULATOR}" --open "${root}/keyboard.bax" --ephemeral
    --script "${root}/keyboard.sim" --out "${root}/out"
  RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE err TIMEOUT 20)
if(NOT status STREQUAL "0")
  message(FATAL_ERROR "Keyboard test failed (${status})\n${log}\n${err}")
endif()

# Start without Tab to exercise the first text commit. Exit with live TTF labels.
file(WRITE "${root}/excel.sim" [=[
wait 300
> app launch excel
wait 800
tap @A1
tap "Abc"
type "=2+3"
key Return
expect @A1 "5"
mode device
expect @A1 "5"
tap @B1
type "=A1+"
mode desktop
type "4"
key Return
expect @B1 "9"
expect @A1 "5"
tap @B1
tap "Abc"
key Shortcut+A
type "Проверка"
key Shift+Left
key Backspace
key Return
expect @B1 "Проверк"
tap "<-"
expect @B1 "Провер"
quit
]=])
execute_process(
  COMMAND "${CMAKE_COMMAND}" -E env SDL_VIDEODRIVER=dummy SDL_RENDER_DRIVER=software
    "${SIMULATOR}" --desktop-scale 100 --ephemeral
    --script "${root}/excel.sim" --out "${root}/excel-out"
  RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE err TIMEOUT 15)
if(NOT status STREQUAL "0")
  message(FATAL_ERROR "Desktop spreadsheet test failed (${status})\n${log}\n${err}")
endif()
