#!/bin/zsh
set -euo pipefail
cd "${0:A:h}"
git submodule update --init --recursive
cmake -S psprecomp -B psprecomp/build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build psprecomp/build --target allegrexrecomp -j 4
mkdir -p port/gen
if [[ ! -f port/gen/recomp_funcs.c || EBOOT.BIN -nt port/gen/recomp_funcs.c || port/hooks.txt -nt port/gen/recomp_funcs.c || port/fixes.txt -nt port/gen/recomp_funcs.c || port/siteload.txt -nt port/gen/recomp_funcs.c ]]; then
    psprecomp/build/tools/allegrexrecomp/allegrexrecomp emit EBOOT.BIN port/gen recomp --hooks port/hooks.txt --fixes port/fixes.txt --switches port/switches.txt --fps30 port/fps30.txt --siteload port/siteload.txt
fi
cmake -S port/macos -B port/build-macos -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$(brew --prefix)"
cmake --build port/build-macos --target psp2i -j 4
