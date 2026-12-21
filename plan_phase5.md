# Phase 5 Plan — Terminal User Interface (FTXUI)

Goal: implement everything under "Phase 5 (Interface, FTXUI)" in `README.md`: a TUI layout design and a render loop on top of the completed Phases 1–4 core. End state: a single `torrenttop` binary that loads a `.torrent` file, announces to its trackers, downloads to disk through `DownloadSession`, and renders live progress in a terminal using FTXUI, with a headless, hermetic test path for all non-terminal logic.

Everything in the default gate (`bash check.sh`) remains hermetic (loopback only, no live network). The only live-network binary stays opt-in via `TORRENTTOP_LIVE_NETWORK=1`.

## Current state (facts to preserve)

- 17 executables in `CMakeLists.txt` (`TORRENTTOP_TARGETS`); `ctest` runs the 10 `test_*` executables with `WORKING_DIRECTORY` set to their phase dir.
- `check.sh` gate: astyle → cppcheck (`--std=c++23`, `--enable=warning,style,performance,portability`, `--error-exitcode=1`) → `python3 check_hex_codes.py` (unique `#<6-hex>` codes) → forbidden-function regex → CMake build → runs every hermetic binary from its phase dir under `timeout 120s`.
- Compiler flags: `-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror`, header-only `.hpp` conventions, ASan+UBSan on by default.
- `DownloadSession` (`phase4/DownloadSession.hpp`) is single-peer, sequential, not thread-safe, and currently has no progress callback, byte counter, or cancellation flag.
- `TrackerClient::announce_all()` (`phase2/TrackerClient.hpp`) already deduplicates/caps URLs and returns aggregated `MultiAnnounceResult` (`results`, `peers`, `min_interval`).
- `TorrentInfo` (`phase3/TorrentInfo.hpp`) has no `announce_urls` field; `parse_torrent()` does not yet read `announce` or `announce-list`.
- FTXUI is installed via system package (`libftxui-dev`).

## Design decisions (fixed)

1. **New directory `phase5/`.** Additive edits only to `phase3/TorrentInfo.hpp` (Step 1), `phase4/DownloadSession.hpp` (Step 2), `CMakeLists.txt`, `check.sh`, and `README.md`. No behavior changes to Phases 1–4 core logic.
2. **Terminal library: system FTXUI (`ftxui::screen`, `ftxui::dom`, `ftxui::component`).** Link via `find_package(ftxui REQUIRED)`. Mark FTXUI include directories as `SYSTEM` so third-party headers do not fail the project's `-Werror` flags.
3. **Strict core/UI boundary.** No `#include <ftxui/...>` anywhere outside `phase5/TuiApp.hpp` and `phase5/torrenttop.cpp`. All non-terminal logic lives in headless headers (`phase5/UiState.hpp`, `phase5/DownloadController.hpp`) and is unit-tested without a terminal.
4. **One state struct: `UiState`.** Do not duplicate state into separate `DownloadSnapshot` and `UiState` structs. Cross-thread sharing goes through `UiStateStore` (`update(const UiState&)` and `UiState snapshot() const` returning by value under a mutex).
5. **No manual ASCII layout engine.** Do not build a giant `render_ui() -> std::string` formatter. FTXUI owns layout natively using `ftxui::Element` (`gauge()`, `border()`, `vbox()`, `hbox()`), which handles terminal resizing automatically. `phase5/UiState.hpp` holds pure formatting helpers only (e.g., `format_bytes()`).
6. **Cooperative cancellation is mandatory.** `DownloadConfig` gains `const std::atomic<bool>* stop_requested = nullptr;`. The UI sets this flag on `q` or `SIGINT`/`SIGTERM`, and `DownloadSession` stops between pieces (and between peers) so the worker thread joins promptly instead of hanging until download completion.
7. **Exception-swallowing progress callback.** `DownloadConfig` gains an optional `on_progress` callback invoked on the worker thread; every invocation is wrapped in `try { ... } catch (...) {}` so a UI/sink error cannot abort the download.
8. **Out of scope for Phase 5.** Parallel multi-peer downloads, seeding/uploading, listening sockets, DHT, and MSE/PE are explicitly scoped to Phase 6 (`6a`, `6b`, `6c`). Phase 5 downloads sequentially via `download_from_peers()` and stops at `"complete"`.

## Steps

### Step 1 — `TorrentInfo` announce URL extraction (additive)

Edit `phase3/TorrentInfo.hpp` and `phase3/test_TorrentInfo.cpp`:

- Add `std::vector<std::string> announce_urls;` to `TorrentInfo`.
- In `parse_torrent()`, read top-level `announce` (byte string) first, then `announce-list` (list of tiers, each a list of byte strings). Flatten tiers in order and deduplicate preserving first occurrence.
- Reject malformed types, empty URLs, or URLs containing control bytes/whitespace, each with a fresh unique `#<6-hex>` error code.
- Absent `announce` and `announce-list` keys are valid (`announce_urls` stays empty). Do not touch `info_hash` computation.

Tests in `phase3/test_TorrentInfo.cpp`:
- Single `announce` only.
- `announce-list` with multiple tiers and duplicates.
- Both keys present (deduplicated, order preserved).
- Absent keys (empty vector).
- Malformed types and empty/control-byte URLs (assert specific `#<6-hex>` codes).

**Verify:** `python3 check_hex_codes.py` OK; `bash check.sh` exit 0. Commit (no push).

---

### Step 2 — `DownloadSession` progress callback and stop flag (additive)

Edit `phase4/DownloadSession.hpp` and `phase4/test_DownloadSession.cpp`:

- Add to `DownloadConfig`:
  ```cpp
  struct DownloadProgress
  {
      size_t pieces_verified = 0;
      size_t piece_count = 0;
      uint64_t bytes_verified = 0; // sum of info.piece_size(i) over verified pieces
      uint64_t total_size = 0;
  };

  std::function<void(const DownloadProgress&)> on_progress;
  const std::atomic<bool>* stop_requested = nullptr;
  ```
- Invoke `on_progress` at download start (after resume scan), after each verified piece is written, and once on failure (before rethrowing). Wrap each call in `try { ... } catch (...) {}`.
- Compute `bytes_verified` from `m_have` via `info.piece_size(i)` rather than keeping a separate counter that can drift.
- Check `stop_requested` at the top of each piece loop in `download_from_peer()` and before each peer attempt in `download_from_peers()`. When set, throw `std::runtime_error` with a fresh `#<6-hex>` code.

Tests in `phase4/test_DownloadSession.cpp`:
- Recording callback fires with monotonically increasing `pieces_verified` and finishes at `pieces_verified == piece_count`, `bytes_verified == total_size`.
- Resume case reports pre-existing pieces on the initial callback.
- Throwing callback does not abort the download.
- `stop_requested` set before `download_from_peer()` throws the dedicated `#<6-hex>` code with `mock_peer::request_count() == 0`.

**Verify:** `python3 check_hex_codes.py` OK; `bash check.sh` exit 0. Commit (no push).

---

### Step 3 — `phase5/UiState.hpp` + `phase5/DownloadController.hpp` + unit tests

Create `phase5/UiState.hpp` (header-only, no FTXUI):
- `struct UiState` with `torrent_name`, `state` (`"idle"`, `"announcing"`, `"downloading"`, `"complete"`, `"error"`, `"stopped"`), `pieces_verified`, `piece_count`, `bytes_verified`, `total_size`, `peer_count`, `last_error`.
- `std::string format_bytes(uint64_t bytes)` — formats `B`, `KiB`, `MiB`, `GiB` with one decimal place (e.g., `512 B`, `1.5 KiB`).
- `class UiStateStore` — mutex-guarded `void update(const UiState&)` and `UiState snapshot() const` (returns by value).

Create `phase5/DownloadController.hpp` (header-only, no FTXUI):
- Owns `DownloadSession` and `TrackerClient`, holds a reference or pointer to `UiStateStore` and `std::atomic<bool>& stop_requested`.
- `UiState run_once()` — announces via `announce_all()`, then calls `download_from_peers(result.peers)`. Updates `UiStateStore` at each transition (`"announcing"` → `"downloading"` → `"complete"` / `"stopped"` / `"error"`). Maps:
  - empty `announce_urls` → `"error"` with clear message
  - all trackers failed → `"error"` with first tracker error
  - stop flag triggered → `"stopped"`
  - download exception → `"error"` with `e.what()`
  - success → `"complete"`
  - Never throws out of `run_once()`.
- Guards against concurrent `run_once()` calls with an `std::atomic<bool> running` flag (re-announce requests while active are safely ignored instead of racing on `DownloadSession`).

Tests:
- `phase5/test_UiState.cpp`: `format_bytes()` boundary cases, `UiStateStore` round-trip.
- `phase5/test_DownloadController.cpp`: hermetic controller tests (empty `announce_urls`, pre-seeded output dir, stop flag behavior, no live network).

Wire both test targets into `CMakeLists.txt` and `check.sh` (run from `phase5/`).

**Verify:** `bash check.sh` exit 0. Commit (no push).

---

### Step 4 — `phase5/exp_tui_smoke.cpp` headless end-to-end check

Create a no-FTXUI smoke binary mirroring `phase4/exp_download.cpp`:
- Build a synthetic torrent in memory, serve it from `mock_peer` on loopback, run `DownloadController::run_once()`, and assert the final `UiState` is `"complete"` with `pieces_verified == piece_count`.
- Wire into `CMakeLists.txt` and `check.sh` so the default gate verifies the full Phase 5 controller path hermetically.

**Verify:** `bash check.sh` exit 0. Commit (no push).

---

### Step 5 — `phase5/TuiApp.hpp` + `phase5/torrenttop.cpp` (FTXUI shell)

Create `phase5/TuiApp.hpp` (FTXUI included only here and in `torrenttop.cpp`):
- Builds the `ftxui::Element` tree from a `UiState` snapshot:
  - Header: torrent name + current state badge
  - Progress section: `ftxui::gauge(fraction)` + `pieces_verified / piece_count` + `format_bytes(bytes_verified) / format_bytes(total_size)`
  - Status section: peer count + last error (wrapped/truncated cleanly by FTXUI)
  - Footer: key hints (`q` quit, `r` re-announce, `p` pause rendering)
- Runs `ftxui::ScreenInteractive::Fullscreen()` with a periodic refresh trigger (~4 Hz / 250 ms) using `screen.PostEvent(ftxui::Event::Custom)`.
- Key bindings:
  - `q`: sets `stop_requested = true` and calls `screen.Exit()`.
  - `p`: toggles rendering pause (UI keeps last displayed snapshot while worker continues).
  - `r`: signals the worker to re-run `run_once()` only if it is not already running.

Create `phase5/torrenttop.cpp`:
- CLI: `torrenttop <file.torrent> <output_dir> [--strategy rarest|sequential|random] [--seed N]`. Usage error prints to `stderr` and exits with code `2`.
- Loads and parses the `.torrent` file, sets up `UiStateStore`, `stop_requested`, and `DownloadController`.
- Installs `SIGINT`/`SIGTERM` handlers that set `stop_requested = true` and exit the FTXUI loop.
- Spawns the worker thread, runs `TuiApp`, waits for the worker thread to join after the UI exits, and returns cleanly.
- Link `ftxui::screen`, `ftxui::dom`, `ftxui::component` with `SYSTEM` include directories.
- Do **not** run `torrenttop` in `check.sh` (requires a TTY); build it in the gate and smoke-test manually.

**Verify:** `bash check.sh` exit 0. Manual smoke run against a local `mock_peer`-served torrent (or real `.torrent`): confirm progress advances, resize works, and `q` / `Ctrl-C` exits cleanly. Commit (no push).

---

### Step 6 — `README.md` update + final verification

- Update `README.md`: mark Phase 5 done, document `torrenttop` CLI usage and manual smoke test, update `ctest` count (10 → 12 test executables).
- Confirm Phase 6 (`6a Multi-peer + seeding`, `6b DHT`, `6c Protocol Encryption (MSE/PE)`) is listed cleanly in `README.md`.
- Run final `bash check.sh` and `python3 check_hex_codes.py`.

## Definition of done

- [ ] `TorrentInfo::announce_urls` populated and tested (Step 1)
- [ ] `DownloadConfig::on_progress` and `stop_requested` implemented and tested (Step 2)
- [ ] `phase5/UiState.hpp` and `phase5/DownloadController.hpp` with unit tests (Step 3)
- [ ] `phase5/exp_tui_smoke.cpp` passing in `check.sh` (Step 4)
- [ ] `phase5/TuiApp.hpp` and `phase5/torrenttop.cpp` building in `check.sh` and manually smoke-tested (Step 5)
- [ ] `README.md` updated; `bash check.sh` exit 0; hex codes unique (Step 6)