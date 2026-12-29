cmake_minimum_required(VERSION 3.16)
string(RANDOM LENGTH 12 ALPHABET "0123456789abcdef" run)
set(root "${TEST_ROOT}/${run}")
file(MAKE_DIRECTORY "${root}")

function(check name file size steps)
  file(WRITE "${root}/${name}.sim" "wait 500\n${steps}\nquit\n")
  execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env SDL_VIDEODRIVER=dummy SDL_RENDER_DRIVER=software
      "${SIMULATOR}" --open "${file}" --ephemeral --screen "${size}" ${ARGN}
      --script "${root}/${name}.sim" --out "${root}/${name}"
    RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE err TIMEOUT 14)
  if(NOT status STREQUAL "0")
    message(FATAL_ERROR "${name} (${status})\n${log}\n${err}")
  endif()
endfunction()

# No host clipboard in headless mode. The same text must survive an app switch.
set(guide "${CMAKE_CURRENT_LIST_DIR}/../examples/webview/webview.bax")
check(touch "${guide}" 240x240 [=[
longpress @reader::heading
tap @clipboard.copy
> app launch word
wait 600
longpress @text
tap @clipboard.selectAll
tap @clipboard.paste
expect @text "Чёртово городище"
longpress 60,110
tap @clipboard.selectAll
tap @clipboard.cut
expect @text ""
longpress 60,110
tap @clipboard.paste
expect @text "Чёртово городище"
]=] --headless)

check(mouse "${guide}" 480x480 [=[
rightclick @reader::heading
key Shortcut+C
> app launch word
wait 500
tap @text
key Shortcut+A
key Shortcut+V
expect @text "Чёртово городище"
key Shift+Left
key Shortcut+X
expect @text "Чёртово городищ"
key Home
key Shortcut+V
expect @text "еЧёртово городищ"
]=])

file(WRITE "${root}/fields.bax" [=[
<app title="Clipboard"><ui default="/main"><page id="main">
  <input id="from" x="10" y="12" w="90%" h="48"/>
  <input id="password" x="10" y="75" w="90%" h="48" password="true"/>
  <input id="locked" x="10" y="145" w="90%" h="48" readonly="true" bind="fixed"/>
  <input id="limited" x="10" y="205" w="90%" h="48" maxlength="3"/>
</page></ui>
<state><string name="fixed" default="Только чтение"/></state></app>
]=])
check(fields "${root}/fields.bax" 480x480 [=[
tap @from
type "Привет"
key Shortcut+A
key Shortcut+C
tap @password
type "secret"
key Shortcut+A
key Shortcut+X
expect @password "secret"
longpress @password
expect @clipboard.copy :hidden
expect @clipboard.cut :hidden
key Escape
tap @limited
key Shortcut+V
expect @limited "При"
longpress @locked
expect @clipboard.paste :hidden
tap @clipboard.selectAll
expect @clipboard.cut :hidden
tap @clipboard.copy
tap @from
key Shortcut+A
key Shortcut+V
expect @from "Только чтение"
longpress @from
> app launch calculator
wait 400
expect @clipboard.paste :hidden
]=])
