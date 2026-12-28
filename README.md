# 🏗️ Under construction 🏗️
Intention:

- Torrent client with a terminal interface, think of htop but for Torrents
- Practically usable
- Lightweight
- Cool personal project, learn some new stuff; parsing, networking, complex file I/O, handling potentially malicious interactions, practical coding with AI for larger projects.

Ideas:

- Header only, just use ccache and avoid duplication over header/implementation. Or avoid the header/implementation split by using the fancy new modules from C++20.
- Everything formatted with astyle
- Tests for as much as possible (test_*)
- Develop small experiments (exp_*) first and then combine with main code.

# 📝 The plan 📝
## ✅ Phase 1 (Data and parsing)
- ✅ Bencode parsing
- ✅ Compute SHA-1 info hash for the Arch Linux .torrent file

## ✅ Phase 2 (Networking 1)
- ✅ HTTP interface for making GET requests to trackers
- ✅ Implement tracker protocol
- ✅ Peer list parser

## ✅ Intermezzo
- ✅ Check for security problems
- ✅ Move tests to Boost test
- ✅ Move from .sh files to CMake

## ✅ Phase 3 (Networking 2)
- ✅ TCP connections with single peer
- ✅ BitTorrent handshake protocol
- ✅ Bitfield Exchange
- ✅ Request/response loop, request blocks receive data
- ✅ Piece assembly

File I/O for assembled pieces remains Phase 4.

## ✅ Phase 4 (Everything else core related)
- ✅ File I/O
- ✅ Strategy for picking which pieces to download (random, first available, rarest first)
- ✅ Single-peer download to disk with resume scan; parallel multi-peer download deferred to Phase 6

## ✅ Phase 5 (Interface, FTXUI)
- ✅ TUI Layout design
- ✅ Render loop
- ✅ `torrenttop` CLI: `torrenttop <file.torrent> <output_dir> [--strategy rarest|sequential|random] [--seed N]`; keys `q` quit, `r` re-announce, `p` pause rendering; `Ctrl-C`/`SIGTERM` exit cleanly
- ✅ `r` re-announces between runs only (it does not interrupt an in-flight download); `p` pauses rendering only (the worker continues); `Ctrl-C`/`SIGTERM` set a stop flag collected by a `sigwait()` thread (FTXUI's own handlers are blocked); the worker parks between runs until `r` or the tracker's `min_interval` elapses
- ✅ Headless smoke test (`exp_tui_smoke`) driving the controller against a local tracker + mock peer

## Phase 6 (Networking 3)
- 6a Multi-peer + seeding
- 6b DHT
- 6c Protocol Encryption (MSE/PE)

# 🔨 Build 🔨
Requires GCC or Clang, CMake ≥ 3.28, FTXUI and Boost (the unit tests use [Boost.Test](https://www.boost.org/doc/libs/release/libs/test/), linked; requires `libboost_unit_test_framework`, e.g. package `libboost-test-dev`).

```sh
cmake -S . -B build
cmake --build build -j
ctest --test-dir build   # runs the 14 test_* executables from their phase dirs
```

Binaries land in `build/bin`; run them from their phase dir (`exp_read_torrent` reads a relative `.torrent` path). The full gate is `bash check.sh`. Fuzzing: `bash phase1/fuzzer_run.sh` (Clang, libFuzzer; extra args like `-max_total_time=30` are passed through).

Manual smoke test for the TUI (requires a TTY and a `.torrent` with a reachable `http://` tracker):

```sh
./build/bin/torrenttop phase1/archlinux-2026.10.01-x86_64.iso.torrent /tmp/tt_out
```

Confirm progress advances, terminal resize works, and `q` / `Ctrl-C` exits cleanly. The headless equivalent (`exp_tui_smoke`) runs in `bash check.sh`.

