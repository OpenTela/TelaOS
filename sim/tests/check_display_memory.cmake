cmake_minimum_required(VERSION 3.16)

string(RANDOM LENGTH 12 ALPHABET "0123456789abcdef" run_id)
set(root "${TEST_ROOT}/${run_id}")
file(MAKE_DIRECTORY "${root}")

# Test the whole boot, including the launcher before the requested app. Checking
# just the final free count misses a draw buffer that is shrunk after app load.
# The static page produces a single full-screen refresh. Count actual panel
# transfers so a smaller buffer cannot pass just by freeing more memory.
if(NOT NATIVE_RUNTIME)
  set(memory_check "expect mem.dram_min_free 32000..2000000; expect mem.dram_failed 0;")
endif()

function(check_buffer name bits scale lines bytes passes request)
  set(mode)
  if(scale)
    set(mode --desktop-scale "${scale}")
  endif()
  set(app "${root}/${name}.bax")
  file(WRITE "${app}" "<app title=\"Buffer\"><config><display buffer=\"${request}\"/></config>"
    "<ui default=\"/main\"><page id=\"main\"><label id=\"probe\">Ready</label></page></ui></app>")
  execute_process(
    COMMAND "${SIMULATOR}" --headless --ephemeral --open "${app}" --screen 480x480
      ${mode} --color-depth "${bits}" ${ARGN}
      --run "wait 500; expect @probe Ready; ${memory_check} shot page"
      --out "${root}/${name}"
    RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE err TIMEOUT 20
  )
  if(NOT status STREQUAL "0" OR NOT log MATCHES "Buffer: ${lines} lines x 1 [(]${bytes} bytes[)]"
     OR NOT log MATCHES "Display buffer: ${lines} lines"
     OR NOT log MATCHES ", 1 frames, ${passes} flushes")
    message(FATAL_ERROR "${name} expected ${lines} lines in ${bytes} bytes, ${passes} panel transfers\n${log}\n${err}")
  endif()
  if(request STREQUAL "small" AND NOT log MATCHES "buffer now 45 lines")
    message(FATAL_ERROR "${name} did not shrink before restoring the boot buffer\n${log}")
  endif()
endfunction()

check_buffer(board 16 0 180 172800 3 auto)
check_buffer(rgb565 16 100 180 172800 3 max)
if(COLOR32 AND NATIVE_RUNTIME)
  check_buffer(native 32 100 180 345600 3 max)
elseif(COLOR32)
  check_buffer(xrgb 32 100 90 172800 6 max)
  check_buffer(restore 32 100 90 172800 6 small)
  check_buffer(scaled 32 150 67 192960 11 max)
  # Even the smallest named preset does not fit at this scale.
  check_buffer(large 32 250 28 134400 43 max)
  check_buffer(constrained 32 100 45 86400 11 max --dram-kb 160)
  check_buffer(roomy 32 100 180 345600 3 max --dram-kb 1024)
  # This profile dips below the former 40 kB trigger during startup. The
  # previous controller halved the buffer and left over 200 kB unused.
  set(memory_check "expect mem.dram_min_free 16384..39999; expect mem.dram_failed 0;")
  check_buffer(near_limit 32 100 180 345600 3 auto --dram-kb 384)
endif()

# Exercise the running app with a real internal allocation. A shortfall of
# a few KiB must not halve the buffer or cost a full-screen transfer.
function(check_pressure bits lines lower upper)
  set(app "${root}/board.bax")
  string(CONCAT script
    "wait 500; expect mem.display_lines ${lines}; "
    "dram-until 30000; wait 250; expect mem.display_lines ${lines}; dram-until release;")
  string(CONCAT cycle
    "dram-until 12000; wait 250; expect mem.display_lines ${lower}..${upper}; "
    "expect mem.dram_free 20480..30000; wait 800; expect mem.display_lines ${lower}..${upper}; "
    "dram-until release; wait 100; expect mem.display_lines ${lower}..${upper}; "
    "wait 800; expect mem.display_lines ${lines};")
  execute_process(
    COMMAND "${SIMULATOR}" --headless --ephemeral --open "${app}" --screen 480x480
      --color-depth "${bits}" --out "${root}/cycle-${bits}"
      --run "${script} ${cycle} ${cycle} expect mem.dram_failed 0; expect @probe Ready"
    RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE err TIMEOUT 20)
  # TLSF can return extra padding on the first shrink. A partial recovery
  # is useful. A second shrink under the same load would be oscillation.
  string(REGEX MATCHALL "buffer now [0-9]+ lines" changes "${log}")
  set(previous ${lines})
  set(drops 0)
  foreach(change IN LISTS changes)
    string(REGEX MATCH "[0-9]+" current "${change}")
    if(current LESS previous)
      math(EXPR drops "${drops} + 1")
    endif()
    set(previous ${current})
  endforeach()
  if(NOT status STREQUAL "0" OR NOT drops EQUAL 2)
    message(FATAL_ERROR "${bits}-bit pressure test\n${log}\n${err}")
  endif()
endfunction()

if(NOT NATIVE_RUNTIME)
  check_pressure(16 180 160 179)
  if(COLOR32)
    check_pressure(32 90 80 89)
  endif()
endif()
