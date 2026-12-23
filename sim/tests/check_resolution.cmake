cmake_minimum_required(VERSION 3.16)

if(NOT NATIVE_RUNTIME)
  set(memory_options --dram-kb 1024)
endif()

string(RANDOM LENGTH 12 ALPHABET "0123456789abcdef" run_id)
set(root "${TEST_ROOT}/${run_id}")
set(fixture "${root}/fixtures")
file(MAKE_DIRECTORY "${fixture}/apps/screen_probe")
file(WRITE "${fixture}/apps/screen_probe/screen_probe.bax" [=[
<app os="1.0" title="Screen probe" version="0.1" category="test">
  <style>
    #large { display: none; }
    @media (min-width: 600px) { #large { display: block; } }
  </style>
  <ui default="/main">
    <page id="main">
      <label id="result" x="5%" y="5%">{result}</label>
      <label id="large" x="5%" y="15%">Wide screen</label>
      <button id="action" x="50%" y="50%" w="50%" h="25%" onclick="selectProbe">Select</button>
    </page>
  </ui>
  <state><string name="result" default="Ready"/></state>
  <script language="lua">
    function selectProbe() state.result = "Selected" end
  </script>
</app>
]=])

function(check_resolution width height media)
  set(resolution "${width}x${height}")
  set(output "${root}/${resolution}")
  set(script "${root}/${resolution}.sim")
  math(EXPR touch_x "${width} * 3 / 4")
  math(EXPR touch_y "${height} * 5 / 8")
  file(WRITE "${script}" "wait 300\n> app launch screen_probe\nwait 800\n")
  file(APPEND "${script}" "expect @large ${media}\ntap ${touch_x},${touch_y}\nwait 200\nexpect @result \"Selected\"\nshot screen\n")
  execute_process(
    COMMAND "${SIMULATOR}" --headless --screen "${resolution}" ${memory_options}
      --extra-data "${fixture}" --script "${script}" --out "${output}"
    RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE err TIMEOUT 20
  )
  if(NOT status STREQUAL "0")
    message(FATAL_ERROR "${resolution} (${status})\n${log}\n${err}")
  endif()
  # The PNG's IHDR dimensions are big-endian integers at byte 16.
  file(READ "${output}/screen.png" dimensions OFFSET 16 LIMIT 8 HEX)
  string(SUBSTRING "${dimensions}" 0 8 png_width)
  string(SUBSTRING "${dimensions}" 8 8 png_height)
  math(EXPR image_width "0x${png_width}")
  math(EXPR image_height "0x${png_height}")
  if(NOT image_width EQUAL width OR NOT image_height EQUAL height)
    message(FATAL_ERROR "Expected a ${resolution} PNG, got ${image_width}x${image_height}")
  endif()
endfunction()

check_resolution(240 240 ":hidden")
check_resolution(720 640 ":visible")

execute_process(
  COMMAND "${SIMULATOR}" --headless --screen 700x0
  RESULT_VARIABLE status OUTPUT_QUIET ERROR_VARIABLE err TIMEOUT 10
)
if(NOT status STREQUAL "2" OR NOT err MATCHES "invalid screen")
  message(FATAL_ERROR "Expected an invalid screen error, got ${status}\n${err}")
endif()
