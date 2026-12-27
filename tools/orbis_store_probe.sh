#!/usr/bin/env bash
# Integrate the actual SDL frontend and store core against Orbis static dependencies.
# Experimental target without libtorrent or direct installation.
set -euo pipefail
sdk="$(realpath "$OO_PS4_TOOLCHAIN")"
root="$(realpath build-orbis-probe)"
out="$root/store"
mkdir -p "$out"
data="$root/data/deps"
xml="$root/xml/deps"
webp="$root/webp/deps"
net="$root/net/deps"
for lib in "$webp/lib/libwebpdecoder.a" "$data/lib/libsqlite3.a" "$data/lib/libjson-c.a" "$xml/lib/libxml2.a" "$net/lib/libcurl.a" "$net/lib/libssl.a" "$net/lib/libcrypto.a"; do
 test -s "$lib"
done
version="$(sed -nE 's/^project\(DementreStore VERSION ([0-9]+\.[0-9]+\.[0-9]+) LANGUAGES CXX\)$/\1/p' CMakeLists.txt)"
test -n "$version"
read -r track sfo extra < ps4/release.version
[[ -z "$extra" && "$sfo" =~ ^[0-9]{2}\.[0-9]{2}$ ]] || { echo "Invalid APP_VER" >&2; exit 1; }
boot="$version"
if [[ "$track" != stable ]]; then
 [[ "$track" =~ ^(alpha|beta)\.[1-9][0-9]{0,3}$ ]] || { echo "Invalid preview channel" >&2; exit 1; }
 version="$version-$track"
 boot="${track#alpha.}"
fi
if [[ "${GITHUB_REF_TYPE:-}" == tag && "${GITHUB_REF_NAME:-}" != "v$version" ]]; then
 echo "Preview tag does not match package version" >&2
 exit 1
fi
printf '%s\n' "$version" > "$out/version.txt"
printf '%s\n' "$sfo" > "$out/sfo-version.txt"
flags=(--target=x86_64-pc-freebsd12-elf -std=c++17 -D_GNU_SOURCE -DDEMENTRE_ORBIS=1
 "-DDEMENTRE_BOOT_LOG=\"/data/Dementre-boot$boot.log\""
 "-DDEMENTRE_GIT_SHA=\"$(git rev-parse HEAD)\"" -O1 -fPIC -funwind-tables -isysroot "$sdk" -isystem "$sdk/include" -isystem "$sdk/include/c++/v1" -isystem "$sdk/include/SDL2"
 "-DDEMENTRE_VERSION=\"$version\"" '-DDEMENTRE_UPDATE_REPO="DementreX/Dementre-Store-PS4"'
 -DDEMENTRE_WEBP=1 -I"$webp/include" -Isrc -I"$data/include" -I"$xml/include/libxml2" -I"$net/include")
objects=()
for src in peer_download access search trust transfer diagnostics native_http platform store site_parser update_proof updater ui_model sdl_frontend; do
 echo "Compile $src.cpp"
 clang++-18 "${flags[@]}" -c "src/$src.cpp" -o "$out/$src.o" 2>&1 | tee "$out/$src.log"
 objects+=("$out/$src.o")
done
llvm-nm-18 "$out/site_parser.o" > "$out/parser-symbols.log"
if grep -q '_GLOBAL__sub_I_site_parser' "$out/parser-symbols.log"; then
 echo "Unexpected pre-main initialization in site_parser.cpp" >&2
 exit 1
fi
# The 0.5.3 converter uses .data as the end of initialized writable data.
# Collect the compiler's .data.* sections after the SDK's own special sections
# have been assigned. Work on a private copy and never change the installed SDK.
linker="$root/preview-link.x"
test "$(grep -Fc '*(.data)' "$sdk/link.x")" = 1
sed 's/\*(\.data)/*(.data .data.*)/' "$sdk/link.x" > "$linker"
# Put .got.plt in RELRO. A split before the process parameter can otherwise
# turn into two identical writable PT_LOAD entries during OELF conversion.
link_flags=(-m elf_x86_64 -pie -z now --script "$linker" --eh-frame-hdr)
ld.lld-18 "${link_flags[@]}" \
 -L"$sdk/lib" "${objects[@]}" "$sdk/lib/crt1.o" \
 --start-group "$webp/lib/libwebpdecoder.a" "$data/lib/libsqlite3.a" "$data/lib/libjson-c.a" "$xml/lib/libxml2.a" \
 "$net/lib/libcurl.a" "$net/lib/libssl.a" "$net/lib/libcrypto.a" --end-group \
 -lc -lkernel -lc++ -lm -lSceNet -lSceNetCtl -lSceHttp -lSceSsl -lSceUserService -lSceVideoOut \
 -lSceAudioOut -lScePad -lSceSysmodule -lSceFreeType -lSDL2 -lSDL2_image \
 -o "$out/store.elf" 2>&1 | tee "$out/link.log"
"$sdk/bin/linux/create-fself" -in="$out/store.elf" -out="$out/store.oelf" \
 --eboot "$out/eboot.bin" --paid 0x3800000000000011
test -s "$out/eboot.bin"
file "$out/store.elf" "$out/store.oelf" "$out/eboot.bin" | tee "$out/formats.txt"
echo 'Actual core + SDL frontend: LINKED; outbound P2P experimental; installer absent; hardware NOT TESTED' | tee "$out/status.txt"
# The read-only inventory diagnostic is a separate application. No AppInstUtil
# import or initializer is added to the storefront process.
probe="$root/inventory"
mkdir -p "$probe"
clang++-18 "${flags[@]}" -c ps4/inventory_probe.cpp -o "$probe/inventory.o" 2>&1 | tee "$probe/compile.log"
ld.lld-18 "${link_flags[@]}" \
 -L"$sdk/lib" "$probe/inventory.o" "$out/platform.o" "$out/access.o" "$sdk/lib/crt1.o" \
 "$data/lib/libjson-c.a" -lc -lkernel -lc++ -lm -lSceNet -lSceNetCtl -lSceUserService -lSceVideoOut \
 -lSceAudioOut -lScePad -lSceSysmodule -lSceAppInstUtil -lSceFreeType -lSDL2 -lSDL2_image \
 -o "$probe/store.elf" 2>&1 | tee "$probe/link.log"
"$sdk/bin/linux/create-fself" -in="$probe/store.elf" -out="$probe/store.oelf" \
 --eboot "$probe/eboot.bin" --paid 0x3800000000000011
