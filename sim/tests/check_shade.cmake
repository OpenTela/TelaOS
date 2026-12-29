cmake_minimum_required(VERSION 3.16)
string(RANDOM LENGTH 12 ALPHABET "0123456789abcdef" run)
set(root "${TEST_ROOT}/${run}")
file(MAKE_DIRECTORY "${root}")

function(check name size steps)
  file(WRITE "${root}/${name}.sim" "wait 500\n${steps}\nquit\n")
  execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env SDL_VIDEODRIVER=dummy SDL_RENDER_DRIVER=software
      "${SIMULATOR}" --screen "${size}" ${ARGN} --script "${root}/${name}.sim" --out "${root}/${name}"
    RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE err TIMEOUT 22)
  if(NOT status STREQUAL "0")
    message(FATAL_ERROR "${name} (${status})\n${log}\n${err}")
  endif()
endfunction()

check(small 240x240 [=[
drag 120,8 120,125 300
wait 350
expect "Настройки" :visible
expect "Через 1 мин" :visible
expect "100%" :visible
tap "Bluetooth"
expect "Включён" :visible
tap "Автосон"
expect "Через 1 мин" :hidden
tap 100,175
wait 250
expect "42%" :visible
expect backlight 107
drag 120,205 120,24 250
wait 300
expect "Настройки" :hidden
]=] --profile "${root}/profile")

check(reopen 480x480 [=[
expect backlight 107
drag 240,8 240,240 300
wait 350
expect "Включён" :visible
expect "Через 1 мин" :hidden
expect "42%" :visible
tap "Автосон"
expect "Через 1 мин" :visible
tap "Bluetooth"
expect "Включён" :hidden
key Escape
wait 300
expect "Настройки" :hidden
]=] --profile "${root}/profile")

# A short tap toggles the setting. Back from the picker changes nothing.
check(delay 240x240 [=[
drag 120,8 120,125 300
wait 350
tap "Автосон"
longpress "Автосон"
expect "Время до сна" :visible
expect "Настройки" :hidden
tap 25,22
expect "Настройки" :visible
expect "Через 1 мин" :hidden
tap 212,62
tap "30 с"
expect "Через 30 с" :visible
tap 212,62
tap "1 мин"
expect "Через 1 мин" :visible
tap 212,62
tap "2 мин"
expect "Через 2 мин" :visible
tap 212,62
tap "5 мин"
expect "Через 5 мин" :visible
tap 212,62
tap "15 с"
expect "Через 15 с" :visible
tap "Автосон"
expect "Через 15 с" :hidden
tap "Автосон"
expect "Через 15 с" :visible
]=] --profile "${root}/profile" --headless)

# Reopen with the saved time and brightness. Check both dimming stages,
# sleep and wake on the virtual backlight, not just the value on the tile.
check(restored 240x240 [=[
drag 120,8 120,125 300
wait 350
expect "Через 15 с" :visible
wait 16000
expect backlight 107
tap 216,23
wait 300
expect "Настройки" :hidden
wait 8900
expect backlight 96
wait 4200
expect backlight 37
wait 3000
expect backlight 0
tap 120,160
wait 200
expect backlight 107
]=] --profile "${root}/profile" --headless)

# Hit targets by physical position after changing resolution in both directions.
# Typing under the shade must not edit the document behind it.
check(document 480x480 [=[
> app launch word
wait 500
tap @text
key Shortcut+A
type "Проверка"
expect @text "Проверка"
drag 240,6 240,105 230
wait 300
expect "Настройки" :visible
type "abc"
expect @text "Проверка"
tap 542,135
expect "Время до сна" :visible
mode device
wait 350
expect "Время до сна" :visible
tap 390,208
expect "Через 10 мин" :visible
tap 434,108
expect "Время до сна" :visible
key Escape
wait 150
expect "Через 10 мин" :visible
mode desktop
wait 350
expect "Через 10 мин" :visible
tap 550,42
wait 320
expect "Настройки" :hidden
expect @text "Проверка"
]=] --ephemeral --desktop-scale 125)

# Shorten the normal 30/45/60 s thresholds for a deterministic wake test.
file(MAKE_DIRECTORY "${root}/flash/system")
file(WRITE "${root}/flash/system/config.yml" [=[
display:
  brightness: 100
power:
  auto_sleep: true
  nudge_timeout: 2
  dim_timeout: 4
  sleep_timeout: 6
]=])
check(wake 480x480 [=[
expect backlight 100
wait 2300
expect backlight 90
wait 2000
expect backlight 35
wait 2000
expect backlight 0
tap 240,260
wait 200
expect backlight 100
drag 240,8 240,240 300
wait 320
expect "Через 6 с" :visible
tap "Автосон"
tap 240,350
wait 7100
expect "Настройки" :hidden
expect backlight 100
]=] --extra-data "${root}/flash" --ephemeral --headless)
