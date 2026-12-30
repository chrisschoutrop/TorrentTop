# CMake Transition Plan

Goal: replace `phase1/compile_run.sh`, `phase2/compile_run.sh` and `phase1/fuzzer_run.sh` with a single top-level CMake build that reproduces current behavior **exactly** (same 8 executables, same compiler flags, same sanitizers, same runtime working-directory requirements). `check.sh` becomes the CMake-driven gate.

## Current state (facts to preserve)

- Header-only project; each executable is a single `.cpp` file including local headers + Boost (`boost/asio`, `boost/hash2` — both header-only, system-installed).
- 8 targets with these exact names:
  - phase1: `test_BencodeParser`, `exp_sha_hash`, `exp_read_torrent`
  - phase2: `phase2`, `test_HttpTransport`, `test_TrackerClient`, `exp_boost_asio`, `exp_announce`
- Flags today (GCC, see [`compile_run.sh`](phase1/compile_run.sh:5)): `-O0 -g3 -std=c++23 -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror -fsanitize=address,undefined -fno-omit-frame-pointer`
- Fuzzer (clang, see [`fuzzer_run.sh`](phase1/fuzzer_run.sh:2)): `-DFUZZER=1 -std=c++23 -Wall -Wextra -Wpedantic -g -O3 -fsanitize=fuzzer,address,signed-integer-overflow` on `test_BencodeParser.cpp`; runs against `fuzzer_corpus/` with `-jobs=$(nproc)`. The file guards its `main()` behind `#ifndef FUZZER`.
- CWD dependencies: [`exp_read_torrent.cpp`](phase1/exp_read_torrent.cpp:77) reads `archlinux-2026.10.01-x86_64.iso.torrent` via **relative path**; the shell scripts `cd` into the phase dir before running. Tests use [`local_test_server.hpp`](phase2/local_test_server.hpp:16) (no file deps), but keep per-phase CWD for parity anyway.
- [`check.sh`](check.sh:51) runs both compile_run scripts under `timeout 120s`. Known bug there: with `set -e` the first failing script aborts the whole gate and `$?` after `timeout` is always 0 — fix while replacing those lines (see Step 4).
- No changes needed to [`.gitignore`](.gitignore) (already covers `build/`, `CMakeFiles/`, `CMakeCache.txt`, `compile_commands.json`) or to the `PRUNE_DIRS` in [`check.sh`](check.sh:7) (already excludes build dirs from astyle/cppcheck).

## Design decisions (fixed — do not revisit during implementation)

1. **One top-level `CMakeLists.txt`** at repo root. No per-phase subdirectory CMake files (8 one-file executables; flat is simpler).
2. **Target names = current binary names exactly** (no renames), so README/TODO references stay valid. Binaries land in `build/bin` via `RUNTIME_OUTPUT_DIRECTORY`.
3. **Boost**: `find_package(Boost REQUIRED)`; link header-only usage through the imported target `Boost::headers` (requires CMake ≥ 3.25 — set `cmake_minimum_required(VERSION 3.28)`). Fallback if system CMake is older: `target_include_directories(... SYSTEM PUBLIC ${Boost_INCLUDE_DIRS})`.
4. **Flags**: warning flags `-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror` apply to all targets (guard with compiler check for GNU/Clang). Option `TORRENTTOP_ASAN`, default **ON**: when ON, add `-O0 -g3 -fsanitize=address,undefined -fno-omit-frame-pointer` to every target — this reproduces the current scripts byte-for-byte. When OFF: no sanitizer flags, standard `CMAKE_BUILD_TYPE` behavior (default to `Debug` if unset).
5. **ctest**: `enable_testing()`; `add_test` for the 3 `test_*` executables only, each with `WORKING_DIRECTORY` set to its source dir (`phase1/` or `phase2/`). Experiments and `phase2` are buildable but **not** in ctest — `exp_announce` hits live network (`opentracker.i2p.rocks`) and must stay out of default test runs.
6. **Fuzzer**: option `TORRENTTOP_BUILD_FUZZERS`, default OFF. When ON: require Clang/AppleClang (else `FATAL_ERROR`), add target `fuzz_bencode_parser` from `phase1/test_BencodeParser.cpp` with `-DFUZZER=1 -O3 -g -fsanitize=fuzzer,address,signed-integer-overflow`. This target must **not** inherit the ASan flags from decision 4 (no mixing sanitizers in one binary).
7. **No source changes**: this task edits no `.cpp`/`.hpp` files. CWD needs are solved via ctest `WORKING_DIRECTORY`, script `cd`s, and `RUNTIME_OUTPUT_DIRECTORY` — never by editing code.

## Steps

### Step 1 — Create top-level `CMakeLists.txt`
Implement decisions 1–4: project setup (`project(TorrentTop CXX)`, `CMAKE_CXX_STANDARD 23` REQUIRED), Boost discovery, warning flags, `TORRENTTOP_ASAN` option with the exact flag strings above, `RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin`, and one `add_executable` per target (8 total, sources are the single `.cpp` files listed in "Current state"). Also set `CMAKE_EXPORT_COMPILE_COMMANDS ON`.
**Verify:** `cmake -S . -B build && cmake --build build -j` produces all 8 binaries in `build/bin`; running each from its phase dir (`cd phase1 && ../bin/test_BencodeParser`, etc.) exits 0 with the same output as today.

### Step 2 — Wire ctest
Add `enable_testing()` + the 3 `add_test` entries per decision 5 (with `WORKING_DIRECTORY`).
**Verify:** `ctest --test-dir build` → 3/3 pass.

### Step 3 — Fuzzer target + rewrite `phase1/fuzzer_run.sh`
Add the `fuzz_bencode_parser` target per decision 6, then reduce [`fuzzer_run.sh`](phase1/fuzzer_run.sh:2) to a thin wrapper that: configures a separate build dir (`build-fuzz`) with `-DCMAKE_CXX_COMPILER=clang -DTORRENTTOP_BUILD_FUZZERS=ON`, builds the fuzz target, ensures `fuzzer_corpus/` exists, and runs `./build-fuzz/bin/fuzz_bencode_parser fuzzer_corpus -jobs=$(nproc)`.
**Verify:** `bash phase1/fuzzer_run.sh` completes a short fuzz session without errors.

### Step 4 — Update `check.sh`
Replace the two compile_run invocations (lines 51–59) with: one configure+build (`cmake -S . -B build && cmake --build build -j`), then run each of the 8 binaries from its source dir under `timeout 120s`, using proper error handling so a failure is reported and the script exits non-zero without being aborted early by `set -e` (pattern: `if ! timeout 120s bash -c "cd phaseX && ../bin/<target>"; then echo "ERROR in <target>" >&2; exit 1; fi`). Keep the astyle/cppcheck/hex-code/forbidden-function sections untouched.
**Verify:** `bash check.sh` passes end-to-end from a clean tree.

### Step 5 — Delete old scripts
Remove `phase1/compile_run.sh` and `phase2/compile_run.sh` (fuzzer_run.sh is rewritten in Step 3, not deleted). Confirm nothing else references them (`grep -r compile_run .`).

### Step 6 — Update `README.md`
Mark the Intermezzo item "Move from .sh files to CMake" as ✅ and add a short Build section: `cmake -S . -B build`, `cmake --build build -j`, `ctest --test-dir build`, plus a one-liner about `phase1/fuzzer_run.sh`.

### Step 7 — Final verification + commit
- `bash check.sh` passes (full gate)
- `ctest --test-dir build` → 3/3
- `bash phase1/fuzzer_run.sh` runs cleanly
- `git add -A && git commit -m "Replace compile_run.sh scripts with CMake build"` — **commit only, no push**

## Gotchas for the implementing agent

- Do not rename targets or move source files; parity of binary names and locations is intentional.
- `exp_read_torrent` hardcodes a relative `.torrent` path → it must always run with CWD=`phase1/`.
- `-Werror` is on: if new warnings appear after migration, that is environment drift — do **not** silence them by editing sources in this task; report instead.
- Never mix the fuzzer sanitizer set and the ASan/UBSan set in one binary (separate target + separate build dir).
- Keep the 120 s per-binary timeout in `check.sh` — tests spin up local servers and threads.
