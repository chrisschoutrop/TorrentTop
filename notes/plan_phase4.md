# Phase 4 Plan — File I/O, piece picking, and download to disk

Goal: implement everything listed under "Phase 4 (Everything else core related)" in [`README.md`](README.md:40): file I/O for assembled pieces, a strategy for picking which pieces to download, and whatever else is required to make the main functionality work end-to-end. End state: a hermetic, single-peer download from a loopback mock peer to real files on disk, byte-exact and SHA-1 verified, with rarest-first piece picking and resume via on-disk verification. Everything must stay hermetic (loopback-only tests, no live network in the default gate), pass `bash check.sh`, and follow project conventions (header-only `.hpp`, astyle allman/tabs, Boost.Test, unique `#<6-hex>` error codes, commit-only-no-push after each step). This plan follows the structure of [`plan_phase3.md`](plan_phase3.md:1).

## Current state (facts to preserve)

- 13 executables in [`CMakeLists.txt`](CMakeLists.txt:69) (`TORRENTTOP_TARGETS`); ctest runs 7 `test_*` executables with `WORKING_DIRECTORY` set to their phase dir; `exp_announce` is excluded from the default gate (live network, `TORRENTTOP_LIVE_NETWORK=1` opt-in).
- [`check.sh`](check.sh) is the full hermetic gate: astyle → cppcheck (`--std=c++23`, error-exitcode) → `python3 check_hex_codes.py` → forbidden-function regex (bans raw `new(`/`delete(`, `sscanf`, etc., [`check.sh`](check.sh:44)) → CMake build → runs every binary from its phase dir under `timeout 120s`.
- Conventions: header-only; `-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror`; ASan+UBSan ON by default (`TORRENTTOP_ASAN`); experiments (`exp_*`) before/alongside main code; every error string carries a unique `#<6-hex>` code (enforced by [`check_hex_codes.py`](check_hex_codes.py:56)).
- [`phase3/TorrentInfo.hpp`](phase3/TorrentInfo.hpp:19) `TorrentInfo` holds `info_hash`, `piece_length`, `pieces`, `total_size`, `name` only. [`parse_torrent()`](phase3/TorrentInfo.hpp:134) sums `files[*].length` into `total_size` but **discards the file list and per-file paths** — file I/O cannot be built on it as-is. Single-file `name` is optional (defaults to empty).
- [`phase3/PieceAssembler.hpp`](phase3/PieceAssembler.hpp:48) `add_block()` verifies a completed piece by SHA-1, but there is **no accessor for verified bytes**: [`release_piece()`](phase3/PieceAssembler.hpp:130) frees the buffer, so a caller cannot write a verified piece to disk. `is_verified()`, `is_corrupt()`, `pieces_verified()`, `memory_usage_bytes()` exist.
- [`phase3/PeerConnection.hpp`](phase3/PeerConnection.hpp:186) is a synchronous single-peer client: `connect()`, `handshake()`, `receive_message()` (keep-alive → `nullopt`), `send_request()`, `send_have()`, `send_bitfield()`, `send_interested()`. No listening socket, no multi-peer support.
- [`phase3/PeerProtocol.hpp`](phase3/PeerProtocol.hpp:233) `BitField` is MSB-first with `from_bytes(bytes, bit_count)`; [`parse_piece_payload()`](phase3/PeerProtocol.hpp:319) parses `<index><begin><block>`; `kMaxBlockSize = 16384` ([`phase3/PeerProtocol.hpp`](phase3/PeerProtocol.hpp:55)).
- [`phase3/mock_peer.hpp`](phase3/mock_peer.hpp:28) serves one connection at a time, always sends an all-have bitfield + unchoke, serves pieces from `MockPeerConfig::pieces`, and `corrupt_piece_index` flips the first byte of **every** block of that piece (not just the first attempt). `request_count()` is an atomic counter.
- [`phase3/exp_peer.cpp`](phase3/exp_peer.cpp:163) proves the request/response loop in-memory only: sequential pieces, 16384-byte blocks, `wait_for_piece()` skipping keep-alives, `release_piece()` after verification. No file I/O, no piece picking.
- [`phase2/TrackerClient.hpp`](phase2/TrackerClient.hpp:70) `Peer { std::string ip; uint16_t port }` and `announce_all()` already exist. Phase 4 consumes `Peer` lists; it does not call trackers itself.

## Design decisions (fixed — do not revisit during implementation)

1. **New directory `phase4/`** for all new headers, tests, and experiments. Additive edits only to [`phase3/TorrentInfo.hpp`](phase3/TorrentInfo.hpp:19), [`phase3/PieceAssembler.hpp`](phase3/PieceAssembler.hpp:34), [`CMakeLists.txt`](CMakeLists.txt:69), [`check.sh`](check.sh), and [`README.md`](README.md:40) (final step). No changes to phase 1/2 sources, [`phase3/PeerConnection.hpp`](phase3/PeerConnection.hpp:93), [`phase3/PeerProtocol.hpp`](phase3/PeerProtocol.hpp:1), or [`phase3/mock_peer.hpp`](phase3/mock_peer.hpp:55).
2. **Single-peer, sequential in Phase 4.** [`DownloadSession`](phase4/DownloadSession.hpp) connects to one peer at a time and iterates a peer list on failure. Parallel multi-peer threads are deferred to Phase 5: [`PeerConnection`](phase3/PeerConnection.hpp:93) is synchronous/blocking, and parallelizing needs shared-state synchronization that must not be improvised here. [`PiecePicker`](phase4/PiecePicker.hpp) already models multi-peer availability (counts across peers), so Phase 5 can parallelize without redesigning the picker.
3. **No tracker calls, no listening socket, no seeding in Phase 4.** `DownloadSession` takes a `std::vector<Peer>` (from [`TrackerClient::announce_all()`](phase2/TrackerClient.hpp:582) in Phase 5 glue) and a `PeerConfig`. Announce-URL extraction from `.torrent` files is Phase 5 glue, not Phase 4.
4. **File layout (BEP-3).** Single-file torrent: output is `output_root / name`. Multi-file torrent: output is `output_root / name / <path components...>`, one file per `files[*]` entry, in torrent order. Pieces are contiguous across files in torrent order; a piece may span file boundaries. To make this unambiguous for `FileWriter`, `TorrentInfo` gains a `bool is_multi_file = false` flag (Step 1): `parse_torrent()` sets it when the `files` key is used, and `FileWriter` prepends `info.name` to each entry's `path` **only when `is_multi_file` is true** — never for single-file torrents, where `files[0].path` already is `{name}` (prepending would produce `output_root / name / name`). Zero-length files are valid BEP-3 entries (e.g. `.gitkeep`, empty `__init__.py`): they are created as empty files, occupy no bytes in the piece-offset mapping, and are skipped by `write_piece()`/`scan_existing()` range loops.
5. **Path safety, validated twice.** Torrent-supplied names/paths are untrusted. [`parse_torrent()`](phase3/TorrentInfo.hpp:134) rejects empty names/paths, empty components, `.` and `..` components, and components containing `/`, `\`, or NUL. [`FileWriter`](phase4/FileWriter.hpp) re-validates every component before any filesystem call (hand-built `TorrentInfo` bypasses the parser). No filesystem call may happen before validation passes.
6. **Preallocation, open-per-operation.** [`FileWriter`](phase4/FileWriter.hpp) constructor creates directories and creates each file **only if missing** (never with `std::ios::trunc` — truncating an existing file would destroy resume data before `scan_existing()` runs), then resizes every file to its full length via `std::filesystem::resize_file` (sparse on most filesystems). `write_piece()` opens the target file with `std::fstream` (`in|out|binary`), seeks, writes, flushes, and closes — no persistent handles, no `mmap`, no raw `new`/`delete`. `write_piece()` is synchronous: data is visible to other processes immediately after it returns.
7. **Resume via on-disk verification.** [`FileWriter::scan_existing()`](phase4/FileWriter.hpp) returns a `BitField` of pieces whose bytes on disk hash to the expected SHA-1. Missing, short, or corrupt files mark pieces absent (never throw). [`DownloadSession`](phase4/DownloadSession.hpp) seeds its `have` set from this scan and never re-downloads verified pieces. [`PieceAssembler`](phase3/PieceAssembler.hpp:34) is per-run only; it is not seeded with resumed pieces.
8. **Piece picking is pure logic.** [`PiecePicker`](phase4/PiecePicker.hpp) knows nothing about sockets or files. It tracks per-peer `BitField`s, computes availability counts, and returns the next piece not in `have` and not in-flight, with availability > 0. Strategies: `RarestFirst` (default; lowest availability, tie-break lowest index), `Sequential` (lowest eligible index), `Random` (uniform among eligible, seeded `std::mt19937_64` for determinism). Block splitting (16384 bytes) stays in the session loop, as in [`exp_peer.cpp`](phase3/exp_peer.cpp:163).
9. **Corrupt pieces are retried, bounded.** A piece that fails SHA-1 verification is marked failed and re-picked; after `max_corrupt_attempts` (default 3) corrupt completions for the same piece, [`DownloadSession`](phase4/DownloadSession.hpp) throws. A peer that lacks remaining pieces (picker returns no eligible piece) throws; `download_from_peers()` catches per-peer exceptions and tries the next peer, rethrowing the last error only if all peers fail.
10. **Build wiring per step.** Each step adds its targets to `TORRENTTOP_TARGETS` in [`CMakeLists.txt`](CMakeLists.txt:69), links `Boost::unit_test_framework` for test executables, adds ctest entries with `WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase4`, and appends a run block (from `phase4/`, under `timeout 120s`) to [`check.sh`](check.sh). The gate must pass at the end of every step. Tests write only under `std::filesystem::temp_directory_path()` in a unique subdir, removed via RAII fixture — never into the workspace.

Download flow covered by this plan:

```mermaid
sequenceDiagram
participant S as DownloadSession
participant W as FileWriter
participant P as PeerConnection
participant M as mock_peer
participant A as PieceAssembler
S->>W : scan_existing on disk
S->>P : connect and handshake
P->>M : handshake
M-->>P : bitfield and unchoke
S->>P : own bitfield and interested
loop per piece picked by PiecePicker
  S->>P : request block
  P->>M : request
  M-->>P : piece
  S->>A : add_block
  S->>W : write_piece verified
  S->>P : have
end
```

## Steps

### Step 1 — `TorrentInfo` file-list extension (additive)

Edit [`phase3/TorrentInfo.hpp`](phase3/TorrentInfo.hpp:19) only (plus its existing test):

- Add `struct TorrentFile { std::vector<std::string> path; uint64_t length = 0; };`, `std::vector<TorrentFile> files;`, and `bool is_multi_file = false;` to `TorrentInfo`. Keep `info_hash`, `piece_length`, `pieces`, `total_size`, `name`, `piece_count()`, `piece_size()`, `piece_hash()` unchanged. `is_multi_file` is the single source of truth for the layout rule in Decision 4: `FileWriter` prepends `info.name` to each entry's `path` only when it is true.
- In [`parse_torrent()`](phase3/TorrentInfo.hpp:134): single-file (`length` present) → if `name` is present, `files = {{ {name}, length }}` and `is_multi_file = false`; if `name` is absent, leave `files` empty (preserve current optional-name behavior). Multi-file (`files` present) → set `is_multi_file = true` and, for each entry, read `length` and `path` (list of byte strings, required). Populate `files` in torrent order. **Zero-length files are valid:** allow `length == 0` in multi-file entries (create the empty file, occupy no piece bytes — Decision 4); keep the existing `*entry_length <= 0` rejection only for negative values, and keep the single-file `length <= 0` rejection unchanged.
- Validate: `path` must be a non-empty list; every component must be a non-empty byte string, not `.` or `..`, and contain no `/`, `\`, or NUL byte. Single-file `name`, when present, must be non-empty, not `.`/`..`, and contain no `/`, `\`, or NUL. Every violation throws `std::invalid_argument` with a fresh unique `#<6-hex>` code.
- Both `length` and `files` present: first grep [`phase3/test_TorrentInfo.cpp`](phase3/test_TorrentInfo.cpp) for a torrent containing both keys. If none exists, throw `std::invalid_argument` with a fresh `#<6-hex>` (ambiguous). If one exists and expects success, keep the current length-precedence behavior and document it in a header comment instead.
- Do not add an `announce` field (Phase 5 glue, decision 3).

Extend [`phase3/test_TorrentInfo.cpp`](phase3/test_TorrentInfo.cpp) (existing target, no CMake change):

- Arch torrent: assert `files.size() == 1`, `files[0].path == {"archlinux-2026.10.01-x86_64.iso"}` (verify the actual `name` from the file if different), `files[0].length == total_size`.
- Synthetic single-file: assert `files` has one entry with the expected name/length.
- Synthetic multi-file: assert two entries, paths preserved in order, lengths preserved, `total_size` equals their sum.
- Malformed, each asserting `std::invalid_argument` and its specific `#<6-hex>`: `files` entry missing `path`; `path` is an empty list; `path` component `..`; `path` component containing `/`; single-file `name` equal to `..`.

**Verify:** `python3 check_hex_codes.py` OK; `cmake -S . -B build && cmake --build build -j` succeeds; `ctest --test-dir build` → 7/7 pass; `bash check.sh` passes end-to-end. Then `git add -A && git commit -m "Phase 4 step 1: TorrentInfo file list"` (commit only, no push).

### Step 2 — `PieceAssembler` verified-bytes accessor (additive)

Edit [`phase3/PieceAssembler.hpp`](phase3/PieceAssembler.hpp:34) only (plus its existing test):

- Add `std::span<const std::byte> verified_piece_bytes(size_t index) const` returning a span into the piece buffer if `index` is in range, the piece is verified, and it has not been released; otherwise return an empty span. Document the lifetime in a header comment: valid until `release_piece(index)` or destruction of the assembler; callers must write or copy before releasing.
- Add `void reset_piece(size_t index)` to discard a piece's state so it can be re-downloaded. This is required because a corrupt piece keeps its buffer and fill bitset and `release_piece()` is a documented no-op for corrupt pieces — without a reset, the first block of a retry would be rejected as `Duplicate`. `reset_piece()` clears the buffer, fill bitset, `filled_count`, and the `verified`/`corrupt`/`released` flags; it is a no-op (never throws) for out-of-range indices. Document this in the header comment.
- No other behavior changes. [`exp_peer.cpp`](phase3/exp_peer.cpp:163) must be untouched and still pass.

Extend [`phase3/test_PieceAssembler.cpp`](phase3/test_PieceAssembler.cpp) (existing target, no CMake change):

- After a piece completes and verifies, `verified_piece_bytes(index).size() == piece_size(index)` and the bytes equal the source content slice.
- After `release_piece(index)`, the span is empty.
- Unverified (partially filled) piece → empty span. Corrupt piece → empty span. Out-of-range index → empty span.
- `reset_piece()` on a corrupt piece: `is_corrupt()` becomes false, `memory_usage_bytes()` drops to 0, and re-adding the correct blocks verifies the piece (no `Duplicate` on the first block).

**Verify:** `ctest --test-dir build` → 7/7 pass; `bash check.sh` passes end-to-end. Then `git add -A && git commit -m "Phase 4 step 2: PieceAssembler verified-bytes accessor"` (commit only, no push).

### Step 3 — `phase4/FileWriter.hpp` + tests

Create `phase4/FileWriter.hpp` (header-only; includes [`phase3/TorrentInfo.hpp`](phase3/TorrentInfo.hpp:19) and [`phase3/PeerProtocol.hpp`](phase3/PeerProtocol.hpp:1) for `BitField`):

- `class FileWriter { public: FileWriter(const TorrentInfo& info, const std::filesystem::path& output_root); void write_piece(size_t index, std::span<const std::byte> data); BitField scan_existing(); };` No `flush()` method and no persistent handles (decision 6).
- Constructor: throw `std::invalid_argument` with a fresh `#<6-hex>` if `info.files` is empty, any `path` is empty, any component is empty/`.`/`..`/contains `/`, `\`, or NUL, or any `length` is negative (impossible for `uint64_t` — so in practice only the path checks fire). **Zero-length files are allowed** (Decision 4): create them as empty files and skip them in the offset-mapping loops. Resolve each entry's on-disk path as `output_root / (info.is_multi_file ? info.name : "") / <path components...>` — prepend `info.name` **only** when `info.is_multi_file` is true; for single-file torrents `files[0].path` already is `{name}`, so prepending would produce `output_root / name / name`. Compute cumulative file offsets. For each file, in this order: `create_directories(parent)`, then create the file **only if `!std::filesystem::exists(path)`** (via `std::ofstream(path, std::ios::binary | std::ios::app)` — never `std::ios::trunc`, which would destroy resume data), then `std::filesystem::resize_file(path, length)` to preallocate (it throws if the file does not exist, hence the create-first order). Throw `std::runtime_error` with a fresh `#<6-hex>` on any filesystem failure.
- `write_piece(index, data)`: throw `std::invalid_argument` with a fresh `#<6-hex>` if `index >= piece_count()` or `data.size() != piece_size(index)`. Map the global piece range `[index * piece_length, index * piece_length + piece_size(index))` across files in order, skipping zero-length files; for each overlapping subrange, open the file (`std::fstream`, `in|out|binary`), `seekp(file_offset)`, `write()`, check `stream.good()`, close. Throw `std::runtime_error` with a fresh `#<6-hex>` on any I/O failure. Use overflow-safe `uint64_t` arithmetic throughout.
- `scan_existing()`: return a `BitField(info.piece_count())`. For each piece, assemble its bytes in memory by reading the overlapping subranges from disk, skipping zero-length files; if any file is missing, short, or unreadable, leave the bit clear. Otherwise hash with `compute_info_hash()` and set the bit iff the hash equals `piece_hash(index)`. Never throw for missing/corrupt files.

Create `phase4/test_FileWriter.cpp` (Boost.Test, `BOOST_TEST_MODULE`). Fixture: unique subdir under `std::filesystem::temp_directory_path()`, `remove_all()` in the destructor. Build `TorrentInfo` by hand (set `piece_length`, `total_size`, `pieces` hashes via `compute_info_hash()`, `files`) — no `.torrent` parsing needed.

- Single-file: write all pieces → file bytes equal the source content exactly; `file_size == total_size`.
- Multi-file: two files, piece length chosen so one piece spans the file boundary → each file's bytes equal the expected content slice.
- Preallocation: immediately after construction, both files exist with `file_size` equal to their lengths, before any `write_piece()`.
- Zero-length file: a multi-file torrent with a 0-byte entry between two non-empty files constructs without throwing, the empty file exists with `file_size == 0`, and writing all pieces produces the correct bytes in the non-empty files.
- `write_piece` with wrong `data.size()` throws `std::invalid_argument` with its `#<6-hex>`; out-of-range index throws with its `#<6-hex>`.
- Constructor rejects: `..` component, component containing `/`, empty `path`, empty `files` — each with its `#<6-hex>`.
- `scan_existing()` on a freshly preallocated (zero-filled) tree → all bits clear. After writing a subset of pieces → exactly those bits set. After writing all pieces → all bits set. With one file deleted → pieces touching it clear, others set, no throw.

Wire into build: add `test_FileWriter` to `TORRENTTOP_TARGETS` + link `Boost::unit_test_framework` + ctest entry with `WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase4`; append the matching run block in [`check.sh`](check.sh) (`cd phase4 && ../build/bin/test_FileWriter`).

**Verify:** `ctest --test-dir build` → 8/8 pass; `bash check.sh` passes end-to-end. Then `git add -A && git commit -m "Phase 4 step 3: FileWriter with preallocation and resume scan"` (commit only, no push).

### Step 4 — `phase4/PiecePicker.hpp` + tests

Create `phase4/PiecePicker.hpp` (header-only; includes [`phase3/PeerProtocol.hpp`](phase3/PeerProtocol.hpp:1) for `BitField`):

- `class PiecePicker { public: enum class Strategy { RarestFirst, Sequential, Random }; PiecePicker(Strategy strategy, uint64_t seed = 0); void set_peer_availability(size_t peer_index, const BitField& bf); void clear_peers(); size_t availability_count(size_t piece_index) const; std::optional<uint32_t> next_piece(const BitField& have); void mark_received(uint32_t index); void mark_failed(uint32_t index); void reset_in_flight(); bool has_work(const BitField& have) const; };`
- `set_peer_availability()` stores/replaces the bitfield for `peer_index` (resizing the internal vector as needed). The first call fixes the piece count; a later call with a different `size()` throws `std::invalid_argument` with a fresh `#<6-hex>`. `availability_count(i)` returns the number of stored peers with bit `i` set (0 if no peers or `i` out of range).
- `next_piece(have)`: throw `std::invalid_argument` with a fresh `#<6-hex>` if `have.size()` differs from the fixed piece count. Return `nullopt` if no peers are stored. Otherwise consider only pieces that are not in `have`, not in-flight, and have availability > 0. `RarestFirst`: lowest availability, tie-break lowest index. `Sequential`: lowest index. `Random`: uniform among eligible via `std::uniform_int_distribution` over the eligible index list. On success, mark the returned piece in-flight and return it.
- `mark_received()` / `mark_failed()` clear the in-flight flag (idempotent, never throw). `reset_in_flight()` clears all. `has_work(have)` returns true iff some piece is not in `have`, not in-flight, and has availability > 0 (false when no peers are stored).
- Constructor: `seed == 0` seeds `std::mt19937_64` from `std::random_device`; otherwise seed directly. Not thread-safe (decision 2); document this.

Create `phase4/test_PiecePicker.cpp` (Boost.Test, `BOOST_TEST_MODULE`):

- Rarest-first: two peers, piece 0 in both, piece 1 in one → first pick is piece 1. Tie (equal availability) → lowest index.
- Sequential: picks lowest eligible index regardless of availability.
- Random with fixed seed: two pickers with the same seed, peer set, and `have` produce the same first pick; every pick is eligible (not in `have`, not in-flight, availability > 0).
- In-flight: second `next_piece()` skips the first pick; after `mark_received()` (or `mark_failed()`) the piece becomes eligible again.
- `have` exclusion: pieces in `have` are never returned; `has_work()` is false when all pieces are in `have`.
- `availability_count()` matches the stored bitfields. `set_peer_availability()` with a mismatched size throws with its `#<6-hex>`. `next_piece()` with no peers stored returns `nullopt`.

Wire into build exactly as Step 3 (`test_PiecePicker`, ctest, check.sh block).

**Verify:** `ctest --test-dir build` → 9/9 pass; `bash check.sh` passes end-to-end. Then `git add -A && git commit -m "Phase 4 step 4: PiecePicker strategies"` (commit only, no push).

### Step 5 — `phase4/DownloadSession.hpp` + tests

Create `phase4/DownloadSession.hpp` (header-only; includes [`phase3/TorrentInfo.hpp`](phase3/TorrentInfo.hpp:19), [`phase3/PieceAssembler.hpp`](phase3/PieceAssembler.hpp:34), [`phase3/PeerConnection.hpp`](phase3/PeerConnection.hpp:93), [`phase3/PeerProtocol.hpp`](phase3/PeerProtocol.hpp:1), [`phase4/FileWriter.hpp`](phase4/FileWriter.hpp), [`phase4/PiecePicker.hpp`](phase4/PiecePicker.hpp), [`phase2/TrackerClient.hpp`](phase2/TrackerClient.hpp:70) for `Peer`):

- `struct DownloadConfig { PeerConfig peer_config; PiecePicker::Strategy strategy = PiecePicker::Strategy::RarestFirst; uint64_t picker_seed = 0; int max_corrupt_attempts = 3; };`
- `class DownloadSession { public: DownloadSession(const TorrentInfo& info, const std::filesystem::path& output_root, DownloadConfig config = {}); BitField scan_existing(); void download_from_peer(const std::string& ip, uint16_t port); void download_from_peers(const std::vector<Peer>& peers); bool is_complete() const; size_t pieces_verified() const; const BitField& have_bitfield() const; };` The session owns a `FileWriter`, `PieceAssembler`, `PiecePicker`, and a `have` `BitField`. The constructor scans the output directory and seeds `have` (decision 7). `scan_existing()` re-scans and updates `have`. `is_complete()` is true iff every bit of `have` is set. `pieces_verified()` returns the count of set bits in `have` (includes resumed pieces).
- `download_from_peer(ip, port)`: return immediately if `is_complete()` (no socket opened). Otherwise: `connect()`, `handshake(info_hash)`, then receive messages until a `BitField` arrives (skip keep-alive `nullopt`s; record `Choke`/`Unchoke` state; handle `Have` by updating the peer bitfield). Feed the peer bitfield to the picker via `set_peer_availability(0, ...)`. Send own bitfield (`have`) + `send_interested(true)`. Then loop while not complete:
  - If choked, receive messages (updating choke state and peer availability) without requesting.
  - Else call `picker.next_piece(have)`. If `nullopt`, throw `std::runtime_error` with a fresh `#<6-hex>` (peer lacks remaining pieces).
  - For each 16384-byte block offset of the picked piece: `send_request()`, then drain messages until a `Piece` arrives whose `parse_piece_payload()` succeeds and whose index/begin match the request (skip keep-alives, `Have`, `Choke`/`Unchoke`; malformed or mismatched `Piece` → throw `std::runtime_error` with a fresh `#<6-hex>`). Feed the block to `PieceAssembler::add_block()`; a `Duplicate`/`OutOfRange` result → throw `std::runtime_error` with a fresh `#<6-hex>`.
  - When the piece completes: if verified, `FileWriter::write_piece(index, assembler.verified_piece_bytes(index))`, `assembler.release_piece(index)`, `have.set_bit(index)`, `send_have(index)`, `picker.mark_received(index)`. If corrupt, call `assembler.reset_piece(index)` **before** anything else — a corrupt piece keeps its buffer and fill bitset and `release_piece()` is a no-op for it, so without the reset the first block of a retry would be rejected as `Duplicate` — then `picker.mark_failed(index)`, increment the per-piece attempt counter, and throw `std::runtime_error` with a fresh `#<6-hex>` once attempts reach `max_corrupt_attempts`.
- `download_from_peers(peers)`: throw `std::invalid_argument` with a fresh `#<6-hex>` if `peers` is empty. Try each peer in order with `download_from_peer()`, catching `std::exception` per peer and continuing; return as soon as `is_complete()`. If all peers fail, rethrow the last caught exception. Already-written pieces persist in `have` across peer attempts. **On any exception from `download_from_peer()` (including mid-piece socket timeouts), call `picker.reset_in_flight()` and `picker.clear_peers()` before trying the next peer** — otherwise a piece left in-flight by the failed attempt stays locked out for the next peer.

Create `phase4/test_DownloadSession.cpp` (Boost.Test, `BOOST_TEST_MODULE`; includes [`phase3/mock_peer.hpp`](phase3/mock_peer.hpp:55)). Reuse the synthetic-torrent builder pattern from [`phase3/exp_peer.cpp`](phase3/exp_peer.cpp:98) (bencode helpers + `compute_info_hash()`), extended with a multi-file builder. Fixture: unique temp subdir, removed via RAII. `PeerConfig` with `allow_private_peers = true` (loopback mock only).

- Single-file download: 90000 bytes, piece length 32768 → after `download_from_peer()`, `is_complete()` is true, `pieces_verified() == 3`, and the output file's bytes equal the source content exactly.
- Multi-file download: two files, piece length chosen so a piece spans the boundary → both output files' bytes equal the expected slices.
- Corrupt-first-peer fallback: first mock with `corrupt_piece_index = 0`, second mock clean → `download_from_peers()` succeeds, first mock's `request_count() > 0`.
- Corrupt-only peer: single mock with `corrupt_piece_index = 0` → `download_from_peer()` throws, and the mock's `request_count()` is bounded (at most `max_corrupt_attempts` full passes over the corrupt piece's blocks).
- Resume: download fully with a clean mock, then construct a second `DownloadSession` on the same output dir → `have_bitfield()` is all set, and `download_from_peer()` against a fresh mock makes zero requests (`request_count() == 0`).
- `download_from_peers({})` throws `std::invalid_argument` with its `#<6-hex>`.

Wire into build exactly as Step 3 (`test_DownloadSession`, ctest, check.sh block).

**Verify:** `ctest --test-dir build` → 10/10 pass; `bash check.sh` passes end-to-end. Then `git add -A && git commit -m "Phase 4 step 5: DownloadSession single-peer download to disk"` (commit only, no push).

### Step 6 — `phase4/exp_download.cpp` hermetic end-to-end demo

Create `phase4/exp_download.cpp` (no Boost.Test):

1. Build a synthetic single-file torrent in memory (90000 bytes, deterministic pattern, piece length 32768 → 3 pieces, short last piece) and parse it back through [`parse_torrent()`](phase3/TorrentInfo.hpp:134).
2. Start a [`mock_peer`](phase3/mock_peer.hpp:55) serving exactly this content; create a `DownloadSession` with `allow_private_peers = true` (comment: local test peer on loopback) writing to a unique temp subdir; call `download_from_peer("127.0.0.1", peer.port())`.
3. Assert the output file's bytes equal the source content and `is_complete()` is true; print one summary line (`exp_download OK: 3/3 pieces verified, <n> bytes written`) and return 0.
4. Resume check: construct a second `DownloadSession` on the same output dir and assert `is_complete()` is true without any download; print a second summary line and return 0. Clean up the temp subdir before returning.

Wire into build: add `exp_download` to `TORRENTTOP_TARGETS` (no Boost.Test link) + a run block in [`check.sh`](check.sh). It is fully hermetic (loopback mock only), so it joins the **default** gate — no `TORRENTTOP_LIVE_NETWORK` opt-in needed.

**Verify:** `bash check.sh` passes end-to-end including the new `exp_download` run; running `cd phase4 && ../build/bin/exp_download` prints the OK summaries and exits 0. Then `git add -A && git commit -m "Phase 4 step 6: hermetic download-to-disk demo"` (commit only, no push).

### Step 7 — README update + final verification

- [`README.md`](README.md:40): mark all three Phase 4 bullets ✅ (file I/O, piece-picking strategy, plus a note that single-peer download to disk with resume scan is implemented and parallel multi-peer download is deferred to Phase 5). Fix the build section's stale test count ("runs the 3 test_* executables") to 10.
- Full gate from a clean state: `bash check.sh` (astyle/cppcheck/hex-codes/forbidden-funcs/build + all binaries), `ctest --test-dir build` → 10/10, `python3 check_hex_codes.py` OK.
- `git add -A && git commit -m "Phase 4: file I/O, piece picking, and single-peer download to disk"` — **commit only, no push**.

## Gotchas for the implementing agent

- `-Werror` + `-Wconversion` are on: `size_t`/`uint64_t`/`uint32_t` boundaries in offset math, `std::filesystem::file_size()` returns, and `BitField` indexing need explicit casts; expect a few iterations here.
- Every new error string needs a **unique** `#<6-hex>` code repo-wide — run `python3 check_hex_codes.py` after adding each header, not at the end; the checker reports collisions and suggests replacements.
- The forbidden-function regex in [`check.sh`](check.sh:44) bans raw `new(`/`delete(` among others — use `std::vector`, `std::fstream`, `std::filesystem` only. Do not "work around" it; restructure the code instead.
- **Loopback must stay connectable when `allow_private_peers = true`.** All tests and `exp_download` run a mock peer on `127.0.0.1`; do not tighten the filter to reject loopback unconditionally.
- CWD matters: phase 4 binaries always run from `phase4/` (check.sh `cd`s, ctest sets `WORKING_DIRECTORY`). Tests must use `std::filesystem::temp_directory_path()` with a unique subdir and remove it via RAII — never write into the workspace or use fixed paths.
- [`mock_peer`](phase3/mock_peer.hpp:55) serves one connection at a time and always sends an all-have bitfield, so with a single mock peer every piece has equal availability and `RarestFirst` degenerates to lowest-index order. Rarest-first distinctness is therefore proven by [`test_PiecePicker.cpp`](phase4/test_PiecePicker.cpp) with synthetic bitfields, not by the mock. Do not modify `mock_peer.hpp` to work around this.
- `corrupt_piece_index` flips the first byte of **every** block of that piece, so a corrupt mock can never succeed on retry. Corrupt-recovery is tested via corrupt-first-peer fallback to a clean peer (Step 5), and corrupt-only peers must throw after `max_corrupt_attempts` — never loop forever.
- [`PieceAssembler::verified_piece_bytes()`](phase3/PieceAssembler.hpp:34) (Step 2) is only valid until `release_piece()`; [`DownloadSession`](phase4/DownloadSession.hpp) must write the piece **before** releasing it.
- Pieces may span file boundaries and the last piece is short. `FileWriter::write_piece()` must map global piece ranges across files and reject `data.size() != piece_size(index)`; do not assume one piece equals one file.
- `std::filesystem::resize_file()` creates sparse files on most filesystems; tests assert `file_size` only, never that preallocated bytes are zero-filled (they are, but do not depend on it beyond `scan_existing()` hashing them).
- `PeerConnection` is synchronous and blocking with per-operation deadlines. Keep timeout tests short (~500 ms) so the 120 s per-binary budget in [`check.sh`](check.sh) is never at risk; do not raise that budget.
- `exp_download` must remain hermetic (loopback mock only). If it ever needs live network, exclude it from check.sh behind `TORRENTTOP_LIVE_NETWORK=1` like `exp_announce` — do not let the default gate depend on the internet.
- Do not modify phase 1/2 sources, [`phase3/PeerConnection.hpp`](phase3/PeerConnection.hpp:93), [`phase3/PeerProtocol.hpp`](phase3/PeerProtocol.hpp:1), or [`phase3/mock_peer.hpp`](phase3/mock_peer.hpp:55); the only shared files touched are [`phase3/TorrentInfo.hpp`](phase3/TorrentInfo.hpp:19), [`phase3/PieceAssembler.hpp`](phase3/PieceAssembler.hpp:34), [`CMakeLists.txt`](CMakeLists.txt:69), [`check.sh`](check.sh) (additive), and [`README.md`](README.md:40) (final step). astyle reformats new files in place during check.sh — run the full gate before each commit so the committed tree is already astyle-clean.
