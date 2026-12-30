# Phase 6 Plan — Multi-peer + seeding, DHT, Protocol Encryption

Goal: implement everything listed under "Phase 6 (Networking 3)" in [`README.md`](README.md:52): `6a` multi-peer + seeding, `6b` DHT, `6c` Protocol Encryption (MSE/PE). End state: `torrenttop` downloads in parallel from several peers, serves pieces to incoming peers after completion, discovers peers via the mainline DHT when trackers are unavailable or insufficient, and can negotiate encrypted peer connections — all hermetically tested on loopback, all passing `bash check.sh`. This plan follows the structure of [`plan_phase4.md`](plan_phase4.md:1) and [`plan_phase5.md`](plan_phase5.md:1).

## Current state (facts to preserve)

- 22 executables in [`CMakeLists.txt`](CMakeLists.txt:64) (`TORRENTTOP_TARGETS`); `ctest` runs 14 `test_*` executables with `WORKING_DIRECTORY` set to their phase dir. [`README.md`](README.md:63) counts must be updated at the end of every sub-phase that adds targets.
- [`check.sh`](check.sh:1) is the full hermetic gate: astyle `--dry-run --error-on-changes` → cppcheck (`--std=c++23`, `--error-exitcode=1`) → `python3 check_hex_codes.py` → forbidden-function regex → CMake build → runs every hermetic binary from its phase dir under `timeout 120s`. Live-network binaries are gated behind `TORRENTTOP_LIVE_NETWORK=1`; the fuzzer smoke check runs only when `clang++` is present.
- Conventions: header-only `.hpp`, C++23, `-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror`, ASan+UBSan ON by default (`TORRENTTOP_ASAN`), experiments (`exp_*`) before/alongside main code, every exception message literal carries a unique `#<6-hex>` code enforced by [`check_hex_codes.py`](check_hex_codes.py:56), tests are Boost.Test executables named `test_*` writing only under `std::filesystem::temp_directory_path()` in a unique RAII subdir, commit after each step, never push.
- [`DownloadSession`](phase4/DownloadSession.hpp:50) is single-peer and sequential: [`download_from_peer()`](phase4/DownloadSession.hpp:95) opens one [`PeerConnection`](phase3/PeerConnection.hpp:100), requests one block at a time, and [`download_from_peers()`](phase4/DownloadSession.hpp:309) tries peers one after another. It owns a [`FileWriter`](phase4/FileWriter.hpp:25), a [`PieceAssembler`](phase3/PieceAssembler.hpp:34), a [`PiecePicker`](phase4/PiecePicker.hpp:18), and a `have` [`BitField`](phase3/PeerProtocol.hpp:258) seeded by [`scan_existing()`](phase4/DownloadSession.hpp:76). It is not thread-safe.
- [`PeerConnection`](phase3/PeerConnection.hpp:100) is a synchronous, blocking client over Boost.Asio with `poll(2)` per-operation deadlines on Unix. It exposes [`connect()`](phase3/PeerConnection.hpp:193), [`handshake()`](phase3/PeerConnection.hpp:231) (which calls [`make_peer_id()`](phase3/PeerProtocol.hpp:359) internally — no peer-id parameter), [`receive_message()`](phase3/PeerConnection.hpp:248), and send helpers including [`send_piece()`](phase3/PeerConnection.hpp:327), [`send_have()`](phase3/PeerConnection.hpp:299), [`send_bitfield()`](phase3/PeerConnection.hpp:306), [`send_interested()`](phase3/PeerConnection.hpp:294), [`send_cancel()`](phase3/PeerConnection.hpp:337), [`send_choke()`](phase3/PeerConnection.hpp:284) / [`send_unchoke()`](phase3/PeerConnection.hpp:289). There is no listening socket, no keep-alive sender, and no encryption. [`PeerConfig`](phase3/PeerConnection.hpp:37) has `timeout`, `overall_timeout`, `allow_private_peers`, `local_ips`, `listen_port`.
- [`PeerProtocol.hpp`](phase3/PeerProtocol.hpp:82) `MsgId` stops at `Cancel = 8`; [`decode_message()`](phase3/PeerProtocol.hpp:210) rejects ids above 8. [`build_handshake()`](phase3/PeerProtocol.hpp:104) writes 8 zero reserved bytes. [`kMaxMessageLength`](phase3/PeerProtocol.hpp:79) is 1 MiB, [`kMaxBlockSize`](phase3/PeerProtocol.hpp:80) is 16384. There is no extension protocol (BEP-10) and no bencode encoder anywhere in the tree — tests and experiments hand-roll `bencode_int` / `bencode_string` / `bencode_bytes`.
- [`PiecePicker`](phase4/PiecePicker.hpp:18) already models multi-peer availability: [`set_peer_availability()`](phase4/PiecePicker.hpp:47) stores a [`BitField`](phase3/PeerProtocol.hpp:258) per `peer_index`, [`next_piece()`](phase4/PiecePicker.hpp:99) returns the next eligible piece and marks it in-flight, [`mark_received()`](phase4/PiecePicker.hpp:186) / [`mark_failed()`](phase4/PiecePicker.hpp:191) clear in-flight, [`has_work()`](phase4/PiecePicker.hpp:204) reports eligibility. It is not thread-safe, its in-flight flag is per-piece (not per-peer), and [`DownloadSession`](phase4/DownloadSession.hpp:50) only ever registers peer index 0.
- [`FileWriter`](phase4/FileWriter.hpp:25) is open-per-operation: [`write_piece()`](phase4/FileWriter.hpp:127) and [`scan_existing()`](phase4/FileWriter.hpp:204) are public; [`read_piece()`](phase4/FileWriter.hpp:295) is private. Seeding needs a public read path.
- [`mock_peer`](phase3/mock_peer.hpp:63) serves **one connection at a time** (accept → handle → next accept), always sends an all-have bitfield plus unchoke, serves pieces from `MockPeerConfig::pieces`, and exposes an atomic [`request_count()`](phase3/mock_peer.hpp:111). It has `omit_bitfield`, `choke_then_unchoke_on_first_request`, `spurious_have_index`, `corrupt_piece_index`, `inject_keepalive_before_piece`, `HandshakeMode::Silent` / `WrongProtocol` / `WrongInfoHash`, and `Misbehavior::OversizedPrefix`.
- [`TrackerClient`](phase2/TrackerClient.hpp:171) exposes [`Peer`](phase2/TrackerClient.hpp:73) `{ip, port}`, [`AnnounceRequest`](phase2/TrackerClient.hpp:87) `{announce_url, info_hash, peer_id, port, uploaded, downloaded, left, event}`, [`AnnounceEvent`](phase2/TrackerClient.hpp:79) `None` / `Started` / `Stopped` / `Completed`, and [`announce_all()`](phase2/TrackerClient.hpp:537) with deduplicated peers and `min_interval`. [`HttpTransport`](phase2/HttpTransport.hpp:165) supports `http://` only.
- [`TorrentInfo`](phase3/TorrentInfo.hpp:27) holds `info_hash`, `piece_length`, `pieces`, `total_size`, `name`, `files`, `is_multi_file`, `announce_urls`. It has **no** `nodes`, **no** `private` flag, and **no** web seeds. [`parse_torrent()`](phase3/TorrentInfo.hpp:134) rejects non-`http://` announce URLs.
- [`DownloadController`](phase5/DownloadController.hpp:35) lazily creates a [`DownloadSession`](phase4/DownloadSession.hpp:50) via [`ensure_session()`](phase5/DownloadController.hpp:223), announces then calls [`download_from_peers()`](phase4/DownloadSession.hpp:309), tracks `m_completed` (sends `event=completed` on re-announce) and `m_last_min_interval`. [`make_announce_request()`](phase5/DownloadController.hpp:289) uses a fixed peer id `"TorrentTop-00000001"`, `port = 0`, `uploaded = downloaded = 0`, `left = total_size`. The worker loop in [`torrenttop.cpp`](phase5/torrenttop.cpp:165) parks until `r` or `min_interval` elapses.
- [`UiState`](phase5/UiState.hpp:13) has `torrent_name`, `state` (`idle` / `announcing` / `downloading` / `complete` / `error` / `stopped`), `pieces_verified`, `piece_count`, `bytes_verified`, `total_size`, `peer_count`, `last_error`. [`CliOptions`](phase5/CliOptions.hpp:18) has `torrent_path`, `output_dir`, `strategy`, `seed` only. [`TuiApp`](phase5/TuiApp.hpp:25) renders snapshots and handles `q` / `r` / `p`.

## Conventions (apply to every step)

1. **New directory `phase6/`** for all new headers, tests, and experiments. Additive edits only to the files named in each step. Do not change behaviour beyond what a step states; if a step's premise is wrong when you read the code, stop, record the discrepancy in the commit message, and do not fix it speculatively.
2. **Build wiring per step.** Each new `test_*` target: add to `TORRENTTOP_TARGETS` in [`CMakeLists.txt`](CMakeLists.txt:88), link `Boost::unit_test_framework`, add a ctest entry with `WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase6`, and append a run block (`cd phase6 && ../build/bin/<target>`, under `timeout 120s`) to [`check.sh`](check.sh:60). Each new `exp_*` target: add to `TORRENTTOP_TARGETS` and a `check.sh` run block. Update the counts in [`README.md`](README.md:63) at the end of each sub-phase (6a, 6b, 6c), not mid-sub-phase.
3. **Verify per step:** `python3 check_hex_codes.py .` exits 0; `bash check.sh` exits 0. Then commit only (no push) with a message naming the step, e.g. `Phase 6a step 3: MultiPeerSession thread-per-peer download`.
4. **Hermetic only.** Tests use loopback (`127.0.0.1`) and temp directories only. No live network, no DNS resolution, no hardcoded public IPs in tests. Live-network experiments stay behind `TORRENTTOP_LIVE_NETWORK=1`.
5. **Security discipline (from the Phase 2 security reviews).** All remote-derived text is sanitized with [`sanitize_for_logging()`](phase2/Logging.hpp:17) before it reaches an exception message or the UI. All attacker-controlled lengths, counts, and indices are bounds-checked before allocation or indexing. Private/loopback peer filtering stays in [`PeerConnection::connect()`](phase3/PeerConnection.hpp:193) — never bypass it for DHT- or tracker-supplied peers. Every new exception message literal starts with a fresh unique `#<6-hex>` code; run `python3 check_hex_codes.py .` and use its suggestion on collision.
6. **Stop conditions.** Stop and report instead of guessing when: a BEP specification detail is ambiguous (record the interpretation chosen and the BEP section); a Boost feature is missing on the installed version (probe first, as was done for `receive_timeout` in [`mock_peer.hpp`](phase3/mock_peer.hpp:206)); or the gate fails for a reason unrelated to the step.

## Architecture overview

```mermaid
flowchart TD
    Main[torrenttop main] --> Controller[DownloadController]
    Controller --> Tracker[TrackerClient announce_all]
    Controller --> Dht[DhtClient find_peers and announce_peer]
    Controller --> Multi[MultiPeerSession]
    Controller --> Seed[SeedServer]
    Multi --> PeerConn[PeerConnection per peer thread]
    Multi --> Picker[PiecePicker shared under mutex]
    Multi --> Writer[FileWriter shared under mutex]
    Seed --> ServerConn[PeerServerConnection per incoming peer]
    ServerConn --> Writer
    Dht --> Udp[DhtTransport UDP]
    Dht --> Routing[Kademlia routing table]
    PeerConn --> Crypto[MSE PE encryption layer]
    ServerConn --> Crypto
```

## Step 0 — Verify the gate (no code changes)

1. Confirm a clean tree: `git status --short` prints nothing. If it does not, stop and report — do not start Phase 6 on a dirty tree.
2. Run `bash check.sh` end-to-end. It must exit 0 (astyle dry-run, cppcheck, hex codes, forbidden functions, CMake build, all hermetic binaries, fuzzer smoke check if `clang++` is present).
3. Run `ctest --test-dir build` and confirm 14/14 pass. Run `python3 check_hex_codes.py .` and confirm all codes are unique.
4. Record the baseline counts: number of `add_executable` targets and `add_test` entries in [`CMakeLists.txt`](CMakeLists.txt:64), and the `test_*` count in [`README.md`](README.md:63). They must agree (22 executables, 14 test suites at plan time; re-count rather than trusting this plan if they differ).
5. **No commit** — Step 0 changes no files. If the gate fails, stop: fix only the gate-breaking issue in its own commit, re-run Step 0, and only then proceed to Phase 6a.

---

## Phase 6a — Multi-peer + seeding

### Design decisions (fixed — do not revisit during implementation)

1. **Thread-per-peer, blocking transport unchanged.** [`PeerConnection`](phase3/PeerConnection.hpp:100) stays synchronous. [`MultiPeerSession`](phase6/MultiPeerSession.hpp) spawns one thread per peer (capped by `max_peers`), each owning its own [`PeerConnection`](phase3/PeerConnection.hpp:100) and [`PieceAssembler`](phase3/PieceAssembler.hpp:34). No async rewrite of [`PeerConnection`](phase3/PeerConnection.hpp:100).
2. **Shared state under one mutex.** `have` [`BitField`](phase3/PeerProtocol.hpp:258), [`PiecePicker`](phase4/PiecePicker.hpp:18), corrupt-attempt counters, and [`FileWriter::write_piece()`](phase4/FileWriter.hpp:127) are guarded by a single `std::mutex`. [`PieceAssembler`](phase3/PieceAssembler.hpp:34) is per-peer and needs no lock. [`on_progress`](phase4/DownloadSession.hpp:41) is invoked with the lock released, wrapped in `try { ... } catch (...) {}` as in [`DownloadSession`](phase4/DownloadSession.hpp:50).
3. **Per-peer piece selection.** [`PiecePicker`](phase4/PiecePicker.hpp:18) gains an additive [`next_piece_for_peer()`](phase4/PiecePicker.hpp:99) that only returns pieces set in that peer's bitfield. [`next_piece()`](phase4/PiecePicker.hpp:99) keeps its current behaviour for [`DownloadSession`](phase4/DownloadSession.hpp:50).
4. **One outstanding request per peer first, pipelining second.** Step 6a-3 uses one outstanding block request per peer thread (same shape as [`download_from_peer_impl()`](phase4/DownloadSession.hpp:108)). Step 6a-4 adds bounded pipelining (`max_outstanding_blocks`, default 4) only after correctness is proven.
5. **Corrupt pieces are global, not per-peer.** A SHA-1 failure increments a shared per-piece counter; the download aborts only when the global count reaches `max_corrupt_attempts`. A single bad peer must not abort a download other peers can complete.
6. **Seeding is a separate server, not a download mode.** [`SeedServer`](phase6/SeedServer.hpp) listens on a TCP socket, serves only pieces in `have` (it requires a complete `have` at construction), and uses a new server-side connection class [`PeerServerConnection`](phase6/PeerServerConnection.hpp) mirroring [`PeerConnection`](phase3/PeerConnection.hpp:100)'s deadline pattern. Choke policy v1: unchoke every interested peer immediately (no tit-for-tat; document the limitation).
7. **Controller integration is additive.** [`DownloadController`](phase5/DownloadController.hpp:35) keeps its single-peer path when `max_peers == 1` (existing tests unchanged); with `max_peers > 1` it uses [`MultiPeerSession`](phase6/MultiPeerSession.hpp). After completion, if seeding is enabled, the controller starts [`SeedServer`](phase6/SeedServer.hpp) and announces with the real listen port, `left = 0`, and tracked `uploaded` / `downloaded`. [`UiState`](phase5/UiState.hpp:13) gains `uploaded_bytes` and a `"seeding"` state; [`state_color()`](phase5/TuiApp.hpp:235) maps `"seeding"` to `Green` like `"complete"`.

### Step 6a-1 — Prerequisite plumbing: public piece read, peer-id plumbing, keep-alive

Edit [`phase4/FileWriter.hpp`](phase4/FileWriter.hpp:25), [`phase3/PeerConnection.hpp`](phase3/PeerConnection.hpp:100), and their existing tests only.

- In [`phase4/FileWriter.hpp`](phase4/FileWriter.hpp:25): move [`read_piece()`](phase4/FileWriter.hpp:295) to the public section unchanged, and add `bool read_block(size_t index, uint32_t begin, std::span<std::byte> block) const` that reads one block via [`read_piece()`](phase4/FileWriter.hpp:295) into a scratch buffer of `piece_size(index)` and copies the `[begin, begin + block.size())` slice, returning `false` on any bounds or I/O failure. Add tests to [`phase4/test_FileWriter.cpp`](phase4/test_FileWriter.cpp): `read_piece` round-trips a written piece; `read_block` returns the exact slice; out-of-range index / `begin` beyond piece end returns `false`.
- In [`phase3/PeerConnection.hpp`](phase3/PeerConnection.hpp:100): add `std::string peer_id` to [`PeerConfig`](phase3/PeerConnection.hpp:37) (empty = fall back to [`make_peer_id()`](phase3/PeerProtocol.hpp:359)); add `handshake(const std::array<std::byte, 20>& info_hash, const std::string& peer_id)` overload and make the existing [`handshake()`](phase3/PeerConnection.hpp:231) delegate to it. Add `void send_keepalive()` writing a zero-length frame directly (not via [`encode_message()`](phase3/PeerProtocol.hpp:186), which rejects zero-length frames). Add tests to [`phase3/test_PeerConnection.cpp`](phase3/test_PeerConnection.hpp): a custom peer id is sent (assert via a [`mock_peer`](phase3/mock_peer.hpp:63) variant or by inspecting the handshake bytes the mock echoes — if the mock cannot observe it, assert only that a custom-id handshake succeeds and a 19-byte id throws the existing `#5e6f7a` code); `send_keepalive()` does not desynchronise the next [`receive_message()`](phase3/PeerConnection.hpp:248).

**Verify:** `python3 check_hex_codes.py .` OK; `bash check.sh` exits 0. Commit: `Phase 6a step 1: FileWriter read access, PeerConnection peer id and keep-alive`.

### Step 6a-2 — `mock_peer` concurrent connections and availability subsets

Edit [`phase3/mock_peer.hpp`](phase3/mock_peer.hpp:63) and [`phase3/test_PeerConnection.cpp`](phase3/test_PeerConnection.hpp) only.

- Serve connections concurrently: one handler thread per accepted connection (the accept loop stays on the serve thread with its 5 ms poll; the destructor must shut down **all** active fds, tracked in a mutex-guarded set, and join all handler threads). Preserve the existing single-connection behaviour and all existing tests.
- Add `std::vector<bool> available_pieces` to `MockPeerConfig` (empty = all pieces, current behaviour). When set, the initial bitfield contains only those pieces, and `Request` for an unavailable piece is ignored (no `Piece` reply), matching a real peer.
- Add `std::chrono::milliseconds request_delay{0}` to `MockPeerConfig`: sleep that long before each `Piece` reply (used to prove parallelism and to widen race windows in tests).
- Add tests to [`phase3/test_PeerConnection.cpp`](phase3/test_PeerConnection.hpp): two simultaneous clients both complete a handshake and receive a `Piece`; a peer with `available_pieces = {true, false, true}` sends a bitfield with only bits 0 and 2 set.

**Verify:** `bash check.sh` exits 0 (all pre-existing [`mock_peer`](phase3/mock_peer.hpp:63) tests still pass). Commit: `Phase 6a step 2: mock_peer concurrent connections and availability subsets`.

### Step 6a-3 — `phase6/MultiPeerSession.hpp` (thread-per-peer, one outstanding request)

Create [`phase6/MultiPeerSession.hpp`](phase6/MultiPeerSession.hpp) and [`phase6/test_MultiPeerSession.cpp`](phase6/test_MultiPeerSession.cpp). Include [`phase4/DownloadSession.hpp`](phase4/DownloadSession.hpp:24) for `DownloadProgress` and `DownloadConfig` field conventions; do not redefine them.

- `struct MultiPeerConfig { PeerConfig peer_config; PiecePicker::Strategy strategy = PiecePicker::Strategy::RarestFirst; uint64_t picker_seed = 0; int max_corrupt_attempts = 3; size_t max_peers = 4; size_t max_outstanding_blocks = 1; const std::atomic<bool>* stop_requested = nullptr; std::function<void(const DownloadProgress&)> on_progress; std::string peer_id; };` Validate `max_corrupt_attempts >= 1`, `max_peers >= 1`, `max_outstanding_blocks >= 1` with fresh `#<6-hex>` codes.
- `class MultiPeerSession { public: MultiPeerSession(const TorrentInfo&, const std::filesystem::path&, MultiPeerConfig); BitField scan_existing(); void download_from_peers(const std::vector<Peer>&); bool is_complete() const; size_t pieces_verified() const; const BitField& have_bitfield() const; uint64_t downloaded_bytes() const; };` Constructor runs [`scan_existing()`](phase4/DownloadSession.hpp:76) like [`DownloadSession`](phase4/DownloadSession.hpp:50). `download_from_peers()` throws `std::invalid_argument` with a fresh code on an empty list, deduplicates peers by `ip:port`, and processes them in batches of at most `max_peers` threads; if a batch ends incomplete and unattempted peers remain, start the next batch; if all peers were attempted and it is still incomplete, rethrow the last peer error (or a fresh code if no peer produced one).
- Per-peer thread: `check_stop()` before connect, at the top of every receive loop, and at the top of the piece loop (stop code: fresh `#<6-hex>`, controller maps by flag, not code). Connect, handshake with the configured peer id, wait for bitfield with the same legal-omission rule as [`download_from_peer_impl()`](phase4/DownloadSession.hpp:108) (Choke/Unchoke before any bitfield ends the wait with an all-clear bitfield), register availability under the mutex, send own bitfield + interested, then loop: pick via [`next_piece_for_peer()`](phase4/PiecePicker.hpp:99) under the mutex; if no pick, exit the thread (peer lacks remaining pieces); request one block, drain messages until the matching `Piece` arrives (same index/begin validation and [`PieceAssembler::add_block()`](phase3/PieceAssembler.hpp:48) handling as [`DownloadSession`](phase4/DownloadSession.hpp:50)); on verified completion, write under the mutex, set `have`, send `Have`, clear in-flight, emit progress. On thread exit, clear in-flight only for pieces that thread owned and reset its assembler pieces.
- Add `std::optional<uint32_t> next_piece_for_peer(const BitField& have, size_t peer_index)` to [`phase4/PiecePicker.hpp`](phase4/PiecePicker.hpp:18) (additive; throws the existing `#7e3a91`-style fresh code if `peer_index` is out of range — use a fresh code, do not reuse). Add tests to [`phase4/test_PiecePicker.cpp`](phase4/test_PiecePicker.cpp): a piece available only from peer 1 is picked only when `peer_index == 1`; in-flight marking prevents a second pick of the same piece.
- Tests in [`phase6/test_MultiPeerSession.cpp`](phase6/test_MultiPeerSession.cpp) (reuse the `make_content` / `split_pieces` / `TempDir` fixture pattern from [`phase4/test_DownloadSession.cpp`](phase4/test_DownloadSession.cpp:44)): two [`mock_peer`](phase3/mock_peer.hpp:63) instances with complementary `available_pieces` subsets complete a download neither could complete alone; file bytes are byte-exact; `downloaded_bytes()` is positive; a corrupt peer plus a clean peer completes (global corrupt counter, not per-peer abort); `stop_requested` set before the call throws the stop code with zero requests on both peers; all peers failing rethrows; `max_peers = 1` behaves like the single-peer path.

**Verify:** `python3 check_hex_codes.py .` OK; `bash check.sh` exits 0. Commit: `Phase 6a step 3: MultiPeerSession thread-per-peer download`.

### Step 6a-4 — Pipelining: bounded outstanding blocks per peer

Edit [`phase6/MultiPeerSession.hpp`](phase6/MultiPeerSession.hpp) and [`phase6/test_MultiPeerSession.cpp`](phase6/test_MultiPeerSession.cpp) only.

- When `max_outstanding_blocks > 1`, each peer thread issues up to that many block requests for the current piece before draining replies, matching replies by `(index, begin)` instead of assuming strict request/reply order. A `Piece` for an unexpected `(index, begin)` throws a fresh `#<6-hex>` code (do not silently drop it). Choke mid-pipeline abandons the current piece exactly as in [`DownloadSession`](phase4/DownloadSession.hpp:50) (reset assembler piece, clear in-flight for owned pieces).
- Tests: with `max_outstanding_blocks = 4` and a [`mock_peer`](phase3/mock_peer.hpp:63) with `request_delay`, the download completes byte-exact and `request_count()` equals the total block count (no duplicate requests); with `max_outstanding_blocks = 1` the existing tests still pass unchanged.

**Verify:** `bash check.sh` exits 0. Commit: `Phase 6a step 4: MultiPeerSession pipelining`.

### Step 6a-5 — `phase6/PeerServerConnection.hpp` + `phase6/SeedServer.hpp`

Create [`phase6/PeerServerConnection.hpp`](phase6/PeerServerConnection.hpp), [`phase6/SeedServer.hpp`](phase6/SeedServer.hpp), and [`phase6/test_SeedServer.cpp`](phase6/test_SeedServer.cpp).

- [`PeerServerConnection`](phase6/PeerServerConnection.hpp) wraps an accepted `boost::asio::ip::tcp::socket` (moved in by the accept loop) with the same `poll(2)` deadline pattern as [`PeerConnection`](phase3/PeerConnection.hpp:100) (Unix path; the non-Unix `io_context` path may mirror [`PeerConnection`](phase3/PeerConnection.hpp:100) or throw a fresh code on non-Unix — record the choice in the header comment). It exposes `handshake(info_hash, peer_id)` (validate protocol string and info hash with the same codes as [`parse_handshake()`](phase3/PeerProtocol.hpp:138)), `receive_message()`, and the same `send_*` helpers as [`PeerConnection`](phase3/PeerConnection.hpp:100), plus `send_keepalive()`.
- `struct SeedConfig { std::string bind_address = "0.0.0.0"; uint16_t listen_port = 6881; PeerConfig peer_config; size_t max_connections = 8; const std::atomic<bool>* stop_requested = nullptr; std::string peer_id; };` `class SeedServer { public: SeedServer(const TorrentInfo&, const std::filesystem::path&, SeedConfig); uint16_t port() const; void run(); void stop(); uint64_t uploaded_bytes() const; size_t active_connections() const; };` The constructor runs a resume scan and throws a fresh `#<6-hex>` code if `have` is not complete. `run()` binds, listens, and accepts until `stop()` or `stop_requested` is set; each connection is handled on its own thread (bounded by `max_connections`; excess connections are closed immediately). `stop()` shuts down the acceptor and all active sockets so `run()` returns promptly; `run()` joins all handler threads before returning.
- Handler: handshake, send own bitfield, wait for `Interested`, send `Unchoke`, then loop on [`receive_message()`](phase3/PeerConnection.hpp:248): `Request` → validate index/begin/length against `piece_size` and [`kMaxBlockSize`](phase3/PeerProtocol.hpp:80), serve via [`FileWriter::read_block()`](phase4/FileWriter.hpp:295), reply with `Piece`, add to `uploaded_bytes`; `Cancel` → ignore; `Have` / `Bitfield` → ignore (seeder already has everything); `Choke` → ignore (do not stop serving: a leecher commonly stays choked toward a seeder, and `Choke` from the remote peer does not revoke the seeder's right to answer `Request`s); `NotInterested` → stop serving that peer (or disconnect). Send a keep-alive every 120 s of idleness (BEP 3: keepalives are generally sent once every two minutes; use the connection deadline, not a busy loop).
- Tests in [`phase6/test_SeedServer.cpp`](phase6/test_SeedServer.cpp): seed a temp dir by writing all pieces via [`FileWriter`](phase4/FileWriter.hpp:25), start [`SeedServer`](phase6/SeedServer.hpp) on `127.0.0.1:0`, download from it with [`DownloadSession::download_from_peer()`](phase4/DownloadSession.hpp:95) (allow private peers) and assert byte-exact output and `uploaded_bytes() > 0`; a client requesting an out-of-range index gets no `Piece` and the connection stays usable for a valid request; constructing a [`SeedServer`](phase6/SeedServer.hpp) on an incomplete output dir throws; `stop()` returns `run()` promptly.

**Verify:** `python3 check_hex_codes.py .` OK; `bash check.sh` exits 0. Commit: `Phase 6a step 5: SeedServer listening socket`.

### Step 6a-6 — Controller, CLI, and UI integration

Edit [`phase5/DownloadController.hpp`](phase5/DownloadController.hpp:35), [`phase5/CliOptions.hpp`](phase5/CliOptions.hpp:18), [`phase5/UiState.hpp`](phase5/UiState.hpp:13), [`phase5/TuiApp.hpp`](phase5/TuiApp.hpp:25), [`phase5/torrenttop.cpp`](phase5/torrenttop.cpp:77), and their tests.

- [`CliOptions`](phase5/CliOptions.hpp:18) gains `uint16_t listen_port = 6881; size_t max_peers = 4; bool seed = true;` with `--listen-port N` (1–65535, reject 0 and non-numeric), `--max-peers N` (1–16), and `--no-seed` (sets `seed = false`). Duplicate-option and missing-value rules match the existing `--strategy` / `--seed` handling. Extend [`phase5/test_CliOptions.cpp`](phase5/test_CliOptions.cpp) for each new option and its rejection cases.
- [`DownloadConfig`](phase4/DownloadSession.hpp:32) gains `size_t max_peers = 1;` (1 = legacy single-peer path, >1 = [`MultiPeerSession`](phase6/MultiPeerSession.hpp)) and `bool seed = false;`. [`DownloadController`](phase5/DownloadController.hpp:35) branches in [`run_once()`](phase5/DownloadController.hpp:69): `max_peers > 1` uses [`MultiPeerSession`](phase6/MultiPeerSession.hpp) (created lazily like the session today, re-scanned on every run); `seed` and complete starts [`SeedServer`](phase6/SeedServer.hpp) on a dedicated thread owned by the controller and sets state `"seeding"` instead of parking. [`make_announce_request()`](phase5/DownloadController.hpp:289) uses the real listen port when seeding, `left = 0` when complete, and `uploaded` / `downloaded` from the session/seed stats. [`UiState`](phase5/UiState.hpp:13) gains `uint64_t uploaded_bytes = 0;`; [`state_color()`](phase5/TuiApp.hpp:235) maps `"seeding"` to `Green`; [`render_state()`](phase5/TuiApp.hpp:85) shows uploaded bytes when non-zero. [`torrenttop.cpp`](phase5/torrenttop.cpp:77) wires the new CLI options into `DownloadConfig` and sets `PeerConfig::listen_port` / `local_ips` (via [`collect_local_ips()`](phase3/PeerConnection.hpp:51)) so self-connects are refused.
- Tests in [`phase5/test_DownloadController.cpp`](phase5/test_DownloadController.cpp): `max_peers = 2` with two [`mock_peer`](phase3/mock_peer.hpp:63) instances completes; seeding enabled on a pre-seeded output dir reaches `"seeding"` and a second [`DownloadSession`](phase4/DownloadSession.hpp:50) can download from the controller's seed server; `seed = false` keeps the old `"complete"` behaviour.

**Verify:** `bash check.sh` exits 0. Commit: `Phase 6a step 6: controller, CLI and UI seeding integration`.

### Step 6a-7 — Experiments and README

- Create [`phase6/exp_multi_peer.cpp`](phase6/exp_multi_peer.cpp): two [`mock_peer`](phase3/mock_peer.hpp:63) instances with complementary availability subsets, [`MultiPeerSession`](phase6/MultiPeerSession.hpp) download, byte-exact assertion, prints pieces verified. Create [`phase6/exp_seed.cpp`](phase6/exp_seed.cpp): seed a temp dir, start [`SeedServer`](phase6/SeedServer.hpp) on `127.0.0.1:0`, download from it with [`DownloadSession`](phase4/DownloadSession.hpp:50), assert byte-exact and `uploaded_bytes() > 0`. Register both in [`CMakeLists.txt`](CMakeLists.txt:88) and [`check.sh`](check.sh:60).
- Update [`README.md`](README.md:40): mark Phase 6a done, document `--listen-port`, `--max-peers`, `--no-seed`, the `"seeding"` state, and the new counts (24 executables, 16 test suites — re-count from [`CMakeLists.txt`](CMakeLists.txt:64)).

**Verify:** `bash check.sh` exits 0. Commit: `Phase 6a step 7: multi-peer and seed experiments, README`.

---

## Phase 6b — DHT (BEP5)

### Design decisions (fixed — do not revisit during implementation)

1. **BEP5 mainline DHT only, UDP.** `ping`, `find_node`, `get_peers`, `announce_peer`. No BEP-10 extensions, no peer exchange, no HTTP bootstrap. DHT failure is **non-fatal**: the controller falls back to tracker peers and logs the sanitized error.
2. **Sequential iterative lookups.** One query at a time, `alpha = 3` shortlist, `k = 8` (BEP 5: K is currently eight). Parallel querying is a documented future improvement, not a v1 requirement.
3. **RC4-free, crypto-free.** Node ids are 20 random bytes from `std::random_device` (documented as non-cryptographic). Distance is XOR compared as a big-endian 160-bit integer.
4. **Routing table v1: BEP 5 bucket splitting, no replacement cache.** The table starts as a single bucket covering `0..2^160`; a bucket holds at most `k = 8` nodes, and when a bucket containing the node's own id is full it splits in half (first split: `0..2^159` and `2^159..2^160`) and the nodes are redistributed. A full bucket not containing the node's own id rejects new nodes. Good/questionable/bad node states and 15-minute freshness are **not** implemented in v1: every inserted node is treated as good, and a full bucket simply rejects new nodes (documented simplification; the BEP 5 ping-eviction and bucket-refresh procedures are future work).
5. **DHT on by default, `--no-dht` disables it.** Test fixtures always disable DHT unless the test is about DHT. Private torrents (`private = 1`) skip DHT entirely and enforce the BEP 27 peer-source restriction: announce only to the private tracker and initiate connections only to peers returned from the private tracker (no DHT, PEX, or LSD peers). Switching trackers on a private torrent disconnects from all current peers and connects only to peers from the new tracker.
6. **Bootstrap:** torrent `nodes` first, then hardcoded `router.utorrent.com:6881` and `dht.transmissionbt.com:6881`. Do **not** add `router.bittorrent.com` — BEP 5 explicitly says not to automatically add it to torrent files or to clients' routing tables. Hostnames are resolved with Boost.Asio resolver under a timeout; tests use `127.0.0.1` mock nodes only and never resolve.

### Step 6b-1 — Bencode encoder

Create [`phase6/BencodeEncoder.hpp`](phase6/BencodeEncoder.hpp) and [`phase6/test_BencodeEncoder.cpp`](phase6/test_BencodeEncoder.cpp).

- `inline std::vector<std::byte> encode_int(int64_t)`, `encode_bytes(std::span<const std::byte>)`, `encode_list(const std::vector<BencodeValue>&)`, `encode_dict(const Dict&)` where `Dict` is `std::map<Bytes, BencodeValue>` from [`BencodeParser.hpp`](phase1/BencodeParser.hpp:73) (map ordering gives sorted keys, as BEP5 requires). Reuse [`BencodeValue`](phase1/BencodeParser.hpp:75) and its constructors; do not add an encoder to [`phase1/BencodeParser.hpp`](phase1/BencodeParser.hpp:196).
- Tests: round-trip int / bytes (including embedded NUL) / list / nested dict through [`Parser::parse()`](phase1/BencodeParser.hpp:241); dict keys are emitted in sorted order regardless of insertion order; negative integers encode correctly.

**Verify:** `bash check.sh` exits 0. Commit: `Phase 6b step 1: bencode encoder`.

### Step 6b-2 — DHT wire types, compact encoding, and UDP transport

Create [`phase6/DhtWire.hpp`](phase6/DhtWire.hpp) and [`phase6/test_DhtWire.cpp`](phase6/test_DhtWire.cpp).

- `using NodeId = std::array<std::byte, 20>;` `struct DhtNode { NodeId id; std::string ip; uint16_t port = 0; };` `struct DhtRequest { std::string transaction_id; std::string query; Dict arguments; };` `struct DhtResponse { std::string transaction_id; std::optional<std::string> error_message; Dict values; };`
- `encode_compact_peers(const std::vector<Peer>&)` → strictly IPv4, 6 bytes per peer (4-byte IP + 2-byte big-endian port) in `values`; `decode_compact_peers(std::span<const std::byte>)` → `std::vector<Peer>`, rejecting truncated groups (length not a multiple of 6) and non-literal addresses with fresh `#<6-hex>` codes. `encode_compact_nodes` / `decode_compact_nodes` → strictly IPv4, 26 bytes per node (20-byte id + 4-byte IP + 2-byte big-endian port) in `nodes`; reject lengths not a multiple of 26. IPv6 compact forms (`values6` / `nodes6`, 18 bytes per peer / 38 bytes per node) are BEP 32, not core BEP 5: do not implement them in this step; if added later, keep them in separate `encode_compact_peers6` / `decode_compact_peers6` / `encode_compact_nodes6` / `decode_compact_nodes6` functions. Caps: reject compact blobs implying more than 100 peers or 100 nodes with a fresh code.
- `build_request(transaction_id, query, arguments)` → bencoded dict with `t`, `y = "q"`, `q`, `a`, and `v` (BEP 5: "A key `v` should be included in every message" — two-character client identifier plus two-character version identifier, e.g. `TT01` for TorrentTop 1; the existing [`make_peer_id()`](phase3/PeerProtocol.hpp:359) format is not a BEP 20 identifier, so `v` is a separate constant). `parse_response(bytes, expected_transaction_id)` → `DhtResponse`, validating `t` matches, `y` is `r` or `e`, and `r` / `e` is a dict; error responses surface `error_message` sanitized via [`sanitize_for_logging()`](phase2/Logging.hpp:17). Transaction ids are 2–4 random bytes.
- `class DhtTransport { public: struct Config { std::chrono::milliseconds timeout{5000}; size_t max_datagram_size = 65536; }; explicit DhtTransport(Config); std::optional<DhtResponse> send_and_wait(const std::string& host, uint16_t port, const std::vector<std::byte>& request, const std::string& transaction_id); };` Synchronous UDP send + receive with a `steady_timer` deadline; returns `nullopt` on timeout, wrong transaction id, or oversized datagram (never throws for network errors — callers treat `nullopt` as "node unresponsive"). Resolve `host` via Asio resolver under the same deadline.
- Tests: compact peer round-trip for IPv4 (6-byte groups); compact node round-trip for IPv4 (26-byte groups); truncated compact blob rejected (length not a multiple of 6 for peers, not a multiple of 26 for nodes); request/response round-trip through [`Parser::parse()`](phase1/BencodeParser.hpp:241); mismatched transaction id rejected; error response parsed with sanitized message.

**Verify:** `bash check.sh` exits 0. Commit: `Phase 6b step 2: DHT wire types, compact encoding, UDP transport`.

### Step 6b-3 — Kademlia routing table

Create [`phase6/DhtRoutingTable.hpp`](phase6/DhtRoutingTable.hpp) and [`phase6/test_DhtRoutingTable.cpp`](phase6/test_DhtRoutingTable.cpp).

- `class DhtRoutingTable { public: static constexpr size_t kBucketSize = 8; static constexpr size_t kAlpha = 3; explicit DhtRoutingTable(NodeId self); void insert(const DhtNode&); std::vector<DhtNode> closest(const NodeId& target, size_t count) const; size_t bucket_count() const; };` BEP 5 bucket model: the table starts as a single bucket covering `0..2^160`; a bucket holds at most `k = 8` nodes; when a bucket containing the node's own id is full, it splits in half (first split: `0..2^159` and `2^159..2^160`) and the nodes are redistributed. A full bucket not containing the node's own id rejects new nodes. `insert` ignores the self node and duplicates; `closest` returns the `count` nearest nodes across buckets in XOR-distance order.
- Tests with fixed `NodeId`s (deterministic, no randomness): insertion into the correct bucket; `closest` returns nodes in XOR-distance order; a full bucket (8 nodes) rejects a 9th distinct node when the bucket does not contain the node's own id; inserting a 9th node into a full bucket containing the node's own id splits it into two buckets and redistributes the nodes; self-insertion is a no-op; empty table returns empty.

**Verify:** `bash check.sh` exits 0. Commit: `Phase 6b step 3: Kademlia routing table`.

### Step 6b-4 — `DhtClient`: ping and iterative `find_node`

Create [`phase6/DhtClient.hpp`](phase6/DhtClient.hpp), [`phase6/mock_dht_node.hpp`](phase6/mock_dht_node.hpp), and [`phase6/test_DhtClient.cpp`](phase6/test_DhtClient.cpp).

- `struct DhtConfig { DhtTransport::Config transport; std::vector<std::pair<std::string, uint16_t>> bootstrap_nodes; size_t max_peers = 50; };` `class DhtClient { public: explicit DhtClient(DhtConfig); bool ping(const DhtNode&); std::vector<DhtNode> find_node(const NodeId& target); DhtRoutingTable& routing_table(); };` Every outgoing BEP 5 query dict (`a`) must include the sender's own 20-byte `id` (the client's own `NodeId`, generated once at construction from `std::random_device`); a query without `id` is malformed and must never be sent. `find_node` runs an iterative lookup: shortlist seeded from the routing table (plus bootstrap nodes on first use), query unqueried shortlist nodes in distance order, insert responding nodes into the routing table, merge returned `nodes` (compact-decoded), stop when the shortlist is exhausted or `k = 8` closer nodes have been found. Unresponsive nodes are skipped, never fatal. The BEP 5 BitTorrent Protocol Extension (reserved-flag last bit + `0x09` PORT message) is **not** implemented in v1 — document it as future work; the routing table is seeded only from torrent `nodes`, bootstrap nodes, and query responses.
- [`mock_dht_node`](phase6/mock_dht_node.hpp): UDP server on `127.0.0.1:0` (port accessor), canned `nodes` / `values` per query type, echoes the request transaction id, supports `ping` / `find_node` / `get_peers` / `announce_peer`, records received requests for assertions, and has a `drop_responses` flag for timeout tests. Destructor closes the socket and joins the serve thread.
- Tests: `ping` against the mock succeeds and against a closed port returns `false`; `find_node` returns the mock's canned nodes and inserts the responding node into the routing table; a mock with `drop_responses` is skipped and the lookup still completes from a second mock; a response with a wrong transaction id is ignored.

**Verify:** `bash check.sh` exits 0. Commit: `Phase 6b step 4: DhtClient ping and find_node`.

### Step 6b-5 — `get_peers` and `announce_peer`

Edit [`phase6/DhtClient.hpp`](phase6/DhtClient.hpp) and [`phase6/test_DhtClient.cpp`](phase6/test_DhtClient.cpp) only.

- `std::vector<Peer> get_peers(const std::array<std::byte, 20>& info_hash);` Iterative lookup targeting the info hash: every outgoing query dict (`a`) must include the sender's own 20-byte `id` (as in Step 6b-4); query `get_peers` with `info_hash` (20 raw bytes) and `token` omitted on first contact; collect `values` (a **list of strings**, each one 6-byte compact peer, compact-decoded per element) and `token` (opaque bytes, stored per responding node); stop when a response carries `values` with peers or when the shortlist is exhausted. `bool announce_peer(const std::array<std::byte, 20>& info_hash, uint16_t port, bool implied_port = false);` Sends `announce_peer` with `id` (the sender's own 20-byte `NodeId`), `info_hash`, `port`, `implied_port` (int 0/1), and the stored token for the target node; returns `true` only on a successful `r` response. Missing token → return `false` without sending (document: announce only to nodes that issued a token).
- Tests: `get_peers` against the mock returns the canned peers and stores the token; `announce_peer` with a stored token succeeds and the mock records `implied_port` and `port`; `announce_peer` without a token sends nothing and returns `false`; a mock returning an `e` error response makes `get_peers` return what it already collected (possibly empty) without throwing.

**Verify:** `bash check.sh` exits 0. Commit: `Phase 6b step 5: DhtClient get_peers and announce_peer`.

### Step 6b-6 — `TorrentInfo` `nodes` / `private` extraction

Edit [`phase3/TorrentInfo.hpp`](phase3/TorrentInfo.hpp:27) and [`phase3/test_TorrentInfo.cpp`](phase3/test_TorrentInfo.cpp) only.

- Add `bool is_private = false;` and `std::vector<std::pair<std::string, uint16_t>> dht_nodes;` to [`TorrentInfo`](phase3/TorrentInfo.hpp:27). In [`parse_torrent()`](phase3/TorrentInfo.hpp:134): the `private` flag (BEP 27) lives inside the **`info` dictionary**, not at the top level — `info.private` present and an integer `1` → `is_private = true` (other integer values → fresh `#<6-hex>` code; non-integer → fresh code); a top-level `private` key is ignored. Top-level `nodes` must be a list of `[host, port]` pairs, each a list of exactly two elements: a byte string `host` (non-empty, no control bytes) and a **bencode integer** `port` in 1–65535 (fresh code per violation; a byte-string port is rejected). Absent keys are valid.
- Tests: synthetic torrent with `info.private = 1` and two `nodes` entries (byte-string host + integer port) parses correctly; `info.private = 2` rejected; `nodes` entry with one element rejected; integer port `0` and `99999` rejected; byte-string port rejected; absent keys leave defaults.

**Verify:** `python3 check_hex_codes.py .` OK; `bash check.sh` exits 0. Commit: `Phase 6b step 6: TorrentInfo nodes and private extraction`.

### Step 6b-7 — Controller, CLI, and experiment integration

Edit [`phase5/DownloadController.hpp`](phase5/DownloadController.hpp:35), [`phase5/CliOptions.hpp`](phase5/CliOptions.hpp:18), [`phase5/torrenttop.cpp`](phase5/torrenttop.cpp:77), and their tests.

- [`CliOptions`](phase5/CliOptions.hpp:18) gains `bool dht = true;` with `--no-dht`. [`DownloadConfig`](phase4/DownloadSession.hpp:32) gains `bool dht = true;`. [`DownloadController`](phase5/DownloadController.hpp:35) takes an optional `DhtClient` (constructed by [`torrenttop.cpp`](phase5/torrenttop.cpp:77) from `info.dht_nodes` plus the hardcoded bootstrap list, or disabled when `dht == false` or `info.is_private`). In [`run_once()`](phase5/DownloadController.hpp:69), after the tracker announce, if DHT is enabled, query `get_peers(info_hash)` and merge the results into the peer list deduplicated by `ip:port` (tracker peers first); DHT errors are non-fatal. When seeding starts, call `announce_peer(info_hash, listen_port)`. For private torrents, enforce the BEP 27 peer-source restriction: announce only to the private tracker and initiate connections only to peers returned from the private tracker (no DHT, PEX, or LSD peers); switching trackers disconnects from all current peers and connects only to peers from the new tracker. Existing tests keep DHT disabled by default in their fixtures.
- Create [`phase6/exp_dht.cpp`](phase6/exp_dht.cpp): start two [`mock_dht_node`](phase6/mock_dht_node.hpp) instances, run `find_node` and `get_peers` against them, assert the canned peers are returned. Register in [`CMakeLists.txt`](CMakeLists.txt:88) and [`check.sh`](check.sh:60).
- Update [`README.md`](README.md:52): mark Phase 6b done, document `--no-dht`, private-torrent behaviour, and the new counts (28 executables, 19 test suites — re-count from [`CMakeLists.txt`](CMakeLists.txt:64)).

**Verify:** `bash check.sh` exits 0. Commit: `Phase 6b step 7: DHT controller integration and experiment`.

---

## Phase 6c — Protocol Encryption (MSE/PE)

### Design decisions (fixed — do not revisit during implementation)

1. **MSE/PE is an independent specification, not a BEP.** BEP 6 is the Fast Extension and BEP 9 is `ut_metadata` (magnet links); neither is MSE/PE. The agent must read the MSE/PE specification before Step 6c-2 and record, in the header comment of [`phase6/MseHandshake.hpp`](phase6/MseHandshake.hpp), the exact 5-step handshake, key-derivation, and drop-byte rules implemented. RC4 only in v1: `crypto_provide` / `crypto_select` advertise `0x01` (plaintext) and `0x02` (RC4) only — no AES. If the specification requires advertising AES for interoperability, stop and report — do not implement AES speculatively.
2. **MSE/PE runs before the BitTorrent handshake, on the raw TCP stream.** It does NOT run after a plaintext handshake and does NOT use a reserved byte in the handshake. The BitTorrent handshake ([`build_handshake()`](phase3/PeerProtocol.hpp:104)) is not exchanged after the MSE/PE handshake completes: it is carried as the initiator's initial payload data `IA` inside step 3 of the MSE/PE handshake (see Step 6c-2), and the responder's payload stream starts immediately after its step-4 response. [`PeerConnection::handshake()`](phase3/PeerConnection.hpp:231) must therefore be restructured: MSE/PE negotiation first (when enabled), with the BitTorrent handshake embedded as `IA` / read from the payload stream.
3. **Encryption is opt-in per connection.** [`PeerConfig`](phase3/PeerConnection.hpp:37) gains `enum class EncryptionMode { Disabled, Preferred, Required };` with default `Preferred` for downloads and `Disabled` for the existing [`DownloadSession`](phase4/DownloadSession.hpp:50) tests unless they opt in. `Preferred` falls back to plaintext when the peer does not support encryption; `Required` throws a fresh `#<6-hex>` code instead.
4. **RC4 is obfuscation, not confidentiality.** Document this in [`phase6/Rc4.hpp`](phase6/Rc4.hpp) and [`README.md`](README.md:52). Nonces are random per connection; keys are never logged; encrypt and decrypt streams are independent.
5. **Seeding accepts both.** [`SeedServer`](phase6/SeedServer.hpp) detects incoming MSE/PE vs plaintext by checking whether the first incoming bytes match the plaintext handshake prefix (`19` followed by `"BitTorrent protocol"`) or an incoming Diffie-Hellman public key (`Ya`); it then runs the MSE/PE responder side or the plaintext handshake accordingly, falling back to plaintext when the peer does not support encryption.

### Step 6c-1 — RC4

Create [`phase6/Rc4.hpp`](phase6/Rc4.hpp) and [`phase6/test_Rc4.cpp`](phase6/test_Rc4.cpp).

- `class Rc4 { public: explicit Rc4(std::span<const std::byte> key); void drop(size_t count); void crypt(std::span<std::byte> data); };` Key-scheduling algorithm (KSA) over a 256-byte state, then keystream generation (PRGA). Keys of length 0 throw a fresh `#<6-hex>` code; keys longer than 256 bytes throw a fresh code. `crypt` transforms in place and is its own inverse.
- Tests against published RC4 test vectors from RFC 6229 (Key / Plaintext / ciphertext `BBF316E8D940AF0AD3`, Wiki / pedia / `1021BF0420`, Secret / Attack at dawn / `45A01F645FBCA0B6E8DFF8C747A38D8D` — verify each vector against the RFC 6229 source before asserting it, do not invent vectors): encrypt then decrypt round-trips; `drop(1024)` changes the keystream as specified; two instances with the same key produce identical streams.

**Verify:** `bash check.sh` exits 0. Commit: `Phase 6c step 1: RC4`.

### Step 6c-2 — MSE/PE handshake (initiator side) and encrypted message stream

Create [`phase6/MseHandshake.hpp`](phase6/MseHandshake.hpp) and edit [`phase3/PeerConnection.hpp`](phase3/PeerConnection.hpp:100). MSE/PE runs **before** the BitTorrent handshake on the raw TCP stream; the BitTorrent handshake is carried as the initiator's initial payload data `IA` inside step 3, and the responder's payload stream starts immediately after its step-4 response.

- [`phase6/MseHandshake.hpp`](phase6/MseHandshake.hpp): implement the 5-step MSE/PE handshake exactly as specified, recording the rules in the header comment:
  1. **Diffie-Hellman key exchange.** 768-bit DH with `G = 2` and the standard MSE/PE safe prime `P = 0xFFFFFFFFFFFFFFFFC90FDAA22168C234C4C6628B80DC1CD129024E088A67CC74020BBEA63B139B22514A08798E3404DDEF9519B3CD3A431B302B0A6DF25F14374FE1356D6D51C245E485B576625E7EC6F44C42E9A63A36210000000000090563` (record the prime in the header comment; do not invent one). Private exponents `Xa` / `Xb` are random integers of at least 128 bits, at most 180 bits (160 bits preferred). Step 1: A sends `Ya, PadA` — the 768-bit public key `Ya = (G^Xa) mod P` first, then random `PadA` of 0–512 bytes. Step 2: B sends `Yb, PadB` in the same order. The shared secret `S = (Ya^Xb) mod P = (Yb^Xa) mod P` is 768 bits, encoded big-endian. Early termination: if a side sends less than 96 bytes within 30 seconds, or more than 608 bytes, the handshake is invalid.
  2. **Initiator request (step 3).** Send `HASH('req1', S)`, then `HASH('req2', SKEY) ^ HASH('req3', S)`, then `ENCRYPT(VC, crypto_provide, len(PadC), PadC, len(IA))`, then `ENCRYPT(IA)`, where `HASH` is SHA-1 (20-byte binary output), `SKEY` is the 20-byte `info_hash`, `VC` is an 8-byte string set to `0x00` (all zero bytes), `crypto_provide` is a 32-bit bitfield `0x01` (plaintext) | `0x02` (RC4), `PadC` is arbitrary data of 0–512 bytes (zeroed for padding-only use), `len(X)` is the length of `X` in 2 bytes, and `IA` is the initiator's initial payload data — the BitTorrent handshake prefix + handshake (up to 65535 bytes; `IA` is atomic and must not block). `ENCRYPT` is RC4 keyed with `HASH('keyA', S, SKEY)` (drop the first 1024 bytes of the RC4 output first); consecutive `ENCRYPT` calls continue the same stream (no reinitialization, no key change).
  3. **Responder response (step 4).** The responder verifies `HASH('req1', S)` and `HASH('req2', SKEY) ^ HASH('req3', S)`, decrypts the request, and replies with `ENCRYPT(VC, crypto_select, len(PadD), PadD)`, then immediately starts `ENCRYPT2(Payload Stream)`, where `crypto_select` is a single bit from `crypto_provide` and `PadD` is arbitrary data of 0–512 bytes (zeroed for padding-only use). The response is encrypted with RC4 keyed with `HASH('keyB', S, SKEY)` (drop the first 1024 bytes first). `ENCRYPT2` is the negotiated method: `0x01` plaintext (payload follows unencrypted after the specified length), `0x02` RC4-160 (the `ENCRYPT` RC4 stream is continued — no reinitialization, no key change). Step 5: A sends `ENCRYPT2(Payload Stream)`.
  4. **Key derivation.** There is no separate payload key derivation: the payload stream uses the same `ENCRYPT` RC4 streams keyed with `HASH('keyA', S, SKEY)` (A's outgoing) and `HASH('keyB', S, SKEY)` (B's outgoing), each with the first 1024 bytes discarded. If `crypto_select` is `0x01` (plaintext), no RC4 streams are installed and the payload follows in the clear.
  5. **Cipher selection.** `crypto_provide` / `crypto_select` bitfield: `0x01` = plaintext, `0x02` = RC4 only (no AES). Any other bit set in `crypto_select` is rejected with a fresh `#<6-hex>` code.
- [`PeerConnection`](phase3/PeerConnection.hpp:100): add `EncryptionMode encryption` to [`PeerConfig`](phase3/PeerConnection.hpp:37). Restructure [`handshake()`](phase3/PeerConnection.hpp:231): when encryption is `Preferred` or `Required`, run the MSE/PE initiator handshake first, embedding the BitTorrent handshake as `IA` in step 3; on success with `crypto_select == 0x02`, wrap every subsequent [`read_exact()`](phase3/PeerConnection.hpp:537) / [`write_exact()`](phase3/PeerConnection.hpp:563) with the continued RC4 streams (no reinitialization — the streams already dropped their first 1024 bytes during the handshake), then read the responder's BitTorrent handshake from the payload stream. When the peer declines encryption, `Preferred` continues with a plaintext BitTorrent handshake and `Required` throws a fresh `#<6-hex>` code. `Disabled` keeps the current plaintext-only behaviour byte-for-byte.
- Tests in [`phase3/test_PeerConnection.cpp`](phase3/test_PeerConnection.hpp): an MSE/PE-capable [`mock_peer`](phase3/mock_peer.hpp:63) (see Step 6c-3) completes the MSE/PE handshake and a `Piece` exchange encrypted; `Required` against a plaintext-only mock throws; `Preferred` against a plaintext-only mock succeeds in plaintext.

**Verify:** `python3 check_hex_codes.py .` OK; `bash check.sh` exits 0. Commit: `Phase 6c step 2: MSE/PE initiator handshake and encrypted message stream`.

### Step 6c-3 — `mock_peer` encryption support (responder side)

Edit [`phase3/mock_peer.hpp`](phase3/mock_peer.hpp:63) and [`phase3/test_PeerConnection.cpp`](phase3/test_PeerConnection.hpp) only.

- Add `enum class EncryptionSupport { PlaintextOnly, Mse }; EncryptionSupport encryption = EncryptionSupport::PlaintextOnly;` to `MockPeerConfig`. In `Mse` mode, before reading the BitTorrent handshake, perform the responder side of the MSE/PE handshake: read the initiator's `Ya` then `PadA`, generate `Xb` / `Yb` (160-bit exponent) and send `Yb, PadB`, verify `HASH('req1', S)` and `HASH('req2', SKEY) ^ HASH('req3', S)`, decrypt the request with the `HASH('keyA', S, SKEY)` stream (drop 1024 bytes first), reply with `ENCRYPT(VC, crypto_select, len(PadD), PadD)` selecting `0x02` (RC4) using the `HASH('keyB', S, SKEY)` stream (drop 1024 bytes first), then read the initiator's BitTorrent handshake from `IA` and encrypt/decrypt all subsequent frames with the continued RC4 streams (no reinitialization) via [`Rc4`](phase6/Rc4.hpp). Keep the existing plaintext behaviour byte-for-byte when `PlaintextOnly`.
- Tests: encrypted handshake + `Piece` exchange succeeds; a client with `EncryptionMode::Required` against a `PlaintextOnly` mock throws; a client with `Preferred` against a `PlaintextOnly` mock succeeds.

**Verify:** `bash check.sh` exits 0. Commit: `Phase 6c step 3: mock_peer MSE/PE responder support`.

### Step 6c-4 — `PeerServerConnection` MSE/PE responder side

Edit [`phase6/PeerServerConnection.hpp`](phase6/PeerServerConnection.hpp) and [`phase6/test_SeedServer.cpp`](phase6/test_SeedServer.cpp) only.

- [`PeerServerConnection`](phase6/PeerServerConnection.hpp) must detect incoming MSE/PE vs plaintext by checking whether the first incoming bytes match the plaintext handshake prefix (`19` followed by `"BitTorrent protocol"`) or an incoming Diffie-Hellman public key (`Ya`). On a plaintext prefix, run the existing plaintext handshake path. On a DH public key, run the MSE/PE responder side exactly as in Step 6c-3 (read `Ya` then `PadA`, send `Yb, PadB`, verify `req1` / `req2`, decrypt the request with the `HASH('keyA', S, SKEY)` stream, reply with `crypto_select` using the `HASH('keyB', S, SKEY)` stream, drop 1024 bytes per stream first), then read the BitTorrent handshake from `IA` and continue the RC4 streams (no reinitialization) for all subsequent frames. A malformed MSE/PE prefix that matches neither is rejected with a fresh `#<6-hex>` code.
- Tests in [`phase6/test_SeedServer.cpp`](phase6/test_SeedServer.cpp): an encrypted client downloads from the seed server byte-exact; a plaintext client still downloads byte-exact; a client with `EncryptionMode::Required` against a plaintext-only seed server throws.

**Verify:** `bash check.sh` exits 0. Commit: `Phase 6c step 4: PeerServerConnection MSE/PE responder side`.

### Step 6c-5 — Download, multi-peer, and seeding integration

Edit [`phase4/DownloadSession.hpp`](phase4/DownloadSession.hpp:50), [`phase6/MultiPeerSession.hpp`](phase6/MultiPeerSession.hpp), [`phase6/SeedServer.hpp`](phase6/SeedServer.hpp), [`phase5/DownloadController.hpp`](phase5/DownloadController.hpp:35), [`phase5/CliOptions.hpp`](phase5/CliOptions.hpp:18), [`phase5/torrenttop.cpp`](phase5/torrenttop.cpp:77), and their tests.

- [`DownloadSession`](phase4/DownloadSession.hpp:50) and [`MultiPeerSession`](phase6/MultiPeerSession.hpp) pass `peer_id` and the encryption mode from their configs into [`PeerConnection::handshake()`](phase3/PeerConnection.hpp:231) (the plumbing from Step 6a-1), which runs the MSE/PE initiator handshake before the BitTorrent handshake when encryption is enabled, embedding the BitTorrent handshake as `IA`. [`SeedServer`](phase6/SeedServer.hpp) negotiates encryption per incoming connection via [`PeerServerConnection`](phase6/PeerServerConnection.hpp) (Step 6c-4).
- [`CliOptions`](phase5/CliOptions.hpp:18) gains `EncryptionMode encryption = EncryptionMode::Preferred;` with `--encryption disabled|preferred|required`. [`torrenttop.cpp`](phase5/torrenttop.cpp:77) wires it into `PeerConfig`.
- Tests: [`phase4/test_DownloadSession.cpp`](phase4/test_DownloadSession.cpp) encrypted download against an MSE mock completes byte-exact; [`phase6/test_MultiPeerSession.cpp`](phase6/test_MultiPeerSession.cpp) mixed encrypted + plaintext peers complete; [`phase6/test_SeedServer.cpp`](phase6/test_SeedServer.cpp) an encrypted client downloads from the seed server.

**Verify:** `bash check.sh` exits 0. Commit: `Phase 6c step 5: encryption integration`.

### Step 6c-6 — Experiment and README

- Create [`phase6/exp_encrypted.cpp`](phase6/exp_encrypted.cpp): encrypted download from an MSE [`mock_peer`](phase3/mock_peer.hpp:63) via [`DownloadSession`](phase4/DownloadSession.hpp:50), byte-exact assertion. Register in [`CMakeLists.txt`](CMakeLists.txt:88) and [`check.sh`](check.sh:60).
- Update [`README.md`](README.md:52): mark Phase 6 complete, document `--encryption`, the RC4-only / obfuscation-not-confidentiality limitation, and the final counts (31 executables, 21 test suites — re-count from [`CMakeLists.txt`](CMakeLists.txt:64)).

**Verify:** `bash check.sh` exits 0; `ctest --test-dir build` reports 21/21. Commit: `Phase 6c step 6: encrypted experiment, README`.

---

## Definition of done

- Step 0 gate green before any Phase 6 code; every step committed individually, `git status --short` empty, nothing pushed.
- `bash check.sh` exits 0 on the final tree (astyle check, cppcheck, hex codes, forbidden functions, ASan+UBSan build, all `test_*` suites, all hermetic experiments).
- `python3 check_hex_codes.py .` reports all codes unique.
- [`README.md`](README.md:52) counts match [`CMakeLists.txt`](CMakeLists.txt:64) and [`check.sh`](check.sh:60); Phase 6 (`6a`, `6b`, `6c`) is marked done.
- No step introduced a behaviour change beyond its stated scope; any premise found wrong during implementation is recorded in the commit message, not silently worked around.
- Manual smoke test (requires a TTY and a reachable `http://` tracker): `./build/bin/torrenttop phase1/archlinux-2026.10.01-x86_64.iso.torrent /tmp/tt_out --max-peers 4` — confirm progress advances, seeding starts after completion, and `q` / `Ctrl-C` exits cleanly. The headless equivalents (`exp_multi_peer`, `exp_seed`, `exp_dht`, `exp_encrypted`) run in `bash check.sh`.
