cmake_minimum_required(VERSION 3.16)
string(RANDOM LENGTH 12 ALPHABET "0123456789abcdef" id)
set(root "${TEST_ROOT}/${id}")
file(MAKE_DIRECTORY "${root}")

function(run_browser size name commands)
  set(display --headless)
  if(name STREQUAL "address" OR name STREQUAL "reading")
    set(display)
  endif()
  execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env SDL_VIDEODRIVER=dummy SDL_RENDER_DRIVER=software
      "${SIMULATOR}" ${display} --profile "${root}/${size}" --screen "${size}"
      --run "> app launch web" --run "wait 650; ${commands}; quit" --out "${root}/${size}-${name}"
    RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE err TIMEOUT 20
  )
  if(NOT status STREQUAL "0")
    message(FATAL_ERROR "${size} ${name} (${status})\n${log}\n${err}")
  endif()
endfunction()

foreach(size 240x240 480x480)
  if(size STREQUAL "240x240")
    set(fullHeight 240)
    set(viewHeight 138)
    set(point "120,142")
    set(swipe "120,196 120,80")
  else()
    set(fullHeight 480)
    set(viewHeight 392)
    set(point "240,250")
    set(swipe "240,420 240,140")
  endif()
  run_browser("${size}" reading "
    tap @one::help; wait 300; expect @one :h ${viewHeight};
    wheel ${point} 0 5; wait 250; expect @one :h ${fullHeight};
    wheel ${point} 0 -2; wait 250; expect @one :h ${viewHeight};
    tap @home; wait 250; tap @one::help; wait 300;
    drag ${swipe} 360; wait 450; expect @one :h ${fullHeight};
    key Shortcut+F; wait 230; expect @needle :visible; expect @one :h ${viewHeight};
    type история; key Return; wait 250; expect @hits 1/1; expect @one :h ${viewHeight}
  ")
  # Editing a URL must work with a real selection, the touch keyboard and SDL.
  # A tab switch must keep unsubmitted text out of both history and bookmarks.
  if(size STREQUAL "240x240")
    set(keyQ "29,156")
    set(enter "220,180")
    set(confirm "220,228")
  else()
    set(keyQ "63,313")
    set(enter "440,360")
    set(confirm "440,455")
  endif()
  run_browser("${size}" address "
    expect @one::heading \"TelaOS Web\"; tap @one::help; wait 300;
    tap @url; wait 180; type tela://svg; expect @url tela://svg;
    tap @tab2; wait 160; type other; expect @url other;
    tap @tab1; wait 150; expect @url tela://svg; expect @one::heading \"Как пользоваться\";
    tap @go; wait 300; expect @one::heading Орбита;
    tap @url; wait 180; tap ${confirm}; wait 350; expect @one::heading Орбита;
    tap @url; wait 200; tap ${keyQ}; expect @url q;
    tap @cancelEdit; wait 200; expect @url tela://svg;
    tap @url; wait 200; type tela://help; tap ${enter}; wait 350;
    expect @one::heading \"Как пользоваться\"; tap @tab2; wait 200; expect @url other;
    tap @cancelEdit; wait 150; expect @two::heading \"TelaOS Web\";
    expect $backDisabled true; expect $forwardDisabled true;
    tap @tab1; wait 200; expect $backDisabled false;
    tap @find; wait 200; type история; key Return; wait 250; tap @closeFind; wait 200;
    tap @find; wait 200; type Адрес; key Return; wait 250; expect @needle Адрес;
    expect @hits 1/2; tap @closeFind; wait 200; tap @back; wait 350;
    expect @one::heading Орбита; expect $forwardDisabled false;
    key Shortcut+L; type bad; wait 150; expect @url bad;
    key Shortcut+F; wait 180; key Escape; wait 150; expect @needle :hidden; expect @url bad;
    key Escape; wait 150; expect @url tela://svg;
    key Shortcut+L; type tela://help; key Return; wait 350;
    key Shortcut+F; wait 180; type история; key Return; wait 210; expect @hits 1/1;
    key Escape; wait 150; expect @needle :hidden;
    key Shortcut+2; wait 180; expect @two :visible; key Shortcut+1; wait 180;
    expect @one::heading \"Как пользоваться\";
    key Alt+Left; wait 300; expect @one::heading Орбита;
    key Alt+Right; wait 300; expect @one::heading \"Как пользоваться\"
  ")
  run_browser("${size}" first [=[
    expect @one::heading "TelaOS Web"; tap @one::help; wait 300;
    expect @one::heading "Как пользоваться"; expect @tab1 "Справка";
    tap @find; wait 200; text @needle "история"; tap @nextHit; wait 200;
    expect @hits 1/1; tap @closeFind; wait 200; expect @tab1 :visible;
    tap @star; wait 250; expect @marked :visible; tap @saved; wait 250;
    expect @list::row1 "Как пользоваться"; tap @find; wait 180; text @needle Закладки;
    tap @nextHit; wait 200; expect @hits 1/1; expect @list::title :visible;
    tap @closeFind; wait 150; expect @list::row1 :visible; tap @tab2; wait 250; expect @two :visible;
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
    --run "wait 650; mode desktop; wait 400; expect @needle :hidden; tap @one::help; wait 450; expect @tab1 Справка; tap @tab2; wait 300; mode device; wait 450; expect @needle :hidden; expect @two :visible; expect @one :hidden; tap @tab1; wait 250; expect @one::heading \"Как пользоваться\"; tap @home; wait 300; expect @one::heading \"TelaOS Web\"; quit"
    --out "${root}/modes"
  RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE err TIMEOUT 25
)
if(NOT status STREQUAL "0")
  message(FATAL_ERROR "browser display modes (${status})\n${log}\n${err}")
endif()
