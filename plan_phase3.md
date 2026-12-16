# Phase 3 Plan — Networking 2 (single-peer BitTorrent client)

Goal: implement everything listed under "Phase 3 (Networking 2)" in [`README.md`](README.md): TCP connection to a single peer, BEP-3 handshake, bitfield exchange, request/response loop (REQUEST → PIECE), and in-memory piece assembly with SHA-1 verification — plus the two security carry-over items that [`20261205_review.md`](20261205_review.md) explicitly defers into Phase 3: **SSRF / private-loopback peer filtering** and **self-connect prevention**. Everything must stay hermetic (loopback-only tests, no live network in the default gate), pass `bash check.sh`, and follow project conventions (header-only `.hpp`, astyle allman/tabs, Boost.Test, unique `#<6-hex>` error codes, commit-only-no-push after each step).

## Current state (facts to preserve)

- 8 existing CMake targets in [`CMakeLists.txt`](CMakeLists.txt:54), names identical to binaries in `build/bin`; ctest runs only the 3 `test_*` executables with `WORKING_DIRECTORY` set to their phase dir; `exp_announce` is excluded from the default gate (live network, `TORRENTTOP_LIVE_NETWORK=1` opt-in).
- [`check.sh`](check.sh) is the full hermetic gate: astyle → cppcheck (`--std=c++23`, error-exitcode) → `python3 check_hex_codes.py` → forbidden-function regex (bans raw `new(`/`delete(`, `sscanf`, etc.) → CMake build → runs every binary from its phase dir under `timeout 120s`.
- Conventions: header-only; `-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror`; ASan+UBSan ON by default (`TORRENTTOP_ASAN`); experiments (`exp_*`) before/alongside main code; every error string carries a unique `#<6-hex>` code.
- [`phase2/local_test_server.hpp`](phase2/local_test_server.hpp) is the hermetic test-server pattern to replicate: bind `127.0.0.1` ephemeral port, serve in a background thread, close the acceptor in the destructor so `join()` cannot hang.
- [`phase2/HttpTransport.hpp`](phase2/HttpTransport.hpp) is the precedent for synchronous-over-Boost.Asio I/O with per-operation deadlines (poll(2)-based on unix; Asio timers elsewhere). Phase 3 reuses this pattern, not a new one.
- [`phase1/BencodeParser.hpp`](phase1/BencodeParser.hpp): `BencodeValue` variant with a documented `raw` span for dicts (valid while the input buffer lives); malformed input throws `std::invalid_argument` with `#hex` codes; rejects trailing bytes.
- Arch test torrent facts (asserted in [`phase1/exp_read_torrent.cpp`](phase1/exp_read_torrent.cpp)): info hash `9b521219bc48550140a666f74a29048ed78e933b`, piece length 524288, total size 5368709120 → exactly 10240 pieces. File lives at `phase1/archlinux-2026.10.01-x86_64.iso.torrent`.
- [`phase2/TrackerClient.hpp`](phase2/TrackerClient.hpp) `Peer { std::string ip; uint16_t port }` intentionally keeps private/loopback literals (BEP-3 LAN swarms); its doc comment states filtering belongs in the connection layer — that is this phase.
- SHA-1 via `boost::hash2` (`sha1_160`) already used in phase 1; Boost.Asio and Boost.Test are the only external deps.

## Design decisions (fixed — do not revisit during implementation)

1. **New files, all under `phase3/`:**
   - `TorrentInfo.hpp` — torrent metadata needed for downloading: info hash, piece length, per-piece SHA-1 hashes, total size, name.
   - `PeerProtocol.hpp` — pure wire functions (no sockets): handshake build/parse, message framing, `BitField`, peer-id helper.
   - `PeerConnection.hpp` — synchronous TCP client over Boost.Asio: security checks, connect with timeout, handshake, framed message send/receive.
   - `PieceAssembler.hpp` — in-memory block assembly + SHA-1 verification against `TorrentInfo`.
   - `mock_peer.hpp` — configurable fake BitTorrent peer server for hermetic tests (loopback only).
   - Tests: `test_TorrentInfo.cpp`, `test_PeerProtocol.cpp`, `test_PeerConnection.cpp`, `test_PieceAssembler.cpp` (Boost.Test, `BOOST_TEST_MODULE`). Demo: `exp_peer.cpp` (hermetic end-to-end; joins the default gate — no live network).
2. **Synchronous API** for `PeerConnection` (matching `HttpTransport`'s facade style): each blocking operation takes a deadline from one configurable timeout. Timeout mechanics follow [`phase2/HttpTransport.hpp`](phase2/HttpTransport.hpp) exactly (poll(2) deadlines on unix, Asio timers elsewhere). No async variants in Phase 3 — the TUI (Phase 5) decides later whether to wrap this.
3. **Wire constants** (BEP-3): handshake = 68 bytes (1 length byte `0x13` + `"BitTorrent protocol"` — the string is exactly 19 bytes, so the length byte is `0x13`, not `0x1c` — + 8 reserved zero bytes + 20-byte info hash + 20-byte peer id); message framing = 4-byte big-endian length + payload; keep-alive = zero-length frame. Message ids: choke=0, unchoke=1, interested=2, not-interested=3, have=4, bitfield=5, request=6, piece=7, cancel=8. Caps: `kMaxMessageLength = 1 MiB` (reject larger length prefixes and close — the check happens in the connection layer **immediately after reading the 4-byte prefix, before any payload allocation**, see Step 3), `kMaxBlockSize = 16384` (reject REQUEST with length 0 or > cap). Piece payloads are `<index (4B)><begin (4B)><block>` and must be validated before slicing (Step 2 helper). Unknown message ids (> 8) are rejected — no extension negotiation in Phase 3.
4. **Security model** (implements both carry-over items):
   - `PeerConfig { std::chrono::milliseconds timeout{5000}; bool allow_private_peers = false; std::vector<std::string> local_ips{}; uint16_t listen_port = 0; }`.
   - Private/loopback filter: by default, connecting to any of the following is rejected **before any socket is opened**: loopback (127.0.0.0/8, `::1`), "this network" 0.0.0.0/8 (routes to localhost on Linux), RFC-1918 (10/8, 172.16/12, 192.168/16), IPv4 link-local 169.254.0.0/16, ULA (`fc00::/7`), IPv6 link-local (`fe80::/10`). **IPv4-mapped IPv6 literals must be unwrapped first** (e.g. `::ffff:127.0.0.1`, `::ffff:10.0.0.1`) — parse with `boost::asio::ip::make_address` and, if `is_v4_mapped()`, apply the IPv4 rules to the mapped address (~5 lines). Non-literal hostnames are treated as private (conservative). `allow_private_peers = true` lifts this for LAN swarms and loopback tests.
   - Self-connect prevention: reject the exact tuple `(ip ∈ local_ips, port == listen_port)` when `listen_port != 0`. Phase 3 never listens, so `local_ips`/`listen_port` stay empty/zero in practice; a helper `collect_local_ips()` (getifaddrs on Linux, empty elsewhere) is provided and unit-tested so Phase 4/5 can populate it. Loopback under default config is already rejected by the private filter.
   - **Loopback must remain connectable when `allow_private_peers = true`** — all hermetic tests and `exp_peer` depend on a mock peer at `127.0.0.1`.
5. **Piece assembly is in-memory** (file I/O is Phase 4): dense per-piece buffer allocated lazily on first block, per-byte fill tracking for duplicate/overlap detection, automatic SHA-1 verification when a piece completes (`boost::hash2`), `release_piece(i)` frees verified data so memory stays bounded. The request/response loop itself lives as plain functions in `exp_peer.cpp`, not a new header (YAGNI until Phase 4's piece-picking strategy exists).
6. **Mock peer is scripted by config, not a general scripting engine**: handshake variant (valid / wrong protocol string / wrong info hash / silent), all-have bitfield + unchoke after handshake, optional choke-then-unchoke-on-first-request, per-piece data served from provided content with an optional one-byte corruption flag. Single connection at a time; atomics for counters the tests assert on.
7. **Build wiring**: each step adds its own targets to `TORRENTTOP_TARGETS` in [`CMakeLists.txt`](CMakeLists.txt:64), links `Boost::unit_test_framework` for test executables, adds ctest entries with `WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase3`, and appends a run block (from `phase3/`, under `timeout 120s`) to [`check.sh`](check.sh). The gate must pass at the end of every step.
8. **No changes** to phase 1/2 sources except additive edits to `CMakeLists.txt` and `check.sh` (and `README.md` in the final step).

Wire exchange covered by this plan:

```mermaid
sequenceDiagram
participant C as PeerConnection
participant P as mock_peer
C->>P : TCP connect 127.0.0.1 ephemeral port
C->>P : handshake 68 bytes, our info hash + peer id
P-->>C : handshake 68 bytes, matching info hash
C->>P : bitfield all zero + interested
P-->>C : bitfield all have + unchoke
loop per block of each piece
C->>P : request index offset length
P-->>C : keep-alive frames possible
P-->>C : piece index offset data
end
Note over C : PieceAssembler verifies SHA-1 per piece
```

## Steps

### Step 1 — `phase3/TorrentInfo.hpp` + tests

Create `phase3/TorrentInfo.hpp`:

- `struct TorrentInfo { std::array<std::byte,20> info_hash; uint64_t piece_length = 0; std::vector<std::byte> pieces; uint64_t total_size = 0; std::string name; }` with helpers: `piece_count() const`, `piece_size(uint64_t index) const` (last piece may be shorter), `std::array<std::byte,20> piece_hash(size_t index) const`.
- `inline std::array<std::byte,20> compute_info_hash(std::span<const std::byte> info_dict_bytes)` — SHA-1 via `boost::hash2` (`sha1_160`), same approach as [`phase1/exp_read_torrent.cpp`](phase1/exp_read_torrent.cpp:12).
- `TorrentInfo parse_torrent(const std::vector<std::byte>& torrent_bytes)`: parse with [`phase1/BencodeParser.hpp`](phase1/BencodeParser.hpp); require the top-level dict to contain an `info` dict; hash the info dict's **raw bytes** (use `BencodeValue`'s documented `raw` span — valid while `torrent_bytes` lives) into `info_hash`; read `piece length` (int, must be > 0), `pieces` (bytes, non-empty, length % 20 == 0), `name` (optional, default empty); total size from `length` (single file) or sum of `files[*].length` (multi-file — support both, ~15 lines). **Consistency check:** require `pieces.size() / 20 == ceil(total_size / piece_length)` exactly — a crafted torrent with too few hashes must fail here, not later in `PieceAssembler::piece_hash()` (`#hex`). Missing/invalid fields throw `std::invalid_argument` with fresh unique `#hex` codes.

Create `phase3/test_TorrentInfo.cpp` (Boost.Test):
- Arch torrent via relative path `../phase1/archlinux-2026.10.01-x86_64.iso.torrent`: assert info hash == `9b521219bc48550140a666f74a29048ed78e933b`, piece_length == 524288, total_size == 5368709120, `piece_count()` == 10240.
- Hand-crafted synthetic bencode (string literals): single-file torrent with known values; multi-file torrent (sum of file lengths); malformed cases — missing `pieces`, pieces length not a multiple of 20, zero piece length, neither `length` nor `files`, and **piece-count mismatch** (e.g. total_size 1000 with piece length 512 but only 1 hash instead of the required 2) — each asserting its specific `#hex`.

Wire into build: add `test_TorrentInfo` to `TORRENTTOP_TARGETS` + link `Boost::unit_test_framework` + ctest entry with `WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase3`; append the matching run block in [`check.sh`](check.sh) (`cd phase3 && ../build/bin/test_TorrentInfo`).

**Verify:** `cmake -S . -B build && cmake --build build -j` succeeds; `ctest --test-dir build` → 4/4 pass; `python3 check_hex_codes.py` OK; `bash check.sh` passes end-to-end. Then `git add -A && git commit -m "Phase 3 step 1: TorrentInfo parser"` (commit only, no push).

### Step 2 — `phase3/PeerProtocol.hpp` + tests (pure wire functions)

Create `phase3/PeerProtocol.hpp` (no sockets):
- Constants per decision 3: `kHandshakeLength = 68`, `kProtocolString = "BitTorrent protocol"`, `kMaxMessageLength = 1048576`, `kMaxBlockSize = 16384`; `enum class MsgId : uint8_t { Choke=0, Unchoke=1, Interested=2, NotInterested=3, Have=4, Bitfield=5, Request=6, Piece=7, Cancel=8 }`; `struct WireMessage { MsgId id; std::vector<std::byte> payload; }`.
- `std::vector<std::byte> build_handshake(const std::array<std::byte,20>& info_hash, const std::string& peer_id)` — throws if `peer_id.size() != 20` (`#hex`).
- `struct RemoteHandshake { std::array<std::byte,20> info_hash; std::string peer_id; };` and `RemoteHandshake parse_handshake(std::span<const std::byte> data, const std::array<std::byte,20>& expected_info_hash)` — rejects size != 68, protocol-string mismatch, info-hash mismatch (distinct `#hex` each).
- Framing: `std::vector<std::byte> encode_message(MsgId id, std::span<const std::byte> payload)` (4-byte BE length + id byte + payload); `WireMessage decode_message(std::span<const std::byte> frame)` where `frame` includes the 4-byte prefix — rejects length > `kMaxMessageLength`, empty payload, and ids > 8 (`#hex` each). Zero-length frames are keep-alives and are handled by the connection layer before `decode_message` is called.
- `class BitField { explicit BitField(size_t bits); void set_bit(size_t i); bool get_bit(size_t i) const; size_t size() const; std::vector<std::byte> to_bytes() const; static BitField from_bytes(std::span<const std::byte> bytes, size_t bit_count); }` — **MSB-first** bit ordering per BEP-3 (bit 0 of byte 0 = piece 0). `from_bytes` takes an explicit `bit_count` (the piece count) because the byte length alone cannot determine it: spare trailing bits in the last byte are ignored (BEP-3 says they should be zero; we do not reject non-zero spares — document this choice in a header comment).
- `struct PieceArgs { uint32_t index = 0; uint32_t begin = 0; std::span<const std::byte> block{}; };` and `bool parse_piece_payload(std::span<const std::byte> payload, PieceArgs& out)` — BEP-3 Piece layout is `<index (4B)><begin (4B)><block>`; returns false if `payload.size() < 8`. Callers must then check `index`/`begin` against what they requested before using `block`.
- `inline std::string make_peer_id()` → exactly 20 bytes, fixed value `"-TorrentTop v1      "` (documented as a placeholder; BEP-10 flags are out of scope for Phase 3).

Create `phase3/test_PeerProtocol.cpp` (Boost.Test): handshake build→parse round-trip (**assert the built handshake's first byte is `0x13`** — guards against a length-byte regression); wrong protocol string; wrong info hash; truncated input (67 bytes); non-20-byte peer id; encode/decode round-trip for every message id; oversized length prefix rejected; unknown id (9) rejected; `parse_piece_payload` rejects a 7-byte payload and parses a valid one with correct index/begin/block fields; `BitField` set/get/to_bytes/from_bytes round-trip plus an explicit MSB-ordering assertion, including the `bit_count` case: a 3-piece torrent → 1 byte, `size() == 3`, `get_bit(0..2)` work.

Wire into build exactly as Step 1 (`test_PeerProtocol`, ctest, check.sh block).

**Verify:** `ctest --test-dir build` → 5/5 pass; `bash check.sh` passes end-to-end. Then commit: `"Phase 3 step 2: BEP-3 wire protocol functions"`.

### Step 3 — `phase3/mock_peer.hpp` + `phase3/PeerConnection.hpp` + tests

Create `phase3/mock_peer.hpp`, modeled on [`phase2/local_test_server.hpp`](phase2/local_test_server.hpp) (bind `127.0.0.1:0`, background thread; the destructor must close **both** the acceptor and the currently-accepted socket before joining — closing only the acceptor leaves a server thread blocked in `read_some()` (e.g. `Silent` mode), so `join()` can hang until check.sh's 120 s timeout kills the binary):
- `struct MockPeerConfig { enum class HandshakeMode { Valid, WrongProtocol, WrongInfoHash, Silent } handshake = HandshakeMode::Valid; bool choke_then_unchoke_on_first_request = false; int corrupt_piece_index = -1; uint64_t piece_length = 0; std::vector<std::vector<std::byte>> pieces; enum class Misbehavior { None, OversizedPrefix } misbehavior = Misbehavior::None; bool inject_keepalive_before_piece = false; };` — `Misbehavior::OversizedPrefix`: after the handshake, send a 4-byte length prefix of `0x7FFFFFFF` and stop (the client must reject it before allocating any payload); `inject_keepalive_before_piece = true`: send one zero-length keep-alive frame before each Piece reply so tests can verify that `nullopt`s do not break the loop.
- `class mock_peer`: constructor starts the server thread; `uint16_t port() const`; per connection: read and validate the client's handshake (protocol string must match, else close), then send the configured handshake variant (`Silent` = never respond, keep the socket open until the client times out). For `Valid`: if `misbehavior == OversizedPrefix`, send a 4-byte length prefix of `0x7FFFFFFF` and stop; otherwise send all-have bitfield + unchoke (or choke first if configured), then loop reading frames — on Request: validate args, reply with Piece data sliced from `pieces[index]` at the requested offset (flip one byte if `corrupt_piece_index` matches); if `inject_keepalive_before_piece`, write a zero-length keep-alive frame before each Piece; ignore Cancel and keep-alives; count requests in a `std::atomic<size_t>` exposed as `request_count()`. **Thread safety:** early client disconnects are expected (WrongInfoHash/WrongProtocol/Silent tests) — the server thread must catch all exceptions per connection, close the socket, and continue/exit cleanly; an uncaught exception on that thread would call `std::terminate()` and kill the test process.

Create `phase3/PeerConnection.hpp`:
- `struct PeerConfig { std::chrono::milliseconds timeout{5000}; bool allow_private_peers = false; std::vector<std::string> local_ips{}; uint16_t listen_port = 0; };` per decision 4.
- Pure, unit-testable security functions: `static bool is_private_or_loopback(const std::string& ip)` (IPv4 literals: 127/8, 10/8, 172.16/12, 192.168/16; IPv6: `::1`, `fc00::/7`, `fe80::/10`; anything not a parseable literal → treated as private) and `static bool is_self_connect(const std::string& ip, uint16_t port, const std::vector<std::string>& local_ips, uint16_t listen_port)` (exact tuple match when `listen_port != 0`). Plus `inline std::vector<std::string> collect_local_ips()` via getifaddrs on Linux (empty elsewhere) — not in the forbidden-function list of [`check.sh`](check.sh:44).
- `void connect(const std::string& ip, uint16_t port)` — performs both security checks **before opening any socket** (distinct `#hex` errors), then TCP-connects with the configured deadline.
- `void handshake(const std::array<std::byte,20>& info_hash)` — sends `build_handshake(info_hash, make_peer_id())`, receives 68 bytes under timeout, runs `parse_handshake`; stores the remote peer id (getter provided).
- `std::optional<WireMessage> receive_message()` — reads the 4-byte length prefix under timeout, then **validates `length <= kMaxMessageLength` immediately, before allocating any payload buffer** (a malicious peer sending `0xFFFFFFFF` must be rejected with a `#hex` error and connection close, not OOM); zero → returns `nullopt` (keep-alive); otherwise reads exactly `length` bytes under timeout and calls `decode_message`.
- `void send_message(MsgId, std::span<const std::byte>)` plus typed helpers: `send_choke()`, `send_unchoke()`, `send_interested(bool)`, `send_have(uint32_t)`, `send_bitfield(const BitField&)`, `send_request(uint32_t index, uint32_t offset, uint32_t length)` (validates `0 < length <= kMaxBlockSize`, `#hex`), `send_piece(...)`, `send_cancel(...)`.
- RAII socket close in the destructor; timeout mechanics per decision 2 with a header comment pointing at [`phase2/HttpTransport.hpp`](phase2/HttpTransport.hpp) as the reference implementation.

Create `phase3/test_PeerConnection.cpp` (Boost.Test):
1. Security: default config → connect to `127.0.0.1:<mock port>` throws the private-reject error **without** touching the network; with `allow_private_peers = true` it connects. Pure-function tests for `is_private_or_loopback` (each range + hostname) and `is_self_connect` (matching tuple rejected, different port allowed); `collect_local_ips()` contains `127.0.0.1`.
2. Handshake: success against a `Valid` mock (remote peer id retrievable); `WrongInfoHash` → info-hash-mismatch error; `WrongProtocol` → protocol error; `Silent` with a short timeout (~500 ms) → read-timeout error, and the test finishes well under the 120 s gate budget.
3. Message exchange: client sends zero bitfield + interested; receives all-have bitfield (assert via `BitField::get_bit`) then unchoke; `send_request` for a block → receives Piece whose bytes exactly match the mock's configured content; with `inject_keepalive_before_piece = true`, the injected keep-alive frame surfaces as `nullopt` without breaking the loop. **Oversized prefix:** configure `misbehavior = Misbehavior::OversizedPrefix` (mock sends length `0x7FFFFFFF`) → client rejects with its `#hex` error before allocating, ASan-clean and fast (no 2 GiB allocation).
4. Choke scenario: with `choke_then_unchoke_on_first_request`, the first post-handshake message is Choke and an Unchoke arrives after the first request, followed by the Piece.

Wire into build (`test_PeerConnection`, ctest, check.sh block).

**Verify:** `ctest --test-dir build` → 6/6 pass; `bash check.sh` passes end-to-end (ASan clean — no thread leaks from `mock_peer`). Then commit: `"Phase 3 step 3: PeerConnection with peer filtering and self-connect prevention"`.

### Step 4 — `phase3/PieceAssembler.hpp` + tests

Create `phase3/PieceAssembler.hpp`:
- `class PieceAssembler { public: explicit PieceAssembler(const TorrentInfo&); enum class BlockStatus { Accepted, Duplicate, OutOfRange }; BlockStatus add_block(uint32_t piece_index, uint32_t offset, std::span<const std::byte> data); bool is_complete(size_t index) const; bool is_verified(size_t index) const; bool is_corrupt(size_t index) const; void release_piece(size_t index); size_t memory_usage_bytes() const; size_t pieces_verified() const; };`
- Behavior: dense per-piece buffer allocated lazily on first block (size `TorrentInfo::piece_size(index)` — the last piece is shorter); a per-byte fill bitset detects overlaps → `Duplicate`; out-of-range index or `offset + data.size() > piece_size` → `OutOfRange`. When a piece becomes complete, immediately compute SHA-1 (`boost::hash2`) and compare against `TorrentInfo::piece_hash(index)` → verified or corrupt. `release_piece` frees the buffer for verified pieces; it is a **documented no-op** (never throws) when called on an unverified or already-released piece — idempotent by design, stated in the header comment. `memory_usage_bytes()` reflects live buffers so tests can assert bounded memory.

Create `phase3/test_PieceAssembler.cpp` (Boost.Test) using a synthetic in-memory `TorrentInfo` (2–3 small pieces, per-piece hashes computed at runtime with SHA-1 over known content — no file I/O; the `info_hash` field can be a dummy value since `PieceAssembler` only consults per-piece hashes): correct assembly; out-of-order blocks; duplicate block → `Duplicate`; offset running past the short last piece → `OutOfRange`; corrupted byte → `is_corrupt` true and not counted in `pieces_verified()`; `release_piece` reduces `memory_usage_bytes()`; `release_piece` on an unverified piece is a no-op (no throw, memory unchanged).

Wire into build (`test_PieceAssembler`, ctest, check.sh block).

**Verify:** `ctest --test-dir build` → 7/7 pass; `bash check.sh` passes end-to-end. Then commit: `"Phase 3 step 4: PieceAssembler with SHA-1 verification"`.

### Step 5 — `phase3/exp_peer.cpp` hermetic end-to-end demo

Create `phase3/exp_peer.cpp`:
1. Build a synthetic torrent **in memory**: content of e.g. 90000 bytes (deterministic pattern), piece length 32768 → 3 pieces with a short last piece; compute the per-piece SHA-1 hashes at runtime (`boost::hash2`); hand-bencode the `.torrent` byte string with `std::string` formatting (info dict: `length`, `name`, `piece length`, `pieces`; no `announce` needed — `parse_torrent` must not require it).
2. Round-trip check: `parse_torrent(bytes)` → assert `piece_count() == 3`, `total_size == 90000`, and that the parsed info hash equals the SHA-1 of the constructed info dict (self-consistency, printed to stdout).
3. Start a `mock_peer` serving exactly this content; create `PeerConnection` with `allow_private_peers = true` (comment: local test peer on loopback — see decision 4); connect to `127.0.0.1:<port>`; handshake with the torrent's info hash.
4. Exchange: send zero bitfield + interested; receive the all-have bitfield and unchoke. Then run the request/response loop as plain functions in this file (decision 5): for each piece, for each 16384-byte block offset — `send_request`, then read messages until a Piece arrives whose args parse via `parse_piece_payload` **and** match the requested index/begin (skip keep-alive `nullopt`s and Have; short or mismatched Piece payloads are an error before any slicing), feed `block` to `PieceAssembler`; when a piece completes it is auto-verified; call `release_piece` after verification.
5. Final assertion: all 3 pieces verified, none corrupt; print one summary line (`exp_peer OK: 3/3 pieces verified`) and return 0.

Wire into build: add `exp_peer` to `TORRENTTOP_TARGETS` (no Boost.Test link) + a run block in [`check.sh`](check.sh). It is fully hermetic (loopback mock only), so it joins the **default** gate — no `TORRENTTOP_LIVE_NETWORK` opt-in needed.

**Verify:** `bash check.sh` passes end-to-end including the new `exp_peer` run; running `cd phase3 && ../build/bin/exp_peer` prints the OK summary and exits 0. Then commit: `"Phase 3 step 5: hermetic single-peer download demo"`.

### Step 6 — README update + final verification

- [`README.md`](README.md): mark all five Phase 3 bullets ✅ (TCP connection, handshake, bitfield exchange, request/response loop, piece assembly) and add a one-line note that file I/O for assembled pieces remains Phase 4.
- Full gate from a clean state: `bash check.sh` (astyle/cppcheck/hex-codes/forbidden-funcs/build + all binaries), `ctest --test-dir build` → 7/7, `python3 check_hex_codes.py` OK.
- `git add -A && git commit -m "Phase 3: single-peer BitTorrent client (handshake, bitfield, request loop, piece assembly)"` — **commit only, no push**.

## Gotchas for the implementing agent

- `-Werror` + `-Wconversion` are on: big-endian encode/decode and all `size_t`/`int64_t`/`uint32_t` boundaries need explicit casts; expect a few iterations here.
- Every new error string needs a **unique** `#<6-hex>` code repo-wide — run `python3 check_hex_codes.py` after adding each header, not at the end; pick values that do not collide with existing ones (the checker reports collisions).
- The forbidden-function regex in [`check.sh`](check.sh:44) bans raw `new(`/`delete(` among others — use `std::make_unique`/vectors only. Do not "work around" it; restructure the code instead.
- **Loopback must stay connectable when `allow_private_peers = true`.** All tests and `exp_peer` run a mock peer on `127.0.0.1`; do not tighten the filter to reject loopback unconditionally — that is exactly what the flag exists for.
- CWD matters: phase 3 binaries always run from `phase3/` (check.sh `cd`s, ctest sets `WORKING_DIRECTORY`). The Arch torrent test uses the relative path `../phase1/archlinux-2026.10.01-x86_64.iso.torrent`.
- ASan is ON by default: `mock_peer`'s destructor must close **both** the acceptor and the currently-accepted socket before joining the thread (the [`local_test_server.hpp`](phase2/local_test_server.hpp) pattern only closes the acceptor, which does not unblock a server thread parked in `read_some()` — e.g. after a `Silent` handshake); no detached threads, no leaks — the gate will catch them.
- Keep per-operation timeouts short (~500 ms) in timeout tests so the 120 s per-binary budget in check.sh is never at risk; do not raise that budget.
- BEP-3 bitfields are **MSB-first**; a byte-order slip passes most tests but fails against real peers — keep the explicit ordering assertion from Step 2.
- `exp_peer` must remain hermetic (loopback mock only). If it ever needs live network, exclude it from check.sh behind `TORRENTTOP_LIVE_NETWORK=1` like [`exp_announce`](check.sh:87) — do not let the default gate depend on the internet.
- Do not modify phase 1/2 sources; the only shared files touched are `CMakeLists.txt`, `check.sh` (additive), and `README.md` (final step). astyle reformats new files in place during check.sh — run the full gate before each commit so the committed tree is already astyle-clean.
