#!/usr/bin/env bash
# Thin wrapper around the CMake fuzz target (see cmake_transition.md, Step 3).
set -euo pipefail

SCRIPT_DIR=$( cd -- "$( dirname -- "${BASH_SOURCE[0]}" )" &> /dev/null && pwd )
cd ${SCRIPT_DIR}

cmake -S .. -B build-fuzz -DCMAKE_CXX_COMPILER=clang -DTORRENTTOP_BUILD_FUZZERS=ON
cmake --build build-fuzz --target fuzz_bencode_parser -j
mkdir -p fuzzer_corpus

# Extra arguments (e.g. -max_total_time=30) are passed through to libFuzzer.
./build-fuzz/bin/fuzz_bencode_parser fuzzer_corpus -jobs=$(nproc) "$@"
