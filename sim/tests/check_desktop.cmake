cmake_minimum_required(VERSION 3.16)

if(NOT NATIVE_RUNTIME)
  set(memory_options --dram-kb 1024)
endif()

string(RANDOM LENGTH 12 ALPHABET "0123456789abcdef" run_id)
set(root "${TEST_ROOT}/${run_id}")
set(app "${root}/Исходники/Проба.BAX")
set(profile "${root}/profile")
file(MAKE_DIRECTORY "${root}/Исходники")
file(WRITE "${root}/Исходники/theme.css" "#hide { display: none; }\n")
file(WRITE "${app}" [=[
<app os="1.0" title="BAX preview" version="0.1">
  <link rel="stylesheet" href="theme.css"/>
  <ui default="/main">
    <page id="main">
      <label id="title" x="10%" y="10%">Local BAX</label>
      <p id="hide">Hidden by local CSS</p>
    </page>
  </ui>
</app>
]=])
set(scenario "wait 800; expect @title \"Local BAX\"; expect @hide :hidden; shot app")

function(check_preview output)
  execute_process(
    COMMAND "${SIMULATOR}" --headless --open "${app}" --profile "${profile}" --screen 480x480
      --run "${scenario}" --out "${root}/${output}" ${ARGN}
    RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE err TIMEOUT 20
  )
  if(NOT status STREQUAL "0")
    message(FATAL_ERROR "${output} (${status})\n${log}\n${err}")
  endif()
endfunction()

check_preview(board)
check_preview(desktop --desktop-scale 150 ${memory_options})
file(READ "${root}/board/app.png" board_dims OFFSET 16 LIMIT 8 HEX)
file(READ "${root}/desktop/app.png" desktop_dims OFFSET 16 LIMIT 8 HEX)
if(NOT board_dims STREQUAL "000001e0000001e0" OR NOT desktop_dims STREQUAL "000002d0000002d0")
  message(FATAL_ERROR "Expected a 480×480 board image and a 720×720 desktop image")
endif()
