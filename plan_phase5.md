# Phase 5 Plan - Terminal user interface

Goal: implement everything listed under "Phase 5 (Interface)" in [`README.md`](README.md:45): a TUI layout design and a render loop, on top of the completed Phases 1-4 core. End state: a single `torrenttop` binary that loads a `.torrent` file, announces to its trackers, downloads to disk through [`DownloadSession`](phase4/DownloadSession.hpp:32), and renders live progress (pieces verified, peer state, errors) in a terminal, with a headless, hermetic test path for all non-terminal logic. Everything must stay hermetic in the default gate (loopback only); the only live-network binary stays opt-in via `TORRENTTOP_LIVE_NETWORK=1`.

## Current state (facts to preserve)

- 17 executables in [`CMakeLists.txt`](CMakeLists.txt:55) (`TORRENTTOP_TARGETS`); `ctest` runs the 10 `test_*` executables; `exp_announce` is excluded from the default gate because it hits a live tracker. 124 `BOOST_AUTO_TEST_CASE`s across the 10 test files.
- [`check.sh`](check.sh:25) gate: astyle -> cppcheck (`--std=c++23`, `--enable=warning,style,performance,portability`, `--error-exitcode=1`) -> `python3 check_hex_codes.py` (all `#<6-hex>` codes unique) -> forbidden-function regex (bans raw `new(`/`delete(`, `sscanf`, etc.) -> CMake build -> runs every binary from its phase dir under `timeout 120s`. Because `style` is enabled with `--error-exitcode=1`, even style findings fail the gate.
- [`DownloadSession`](phase4/DownloadSession.hpp:32) is single-peer, sequential, not thread-safe, and has no progress callback, byte counter, or cancellation hook. It exposes `pieces_verified()`, `have_bitfield()`, `is_complete()`, `scan_existing()`, `download_from_peer(ip, port)`, and `download_from_peers(peers)`. [`DownloadConfig`](phase4/DownloadSession.hpp:22) holds `PeerConfig`, `strategy`, `picker_seed`, `max_corrupt_attempts`.
- [`TrackerClient::announce_all()`](phase2/TrackerClient.hpp:582) takes `std::vector<std::string> announce_urls` and returns an aggregated [`MultiAnnounceResult`](phase2/TrackerClient.hpp:111) (`results`, deduplicated `peers`, `min_interval`). It already deduplicates and caps the URL list internally.
- [`TorrentInfo`](phase3/TorrentInfo.hpp:26) has no `announce` field; [`parse_torrent()`](phase3/TorrentInfo.hpp:156) reads only `piece length`, `pieces`, `name`, `length`, and `files`. Tracker URLs must be extracted in Phase 5 Step 1.
- ncurses is installed (`ncursesw` 6.6, headers at `/usr/include/ncursesw/ncurses.h`); FTXUI is not installed. Use ncurses only.
- [`mock_peer`](phase3/mock_peer.hpp:58) is the hermetic peer for tests; [`exp_download.cpp`](phase4/exp_download.cpp) is the existing hermetic end-to-end demo pattern to mirror.

## Design decisions (fixed - do not revisit during implementation)

- New `phase5/` directory; no changes to Phases 1-4 behavior except the two additive steps (1 and 2).
- ncurses (`ncursesw`) only, via `find_package(Curses REQUIRED)`; fail loudly at configure time if missing. No FTXUI, no other TUI library.
- Single-threaded UI thread + one worker thread. The worker runs announce + download; the UI thread only renders and reads keys. All cross-thread state goes through a mutex-guarded `UiState` snapshot (`UiStateStore`); the worker never touches ncurses, the UI thread never touches sockets.
- Progress via `std::function<void(const DownloadProgress&)>` in [`DownloadConfig`](phase4/DownloadSession.hpp:22). The callback is invoked from the worker thread and must be exception-swallowing (a throwing callback must not kill the download).
- Multi-peer parallelism is deferred (Phase 4 already deferred it); Phase 5 downloads from peers sequentially via `download_from_peers()`.
- Seeding is out of scope; the TUI stops at "complete".
- Tracker glue lives in Phase 5 (Step 3 `DownloadController`), not in `DownloadSession`.
- One-screen fixed layout via a pure `render(state, width, height) -> std::string` function, so layout is unit-testable without a terminal.
- Cancellation is display-only in Phase 5: `q` quits the UI (worker is joined after `endwin()`); `p` pauses rendering only. No mid-download abort hook in `DownloadSession` (that would be a Phase 6 concern).
- Per-step build wiring: each step adds its target to [`CMakeLists.txt`](CMakeLists.txt:55) and, where applicable, a `check.sh` run block, so the gate stays green after every step.

## Steps

### Step 1 - `TorrentInfo` announce URL extraction (additive)

Add `std::vector<std::string> announce_urls;` to [`TorrentInfo`](phase3/TorrentInfo.hpp:26) and populate it in [`parse_torrent()`](phase3/TorrentInfo.hpp:156) from the top-level `announce` (byte string) and `announce-list` (list of tiers, each a list of byte strings) keys:

- Flatten tiers in order, de-duplicate preserving first occurrence.
- Reject wrong types (e.g. `announce` not a byte string, `announce-list` not a list of lists of byte strings), empty URLs, and URLs containing control bytes, each with a fresh `#<6-hex>` code (check uniqueness with `python3 check_hex_codes.py`).
- Absent keys are fine: `announce_urls` stays empty (the TUI then reports "no trackers" instead of crashing).
- Do not touch `info_hash` computation: `announce` keys are top-level, outside the `info` dict, so hashes are unaffected.

Tests in [`phase3/test_TorrentInfo.cpp`](phase3/test_TorrentInfo.cpp): single `announce`; `announce-list` with multiple tiers and duplicates; both keys present; malformed types; empty/control-byte URL; absent keys.

### Step 2 - `DownloadSession` progress callback (additive)

Add to [`DownloadConfig`](phase4/DownloadSession.hpp:22):

```cpp
struct DownloadProgress
{
    size_t pieces_verified = 0;
    size_t piece_count = 0;
    uint64_t bytes_verified = 0; // sum of piece_size() over verified pieces
    uint64_t total_size = 0;
};

std::function<void(const DownloadProgress&)> on_progress;
```

- Fire the callback at download start (after the resume scan, so `bytes_verified` is resume-aware), after each verified piece, and once on failure (before rethrowing).
- Compute `bytes_verified` from `m_have` via `info.piece_size(i)`; do not add a separate byte counter that can drift from `have`.
- Wrap every invocation in `try { ... } catch (...) {}` so a throwing callback cannot abort the download.
- Default-constructed (empty) callback is a no-op; existing tests and `exp_download` are unaffected.

Tests in [`phase4/test_DownloadSession.cpp`](phase4/test_DownloadSession.cpp): callback fires with monotonically increasing `pieces_verified` and ends at `piece_count`; resume case reports pre-existing pieces at start; a throwing callback does not fail the download.

### Step 3 - `phase5/UiState.hpp` + pure `render_ui()` + `DownloadController` + tests

Create `phase5/UiState.hpp` (header-only):

- `struct UiState { std::string torrent_name; std::string state; size_t pieces_verified = 0; size_t piece_count = 0; uint64_t bytes_verified = 0; uint64_t total_size = 0; size_t peer_count = 0; std::string last_error; };` with `state` one of `"idle"`, `"announcing"`, `"downloading"`, `"complete"`, `"error"`, `"stopped"`.
- `std::string format_bytes(uint64_t)` - B/KiB/MiB/GiB with one decimal, e.g. `512 B`, `1.5 KiB`.
- `std::string render_ui(const UiState& state, int width, int height)` - pure function returning the full screen as a string: title line, state, progress bar (`[####------] 42%`), `pieces_verified/piece_count`, `bytes_verified/total_size`, peer count, last error (truncated to width), footer with key hints (`q` quit, `r` re-announce, `p` pause). Clamp every line to `width`; never emit more than `height` lines; handle `width < 20` / `height < 5` by returning a minimal "terminal too small" message.
- `class UiStateStore` - mutex-guarded snapshot: `void update(const UiState&)` and `UiState snapshot() const`.

Create `phase5/DownloadController.hpp` (header-only; includes [`phase3/TorrentInfo.hpp`](phase3/TorrentInfo.hpp:26), [`phase2/TrackerClient.hpp`](phase2/TrackerClient.hpp:70), [`phase4/DownloadSession.hpp`](phase4/DownloadSession.hpp:32)):

- `struct DownloadSnapshot { std::string state; size_t pieces_verified = 0; size_t piece_count = 0; uint64_t bytes_verified = 0; uint64_t total_size = 0; size_t peer_count = 0; std::string last_error; };` with `state` one of `"idle"`, `"announcing"`, `"downloading"`, `"complete"`, `"error"`, `"stopped"`.

- `DownloadController(const TorrentInfo& info, const std::filesystem::path& output_root, DownloadConfig config = {})` - owns a `DownloadSession` and a `TrackerClient`; no ncurses dependency.
- `DownloadSnapshot run_once()` - announce to `info.announce_urls` via `announce_all()`, then `download_from_peers(result.peers)`; map every outcome onto a snapshot: empty `announce_urls` -> `"error"` with a clear message; all trackers failed -> `"error"` with the first `TrackerResult::error` message; download exception -> `"error"` with `e.what()`; success -> `"complete"`. Never throws.
- `void set_progress_sink(std::function<void(const DownloadSnapshot&)>)` - called from the `on_progress` callback (Step 2) and at each state transition; exceptions from the sink are swallowed.
- `const DownloadSnapshot& snapshot() const` - last known state, for the UI thread to poll.

Tests: `phase5/test_UiState.cpp` (render layout at 80x24 and 40x10, width clamping, too-small terminal, `format_bytes` boundaries, `UiStateStore` round-trip) and `phase5/test_DownloadController.cpp` (hermetic: `mock_peer` + a local `local_test_server.hpp`-style HTTP stub, or a controller-level test with an empty `announce_urls` list and a pre-seeded output dir; no live network). Wire both into [`CMakeLists.txt`](CMakeLists.txt:55) and [`check.sh`](check.sh:25) (run from `phase5/`).

### Step 4 - `phase5/exp_tui_smoke.cpp` headless glue

A no-ncurses smoke binary that exercises the full non-terminal path end to end: build a synthetic torrent in memory, serve it from `mock_peer`, run `DownloadController::run_once()`, and assert the final snapshot is `"complete"` with `pieces_verified == piece_count`. This is the hermetic stand-in for the TUI binary in the default gate. Wire into [`CMakeLists.txt`](CMakeLists.txt:55) and [`check.sh`](check.sh:25).

### Step 5 - `phase5/torrenttop.cpp` ncurses binary

- CLI: `torrenttop <file.torrent> <output_dir> [--strategy rarest|sequential|random] [--seed N]`. Parse args by hand (no CLI library); usage error -> exit 2 with a usage line on stderr.
- Load the `.torrent` file, `parse_torrent()`, then spawn the worker thread running `DownloadController::run_once()` with a progress sink that writes into a `UiStateStore`.
- UI thread: `initscr()`, `noecho()`, `cbreak()`, `keypad(stdscr, TRUE)`, `timeout(100)` (100 ms poll). Each iteration: `UiStateStore::snapshot()` -> `render_ui()` -> `clear()` + `printw()` + `refresh()`. Keys: `q` quit, `r` re-announce (re-run `run_once()` on the worker), `p` pause/resume rendering only.
- Signal handling: install `SIGINT`/`SIGTERM` handlers that set an `std::atomic<bool>` stop flag; the render loop checks it. Always call `endwin()` before joining the worker thread, and join before returning from `main()`.
- Link `Curses::Curses` (ncursesw). Do NOT run this binary in [`check.sh`](check.sh:25) (it needs a real terminal); it is built by the gate but only exercised manually. Document the manual smoke test in the README step.

### Step 6 - README update + final verification

- [`README.md`](README.md:45): mark Phase 5 items done, add the `torrenttop` usage line and the manual smoke-test instructions, update the `ctest` count (10 -> 12 test executables).
- Final verification: `bash check.sh` exit 0, `python3 check_hex_codes.py` clean, `git status` reviewed. Manual: run `torrenttop` against a local `mock_peer`-served torrent (or a real `.torrent` with `TORRENTTOP_LIVE_NETWORK=1` for `exp_announce` only) and confirm the progress bar advances and `q` exits cleanly.

## Gotchas for the implementing agent

- `DownloadSession` is not thread-safe: only the worker thread may call it. The UI thread must only read `UiStateStore` snapshots.
- `announce_all()` already deduplicates and caps URLs; do not re-implement that in `DownloadController`.
- `render_ui()` must be pure and total: no ncurses calls, no I/O, defined for every `UiState` and every `width`/`height` (including 0 and negative).
- Every new error code must be unique; run `python3 check_hex_codes.py` after each step.
- cppcheck `style` findings fail the gate (`--error-exitcode=1`): prefer `std::ranges` algorithms over raw loops, as in the `FileWriter` duplicate-path fix.
- `check.sh` runs binaries from their phase dir with relative paths; `phase5` binaries must follow the same convention.
- Do not add a cancellation hook to `DownloadSession` in Phase 5; `q` quits the UI and the worker is joined after `endwin()`.

## Definition of done

- [ ] `TorrentInfo::announce_urls` populated and tested (Step 1)
- [ ] `DownloadConfig::on_progress` fired at start / per verified piece / on failure, exception-swallowing (Step 2)
- [ ] `phase5/UiState.hpp` + `render_ui()` + `UiStateStore` + `DownloadController` with tests (Step 3)
- [ ] `phase5/exp_tui_smoke.cpp` hermetic end-to-end, in the default gate (Step 4)
- [ ] `phase5/torrenttop.cpp` ncurses binary, built by the gate, manually smoke-tested (Step 5)
- [ ] README updated; `bash check.sh` exit 0; hex codes unique (Step 6)
