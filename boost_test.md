# Boost.Test Migration Plan

Goal: convert the 3 hand-rolled unit-test executables to **Boost.Test** (linked against `libboost_unit_test_framework`), keeping everything else — target names, CMake layout, ctest wiring, fuzzer target, [`check.sh`](check.sh) gate — working unchanged. **Zero changes to production headers** ([`phase1/BencodeParser.hpp`](phase1/BencodeParser.hpp), [`phase2/HttpTransport.hpp`](phase2/HttpTransport.hpp), [`phase2/TrackerClient.hpp`](phase2/TrackerClient.hpp)) and to [`phase2/local_test_server.hpp`](phase2/local_test_server.hpp). The only CMake edits are adding the Boost.Test component and linking it into the 3 test targets (decision 5).

## Current state (facts — verified, do not re-derive)

| File | Test class | Cases (constructor order = case list) | Notes |
|---|---|---|---|
| [`phase1/test_BencodeParser.cpp`](phase1/test_BencodeParser.cpp:6) | `test_Parser` | 10 (`test_integers`, `test_bytes`, `test_list`, `test_dict`, `test_parse`, `test_integer_invalid`, `test_bytes_invalid`, `test_parse_invalid`, `test_element_limit`, `test_random_inputs`) | static helpers `convert_string_to_bytes`, `convert_strings_to_bytes`, `span_equals_string` (lines 22–51) are shared by several cases; file is also the libFuzzer target source ([`CMakeLists.txt`](CMakeLists.txt:100)); **`test_element_limit` reads private `Parser::m_max_elements` via `friend class test_Parser;`** ([`phase1/BencodeParser.hpp`](phase1/BencodeParser.hpp:146)) |
| [`phase2/test_HttpTransport.cpp`](phase2/test_HttpTransport.cpp:17) | `test_HttpTransport` | 25 (see constructor, lines 20–47) | uses `local_test_server.hpp`; async cases spin threads/timeouts — keep the 120 s per-binary timeout in [`check.sh`](check.sh:58) |
| [`phase2/test_TrackerClient.cpp`](phase2/test_TrackerClient.cpp:16) | `test_TrackerClient` | 33 (see constructor, lines 19–54; `make_announce_body`, line 1116, is a helper, not a case) | uses `local_test_server.hpp`; several cases assert on exception messages (`e.what()`) |

Verified facts:
- All assertions are raw `assert(...)`: **322 total** (53 / 111 / 158 per file). Every `std::cout` in these files is one of the 38 hex-code probes below — there are no other cout uses.
- Each probe is immediately followed by a trailing `assert(exceptionThrown)` or `assert(!threw)`, so **a firing probe already aborts the run today**. Converting to `BOOST_FAIL` changes *how* failure is reported (per-case Boost report instead of process abort), not pass/fail outcomes.
- All three files end with `#ifndef FUZZER … int main() { <Class> test; return 0; } #else extern "C" int LLVMFuzzerTestOneInput(...) #endif` (e.g. [`phase1/test_BencodeParser.cpp`](phase1/test_BencodeParser.cpp:546)). The fuzzer target compiles the phase-1 file with `-DFUZZER=1` and links only `Boost::headers` ([`CMakeLists.txt`](CMakeLists.txt:96)–[110](CMakeLists.txt:110)); [`phase1/fuzzer_run.sh`](phase1/fuzzer_run.sh) drives it.
- Hex-code probes are checked for uniqueness by [`check_hex_codes.py`](check_hex_codes.py), invoked from [`check.sh`](check.sh:41). It scans string literals for `#<6hex>` prefixes (duplicates fail) and requires every `throw <Type>("...")` literal to carry one. The 4 throw statements in the test files (`#b53094`, `#10d1df` in [`phase2/test_HttpTransport.cpp`](phase2/test_HttpTransport.cpp:1151); `#f7b3d9`, `#8d3c91` in [`phase2/test_TrackerClient.cpp`](phase2/test_TrackerClient.cpp:963)) must survive verbatim.
- Toolchain (verified on this machine): g++ 15.2.0, CMake 4.2.3, Boost 1.90 with **both** `/usr/include/boost/test/included/unit_test.hpp` and `libboost_unit_test_framework.so` installed — no install step needed; Step 0's check is a formality.
- [`check.sh`](check.sh) additionally enforces: astyle allman/tabs (line 5), cppcheck with suppressions incl. `assertWithSideEffect` (lines 31–38), and a forbidden-C-function regex that bans raw `new(`/`delete(` in `.cpp/.hpp` (line 44). Migrated code must stay compliant.
- [`CMakeLists.txt`](CMakeLists.txt:25) already does `find_package(Boost REQUIRED)` (config mode, `Boost::headers`) and links `${TORRENTTOP_BOOST_TARGET}` into all 8 targets via the foreach at lines 75–84; ctest entries with phase-dir working directories are at lines 87–93.

## Design decisions (fixed — do not revisit during implementation)

1. **Linked Boost.Test, fuzzer-guarded.** Each test file stays a single `.cpp` executable; `main()` comes from `libboost_unit_test_framework`. Pattern per file:
   ```cpp
   #include "TrackerClient.hpp"                 // existing includes stay first, unchanged

   #ifndef FUZZER
   #define BOOST_TEST_MODULE <module_name>      // = target name, e.g. test_BencodeParser
   #include <boost/test/unit_test.hpp>          // macros only; main() provided by the linked library

   class test_TrackerClient { /* existing static methods, converted per decisions 2–4 */ };

   BOOST_AUTO_TEST_SUITE(TrackerClient)
   BOOST_AUTO_TEST_CASE(percent_encode_unreserved_punctuation) { test_TrackerClient::test_percent_encode_unreserved_punctuation(); }
   /* one thin wrapper per case, in constructor order */
   BOOST_AUTO_TEST_SUITE_END()
   #endif  // !FUZZER

   #ifdef FUZZER
   extern "C" int LLVMFuzzerTestOneInput(...) { /* byte-for-byte unchanged */ }
   #endif
   ```
   The **entire Boost.Test section is wrapped in `#ifndef FUZZER`** so the libFuzzer build references no Boost.Test symbols and never links the framework (avoids a duplicate-`main` clash with `-fsanitize=fuzzer`). Delete the old hand-written `int main()`; keep the `LLVMFuzzerTestOneInput` blocks byte-for-byte.
2. **Keep the test classes and their static methods — do NOT delete or flatten them.** Each existing static `test_*()` method becomes one `BOOST_AUTO_TEST_CASE(<same_name>)` that is a **thin wrapper delegating to the unchanged static method**, in constructor order, inside a single suite per file (`BencodeParser`, `HttpTransport`, `TrackerClient`). Delete only: the class constructor and `int main()`. Rationale:
   - [`phase1/BencodeParser.hpp`](phase1/BencodeParser.hpp:146) declares `friend class test_Parser;` — renaming or deleting the class forces a production-header edit, which is out of scope. Keeping the name means **zero production diff**.
   - Shared static helpers (`convert_string_to_bytes`, etc.) keep working as-is with no access-specifier changes.
   Parity check: exactly 10 / 25 / 33 `BOOST_AUTO_TEST_CASE` entries after migration, in constructor order.
3. **Assertion mapping — uniform and minimal:**
   - Every `assert(cond)` → `BOOST_REQUIRE(cond)`. No exceptions (uniform; REQUIRE's abort-on-failure matches assert semantics better than CHECK). This includes asserts inside loops over invalid inputs and asio `assert(!ec)`.
   - **Do not** rewrite the existing try/catch + bool-flag "expect exception" patterns into `BOOST_CHECK_THROW`/`BOOST_REQUIRE_THROW`: many catches are `catch(...)` or `catch (const std::exception&)`, type-based macros would be awkward, and restructuring risks semantic drift. Keep the flag structure; only convert the trailing assert per the first bullet.
   - Cases that inspect thrown messages keep their existing `e.what()` asserts, converted to `BOOST_REQUIRE` as-is.
4. **Hex-code probes become `BOOST_FAIL`, split into two rules by catch type.** `BOOST_FAIL(M)` expands to `BOOST_REQUIRE_MESSAGE(false, M)`, which on failure throws `boost::test_tools::exception` (derives from `std::runtime_error`). That exception is **swallowed** by an enclosing `catch(...)`, `catch (const std::exception&)`, or `catch (const std::runtime_error&)` — so:
   - **Rule B (direct replacement)** — probe sits in a try whose catch cannot swallow it (`catch (const std::invalid_argument&)`, `catch(const std::system_error& e)`), or inside a catch body with no enclosing try. Replace the cout line in place, keeping the hex literal verbatim and concatenating dynamic parts:
     ```cpp
     // was: std::cout << "#d994f9: connect to " << port << " unexpectedly succeeded" << std::endl;
     BOOST_FAIL(std::string("#d994f9: connect to ") + std::to_string(port) + " unexpectedly succeeded");
     ```
   - **Rule C (flag + post-try fail)** — probe sits in a try whose catch WOULD swallow it. Set a flag instead of printing, then `BOOST_FAIL` after the try/catch:
     ```cpp
     // was: ... std::cout << "#e29e5d: " << inputs_strings[i] << std::endl; } catch(...) { exceptionThrown = true; } assert(exceptionThrown);
     bool unexpectedSuccess = false;
     try
     {
         Parser P(inputs[i]);
         BencodeValue result = P.parse_integer();
         unexpectedSuccess = true;
     }
     catch(...)
     {
         exceptionThrown = true;
     }
     if (unexpectedSuccess) BOOST_FAIL(std::string("#e29e5d: ") + inputs_strings[i]);
     BOOST_REQUIRE(exceptionThrown);
     ```
   **Complete site list (verified by grep — re-verify line numbers with `grep -n 'std::cout << "#' <file>` before editing, they may shift as you work top-down):**

   | File | Rule C sites (swallowing catch) | Rule B sites (direct) |
   |---|---|---|
   | [`phase1/test_BencodeParser.cpp`](phase1/test_BencodeParser.cpp:324) | 324 `#e29e5d` (`catch(...)`), 363 `#46188c` (`catch(...)`), 438 `#0a9e8b` (`catch(...)`), 477 `#5d8f2a` (`catch (const std::exception& e)`) | — |
   | [`phase2/test_HttpTransport.cpp`](phase2/test_HttpTransport.cpp:161) | 161 `#c644a3` (`catch(...)`), 247 `#cea6a9` (`catch(...)`), 652 `#fd4b6c` (`catch(const std::runtime_error& e)`) | 289, 304, 318, 336, 360, 389, 408 (all `catch (const std::invalid_argument&)`), 562 `#d994f9` (`catch(const std::system_error& e)`) |
   | [`phase2/test_TrackerClient.cpp`](phase2/test_TrackerClient.cpp:211) | 697 `#2f8a4e` (`catch (const std::exception& e)`), 793 `#2f0ac0` (`catch (const std::runtime_error& e)`) | 211, 225, 272, 286, 333, 347, 361, 375, 389, 403, 480, 494, 525, 550, 572, 605, 624, 639, 667, 681 (all `catch (const std::invalid_argument&)`), and **1236** `#075290` — this one is *inside* a catch body (`threw = true;` precedes it) with no enclosing try: direct replacement is safe because the thrown exception propagates out of the handler; message needs `+ e.what()` |

   Totals: 38 probes = 9 Rule C + 29 Rule B. After migration, drop `#include <iostream>` and `#include <cassert>` from any file that no longer uses them (verify with grep first).
5. **Minimal CMake changes.** Target names, sources, flags, ctest entries and working directories stay as-is ([`CMakeLists.txt`](CMakeLists.txt:54)–[93](CMakeLists.txt:93)). Exactly two edits to [`CMakeLists.txt`](CMakeLists.txt):
   - Line 25: `find_package(Boost REQUIRED)` → `find_package(Boost REQUIRED COMPONENTS unit_test_framework)` (config mode still provides `Boost::headers` for asio/hash2, so the existing `${TORRENTTOP_BOOST_TARGET}` logic at lines 29–35 is untouched).
   - After the foreach loop (line 84), add:
     ```cmake
     target_link_libraries(test_BencodeParser PRIVATE Boost::unit_test_framework)
     target_link_libraries(test_HttpTransport PRIVATE Boost::unit_test_framework)
     target_link_libraries(test_TrackerClient PRIVATE Boost::unit_test_framework)
     ```
   The `fuzz_bencode_parser` target must **not** link it (decision 1). No ctest changes: Boost.Test's default runner exits non-zero on failure, so existing `add_test` entries keep working.
6. **Formatting/lint compliance.** New code must pass [`check.sh`](check.sh) as-is: astyle allman + tabs (run the exact `ASTYLE_SETTINGS` from line 5 on touched files), cppcheck clean under its current suppressions, no raw `new(`/`delete(`, unique hex codes.

## Steps

### Step 0 — Baseline capture
- Confirm the framework library is present: `ldconfig -p | grep unit_test_framework` (already verified installed; if ever missing on another machine: `sudo apt install libboost-test-dev`).
- Build and run all three binaries from their phase dirs (`cmake --build build -j`, then e.g. `cd phase1 && ../build/bin/test_BencodeParser`); record exit codes — all must be 0 before migration.

### Step 1 — Migrate [`phase1/test_BencodeParser.cpp`](phase1/test_BencodeParser.cpp) (smallest; establishes the pattern) + CMake edits
- Apply the two `CMakeLists.txt` edits from decision 5 first.
- Restructure per decision 1: wrap all test-case code in `#ifndef FUZZER`, add `BOOST_TEST_MODULE test_BencodeParser` + `<boost/test/unit_test.hpp>` inside that guard, delete constructor and `int main()`, keep class `test_Parser` with its statics (decision 2), convert the 53 asserts to `BOOST_REQUIRE` and the 4 probes per Rule C (all four are Rule C — decision 4 table).
- Add the 10 thin `BOOST_AUTO_TEST_CASE` wrappers in constructor order inside `BOOST_AUTO_TEST_SUITE(BencodeParser)`.
- Keep the trailing `LLVMFuzzerTestOneInput` block byte-for-byte.
- **Verify:** `cmake --build build -j`; `cd phase1 && ../build/bin/test_BencodeParser` → 10/10 pass with Boost.Test output; `ctest --test-dir build -R test_BencodeParser` passes; `bash phase1/fuzzer_run.sh` still configures/builds/runs (proves the FUZZER guard excludes all Boost.Test symbols).

### Step 2 — Migrate [`phase2/test_HttpTransport.cpp`](phase2/test_HttpTransport.cpp)
- Same transformation: module name `test_HttpTransport`, suite `HttpTransport`, all 25 cases in constructor order. Keep `#include "local_test_server.hpp"` and per-case server instances (they are local to each method — no fixture needed). Convert 111 asserts; probes: 3 Rule C + 8 Rule B per the decision-4 table.
- **Verify:** build; run binary from `phase2/` → 25/25 pass under the existing 120 s timeout; ctest entry passes.

### Step 3 — Migrate [`phase2/test_TrackerClient.cpp`](phase2/test_TrackerClient.cpp)
- Same transformation: module name `test_TrackerClient`, suite `TrackerClient`, all 33 cases in constructor order (`make_announce_body` stays a helper, gets no case). Convert 158 asserts; probes: 2 Rule C + 21 Rule B per the decision-4 table (note the special 1236 site).
- **Verify:** build; run binary from `phase2/` → 33/33 pass; ctest entry passes.

### Step 4 — Lint/format pass on the three files
- Run astyle with the exact settings from [`check.sh`](check.sh:5) on the three migrated files (or just run `bash check.sh` and fix what it reports).
- Confirm `python3 check_hex_codes.py` passes (hex codes preserved verbatim in `BOOST_FAIL` messages; the 4 throw statements untouched).

### Step 5 — Full gate + docs
- `bash check.sh` end-to-end from a clean tree (forbidden files, astyle, cppcheck, hex codes, forbidden functions, CMake build, all 8 binaries under timeout).
- `ctest --test-dir build` → 3/3.
- Update [`README.md`](README.md) build section: tests now use Boost.Test (linked; requires `libboost_unit_test_framework`, e.g. package `libboost-test-dev`). Commands unchanged (`cmake -S . -B build`, `ctest --test-dir build`). Optionally tick the "Move to Boost test" item in [`TODO_notes.md`](TODO_notes.md:156).
- **Commit only, no push:** message e.g. "Migrate unit tests to Boost.Test".

## Gotchas for the implementing agent

- `-Werror` is on (with `-Wall -Wextra -Wpedantic -Wshadow -Wconversion`, [`CMakeLists.txt`](CMakeLists.txt:42)): Boost headers come through imported targets' `SYSTEM` includes, so boost-internal warnings are suppressed; if a warning appears *in test code*, fix the code, don't add pragmas.
- Do **not** rename targets or move files — [`check.sh`](check.sh:58) and ctest reference exact binary names/paths.
- The fuzzer target compiles `phase1/test_BencodeParser.cpp` with `-DFUZZER=1`: the `#ifndef FUZZER` wrapper (decision 1) is what keeps that build working — under FUZZER no Boost.Test macro or symbol may be referenced, and `Boost::unit_test_framework` must not be linked into `fuzz_bencode_parser`.
- **Do not delete or rename `class test_Parser`** — [`phase1/BencodeParser.hpp`](phase1/BencodeParser.hpp:146) friended it; `test_element_limit` reads private `Parser::m_max_elements` through that friendship. Same keep-the-class rule applies to the other two files for consistency (decision 2).
- `BOOST_AUTO_TEST_CASE` bodies must not use raw `assert()` — replace all of them, including ones inside loops over invalid inputs.
- Rule C is mandatory at exactly the 9 sites in the decision-4 table: a naive in-place `BOOST_FAIL` there would be swallowed by the enclosing catch and silently pass (decision 4 explains why).
- Async/slow-drip cases rely on real timeouts; do not add per-case Boost.Test timeout settings that shorten the existing 120 s budget.
- If cppcheck flags anything new in migrated code (e.g. macro-related), fix the test code rather than adding suppressions to [`check.sh`](check.sh).
