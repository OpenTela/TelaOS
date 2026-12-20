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
    expect @one::heading "Как пользоваться"; expect @tab1 "Справка";
    tap @star; wait 250; expect @marked :visible; tap @saved; wait 250;
    expect @list::row1 "Как пользоваться"; tap @tab2; wait 250; expect @two :visible;
    expect @one :hidden; tap @tab1; wait 250; expect @one::heading "Как пользоваться";
    tap @back; wait 300; expect @one::heading "TelaOS Web"; tap @forward; wait 300;
    expect @one::heading "Как пользоваться"
  ]=])
  run_browser("${size}" reopen [=[
    tap @saved; wait 250; expect @list::row1 "Как пользоваться"; tap @list::row1; wait 300;
    expect @one::heading "Как пользоваться"; expect @tab1 "Справка";
    tap @marked; wait 250; expect @star :visible; tap @saved; wait 250;
    expect @list::empty "Список пуст"; tap @back; wait 250; tap @reload; wait 300;
    expect @one::heading "Как пользоваться"; tap @home; wait 300;
    expect @one::heading "TelaOS Web"; tap @recent; wait 250;
    expect @list::row1 "Начальная страница"; tap @back; wait 250;
    text @url tela://svg; tap @go; wait 300; expect @one::heading "Орбита";
    expect @tab1 "Орбита"; expect @one::orbit :w 224; expect @one::orbit :h 132;
    tap @back; wait 250;
    expect @one::heading "TelaOS Web"
  ]=])
endforeach()

# Rebuilding the window must resize the browser controls before restoring the tabs.
execute_process(
  COMMAND "${CMAKE_COMMAND}" -E env SDL_VIDEODRIVER=dummy SDL_RENDER_DRIVER=software
    "${SIMULATOR}" --ephemeral --screen 480x480 --run "> app launch web"
    --run "wait 650; mode desktop; wait 400; tap @one::help; wait 450; expect @tab1 Справка; tap @tab2; wait 300; mode device; wait 450; expect @two :visible; expect @one :hidden; tap @tab1; wait 250; expect @one::heading \"Как пользоваться\"; tap @home; wait 300; expect @one::heading \"TelaOS Web\"; quit"
    --out "${root}/modes"
  RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE err TIMEOUT 25
)
if(NOT status STREQUAL "0")
  message(FATAL_ERROR "browser display modes (${status})\n${log}\n${err}")
endif()
