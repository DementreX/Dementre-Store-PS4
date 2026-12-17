#!/bin/sh
# Basic preflight only. It does not compile or package a PS4 binary.
set -eu
if [ -z "${OO_PS4_TOOLCHAIN:-}" ]; then
  echo 'Missing OO_PS4_TOOLCHAIN: set it to your installed OpenOrbis SDK directory.' >&2
  exit 1
fi
sdk=$OO_PS4_TOOLCHAIN
missing=0
for p in include lib samples/SDL2/Makefile; do
  if [ ! -e "$sdk/$p" ]; then echo "Missing SDK component: $sdk/$p" >&2; missing=1; fi
done
for c in clang clang++ ld.lld; do
  if ! command -v "$c" >/dev/null 2>&1; then echo "Missing compiler tool: $c" >&2; missing=1; fi
done
if [ "$missing" -ne 0 ]; then exit 1; fi
printf '%s\n' 'Basic SDK paths present. Target libraries, ABI, linker, packaging and actual console execution are not verified.'
