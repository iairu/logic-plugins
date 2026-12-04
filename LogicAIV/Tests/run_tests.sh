#!/bin/sh
# Builds and runs the offline DSP measurements. Needs only a C++17 compiler.
set -e
cd "$(dirname "$0")"
CXX="${CXX:-c++}"
mkdir -p build
"$CXX" -std=c++17 -O2 -Wall -Wextra -Wno-unknown-pragmas \
  -I shim -I ../Shared/AudioUnit/Support \
  dsp_tests.cpp -o build/dsp_tests
./build/dsp_tests
