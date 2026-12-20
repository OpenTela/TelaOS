cmake_minimum_required(VERSION 3.16)
string(RANDOM LENGTH 12 ALPHABET "0123456789abcdef" id)
set(root "${TEST_ROOT}/${id}")
file(MAKE_DIRECTORY "${root}")

function(run_browser size name commands)
  execute_process(
    COMMAND "${SIMULATOR}" --headless --profile "${root}/${size}" --screen "${size}"
      --run "> app launch web" --run "wait 650; ${commands}" --out "${root}/${size}-${name}"
    RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE err TIMEOUT 20
  )
  if(NOT status STREQUAL "0")
    message(FATAL_ERROR "${size} ${name} (${status})\n${log}\n${err}")
  endif()
endfunction()

foreach(size 240x240 480x480)
  run_browser("${size}" first [=[
    expect @one::heading "TelaOS Web"; tap @one::help; wait 300;
    expect @one::heading "Как пользоваться"; tap @star; wait 250; tap @saved; wait 250;
    expect @list::row1 "Как пользоваться"; tap @tab2; wait 250; expect @two :visible;
    expect @one :hidden; tap @tab1; wait 250; expect @one::heading "Как пользоваться";
    tap @back; wait 300; expect @one::heading "TelaOS Web"; tap @forward; wait 300;
    expect @one::heading "Как пользоваться"
  ]=])
  run_browser("${size}" reopen [=[
    tap @saved; wait 250; expect @list::row1 "Как пользоваться"; tap @list::row1; wait 300;
    expect @one::heading "Как пользоваться"; tap @star; wait 250; tap @saved; wait 250;
    expect @list::empty "Список пуст"
  ]=])
endforeach()
