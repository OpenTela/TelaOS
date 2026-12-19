#!/bin/bash
set -eo pipefail

if [[ $(uname -s) != Darwin ]]; then
    echo 'Этот скрипт запускается на самом Mac.' >&2
    exit 1
fi

# A Rosetta terminal reports x86_64 even on Apple Silicon.
architecture=$(uname -m)
if [[ $architecture == x86_64 && $(sysctl -n hw.optional.arm64 2>/dev/null) == 1 ]]; then
    exec /usr/bin/arch -arm64 /bin/bash "$0"
fi

root=$(cd "$(dirname "$0")/../.." && pwd -P)
build="$root/build/macos-local/$architecture"
app="$build/TelaOS.app"
mkdir -p "$build"

if ! /usr/bin/xcrun --find clang >/dev/null 2>&1 ||
   ! /usr/bin/xcrun --sdk macosx --show-sdk-path >/dev/null 2>&1; then
    echo 'Нужны Apple Command Line Tools. После установки запусти этот файл ещё раз.'
    /usr/bin/xcode-select --install
    exit 1
fi

# Use Homebrew only when a separate dependency prefix has not been supplied.
prefixes=${CMAKE_PREFIX_PATH:-}
if [[ -z $prefixes ]]; then
    brew=$(command -v brew || true)
    if [[ $architecture == arm64 && -x /opt/homebrew/bin/brew ]]; then
        brew=/opt/homebrew/bin/brew
    elif [[ $architecture == x86_64 && -x /usr/local/bin/brew ]]; then
        brew=/usr/local/bin/brew
    fi
    if [[ -z $brew ]]; then
        echo 'Установи Homebrew с https://brew.sh и повтори запуск.' >&2
        echo 'Если CMake и библиотеки уже установлены вручную, задай CMAKE_PREFIX_PATH.' >&2
        exit 1
    fi

    missing=()
    for package in sdl2-compat libpng mbedtls@3; do
        if [[ -z $("$brew" list --versions "$package" 2>/dev/null || true) ]]; then
            missing+=("$package")
        fi
    done
    if ! command -v cmake >/dev/null && [[ ! -x /Applications/CMake.app/Contents/bin/cmake ]]; then
        if [[ -z $("$brew" list --versions cmake 2>/dev/null || true) ]]; then
            missing+=(cmake)
        fi
    fi
    if (( ${#missing[@]} )); then
        echo "Homebrew установит недостающие зависимости: ${missing[*]}"
        HOMEBREW_NO_AUTO_UPDATE=1 "$brew" install "${missing[@]}"
    fi
    export PATH="$("$brew" --prefix)/bin:$PATH"
    prefixes="$("$brew" --prefix sdl2-compat);$("$brew" --prefix libpng);$("$brew" --prefix mbedtls@3)"
fi

cmake=$(command -v cmake || true)
if [[ -z $cmake ]]; then
    cmake=/Applications/CMake.app/Contents/bin/cmake
fi
if [[ ! -x $cmake ]]; then
    echo 'CMake не найден. Добавь его в PATH и повтори запуск.' >&2
    exit 1
fi
ctest="$(dirname "$cmake")/ctest"

jobs=$(sysctl -n hw.logicalcpu)
if (( jobs > 4 )); then
    jobs=4
fi

echo "Сборка TelaOS для $architecture. Журнал: $build/build.log"
{
    "$cmake" -S "$root/sim" -B "$build" -G 'Unix Makefiles' \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES="$architecture" \
        -DCMAKE_PREFIX_PATH="$prefixes" -DBUILD_TESTING=ON &&
    "$cmake" --build "$build" --parallel "$jobs"
} 2>&1 | tee "$build/build.log"

test_status=0
(cd "$build" && "$ctest" --output-on-failure --parallel "$jobs") 2>&1 | tee "$build/test.log" || test_status=$?
if (( test_status )); then
    echo "Есть ошибки в тестах. Для ручной проверки окно всё равно откроется. Журнал: $build/test.log" >&2
fi
echo "Профиль для проверки: $build/profile"
/usr/bin/open "$app" --args --profile "$build/profile"
exit "$test_status"
