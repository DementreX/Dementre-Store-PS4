#!/usr/bin/env bash
# Compile and link a diagnostic only. Never label the result as a store PKG.
set -euxo pipefail
test -n "$OO_PS4_TOOLCHAIN"
sdk="$(realpath "$OO_PS4_TOOLCHAIN")"
out=build-orbis-probe
mkdir -p "$out"
test -f "$sdk/link.x"
test -f "$sdk/lib/crt1.o"
test -d "$sdk/include/c++/v1"
clang++ --version
ld.lld --version
flags=(--target=x86_64-pc-freebsd12-elf -std=c++17 -D_GNU_SOURCE -fPIC -funwind-tables -isysroot "$sdk" -isystem "$sdk/include" -isystem "$sdk/include/c++/v1" -isystem "$sdk/include/SDL2")
clang++ "${flags[@]}" -c ps4/probe.cpp -o "$out/probe.o"
ld.lld -m elf_x86_64 -pie --script "$sdk/link.x" --eh-frame-hdr -L"$sdk/lib" "$out/probe.o" "$sdk/lib/crt1.o" -lc -lkernel -lc++ -lSceUserService -lSceVideoOut -lSceAudioOut -lScePad -lSceSysmodule -lSceFreeType -lSDL2 -lSDL2_image -o "$out/probe.elf"
"$sdk/bin/linux/create-fself" -in="$out/probe.elf" -out="$out/probe.oelf" --eboot "$out/eboot.bin" --paid 0x3800000000000011
test -s "$out/eboot.bin"
file "$out/probe.elf" "$out/probe.oelf" "$out/eboot.bin" | tee "$out/formats.txt"
# Additional ABI compile probes for the actual UI model and SDL frontend.
for src in src/ui_model.cpp src/sdl_frontend.cpp; do
 name="$(basename "$src" .cpp)"
 if clang++ "${flags[@]}" -DDEMENTRE_ORBIS=1 -Isrc -c "$src" -o "$out/$name.o" >"$out/$name.log" 2>&1; then
   echo "$src: COMPILED" | tee -a "$out/port-status.txt"
 else
   echo "$src: FAILED (see log)" | tee -a "$out/port-status.txt"
 fi
done
