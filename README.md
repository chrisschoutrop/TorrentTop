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
- ✅ `torrenttop` CLI: `torrenttop <file.torrent> <output_dir> [--strategy rarest|sequential|random] [--seed N] [--listen-port N] [--max-peers N] [--no-seed]`; keys `q` quit, `r` re-announce, `p` pause rendering; `Ctrl-C`/`SIGTERM` exit cleanly
- ✅ `r` re-announces between runs only (it does not interrupt an in-flight download); `p` pauses rendering only (the worker continues); `Ctrl-C`/`SIGTERM` set a stop flag collected by a `sigwait()` thread (FTXUI's own handlers are blocked); the worker parks between runs until `r` or the tracker's `min_interval` elapses
- ✅ Headless smoke test (`exp_tui_smoke`) driving the controller against a local tracker + mock peer

## Phase 6 (Networking 3)
- ✅ 6a Multi-peer + seeding: thread-per-peer `MultiPeerSession` with block-level `PieceState`, pipelining, and endgame duplicates; `SeedServer` serves completed torrents on `--listen-port` (default 6881) with keep-alives; `--max-peers N` (1–16, default 4) selects the multi-peer path, `--no-seed` disables seeding; a completed torrent with seeding enabled enters the `"seeding"` state (green in the TUI, uploaded bytes shown) instead of parking as `"complete"`
- ✅ 6b DHT (BEP 5): iterative `ping`/`find_node`/`get_peers`/`announce_peer` over UDP with a Kademlia routing table, bootstrapped from the torrent's `nodes` plus hardcoded public bootstrap nodes; DHT peers are merged after tracker peers (deduplicated by `ip:port`) and seeding announces to the DHT; `--no-dht` disables it, and private torrents (BEP 27 `info.private = 1`) never use the DHT
- ✅ 6c Protocol Encryption (MSE/PE): RC4 stream cipher with 768-bit Diffie–Hellman key exchange and SHA-1 key derivation, negotiated before the BitTorrent handshake; `EncryptionMode` disabled/preferred/required (default preferred, falling back to plaintext on a fresh connection) via `--encryption`, applied to downloads, multi-peer sessions, and seeding; `exp_encrypted` exercises a required-encryption download from a seed

# 🔨 Build 🔨
Requires GCC or Clang, CMake ≥ 3.28, FTXUI and Boost (the unit tests use [Boost.Test](https://www.boost.org/doc/libs/release/libs/test/), linked; requires `libboost_unit_test_framework`, e.g. package `libboost-test-dev`).

```sh
cmake -S . -B build
cmake --build build -j
ctest --test-dir build   # runs the 22 test_* executables from their phase dirs
```

Binaries land in `build/bin`; run them from their phase dir (`exp_read_torrent` reads a relative `.torrent` path). The full gate is `bash check.sh`. Fuzzing: `bash phase1/fuzzer_run.sh` (Clang, libFuzzer; extra args like `-max_total_time=30` are passed through).

Manual smoke test for the TUI (requires a TTY and a `.torrent` with a reachable `http://` tracker):

```sh
./build/bin/torrenttop phase1/archlinux-2026.10.01-x86_64.iso.torrent /tmp/tt_out
```

Confirm progress advances, terminal resize works, and `q` / `Ctrl-C` exits cleanly. The headless equivalent (`exp_tui_smoke`) runs in `bash check.sh`.

