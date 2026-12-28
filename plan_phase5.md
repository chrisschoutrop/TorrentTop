# Phase 5 Plan — Terminal User Interface (FTXUI)

Goal: implement everything under "Phase 5 (Interface, FTXUI)" in `README.md`: a TUI layout design and a render loop on top of the completed Phases 1–4 core. End state: a single `torrenttop` binary that loads a `.torrent` file, announces to its trackers, downloads to disk through `DownloadSession`, and renders live progress in a terminal using FTXUI, with a headless, hermetic test path for all non-terminal logic.

Everything in the default gate (`bash check.sh`) remains hermetic (loopback only, no live network). The only live-network binary stays opt-in via `TORRENTTOP_LIVE_NETWORK=1`.

## Current state (facts to preserve)

- 17 executables in `CMakeLists.txt` (`TORRENTTOP_TARGETS`); `ctest` runs the 10 `test_*` executables with `WORKING_DIRECTORY` set to their phase dir.
- `check.sh` gate: astyle → cppcheck (`--std=c++23`, `--enable=warning,style,performance,portability`, `--error-exitcode=1`) → `python3 check_hex_codes.py` (unique `#<6-hex>` codes) → forbidden-function regex → CMake build → runs every hermetic binary from its phase dir under `timeout 120s`.
- Compiler flags: `-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror`, header-only `.hpp` conventions, ASan+UBSan on by default.
- `DownloadSession` (`phase4/DownloadSession.hpp`) is single-peer, sequential, not thread-safe, and currently has no progress callback, byte counter, or cancellation flag.
- `TrackerClient::announce_all()` (`phase2/TrackerClient.hpp`) already deduplicates/caps URLs and returns aggregated `MultiAnnounceResult` (`results`, `peers`, `min_interval`). It is synchronous and spawns its own worker threads internally.
- `TorrentInfo` (`phase3/TorrentInfo.hpp`) has no `announce_urls` field; `parse_torrent()` does not yet read `announce` or `announce-list`.
- `BencodeParser` enforces sorted dict keys (`#280070`), so top-level `announce` and `announce-list` must precede `info` in test torrents.
- `local_test_server` (`phase2/local_test_server.hpp`) is single-shot: it serves exactly one connection. `mock_peer` (`phase3/mock_peer.hpp`) serves one connection at a time on loopback and exposes `port()` and `request_count()`.
- `PeerConfig` (`phase3/PeerConnection.hpp`) defaults to `timeout = 5s` per operation and `overall_timeout = 0` (disabled); `allow_private_peers = false` by default.
- `HttpTransport::Config` (`phase2/HttpTransport.hpp`) defaults to `request_timeout = 30s`. `HttpTransport` supports `http://` only (no https, no udp).
- FTXUI is claimed installed via system package (`libftxui-dev`) but this is **not yet verified in this plan**. Before Step 5, run and record the results:
  - `dpkg -l libftxui-dev`
  - `ls /usr/lib/*/cmake/ftxui/ /usr/share/cmake/ftxui/ 2>/dev/null`
  - Confirm the installed version, the CMake config location, and the imported target names (`ftxui::screen`, `ftxui::dom`, `ftxui::component`). If `find_package(ftxui REQUIRED)` fails or the targets differ, stop and report instead of guessing.

## Design decisions (fixed)

1. **New directory `phase5/`.** Additive edits only to `phase3/TorrentInfo.hpp` (Step 1), `phase4/DownloadSession.hpp` (Step 2), `CMakeLists.txt`, `check.sh`, and `README.md`. No behavior changes to Phases 1–4 core logic.
2. **Terminal library: system FTXUI (`ftxui::screen`, `ftxui::dom`, `ftxui::component`).** Link via `find_package(ftxui REQUIRED)`. Do not assume imported-target include directories can be re-marked `SYSTEM` after the fact; verify with a minimal build in Step 5. If FTXUI headers trigger `-Werror` failures, isolate FTXUI includes to `phase5/TuiApp.hpp` and `phase5/torrenttop.cpp` and fix the include marking at the `find_package` / target level only; do not weaken project warning flags globally.
3. **Strict core/UI boundary.** No `#include <ftxui/...>` anywhere outside `phase5/TuiApp.hpp` and `phase5/torrenttop.cpp`. All non-terminal logic lives in headless headers (`phase5/UiState.hpp`, `phase5/DownloadController.hpp`) and is unit-tested without a terminal.
4. **One state struct: `UiState`.** Do not duplicate state into separate `DownloadSnapshot` and `UiState` structs. Cross-thread sharing goes through `UiStateStore` (`update(const UiState&)` and `UiState snapshot() const` returning by value under a mutex).
5. **No manual ASCII layout engine.** Do not build a giant `render_ui() -> std::string` formatter. FTXUI owns layout natively using `ftxui::Element` (`gauge()`, `border()`, `vbox()`, `hbox()`), which handles terminal resizing automatically. `phase5/UiState.hpp` holds pure formatting helpers only (e.g., `format_bytes()`).
6. **Cooperative cancellation is mandatory, and it must be checked inside every blocking loop.** `DownloadConfig` gains `const std::atomic<bool>* stop_requested = nullptr;`. The UI sets this flag on `q` or `SIGINT`/`SIGTERM`, and `DownloadSession` checks it before `connect()`, at the top of every receive loop (bitfield wait, choked wait, block drain), at the top of the piece loop, and before each peer attempt. `download_from_peers()` must rethrow the stop exception immediately from its per-peer catch block instead of trying the next peer. Worst-case join bound is one per-operation `PeerConfig::timeout` (5s default) during download and one `HttpTransport::Config::request_timeout` (30s default) during announce; `torrenttop.cpp` sets shorter timeouts (see Step 5) so the bound is explicit.
7. **Exception-swallowing progress callback.** `DownloadConfig` gains an optional `on_progress` callback invoked on the worker thread; every invocation is wrapped in `try { ... } catch (...) {}` so a UI/sink error cannot abort the download.
8. **Out of scope for Phase 5.** Parallel multi-peer downloads, seeding/uploading, listening sockets, DHT, and MSE/PE are explicitly scoped to Phase 6 (`6a`, `6b`, `6c`). Phase 5 downloads sequentially via `download_from_peers()` and stops at `"complete"`.
9. **Hermetic tracker fixture (Steps 3–4).** A controller end-to-end test needs a tracker that returns the loopback `mock_peer` address. Construction order is fixed: create `mock_peer` first (its port is then known), then create `local_test_server` with a bencoded response containing that peer, then build the synthetic torrent with an announce URL using the server port. `local_test_server` is single-shot, so one fixture supports exactly one announce; re-announce tests use a fresh fixture or skip the announce path. Tests use short `HttpTransport::Config` timeouts and `allow_private_peers = true` (loopback mock only).

## Steps

### Step 1 — `TorrentInfo` announce URL extraction (additive)

Edit `phase3/TorrentInfo.hpp` and `phase3/test_TorrentInfo.cpp`:

- Add `std::vector<std::string> announce_urls;` to `TorrentInfo`.
- In `parse_torrent()`, read top-level `announce` (byte string) first, then `announce-list` (list of tiers, each tier a list of byte strings). Flatten tiers in order and deduplicate preserving first occurrence.
- Shape rules: a tier that is a bare byte string is rejected; an empty `announce-list` list is rejected; an empty tier is rejected. `announce` present but not a byte string, `announce-list` present but not a list, a tier present but not a list, and a URL present but not a byte string each get a distinct fresh unique `#<6-hex>` code.
- URL validation: non-empty; no control bytes (`< 0x20` or `0x7f`); no whitespace (space included); must start with `http://` (the only scheme `HttpTransport` supports — `https://` and `udp://` are rejected with a distinct code). Each violation gets a distinct fresh unique `#<6-hex>` code.
- Absent `announce` and `announce-list` keys are valid (`announce_urls` stays empty). Do not touch `info_hash` computation.
- Test helper: the existing `make_torrent()` in `phase3/test_TorrentInfo.cpp` builds only an `info` dict. Add a top-level helper that emits `announce` / `announce-list` keys before `info` (sorted-key order enforced by `BencodeParser`).

Tests in `phase3/test_TorrentInfo.cpp`:

- Single `announce` only.
- `announce-list` with multiple tiers and duplicates.
- Both keys present (deduplicated, order preserved).
- Absent keys (empty vector).
- Malformed types, bare-string tier, empty tier, empty `announce-list`, empty/control-byte/whitespace URLs, non-`http://` scheme (assert specific `#<6-hex>` codes).
- Arch torrent: assert `announce_urls` is non-empty and every entry starts with `http://`.

**Verify:** `python3 check_hex_codes.py` OK; `bash check.sh` exit 0. Commit (no push).

---

### Step 2 — `DownloadSession` progress callback and stop flag (additive)

Edit `phase4/DownloadSession.hpp` and `phase4/test_DownloadSession.cpp`:

- Add a top-level (namespace-scope, before `DownloadConfig`) struct and two fields to `DownloadConfig`:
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
  Add the missing includes (`<atomic>`, `<functional>`).
- Compute `bytes_verified` from `m_have` via `info.piece_size(i)` rather than keeping a separate counter that can drift. Add a private helper that builds a `DownloadProgress` from `m_have` and a private `check_stop()` helper that throws `std::runtime_error` with a fresh `#<6-hex>` code when `stop_requested` is non-null and set.
- Emission points (all wrapped in `try { ... } catch (...) {}`):
  - Initial progress: lazily at the top of `download_from_peer()`, before the `is_complete()` early return, so a resume case reports pre-existing pieces. Do not emit from the constructor (it calls `scan_existing()` before construction completes).
  - After each verified piece is written.
  - Once on failure, before rethrowing, from `download_from_peer()` only. `download_from_peers()` does not emit its own failure progress; the controller maps the final outcome.
- Stop checks: before `connect()` in `download_from_peer()`; at the top of the bitfield-wait loop, the choked-wait loop, and the block-drain loop; at the top of the piece loop; and before each peer attempt in `download_from_peers()`. In the `download_from_peers()` catch block, if the stop flag is set, rethrow immediately without resetting picker/assembler state or trying the next peer. The controller distinguishes `"stopped"` from `"error"` by checking the stop flag after `download_from_peers()` throws.

Tests in `phase4/test_DownloadSession.cpp`:

- Recording callback fires with monotonically increasing `pieces_verified` and finishes at `pieces_verified == piece_count`, `bytes_verified == total_size`.
- Resume case reports pre-existing pieces on the initial callback.
- Throwing callback does not abort the download.
- `stop_requested` set before `download_from_peer()` throws the dedicated `#<6-hex>` code with `mock_peer::request_count() == 0` (and, to prove the check is before connect, the mock must not have served a connection — assert via request count plus the dedicated code, not request count alone).
- `stop_requested` set before `download_from_peers()` with two peers throws the stop code and the second peer receives no requests.

**Verify:** `python3 check_hex_codes.py` OK; `bash check.sh` exit 0. Commit (no push).

---

### Step 3 — `phase5/UiState.hpp` + `phase5/DownloadController.hpp` + unit tests

Create `phase5/UiState.hpp` (header-only, no FTXUI):

- `struct UiState` with fields and types: `std::string torrent_name`, `std::string state` (`"idle"`, `"announcing"`, `"downloading"`, `"complete"`, `"error"`, `"stopped"`), `size_t pieces_verified = 0`, `size_t piece_count = 0`, `uint64_t bytes_verified = 0`, `uint64_t total_size = 0`, `size_t peer_count = 0`, `std::string last_error`.
- `std::string format_bytes(uint64_t bytes)` — `B` as an integer, then `KiB`, `MiB`, `GiB`, `TiB` with one decimal place (e.g., `512 B`, `1.5 KiB`). Unit is chosen by threshold (`>= 1024` promotes); rounding may display `1024.0 KiB` just below a MiB boundary — no promotion on rounding.
- `class UiStateStore` — mutex-guarded `void update(const UiState&)` and `UiState snapshot() const` (returns by value).

Create `phase5/DownloadController.hpp` (header-only, no FTXUI):

- Constructor: `DownloadController(const TorrentInfo& info, const std::filesystem::path& output_root, DownloadConfig config, TrackerClient tracker, UiStateStore& store, std::atomic<bool>& stop_requested)`. Owns `DownloadSession` and `TrackerClient` by value; holds references to `UiStateStore` and `std::atomic<bool>`. The `DownloadConfig` passed in must already carry `on_progress` and `stop_requested` pointers; the controller installs its own `on_progress` (capturing `this` and the store by pointer) before constructing the session, and sets `config.stop_requested` to point at the caller's flag if it is null. The controller must outlive the worker thread that calls `run_once()`.
- `UiState run_once()` — announces via `announce_all()`, then calls `download_from_peers(result.peers)`. Updates `UiStateStore` at each transition (`"announcing"` → `"downloading"` → `"complete"` / `"stopped"` / `"error"`). Maps:
  - empty `announce_urls` → `"error"` with clear message, no announce attempted.
  - `announce_all()` throws → `"error"` with `e.what()`.
  - successful announce with a failure reason in any `TrackerResult` → `"error"` with that reason (a failure reason is not an exception in `TrackerResult`).
  - successful announce returning zero peers → `"error"` with clear message (do not call `download_from_peers({})`, which throws `std::invalid_argument`).
  - `download_from_peers()` throws and `stop_requested` is set → `"stopped"`; otherwise `"error"` with `e.what()`.
  - `download_from_peers()` returns and `session.is_complete()` → `"complete"`; returns without completion → `"error"`.
  - Precedence: if the session is already complete on construction (pre-seeded output), `run_once()` still announces first, then `download_from_peers()` returns immediately with zero requests; the final state is `"complete"`. Do not short-circuit before announcing.
  - `run_once()` while already running (guarded by an internal `std::atomic<bool> running`) returns the current store snapshot unchanged and does not start a second announce/download.
- `AnnounceRequest` construction: `info_hash` from `TorrentInfo`, `peer_id` from a fixed 20-byte constant `"TorrentTop-00000001"` (no listening socket exists in Phase 5, so `port = 0` and `uploaded`/`downloaded`/`left` are `0`/`0`/`total_size`); `event` is `"started"` on the first run and `"stopped"` is never sent (no socket to close). `TrackerClient` is constructed by the caller with an `HttpTransport` carrying short timeouts for tests and the production timeouts for `torrenttop.cpp`.
- `on_progress` installed by the controller captures `this` and the store by pointer and merges `DownloadProgress` into the current snapshot (preserving `torrent_name`, `state`, `peer_count`, `last_error`). The controller must outlive the worker thread that calls `run_once()`.

Tests in `phase5/test_UiState.cpp`:
- `format_bytes()` boundaries: `0` → `"0 B"`, `1023` → `"1023 B"`, `1024` → `"1.0 KiB"`, `1536` → `"1.5 KiB"`, `1048575` → `"1024.0 KiB"` (no promotion on rounding), `1048576` → `"1.0 MiB"`, `1099511627776` → `"1.0 TiB"`.
- `UiStateStore` round-trip and concurrent update/snapshot smoke (no data race under TSan if enabled).

Tests in `phase5/test_DownloadController.cpp` (hermetic fixture per Design decision 9):
- Success path: `mock_peer` first, then `local_test_server` returning a bencoded response with that peer, then synthetic torrent with the server's announce URL. Assert final `UiState` is `"complete"`, `pieces_verified == piece_count`, `bytes_verified == total_size`, and the on-disk file is byte-exact.
- Empty `announce_urls` → `"error"`, no announce attempted.
- Pre-seeded complete output → `"complete"` with zero peer requests.
- `stop_requested` set before `run_once()` → `"stopped"`, no peer requests.
- Announce failure reason (tracker returns `failure reason`) → `"error"` with that reason.
- Zero peers returned → `"error"`, `download_from_peers` not called with an empty list.

**Verify:** `python3 check_hex_codes.py` OK; `bash check.sh` exit 0. Commit (no push).

---

### Step 4 — `phase5/exp_tui_smoke.cpp` (headless smoke binary)

Create a no-FTXUI smoke binary mirroring `phase4/exp_download.cpp`:
- Build a synthetic torrent in memory, serve it from `mock_peer` on loopback, run `DownloadController::run_once()`, and assert the final `UiState` is `"complete"` with `pieces_verified == piece_count` and the on-disk file is byte-exact.
- Use the hermetic tracker fixture from Design decision 9 (mock peer first, then single-shot `local_test_server` returning that peer, then synthetic torrent with the server's announce URL).
- Register in `CMakeLists.txt` as a hermetic target run by `check.sh` from `phase5/`.

**Verify:** `bash check.sh` exit 0. Commit (no push).

---

### Step 5 — `phase5/TuiApp.hpp` + `phase5/torrenttop.cpp` (FTXUI shell)
- Builds the `ftxui::Element` tree from a `UiState` snapshot:
  - Header: torrent name + current state badge
  - Progress section: `ftxui::gauge(fraction)` + `pieces_verified / piece_count` + `format_bytes(bytes_verified) / format_bytes(total_size)`
  - Status section: peer count + last error (wrapped/truncated cleanly by FTXUI)
  - Footer: key hints (`q` quit, `r` re-announce, `p` pause rendering)
- Runs `ftxui::ScreenInteractive::Fullscreen()` with a periodic refresh trigger (~4 Hz / 250 ms) using `screen.PostEvent(ftxui::Event::Custom)`. The refresh thread is joined before the screen exits. The UI thread polls `stop_requested` on each refresh tick and calls `screen.Exit()` when set (the signal handler itself must not call `screen.Exit()` or post events — see below).
- Key bindings:
  - `q`: sets `stop_requested = true` and calls `screen.Exit()`.
  - `p`: toggles rendering pause (UI keeps last displayed snapshot while worker continues).
  - `r`: sets a shared `std::atomic<bool> reannounce_requested` flag; the worker loop checks it between `run_once()` calls and re-runs only if `run_once()` is not already running (guarded by the controller's internal `running` flag). `r` does not interrupt an in-flight download.

Create `phase5/torrenttop.cpp`:
- CLI: `torrenttop <file.torrent> <output_dir> [--strategy rarest|sequential|random] [--seed N]`. Positional arguments must come first; options may appear in any order after them. Unknown option, missing option value, invalid `--strategy` value, duplicate option, or wrong positional count prints usage to `stderr` and exits with code `2`. Torrent load/parse failure prints the error to `stderr` and exits with code `1`.
- Loads and parses the `.torrent` file, sets up `UiStateStore`, `stop_requested`, `reannounce_requested`, and `DownloadController`.
- Worker loop: `while (!stop_requested) { controller.run_once(); if (stop_requested) break; wait on `reannounce_requested` (poll with a short sleep, e.g. 100 ms) until set or `stop_requested`; clear the flag; }`. The worker thread is joined after the UI exits; the join is bounded by the timeouts below.
- Installs `SIGINT`/`SIGTERM` handlers that set `stop_requested = true` and nothing else (async-signal-safe only). The UI thread observes the flag on the next refresh tick and exits the FTXUI loop.
- Timeouts: `HttpTransport::Config` with `request_timeout = 10s` (down from the 30s default) and `PeerConfig` with `timeout = 2s` and `overall_timeout = 30s`, so the worst-case join after `q`/`Ctrl-C` is bounded and explicit.
- Link `ftxui::screen`, `ftxui::dom`, `ftxui::component`. Verify the imported targets' include directories in the Step 5 minimal build; mark them `SYSTEM` only if the CMake config allows it (see Design decision 2).
- Do **not** run `torrenttop` in `check.sh` (requires a TTY); build it in the gate and smoke-test manually.

**Verify:** `bash check.sh` exit 0. Manual smoke run against a real `.torrent` with a live tracker (the controller still needs a tracker; a `mock_peer` alone is insufficient) or a local tracker harness: confirm progress advances, resize works, and `q` / `Ctrl-C` exits cleanly. Commit (no push).

---

### Step 6 — `README.md` update + final verification

- Update `README.md`: mark Phase 5 done, document `torrenttop` CLI usage and manual smoke test, update counts (ctest suites 10 → 12; total executables in `TORRENTTOP_TARGETS` 17 → 21: two new `test_*` suites, `exp_tui_smoke`, and `torrenttop`).
- Confirm Phase 6 (`6a Multi-peer + seeding`, `6b DHT`, `6c Protocol Encryption (MSE/PE)`) is listed cleanly in `README.md`.
- Run final `bash check.sh` and `python3 check_hex_codes.py`.

## Gotchas

- `BencodeParser` enforces sorted dict keys (`#280070`): top-level `announce` and `announce-list` must precede `info` in every synthetic test torrent, or parsing fails before announce extraction runs.
- `local_test_server` is single-shot: one fixture supports exactly one announce. A second announce against the same server hangs or fails; build a fresh fixture per announce.
- `download_from_peers()` swallows per-peer exceptions: a stop exception must be rethrown from its catch block, or the next peer is attempted and the stop is silently lost.
- `PeerConfig::overall_timeout` defaults to `0` (disabled): without an explicit bound, a silent or choked peer blocks for a full per-operation `timeout` (5s default) per receive loop. `torrenttop.cpp` sets explicit timeouts; tests must do the same.
- Signal handlers must be async-signal-safe: set the atomic flag only. `screen.Exit()` and `PostEvent()` from a handler are undefined behaviour.
- FTXUI API and CMake target names vary by major version: verify `dpkg -l libftxui-dev` and the cmake config location before Step 5, and do not assume imported-target include directories can be re-marked `SYSTEM` after `find_package`.
- `HttpTransport` supports `http://` only: `https://` and `udp://` tracker URLs are rejected at parse time in Step 1, not at announce time.
- `DownloadSession` is not thread-safe: only the worker thread may call `run_once()` / `download_from_peers()`; the UI thread only reads `UiStateStore` snapshots.

## Definition of done

- [ ] `TorrentInfo::announce_urls` populated and tested (Step 1)
- [ ] `DownloadConfig::on_progress` and `stop_requested` implemented and tested (Step 2)
- [ ] `phase5/UiState.hpp` and `phase5/DownloadController.hpp` with unit tests (Step 3)
- [ ] `phase5/exp_tui_smoke.cpp` passing in `check.sh` (Step 4)
- [ ] `phase5/TuiApp.hpp` and `phase5/torrenttop.cpp` building in `check.sh` and manually smoke-tested (Step 5)
- [ ] `README.md` updated; `bash check.sh` exit 0; hex codes unique (Step 6)

## Design notes (deviations from the original plan, recorded 2026-12-27)

- Signals are collected by a dedicated `sigwait()` thread (SIGINT/SIGTERM blocked via `pthread_sigmask`) that sets the stop flag and writes to a self-pipe to wake the UI, instead of async-signal-safe handlers. FTXUI installs its own handlers, so the signals must be blocked before the UI starts and collected out-of-band.
- `DownloadSession` is created lazily on the first `run_once()` (`ensure_session()`), not in the `DownloadController` constructor, so a constructor failure surfaces as an `"error"` state instead of aborting startup.
- Re-announcing after a completed download sends `event=completed` (tracked via `m_completed`); `event=stopped` is never sent.
- The worker parks between runs until `r` is pressed or the tracker's `min_interval` (smallest positive interval from `announce_all()`) elapses, instead of re-announcing immediately.