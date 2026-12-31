# TODO Notes

### ✅ Checking for security problems

Checking everything in phase 2 is too much for a single prompt. Qwen can't handle that, so we break it down into steps.

✅<prompt>
Can you critically review everything in phase2/TrackerClient.hpp for me? Assume that inputs can be malicious, since this is a BitTorrent program and there is a high risk of malicious input files or peers. Write the potential security problems in markdown to security_problems_TrackerClient.md.
</prompt>

✅<prompt>
Can you critically review everything in phase2/HttpTransport.hpp for me? Assume that inputs can be malicious, since this is a BitTorrent program and there is a high risk of malicious input files or peers. Write the potential security problems in markdown to security_problems_HttpTransport.md.
</prompt>

✅<prompt>
Can you critically review everything in phase1/BencodeParser.hpp for me? Assume that inputs can be malicious, since this is a BitTorrent program and there is a high risk of malicious input files or peers. Write the potential security problems in markdown to security_problems_BencodeParser.md.
</prompt>

❌<prompt>
Can you fix the security problems mentioned in security_problems_TrackerClient.md? Make sure that check.sh all compile_run.sh still pass. 
</prompt>

✅<<prompt>
Can you fix the following security issue layed out in security_problems_TrackerClient.md:

H1. Memory amplification: no cap on bencode element count or peer list size
</prompt>

✅<<prompt>
Lees `security_problems_TrackerClient.md` en `TrackerClient.hpp` / `TrackerClient.cpp`.
Los de onderstaande 5 security-issues **strikt één voor één** op. Doe NOOIT twee fixes tegelijk in één stap.

Werk voor elk punt onderstaande vaste cyclus af voordat je aan het volgende punt begint:
1. Lees de beschrijving van het specifieke issue in `security_problems_TrackerClient.md`.
2. Pas alleen de relevante code in `TrackerClient` (en eventuele unit tests) aan.
3. Draai de build / unit tests om te verifiëren dat alles compileert en slaagt.
4. Vink het punt af in je overzicht en ga pas daarna door naar het volgende punt.

Lijst van op te lossen issues:
- [ ] 1. "Unbounded tracker fan-out from attacker-controlled URL list"
- [ ] 2. "H3. SSRF / local-network exposure via attacker-chosen peers and tracker hosts"
- [ ] 3. "No sanity bounds on `interval`"
- [ ] 4. "`async_announce` user callback throwing → `std::terminate`"
- [ ] 5. "Attacker-controlled strings embedded in exceptions and logs (log/UI injection)"

Na elke stap, draai check.sh en los de problemen op die dit script geeft.

Begin nu uitsluitend met punt 1.
</prompt>

✅<prompt>
Controleer of de onderstaande prompt duidelijk is, stop daarna. De prompt:
```
Lees `security_problems_HttpTransport.md` en `HttpTransport.hpp`.
Los de onderstaande security-issues **strikt één voor één** op. Doe NOOIT twee fixes tegelijk in één stap.

Werk voor elk punt onderstaande vaste cyclus af voordat je aan het volgende punt begint:
1. Lees de beschrijving van het specifieke issue in `security_problems_HttpTransport.md`.
2. Pas alleen de relevante code in `HttpTransport` (en eventuele unit tests) aan.
3. Draai de build / unit tests via check.sh om te verifiëren dat alles compileert en slaagt.
4. Maak een git commit van de aangepaste bestanden, benoem de issue in de commit tekst. GEEN PUSH, ALLEEN COMMIT.
5. Vink het punt af in je overzicht en ga pas daarna door naar het volgende punt.

Lijst van op te lossen issues:
- [ ] "H1. CRLF / control-character injection into the request → HTTP header injection & request smuggling"
- [ ] "M1. Integer overflow in the Content-Length completion check → silently truncated body"
- [ ] "M2. Slowloris-style unbounded total read time"
- [ ] "M3. `connect()` is not actually bounded by the socket timeouts (comment at line 381 is wrong)"
- [ ] "M4. SSRF / local-network exposure via attacker-chosen host, empty host, and service-name ports"
- [ ] "M5. User callback throwing inside an Asio handler → `std::terminate`"
- [ ] "L1. O(n²) rescanning of the growing response buffer (CPU DoS)"
- [ ] "L2. Memory amplification"
- [ ] "L3. Timeouts silently absent on non-unix platforms"
- [ ] "L4. Log/UI injection via attacker-controlled strings in exceptions"
- [ ] "L5. Trailing bytes after Content-Length are silently discarded"
- [ ] "L6. Status code cast can wrap negative"
- [ ] "L7. Async session thread-safety is undocumented"

Begin nu uitsluitend met punt 1.
```
</prompt>

✅<prompt>
Lees `security_problems_HttpTransport.md`, `phase2/HttpTransport.hpp` en `phase2/test_HttpTransport.cpp`.
Los de onderstaande security-issues **strikt één voor één** op. Doe NOOIT twee fixes tegelijk in één stap. Controleer na het lezen de git history of er al issues uit te lijst zijn opgelost. Als je tijdelijke bestanden nodig hebt, zet ze in de torrenttop_temp map.

Werk voor elk punt onderstaande vaste cyclus af voordat je aan het volgende punt begint:
1. Lees de beschrijving van het specifieke issue in `security_problems_HttpTransport.md`.
2. Pas alleen de relevante code in `HttpTransport` (en eventuele unit tests) aan.
3. Draai check.sh om te verifiëren dat alles compileert, slaagt en geformat is, fix alle problemen die check.sh noemt. Je hoeft niet zelf unieke hex codes te genereren voor error messages, check.sh geeft suggesties.
4. Maak een git commit van alle in het repo aangepaste bestanden, benoem de issue in de commit tekst. GEEN PUSH, ALLEEN COMMIT.
5. Vink het punt af in je overzicht en ga pas daarna door naar het volgende punt.

Lijst van op te lossen issues:
- [ ] "H1. CRLF / control-character injection into the request → HTTP header injection & request smuggling"
- [ ] "M1. Integer overflow in the Content-Length completion check → silently truncated body"
- [ ] "M2. Slowloris-style unbounded total read time"
- [ ] "M3. `connect()` is not actually bounded by the socket timeouts (comment at line 381 is wrong)"
- [ ] "M4. SSRF / local-network exposure via attacker-chosen host, empty host, and service-name ports"
- [ ] "M5. User callback throwing inside an Asio handler → `std::terminate`"
- [ ] "L1. O(n²) rescanning of the growing response buffer (CPU DoS)"
- [ ] "L2. Memory amplification"
- [ ] "L3. Timeouts silently absent on non-unix platforms"
- [ ] "L4. Log/UI injection via attacker-controlled strings in exceptions"
- [ ] "L5. Trailing bytes after Content-Length are silently discarded"
- [ ] "L6. Status code cast can wrap negative"
- [ ] "L7. Async session thread-safety is undocumented"
</prompt>

### ✅ Move to CMake

✅<prompt>
The next task here is to move everything to CMake. Write up a plan with concrete steps to do this, save it as cmake_transition.md. Do not write code yet, only a very concrete plan that can be followed by an AI Agent later.
</prompt>

✅<prompt>
Execute the plan in cmake_transition.md.
</prompt>

### ✅ Move to Boost test

✅<prompt>
The next task here is to move the current unit tests to Boost Test. Write up a plan with concrete steps to do this, save it as boost_test.md. Do not write code yet, only a very concrete plan that can be followed by an AI Agent later.
</prompt>

✅<prompt>
Execute the plan in boost_test.md.
</prompt>

### ✅ Preparing for phase 3

✅<prompt>
Can you review everything in this project, to make sure everything is ready for phase 3 from README.md to begin? Write the work that still has to be done to prepare for phase 3 in 20261205_review.md in a way that an AI Agent can easily use it.
</prompt>

✅<prompt>
Execute the tasks in 20261205_review.md, make a todo list, then work on these tasks one by one.
</prompt>


### ✅ Phase 3
✅<promptToGemini>
Can you write me a prompt so that a local model can get to work on implementing step 1 from this plan properly?
</promptToGemini>

✅<prompt>
You are implementing **Step 1 of Phase 3** (`phase3/TorrentInfo.hpp` and `phase3/test_TorrentInfo.cpp`).

### First, inspect these existing files (read-only unless noted)
- `phase1/BencodeParser.hpp` (to use `BencodeValue` and its documented `raw` span)
- `phase1/exp_read_torrent.cpp` (lines ~12+: follow its exact `boost::hash2` `sha1_160` usage)
- `CMakeLists.txt` (around line 54–64: see `TORRENTTOP_TARGETS`, `Boost::unit_test_framework`, and `WORKING_DIRECTORY`)
- `check.sh` (see formatting, forbidden-function regex, and how tests are run from their phase dir)

### Strict boundaries
- Create ONLY `phase3/TorrentInfo.hpp` and `phase3/test_TorrentInfo.cpp`.
- Make ONLY additive edits to `CMakeLists.txt` and `check.sh`.
- Do NOT modify any `phase1/` or `phase2/` source files or `README.md`.
- Do NOT start Step 2.

### 1. Create `phase3/TorrentInfo.hpp` (header-only)
Implement the following:
- `struct TorrentInfo`:
  - `std::array<std::byte, 20> info_hash{};`
  - `uint64_t piece_length = 0;`
  - `std::vector<std::byte> pieces;`
  - `uint64_t total_size = 0;`
  - `std::string name;`
  - Helper methods:
    - `size_t piece_count() const` (or matching return type; be careful with `-Wconversion`)
    - `uint64_t piece_size(uint64_t index) const` (last piece may be shorter)
    - `std::array<std::byte, 20> piece_hash(size_t index) const`
- `inline std::array<std::byte, 20> compute_info_hash(std::span<const std::byte> info_dict_bytes)`:
  - Compute SHA-1 using `boost::hash2` (`sha1_160`), matching `phase1/exp_read_torrent.cpp`.
- `inline TorrentInfo parse_torrent(const std::vector<std::byte>& torrent_bytes)`:
  - Parse with `phase1/BencodeParser.hpp`.
  - Require the top-level value to be a dict containing an `info` dict (do NOT require `announce`).
  - Hash the `info` dict's **raw bytes** (using `BencodeValue`'s documented `raw` span, valid while `torrent_bytes` is alive) into `info_hash`.
  - Read `piece length` (int, must be `> 0`).
  - Read `pieces` (bytes, non-empty, `length % 20 == 0`).
  - Read `name` (optional; default empty string).
  - Compute `total_size` from either `length` (single-file) or the sum of `files[*].length` (multi-file). Support both.
  - **Consistency check:** require `pieces.size() / 20 == ceil(total_size / piece_length)` exactly.
  - Every missing/invalid field or consistency failure must throw `std::invalid_argument` with a **fresh, unique** `#<6-hex>` error code (no collisions across the repo).

### 2. Create `phase3/test_TorrentInfo.cpp` (Boost.Test, `BOOST_TEST_MODULE`)
Write tests covering:
- **Arch torrent** loaded via relative path `../phase1/archlinux-2026.10.01-x86_64.iso.torrent`:
  - `info_hash` == `9b521219bc48550140a666f74a29048ed78e933b`
  - `piece_length` == `524288`
  - `total_size` == `5368709120`
  - `piece_count()` == `10240`
- **Synthetic single-file torrent** (hand-crafted bencode string literal) with known values.
- **Synthetic multi-file torrent** verifying `total_size` equals the sum of file lengths.
- **Malformed inputs**, each asserting `std::invalid_argument` AND its specific `#<6-hex>` code in `what()`:
  - missing `pieces`
  - `pieces` length not a multiple of 20
  - zero `piece length`
  - neither `length` nor `files`
  - piece-count mismatch (e.g., `total_size` 1000, `piece length` 512, only 1 hash instead of 2)

### 3. Wire into build
- `CMakeLists.txt`: add `test_TorrentInfo` to `TORRENTTOP_TARGETS`, link `Boost::unit_test_framework`, and add a `ctest` entry with `WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase3`.
- `check.sh`: append the matching run block (`cd phase3 && ../build/bin/test_TorrentInfo` under `timeout 120s`, matching the existing phase 1/2 blocks).

### Constraints & gotchas
- Compiled with `-std=c++23 -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror` and ASan+UBSan enabled by default. Use explicit casts at all `size_t`/`uint64_t`/`int64_t` boundaries.
- Forbidden functions in `check.sh` include raw `new(`, `delete(`, `sscanf`, etc. Use standard containers/helpers only.
- Run `python3 check_hex_codes.py` right after writing the header to verify zero `#<6-hex>` collisions.
- `astyle` (allman/tabs) runs inside `check.sh` and reformats in place—run `bash check.sh` before committing.

### Verification & commit
Run these commands and fix any errors until all pass:
1. `python3 check_hex_codes.py`
2. `cmake -S . -B build && cmake --build build -j`
3. `ctest --test-dir build` (expect 4/4 pass)
4. `bash check.sh` (must pass end-to-end)

Then commit ONLY (do NOT push):
`git add -A && git commit -m "Phase 3 step 1: TorrentInfo parser"`
</prompt>

✅<prompt>
Please address these code-review comments on `phase3/TorrentInfo.hpp` and `phase3/test_TorrentInfo.cpp` (keep all other files unchanged, do not start Step 2):

1. **Overflow-safe `expected_pieces` in `phase3/TorrentInfo.hpp`:**
   Replace:
   `const uint64_t expected_pieces = (total_size + result.piece_length - 1) / result.piece_length;`
   with the overflow-safe form:
   `const uint64_t expected_pieces = (total_size == 0) ? 0 : 1 + (total_size - 1) / result.piece_length;`

2. **Overflow check on multi-file `total_size` in `phase3/TorrentInfo.hpp`:**
   Include `<limits>`. In the `files` loop, before `total_size += static_cast<uint64_t>(*entry_length);`, check:
   `if (static_cast<uint64_t>(*entry_length) > std::numeric_limits<uint64_t>::max() - total_size)`
   and throw `std::invalid_argument` with a fresh unique `#<6-hex>` code.

3. **Consistent `length` check in `phase3/TorrentInfo.hpp`:**
   For single-file `length`, reject `*single_length <= 0` (matching the multi-file entry check) instead of `*single_length < 0`, since a 0-byte torrent cannot have a non-empty `pieces` array anyway.

4. **Safe `tellg()` check in `phase3/test_TorrentInfo.cpp`:**
   In `readFileData()`, return `{}` if `length < 0` before casting to `size_t`.

After applying the fixes:
1. Run `python3 check_hex_codes.py`
2. Run `bash check.sh`
3. Run `git add phase3/TorrentInfo.hpp phase3/test_TorrentInfo.cpp && git commit -m "Phase 3 step 1: address review comments (overflow checks, length validation)"` (do NOT push, and do NOT use `git add -A` so unrelated files aren't swept in).
</prompt>

<prompt>
You are implementing **Step 2 of Phase 3** (`phase3/PeerProtocol.hpp` and `phase3/test_PeerProtocol.cpp` — pure BEP-3 wire functions, no sockets).

### Strict boundaries
- Create ONLY `phase3/PeerProtocol.hpp` and `phase3/test_PeerProtocol.cpp`.
- Make ONLY additive edits to `CMakeLists.txt` and `check.sh`.
- Do NOT modify any `phase1/` or `phase2/` source files, `phase3/TorrentInfo.hpp`, `phase3/test_TorrentInfo.cpp`, or `README.md`.
- Do NOT start Step 3.

### 1. Create `phase3/PeerProtocol.hpp` (header-only, no sockets)
Implement the following:
- **Constants & types:**
  - `kHandshakeLength = 68`
  - `kProtocolString = "BitTorrent protocol"` (exactly 19 bytes, so the leading pstrlen byte is `0x13`, NOT `0x1c`)
  - `kMaxMessageLength = 1048576` (1 MiB)
  - `kMaxBlockSize = 16384`
  - `enum class MsgId : uint8_t { Choke = 0, Unchoke = 1, Interested = 2, NotInterested = 3, Have = 4, Bitfield = 5, Request = 6, Piece = 7, Cancel = 8 };`
  - `struct WireMessage { MsgId id; std::vector<std::byte> payload; };`
- **Handshake:**
  - `std::vector<std::byte> build_handshake(const std::array<std::byte, 20>& info_hash, const std::string& peer_id)`
    - 68 bytes: `0x13` + `"BitTorrent protocol"` + 8 zero reserved bytes + 20-byte `info_hash` + 20-byte `peer_id`.
    - Throws `std::invalid_argument` with a unique `#<6-hex>` code if `peer_id.size() != 20`.
  - `struct RemoteHandshake { std::array<std::byte, 20> info_hash; std::string peer_id; };`
  - `RemoteHandshake parse_handshake(std::span<const std::byte> data, const std::array<std::byte, 20>& expected_info_hash)`
    - Rejects `size() != 68`, protocol-string mismatch (including wrong length byte), and `info_hash` mismatch — each with a **distinct** `#<6-hex>` code.
- **Framing:**
  - `std::vector<std::byte> encode_message(MsgId id, std::span<const std::byte> payload)`
    - 4-byte big-endian length (`1 + payload.size()`) + 1-byte `id` + `payload`.
  - `WireMessage decode_message(std::span<const std::byte> frame)`
    - `frame` includes the 4-byte big-endian length prefix.
    - Rejects length > `kMaxMessageLength`, empty payload (zero-length keep-alives are handled by the connection layer before calling this), and message ids > 8 — each with a distinct `#<6-hex>` code.
    - Also validate `frame.size()` matches the declared length prefix.
- **BitField:**
  - `class BitField` with:
    - `explicit BitField(size_t bits);`
    - `void set_bit(size_t i);`
    - `bool get_bit(size_t i) const;`
    - `size_t size() const;`
    - `std::vector<std::byte> to_bytes() const;`
    - `static BitField from_bytes(std::span<const std::byte> bytes, size_t bit_count);`
  - **MSB-first** bit ordering per BEP-3 (bit 0 / MSB of byte 0 = piece 0).
  - `from_bytes` takes an explicit `bit_count` because byte length alone cannot determine it; ignore spare trailing bits in the last byte (document this choice in a header comment).
- **Piece payload helper:**
  - `struct PieceArgs { uint32_t index = 0; uint32_t begin = 0; std::span<const std::byte> block{}; };`
  - `bool parse_piece_payload(std::span<const std::byte> payload, PieceArgs& out)`
    - Layout: `<index (4B BE)><begin (4B BE)><block>`.
    - Returns `false` if `payload.size() < 8`.
- **Peer ID helper:**
  - `inline std::string make_peer_id()` returning exactly 20 bytes: `"-TorrentTop v1      "` (document as a placeholder; BEP-10 flags are out of scope for Phase 3).

### 2. Create `phase3/test_PeerProtocol.cpp` (Boost.Test, `BOOST_TEST_MODULE`)
Write tests covering:
- Handshake build → parse round-trip; **explicitly assert the first byte of the built handshake is `0x13`**.
- Handshake rejections: wrong protocol string, wrong info hash, truncated input (67 bytes), non-20-byte `peer_id`.
- `encode_message` / `decode_message` round-trip for every `MsgId` (`Choke` through `Cancel`).
- Framing rejections: oversized length prefix (> `kMaxMessageLength`), unknown message id (`9`).
- `parse_piece_payload`: rejects a 7-byte payload; parses a valid payload with exact `index`, `begin`, and `block` bytes.
- `BitField`: `set_bit` / `get_bit` / `to_bytes` / `from_bytes` round-trip, explicit **MSB-first** ordering assertion, and the `bit_count` case (3-piece torrent → 1 byte, `size() == 3`, `get_bit(0..2)` work).
- Note on `check_hex_codes.py`: if asserting specific `#<6-hex>` codes in the test, build the expected string at runtime (e.g. `std::string("#") + "abcdef"`) so the checker doesn't flag header + test as a duplicate code.

### 3. Wire into build
- `CMakeLists.txt`: add `test_PeerProtocol` to `TORRENTTOP_TARGETS`, link `Boost::unit_test_framework`, and add a `ctest` entry with `WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase3`.
- `check.sh`: append the matching run block (`cd phase3 && ../build/bin/test_PeerProtocol` under `timeout 120s`).

### Constraints & gotchas
- Compiled with `-std=c++23 -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror` and ASan+UBSan ON by default. Use explicit casts on all big-endian encode/decode and `size_t`/`uint32_t` boundaries.
- Every new error string must have a **unique** `#<6-hex>` code repo-wide; run `python3 check_hex_codes.py` right after writing the header.
- No raw `new(`/`delete(` or other functions banned by `check.sh`.

### Verification & commit
1. `python3 check_hex_codes.py`
2. `cmake -S . -B build && cmake --build build -j`
3. `ctest --test-dir build` (expect 5/5 pass)
4. `bash check.sh` (must pass end-to-end)

Then commit ONLY the Step 2 files (do NOT use `git add -A`, do NOT push):
`git add phase3/PeerProtocol.hpp phase3/test_PeerProtocol.cpp CMakeLists.txt check.sh && git commit -m "Phase 3 step 2: BEP-3 wire protocol functions"`
</prompt>

✅<prompt>
Please address these two minor code-review comments on `phase3/PeerProtocol.hpp` (and add matching assertions in `phase3/test_PeerProtocol.cpp`). Keep all other files unchanged and do not start Step 3:

1. **Reject oversized payloads in `encode_message()` (`phase3/PeerProtocol.hpp`):**
   Before reserving/encoding, check:
   `if (payload.size() >= static_cast<size_t>(kMaxMessageLength))`
   and throw `std::invalid_argument` with a fresh, unique `#<6-hex>` error code (so `1 + payload.size()` can never exceed `kMaxMessageLength` or truncate when cast to `uint32_t`).

2. **Mask spare trailing bits in `BitField::from_bytes()` (`phase3/PeerProtocol.hpp`):**
   After copying the `required` bytes into `out.m_bytes`, if `bit_count % 8 != 0`, mask off the unused trailing bits in `out.m_bytes[required - 1]` so `to_bytes()` always emits canonical zeroed spare bits per BEP-3:
   ```cpp
   const size_t rem = bit_count % static_cast<size_t>(8);
   if (rem != 0)
   {
       const unsigned int mask = (0xFFu << (static_cast<size_t>(8) - rem)) & 0xFFu;
       out.m_bytes[required - 1] &= static_cast<std::byte>(mask);
   }
Update the header comment on from_bytes to note that non-zero spare trailing bits are accepted and masked to zero.

3. Update phase3/test_PeerProtocol.cpp:

    Assert that encode_message throws the new #<6-hex> code when passed a payload of size kMaxMessageLength.

    In the BitField::from_bytes({0xFF}, 3) test, also assert that parsed.to_bytes()[0] == 0xE0.

4. After applying the fixes:

    Run python3 check_hex_codes.py

    Run bash check.sh

    Run git add phase3/PeerProtocol.hpp phase3/test_PeerProtocol.cpp && git commit -m "Phase 3 step 2: address review comments (encode cap, mask spare bitfield bits)" (do NOT push, do NOT use git add -A).
</prompt>

❌<prompt>
You are implementing **Step 3 of Phase 3** (`phase3/mock_peer.hpp`, `phase3/PeerConnection.hpp`, and `phase3/test_PeerConnection.cpp`).

### First, inspect these existing files (read-only)
- `phase2/local_test_server.hpp` (hermetic loopback server pattern)
- `phase2/HttpTransport.hpp` (synchronous Boost.Asio I/O with `poll(2)` per-operation deadlines on unix and Asio timers elsewhere)
- `phase3/PeerProtocol.hpp` (reuse all constants, `MsgId`, `WireMessage`, `build_handshake`, `parse_handshake`, `encode_message`, `decode_message`, `BitField`, `make_peer_id`)
- `CMakeLists.txt` and `check.sh`

### Strict boundaries
- Create ONLY `phase3/mock_peer.hpp`, `phase3/PeerConnection.hpp`, and `phase3/test_PeerConnection.cpp`.
- Make ONLY additive edits to `CMakeLists.txt` and `check.sh`.
- Do NOT modify any `phase1/` or `phase2/` source files, `TorrentInfo.hpp`, `PeerProtocol.hpp`, their tests, or `README.md`.
- Do NOT start Step 4.

### 1. Create `phase3/mock_peer.hpp` (header-only, loopback only)
Model on `phase2/local_test_server.hpp` (bind `127.0.0.1:0`, background thread, single connection at a time):
- **CRITICAL destructor requirement:** close **both** the acceptor AND the currently-accepted socket before calling `join()`. Closing only the acceptor leaves the server thread blocked in `read_some()` (e.g. in `Silent` mode), which hangs `join()` until `check.sh`'s 120s timeout kills the binary.
- `struct MockPeerConfig`:
  - `enum class HandshakeMode { Valid, WrongProtocol, WrongInfoHash, Silent } handshake = HandshakeMode::Valid;`
  - `bool choke_then_unchoke_on_first_request = false;`
  - `int corrupt_piece_index = -1;`
  - `uint64_t piece_length = 0;`
  - `std::vector<std::vector<std::byte>> pieces;`
  - `enum class Misbehavior { None, OversizedPrefix } misbehavior = Misbehavior::None;`
  - `bool inject_keepalive_before_piece = false;`
- `class mock_peer`:
  - Constructor starts the background server thread on `127.0.0.1` ephemeral port.
  - `uint16_t port() const;`
  - `size_t request_count() const;` (backed by `std::atomic<size_t>`).
  - Per connection:
    - Read and validate the client's 68-byte handshake (protocol string must match, else close).
    - Send the configured handshake variant:
      - `Silent`: never respond; keep the socket open until the client times out or the destructor closes it.
      - `WrongProtocol` / `WrongInfoHash`: send a mutated 68-byte handshake.
      - `Valid`: send valid matching handshake.
    - If `misbehavior == OversizedPrefix`: after handshake, send a 4-byte BE length prefix of `0x7FFFFFFF` and stop.
    - Otherwise, send an all-have `BitField` followed by `Unchoke` (or `Choke` first if `choke_then_unchoke_on_first_request` is true).
    - Loop reading framed messages:
      - Ignore keep-alives and `Cancel`.
      - On `Request`: increment `request_count()`, validate args; if `choke_then_unchoke_on_first_request` and this is the first request, send `Unchoke` first; if `inject_keepalive_before_piece`, write a zero-length keep-alive frame (`00 00 00 00`) before the `Piece`; slice data from `pieces[index]` at the requested offset (flip one byte if `static_cast<int>(index) == corrupt_piece_index`) and send `Piece`.
  - **Thread safety:** early client disconnects are expected in negative tests. The server thread must catch all exceptions per connection, close the socket, and exit/continue cleanly (never let an exception escape to `std::terminate()`).

### 2. Create `phase3/PeerConnection.hpp` (header-only)
Synchronous TCP client over Boost.Asio reusing `phase2/HttpTransport.hpp`'s deadline pattern (`poll(2)` on unix, Asio timers elsewhere; add a header comment pointing to `phase2/HttpTransport.hpp` as the reference).
- `struct PeerConfig`:
  - `std::chrono::milliseconds timeout{5000};`
  - `bool allow_private_peers = false;`
  - `std::vector<std::string> local_ips{};`
  - `uint16_t listen_port = 0;`
- **Pure, unit-testable security functions:**
  - `static bool is_private_or_loopback(const std::string& ip)`:
    - Parse with `boost::asio::ip::make_address`. Non-literal hostnames / unparseable strings → treated as private (`true`).
    - **Unwrap IPv4-mapped IPv6 literals first** (e.g. `::ffff:127.0.0.1`, `::ffff:10.0.0.1`): if `is_v4_mapped()`, apply the IPv4 rules to the mapped address.
    - IPv4 rejected ranges: `127.0.0.0/8`, `0.0.0.0/8` ("this network"), `10.0.0.0/8`, `172.16.0.0/12`, `192.168.0.0/16`, `169.254.0.0/16` (link-local).
    - IPv6 rejected ranges: `::1`, `fc00::/7` (ULA), `fe80::/10` (link-local).
  - `static bool is_self_connect(const std::string& ip, uint16_t port, const std::vector<std::string>& local_ips, uint16_t listen_port)`:
    - Reject exact tuple match (`ip ∈ local_ips && port == listen_port`) when `listen_port != 0`.
  - `inline std::vector<std::string> collect_local_ips()`:
    - Uses `getifaddrs` on Linux; returns empty vector elsewhere.
- **Connection & protocol API:**
  - `void connect(const std::string& ip, uint16_t port)`:
    - Run both security checks **before opening any socket** (distinct `#<6-hex>` codes for private-peer reject and self-connect reject).
    - Loopback (`127.0.0.1`) **must remain connectable when `allow_private_peers == true`**.
    - TCP-connect with the configured timeout deadline.
  - `void handshake(const std::array<std::byte, 20>& info_hash)`:
    - Send `build_handshake(info_hash, make_peer_id())`, receive 68 bytes under timeout, validate with `parse_handshake`, store remote peer id (expose getter `const std::string& remote_peer_id() const`).
  - `std::optional<WireMessage> receive_message()`:
    - Read the 4-byte BE length prefix under timeout.
    - If `length == 0` → return `std::nullopt` (keep-alive).
    - **Validate `length <= kMaxMessageLength` IMMEDIATELY, before allocating any payload buffer** (reject with `#<6-hex>` and close connection).
    - Read exactly `length` bytes under timeout, assemble the full frame (4-byte prefix + payload), and call `decode_message`.
  - `void send_message(MsgId id, std::span<const std::byte> payload)`
  - Typed helpers: `send_choke()`, `send_unchoke()`, `send_interested(bool)`, `send_have(uint32_t)`, `send_bitfield(const BitField&)`, `send_request(uint32_t index, uint32_t offset, uint32_t length)` (validate `0 < length && length <= kMaxBlockSize` with `#<6-hex>`), `send_piece(uint32_t index, uint32_t begin, std::span<const std::byte> block)`, `send_cancel(uint32_t index, uint32_t offset, uint32_t length)`.
  - RAII socket close in the destructor.

### 3. Create `phase3/test_PeerConnection.cpp` (Boost.Test, `BOOST_TEST_MODULE`)
Write tests covering:
1. **Security:**
   - Default config connecting to `127.0.0.1:<mock port>` throws the private-reject `#<6-hex>` error without touching the network.
   - `allow_private_peers = true` connects successfully.
   - Pure-function tests for `is_private_or_loopback`: every IPv4/IPv6 range, `::ffff:127.0.0.1` / `::ffff:10.0.0.1`, `0.0.0.0`, `169.254.0.1`, a public IP (e.g. `8.8.8.8` returns `false`), and a non-literal hostname (returns `true`).
   - Pure-function tests for `is_self_connect` (matching tuple rejected, different port allowed, `listen_port == 0` allowed).
   - `collect_local_ips()` contains `"127.0.0.1"`.
2. **Handshake:**
   - `Valid` mock succeeds and `remote_peer_id()` is retrievable.
   - `WrongInfoHash` → info-hash mismatch error.
   - `WrongProtocol` → protocol error.
   - `Silent` with short timeout (~500 ms) → read-timeout error, finishing well under the 120s budget.
3. **Message exchange:**
   - Client sends zero bitfield + `interested`; receives all-have bitfield (assert via `BitField::get_bit`) then `Unchoke`.
   - `send_request` for a block → receives `Piece` whose bytes exactly match the mock's configured content.
   - `inject_keepalive_before_piece = true` → injected keep-alive surfaces as `std::nullopt` without breaking the loop.
   - **Oversized prefix:** `misbehavior = Misbehavior::OversizedPrefix` (`0x7FFFFFFF`) → client rejects with its `#<6-hex>` error before allocating (ASan-clean and fast).
4. **Choke scenario:**
   - `choke_then_unchoke_on_first_request = true` → first post-handshake message is `Choke`, `Unchoke` arrives after the first request, followed by the `Piece`.

### 4. Wire into build
- `CMakeLists.txt`: add `test_PeerConnection` to `TORRENTTOP_TARGETS`, link `Boost::unit_test_framework`, and add a `ctest` entry with `WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase3`.
- `check.sh`: append the matching run block (`cd phase3 && ../build/bin/test_PeerConnection` under `timeout 120s`).

### Constraints & gotchas
- `-std=c++23 -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror` and ASan+UBSan ON by default.
- Every new error string needs a **unique** `#<6-hex>` code repo-wide; run `python3 check_hex_codes.py` right after writing the headers. If asserting codes in tests, build the expected string as `std::string("#") + hex_literal`.
- No raw `new(`/`delete(` or other functions banned by `check.sh`.

### Verification & commit
1. `python3 check_hex_codes.py`
2. `cmake -S . -B build && cmake --build build -j`
3. `ctest --test-dir build` (expect 6/6 pass)
4. `bash check.sh` (must pass end-to-end, ASan-clean, no thread leaks or hangs)

Then commit ONLY the Step 3 files (do NOT use `git add -A`, do NOT push):
`git add phase3/mock_peer.hpp phase3/PeerConnection.hpp phase3/test_PeerConnection.cpp CMakeLists.txt check.sh && git commit -m "Phase 3 step 3: PeerConnection with peer filtering and self-connect prevention"`
</prompt>

❌<prompt>
You are implementing **Step 3 of Phase 3** (`phase3/mock_peer.hpp`, `phase3/PeerConnection.hpp`, `phase3/test_PeerConnection.cpp`).

Work through the checklist below **one item at a time**. Complete and verify each sub-task before moving to the next. Do NOT modify `phase1/`, `phase2/`, `TorrentInfo.hpp`, `PeerProtocol.hpp`, their tests, or `README.md`. Do NOT start Step 4.

### Task Checklist

- [ ] **1. Inspect reference files (read-only)**
  - Read `phase2/local_test_server.hpp` (for the loopback server thread pattern).
  - Read `phase2/HttpTransport.hpp` (for the `poll(2)` deadline pattern on unix / Asio timers elsewhere).
  - Check `phase3/PeerProtocol.hpp` signatures you will reuse (`build_handshake`, `parse_handshake`, `encode_message`, `decode_message`, `BitField`, `make_peer_id`, `kMaxMessageLength`, `kMaxBlockSize`, `MsgId`, `WireMessage`).

- [ ] **2. Create `phase3/mock_peer.hpp` (header-only, loopback only)**
  - `MockPeerConfig` struct:
    - `enum class HandshakeMode { Valid, WrongProtocol, WrongInfoHash, Silent } handshake = HandshakeMode::Valid;`
    - `bool choke_then_unchoke_on_first_request = false;`
    - `int corrupt_piece_index = -1;`
    - `uint64_t piece_length = 0;`
    - `std::vector<std::vector<std::byte>> pieces;`
    - `enum class Misbehavior { None, OversizedPrefix } misbehavior = Misbehavior::None;`
    - `bool inject_keepalive_before_piece = false;`
  - `class mock_peer`:
    - Bind `127.0.0.1:0`, run server in background thread, expose `uint16_t port() const` and `size_t request_count() const` (`std::atomic<size_t>`).
    - **Destructor:** close **both** the acceptor AND the currently-accepted socket before calling `join()` (so `Silent` mode cannot hang `read_some()`).
    - **Thread safety:** catch all exceptions per connection, close socket, continue/exit cleanly.
    - Per connection: read/validate client's 68-byte handshake (protocol string must match). Respond per `HandshakeMode` (`Silent` = keep open, send nothing).
    - If `misbehavior == OversizedPrefix`: send 4-byte BE `0x7FFFFFFF` and stop.
    - Otherwise send all-have `BitField` + `Unchoke` (or `Choke` first if `choke_then_unchoke_on_first_request`).
    - Loop reading frames: ignore keep-alives/`Cancel`. On `Request`: increment `request_count()`, send `Unchoke` first if configured & first request, send `00 00 00 00` keep-alive before `Piece` if `inject_keepalive_before_piece`, slice `pieces[index]` at offset (flip 1 byte if `corrupt_piece_index` matches), send `Piece`.

- [ ] **3. Create `phase3/PeerConnection.hpp` — Part A: Config & Security**
  - `PeerConfig { std::chrono::milliseconds timeout{5000}; bool allow_private_peers = false; std::vector<std::string> local_ips{}; uint16_t listen_port = 0; };`
  - `static bool is_private_or_loopback(const std::string& ip)`:
    - Parse with `boost::asio::ip::make_address`; non-literal/unparseable → `true`.
    - If `is_v4_mapped()`, unwrap to IPv4 first.
    - Reject IPv4: `127/8`, `0/8`, `10/8`, `172.16/12`, `192.168/16`, `169.254/16`.
    - Reject IPv6: `::1`, `fc00::/7`, `fe80::/10`.
  - `static bool is_self_connect(const std::string& ip, uint16_t port, const std::vector<std::string>& local_ips, uint16_t listen_port)`: reject exact `(ip ∈ local_ips, port == listen_port)` when `listen_port != 0`.
  - `inline std::vector<std::string> collect_local_ips()`: `getifaddrs` on Linux, empty elsewhere.

- [ ] **4. Finish `phase3/PeerConnection.hpp` — Part B: Socket & Protocol API**
  - Add a header comment noting `phase2/HttpTransport.hpp` as the deadline reference (`poll(2)` on unix, Asio timers elsewhere).
  - RAII socket close in destructor.
  - `connect(ip, port)`: run both security checks **before opening any socket** (distinct `#<6-hex>` codes). Loopback MUST work when `allow_private_peers == true`. TCP-connect with deadline.
  - `handshake(info_hash)`: send `build_handshake(info_hash, make_peer_id())`, read 68 bytes under timeout, validate via `parse_handshake`, store & expose `remote_peer_id()`.
  - `receive_message()`: read 4-byte BE prefix under timeout; `0` → `std::nullopt`; **reject `length > kMaxMessageLength` immediately BEFORE allocating any payload buffer** (`#<6-hex>` + close); read `length` bytes under timeout and call `decode_message`.
  - `send_message(MsgId, std::span<const std::byte>)` + typed helpers: `send_choke()`, `send_unchoke()`, `send_interested(bool)`, `send_have(uint32_t)`, `send_bitfield(const BitField&)`, `send_request(index, offset, length)` (reject `length == 0 || length > kMaxBlockSize`, `#<6-hex>`), `send_piece(...)`, `send_cancel(...)`.
  - **Checkpoint:** run `python3 check_hex_codes.py` and fix any collisions before writing tests.

- [ ] **5. Create `phase3/test_PeerConnection.cpp` (Boost.Test, `BOOST_TEST_MODULE`)**
  - If asserting `#<6-hex>` codes, build expected string as `std::string("#") + "abcdef"` to satisfy `check_hex_codes.py`.
  - Test 1 (Security): default config rejects `127.0.0.1:<mock port>` without touching network; `allow_private_peers = true` connects; pure-function checks for `is_private_or_loopback` (all ranges, `::ffff:127.0.0.1`, `::ffff:10.0.0.1`, `0.0.0.0`, `169.254.0.1`, `8.8.8.8` -> false, hostname -> true); `is_self_connect`; `collect_local_ips()` contains `"127.0.0.1"`.
  - Test 2 (Handshake): `Valid` (check `remote_peer_id()`), `WrongInfoHash`, `WrongProtocol`, `Silent` (short ~500 ms timeout).
  - Test 3 (Messages): zero bitfield + interested → all-have bitfield + unchoke; `send_request` → matching `Piece`; `inject_keepalive_before_piece = true` → `std::nullopt` doesn't break loop; `Misbehavior::OversizedPrefix` (`0x7FFFFFFF`) → rejected before allocation, ASan-clean.
  - Test 4 (Choke): `choke_then_unchoke_on_first_request = true` → `Choke`, then after first request `Unchoke` + `Piece`.

- [ ] **6. Wire build, verify, and commit**
  - Add `test_PeerConnection` to `TORRENTTOP_TARGETS` in `CMakeLists.txt` (link `Boost::unit_test_framework`, ctest `WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase3`).
  - Append matching `timeout 120s` run block in `check.sh`.
  - Run `python3 check_hex_codes.py`
  - Run `cmake -S . -B build && cmake --build build -j`
  - Run `ctest --test-dir build` (expect 6/6 pass)
  - Run `bash check.sh` (must pass end-to-end, ASan-clean, no hangs)
  - Commit ONLY Step 3 files (NO `git add -A`, NO push):
    `git add phase3/mock_peer.hpp phase3/PeerConnection.hpp phase3/test_PeerConnection.cpp CMakeLists.txt check.sh && git commit -m "Phase 3 step 3: PeerConnection with peer filtering and self-connect prevention"`
</prompt>

<prompt>
You are implementing **Step 3 of Phase 3** (`phase3/mock_peer.hpp`, `phase3/PeerConnection.hpp`, `phase3/test_PeerConnection.cpp`).

Work through the checklist below **one item at a time**. Complete and verify each sub-task before moving to the next. Do NOT modify `phase1/`, `phase2/`, `TorrentInfo.hpp`, `PeerProtocol.hpp`, their tests, or `README.md`. Do NOT start Step 4.

### Task Checklist

- [ ] **1. Inspect reference files (read-only)**
  - Read `phase2/local_test_server.hpp` (for the loopback server thread pattern).
  - Read `phase2/HttpTransport.hpp` (for the `poll(2)` deadline pattern on unix / Asio timers elsewhere).
  - Check `phase3/PeerProtocol.hpp` signatures you will reuse (`build_handshake`, `parse_handshake`, `encode_message`, `decode_message`, `BitField`, `make_peer_id`, `kMaxMessageLength`, `kMaxBlockSize`, `MsgId`, `WireMessage`).

- [ ] **2. Create `phase3/mock_peer.hpp` (header-only, loopback only)**
  - `MockPeerConfig` struct:
    - `enum class HandshakeMode { Valid, WrongProtocol, WrongInfoHash, Silent } handshake = HandshakeMode::Valid;`
    - `bool choke_then_unchoke_on_first_request = false;`
    - `int corrupt_piece_index = -1;`
    - `uint64_t piece_length = 0;`
    - `std::vector<std::vector<std::byte>> pieces;`
    - `enum class Misbehavior { None, OversizedPrefix } misbehavior = Misbehavior::None;`
    - `bool inject_keepalive_before_piece = false;`
  - `class mock_peer`:
    - Bind `127.0.0.1:0`, run server in background thread, expose `uint16_t port() const` and `size_t request_count() const` (`std::atomic<size_t>`).
    - **Destructor:** close **both** the acceptor AND the currently-accepted socket before calling `join()` (so `Silent` mode cannot hang `read_some()`).
    - **Thread safety:** catch all exceptions per connection, close socket, continue/exit cleanly.
    - Per connection: read/validate client's 68-byte handshake (protocol string must match). Respond per `HandshakeMode` (`Silent` = keep open, send nothing).
    - If `misbehavior == OversizedPrefix`: send 4-byte BE `0x7FFFFFFF` and stop.
    - Otherwise send all-have `BitField` + `Unchoke` (or `Choke` first if `choke_then_unchoke_on_first_request`).
    - Loop reading frames: ignore keep-alives/`Cancel`. On `Request`: increment `request_count()`, send `Unchoke` first if configured & first request, send `00 00 00 00` keep-alive before `Piece` if `inject_keepalive_before_piece`, slice `pieces[index]` at offset (flip 1 byte if `corrupt_piece_index` matches), send `Piece`.
</prompt>

Qwen could not complete the task, switching to gemma-4-12b-qat, since it is much more efficient with tokens and doesn't get stuck in a very deep rabbithole like Qwen. Gemma at least understands that it has to make a TODO list. 

<prompt>
You are implementing **Step 3 of Phase 3** (`phase3/mock_peer.hpp`, `phase3/PeerConnection.hpp`, `phase3/test_PeerConnection.cpp`).

Work through the checklist below **one item at a time**. Complete and verify each sub-task before moving to the next. Do NOT modify `phase1/`, `phase2/`, `TorrentInfo.hpp`, `PeerProtocol.hpp`, their tests, or `README.md`. Do NOT start Step 4.

### Task Checklist

- [ ] **1. Inspect reference files (read-only)**
  - Read `phase2/local_test_server.hpp` (for the loopback server thread pattern).
  - Read `phase2/HttpTransport.hpp` (for the `poll(2)` deadline pattern on unix / Asio timers elsewhere).
  - Check `phase3/PeerProtocol.hpp` signatures you will reuse (`build_handshake`, `parse_handshake`, `encode_message`, `decode_message`, `BitField`, `make_peer_id`, `kMaxMessageLength`, `kMaxBlockSize`, `MsgId`, `WireMessage`).

- [ ] **2. Create `phase3/mock_peer.hpp` (header-only, loopback only)**
  - `MockPeerConfig` struct:
    - `enum class HandshakeMode { Valid, WrongProtocol, WrongInfoHash, Silent } handshake = HandshakeMode::Valid;`
    - `bool choke_then_unchoke_on_first_request = false;`
    - `int corrupt_piece_index = -1;`
    - `uint64_t piece_length = 0;`
    - `std::vector<std::vector<std::byte>> pieces;`
    - `enum class Misbehavior { None, OversizedPrefix } misbehavior = Misbehavior::None;`
    - `bool inject_keepalive_before_piece = false;`
  - `class mock_peer`:
    - Bind `127.0.0.1:0`, run server in background thread, expose `uint16_t port() const` and `size_t request_count() const` (`std::atomic<size_t>`).
    - **Destructor:** close **both** the acceptor AND the currently-accepted socket before calling `join()` (so `Silent` mode cannot hang `read_some()`).
    - **Thread safety:** catch all exceptions per connection, close socket, continue/exit cleanly.
    - Per connection: read/validate client's 68-byte handshake (protocol string must match). Respond per `HandshakeMode` (`Silent` = keep open, send nothing).
    - If `misbehavior == OversizedPrefix`: send 4-byte BE `0x7FFFFFFF` and stop.
    - Otherwise send all-have `BitField` + `Unchoke` (or `Choke` first if `choke_then_unchoke_on_first_request`).
    - Loop reading frames: ignore keep-alives/`Cancel`. On `Request`: increment `request_count()`, send `Unchoke` first if configured & first request, send `00 00 00 00` keep-alive before `Piece` if `inject_keepalive_before_piece`, slice `pieces[index]` at offset (flip 1 byte if `corrupt_piece_index` matches), send `Piece`.

- [ ] **3. Create `phase3/PeerConnection.hpp` — Part A: Config & Security**
  - `PeerConfig { std::chrono::milliseconds timeout{5000}; bool allow_private_peers = false; std::vector<std::string> local_ips{}; uint16_t listen_port = 0; };`
  - `static bool is_private_or_loopback(const std::string& ip)`:
    - Parse with `boost::asio::ip::make_address`; non-literal/unparseable → `true`.
    - If `is_v4_mapped()`, unwrap to IPv4 first.
    - Reject IPv4: `127/8`, `0/8`, `10/8`, `172.16/12`, `192.168/16`, `169.254/16`.
    - Reject IPv6: `::1`, `fc00::/7`, `fe80::/10`.
  - `static bool is_self_connect(const std::string& ip, uint16_t port, const std::vector<std::string>& local_ips, uint16_t listen_port)`: reject exact `(ip ∈ local_ips, port == listen_port)` when `listen_port != 0`.
  - `inline std::vector<std::string> collect_local_ips()`: `getifaddrs` on Linux, empty elsewhere.

- [ ] **4. Finish `phase3/PeerConnection.hpp` — Part B: Socket & Protocol API**
  - Add a header comment noting `phase2/HttpTransport.hpp` as the deadline reference (`poll(2)` on unix, Asio timers elsewhere).
  - RAII socket close in destructor.
  - `connect(ip, port)`: run both security checks **before opening any socket** (distinct `#<6-hex>` codes). Loopback MUST work when `allow_private_peers == true`. TCP-connect with deadline.
  - `handshake(info_hash)`: send `build_handshake(info_hash, make_peer_id())`, read 68 bytes under timeout, validate via `parse_handshake`, store & expose `remote_peer_id()`.
  - `receive_message()`: read 4-byte BE prefix under timeout; `0` → `std::nullopt`; **reject `length > kMaxMessageLength` immediately BEFORE allocating any payload buffer** (`#<6-hex>` + close); read `length` bytes under timeout and call `decode_message`.
  - `send_message(MsgId, std::span<const std::byte>)` + typed helpers: `send_choke()`, `send_unchoke()`, `send_interested(bool)`, `send_have(uint32_t)`, `send_bitfield(const BitField&)`, `send_request(index, offset, length)` (reject `length == 0 || length > kMaxBlockSize`, `#<6-hex>`), `send_piece(...)`, `send_cancel(...)`.
  - **Checkpoint:** run `python3 check_hex_codes.py` and fix any collisions before writing tests.

- [ ] **5. Create `phase3/test_PeerConnection.cpp` (Boost.Test, `BOOST_TEST_MODULE`)**
  - If asserting `#<6-hex>` codes, build expected string as `std::string("#") + "abcdef"` to satisfy `check_hex_codes.py`.
  - Test 1 (Security): default config rejects `127.0.0.1:<mock port>` without touching network; `allow_private_peers = true` connects; pure-function checks for `is_private_or_loopback` (all ranges, `::ffff:127.0.0.1`, `::ffff:10.0.0.1`, `0.0.0.0`, `169.254.0.1`, `8.8.8.8` -> false, hostname -> true); `is_self_connect`; `collect_local_ips()` contains `"127.0.0.1"`.
  - Test 2 (Handshake): `Valid` (check `remote_peer_id()`), `WrongInfoHash`, `WrongProtocol`, `Silent` (short ~500 ms timeout).
  - Test 3 (Messages): zero bitfield + interested → all-have bitfield + unchoke; `send_request` → matching `Piece`; `inject_keepalive_before_piece = true` → `std::nullopt` doesn't break loop; `Misbehavior::OversizedPrefix` (`0x7FFFFFFF`) → rejected before allocation, ASan-clean.
  - Test 4 (Choke): `choke_then_unchoke_on_first_request = true` → `Choke`, then after first request `Unchoke` + `Piece`.

- [ ] **6. Wire build, verify, and commit**
  - Add `test_PeerConnection` to `TORRENTTOP_TARGETS` in `CMakeLists.txt` (link `Boost::unit_test_framework`, ctest `WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase3`).
  - Append matching `timeout 120s` run block in `check.sh`.
  - Run `python3 check_hex_codes.py`
  - Run `cmake -S . -B build && cmake --build build -j`
  - Run `ctest --test-dir build` (expect 6/6 pass)
  - Run `bash check.sh` (must pass end-to-end, ASan-clean, no hangs)
  - Commit ONLY Step 3 files (NO `git add -A`, NO push):
    `git add phase3/mock_peer.hpp phase3/PeerConnection.hpp phase3/test_PeerConnection.cpp CMakeLists.txt check.sh && git commit -m "Phase 3 step 3: PeerConnection with peer filtering and self-connect prevention"`
</prompt>

I've asked Gemini to do it, since both Qwen and Gemma couldn't figure it out.

We're now using Muse Glimmer 1.5, that one seems decently capable
<prompt>
Apply the following targeted fixes to `PeerConnection.hpp` and `mock_peer.hpp`. Preserve existing code style (tabs, explicit loops, left-aligned references like `Type& var`, `#error_code` exception prefixes) and make minimal, clean edits. Do not alter unrelated logic or public signatures.

### 1. `PeerConnection.hpp`
1. **Includes:** Add `#include <cerrno>`, `#include <limits>`, and `#include <optional>`.
2. **Non-blocking I/O for deadlines (Unix):**
   - In `connect_with_timeout()`, remove `m_socket.non_blocking(false, ec);` so the socket stays non-blocking for subsequent `read_exact` / `write_exact` calls.
   - In `read_exact()` and `write_exact()` (Unix branch), handle `ec == boost::asio::error::would_block || ec == boost::asio::error::try_again` by continuing the loop rather than closing and throwing.
3. **Overall operation deadline & `EINTR` handling:**
   - Update `wait_for_fd()` to take a `std::chrono::steady_clock::time_point deadline` (or compute remaining milliseconds inside the loop).
   - Clamp `timeout_ms` to `[0, std::numeric_limits<int>::max()]` before casting to `int` for `::poll()`.
   - If `::poll()` returns `< 0` and `errno == EINTR`, continue retrying until the deadline expires.
   - Compute `const auto deadline = std::chrono::steady_clock::now() + m_config.timeout;` once at the start of `connect_with_timeout()`, `read_exact()`, and `write_exact()` so slow-drip peers cannot reset the timeout on every byte.
4. **Validation order in `connect()`:**
   - Parse `ip` with `boost::asio::ip::make_address(ip, ec)` *first* and throw `#3c6f9a` if invalid, before checking `is_private_or_loopback()` or `is_self_connect()`.
5. **Address normalization & ranges:**
   - In `is_self_connect()`, parse both `ip` and each `local_ip` with `boost::asio::ip::make_address` and compare the parsed `address` objects (unwrapping v4-mapped IPv6 addresses to IPv4 on both sides) instead of raw strings.
   - In `is_private_or_loopback()`, also return `true` for `v6.is_unspecified()`, `v6.is_multicast()`, and in `is_private_v4()` for CGNAT (`100.64.0.0/10`, i.e., `(addr & 0xFFC00000u) == 0x64400000u`).

### 2. `mock_peer.hpp`
1. **Includes:** Add `#include <span>`.
2. **Fix FD close race in `serve()`:**
   - Call `clear_active_fd();` *before* `socket.close(close_ec);` so the destructor cannot call `::shutdown()` on a closed or reused file descriptor.
3. **Clean up unused config:**
   - Remove the unused `uint64_t piece_length = 0;` field from `MockPeerConfig` (only if not referenced by external tests; otherwise leave it and add a brief comment).
4. **Document intentional choke behavior:**
   - Add a 1-line comment above `if (req_num == 0 && choked)` noting that unchoking on the first received `Request` is intentional for the choke/unchoke test scenario.

### Verification
- Compile the project and its tests with existing compiler flags and warnings enabled.
- Run the Phase 3 peer connection tests to confirm all positive, timeout, private-IP, self-connect, and `Silent` mock peer teardown tests pass without hangs or regressions.
</prompt>

<prompt>
Implement step 4 from phase 3 from plan_phase3.md.
</prompt>

<prompt>
Please apply the following review findings and improvements to the Phase 4 codebase (`FileWriter.hpp`, `PiecePicker.hpp`, `DownloadSession.hpp`, `exp_download.cpp`, and the unit tests). Keep existing style conventions (left-aligned references, explicit loops, `#xxxxxx` error codes, minimal dependencies, header-only design). Run the full build and test suite after each logical change.

### 1. `DownloadSession.hpp`

* **Validate `Have` message piece index before calling `set_bit()`**
  * In all three `case MsgId::Have:` blocks (waiting for bitfield, waiting for unchoke, and draining for a `Piece`), `peer_protocol_detail::read_be32(msg->payload)` is passed straight to `peer_bf.set_bit(...)` without checking bounds against `m_info.piece_count()`. A malicious or buggy peer sending an out-of-range `Have` index will trigger an unhandled exception or UB depending on `BitField::set_bit`. Guard with `if (index < m_info.piece_count())` (or ignore out-of-range indices).
* **Handle `Bitfield` arriving after the initial loop or missing `Bitfield` (protocol edge case)**
  * Currently `while (!got_bitfield)` blocks indefinitely if a peer never sends a `Bitfield` (in BitTorrent, a peer with zero pieces is allowed to omit `Bitfield`, and peers can send `Have` messages instead). Consider whether you want to keep requiring `Bitfield` for Phase 4; if not, handle `Unchoke` / `Have` without stalling forever. If requiring `Bitfield` is intentional for the current mock peer, document that explicitly in a comment above the loop.
* **Do not ignore `choked` state while mid-piece**
  * Inside the `for (uint64_t offset = 0; offset < piece_size; offset += kBlockSize)` loop, receiving `MsgId::Choke` updates `choked = true`, which is only checked on the *next* piece. If a peer chokes mid-piece, subsequent `send_request` calls are still sent while choked. Check `if (choked)` before sending the next block request (or break out, call `m_assembler.reset_piece(piece_index)` and `m_picker.mark_failed(piece_index)`).
* **Avoid `m_picker.set_peer_availability(0, peer_bf)` on every `Have` in a tight loop if unnecessary, and handle `download_from_peers` partial state cleanly**
  * When `download_from_peer` throws in `download_from_peers`, `m_picker.reset_in_flight()` and `m_picker.clear_peers()` are called, which is good. Also consider calling `m_assembler.reset_piece(...)` for any partially downloaded piece left over from the failed peer so the next peer does not hit `BlockStatus::Duplicate` when re-requesting that piece.
* **De-duplicate the `MsgId::Choke` / `Unchoke` / `Have` handling**
  * The same switch cases appear three times in `download_from_peer()`. Extract a small private helper method (e.g., `handle_state_message(const WireMessage& msg, BitField& peer_bf, bool& choked)`) to reduce duplication and ensure the bounds check on `Have` lives in one place.

### 2. `FileWriter.hpp`

* **Check `file_offset` and `length` against `std::streamoff` / `std::streamsize` limits**
  * In `write_piece()` and `read_piece()`, `file_offset` (`uint64_t`) is cast to `std::streamoff` without verifying it fits in `std::numeric_limits<std::streamoff>::max()`. Add a defensive bounds check in the constructor (or before seeking) so huge offsets cannot silently wrap on 32-bit/signed `streamoff`.
* **Validate `m_info.piece_length > 0` in the constructor**
  * Hand-built `TorrentInfo` bypasses `parse_torrent()`. If `info.piece_length == 0`, `m_info.piece_count()` or index math can misbehave. Reject `info.piece_length == 0` with `std::invalid_argument` alongside the other constructor checks.
* **Validate `info.name` for single-file torrents as well (or document why not)**
  * For multi-file torrents, `validate_component(info.name)` is called; for single-file torrents, `files[0].path` is validated and `info.name` is unused. That is fine, just make sure it matches `TorrentInfo`'s contract.
* **Check `std::filesystem::exists(entry.path, ec)` error code**
  * In `create_and_preallocate()`, `ec` is populated by `std::filesystem::exists(entry.path, ec)` and then overwritten by `resize_file()` without checking `if (ec)`. Check and throw on `ec` after `exists()` so permission errors on parent directories are reported with the right error context.
* **Guard against `stream.seekp()` failure in `write_piece()`**
  * `read_piece()` checks `if (!stream)` after `seekg()`, whereas `write_piece()` does not check immediately after `seekp()` (it relies on `!stream.good()` after `write()`). Checking `!stream` or keeping it consistent is slightly cleaner.

### 3. `PiecePicker.hpp`

* **`next_piece()` with `Strategy::RarestFirst` and `Strategy::Sequential` is clean; fix a minor typo in `test_PiecePicker.cpp` comment**
  * In `test_PiecePicker.cpp` inside `test_random_picks_are_eligible()`, the comment says `// All four picks are distinct:` when the loop only makes 3 picks (`{2, 3, 4}`). Update the comment to `three`.
* **Optional hardening: `set_peer_availability` with `bf.size() == 0`**
  * If the first call sets a 0-length `BitField`, `m_piece_count` becomes `0` and `m_in_flight` is empty; subsequent calls with non-zero bitfields throw, which is consistent. If a 0-piece torrent is invalid in your domain, throwing on `bf.size() == 0` is optional.

### 4. Tests & `exp_download.cpp`

* **`test_FileWriter.cpp`**
  * Add a test verifying that constructing `FileWriter` on an existing directory with already-written data does **not** truncate existing files (resume survival is promised in the `FileWriter` constructor comment).
  * Add a test for `FileWriter` constructor rejecting `piece_length == 0` (if you add that check).
* **`test_DownloadSession.cpp`**
  * Add a test where a peer sends a `Have` message with an out-of-range piece index (if `MockPeerConfig` supports it, or via a minimal check) to verify it is safely ignored.
  * In `test_corrupt_only_peer_throws`, you assert `peer.request_count() <= 6`. That is accurate; keep it as is.
* **`exp_download.cpp`**
  * `TempDir::~TempDir()` calls `fs::remove_all(path)` without an `std::error_code` overload. Because it runs in a destructor, use `std::error_code ec; fs::remove_all(path, ec);` (matching `test_FileWriter.cpp`) to avoid `std::terminate` if cleanup fails during stack unwinding.
  * Same fix for `TempDir::~TempDir()` in `test_DownloadSession.cpp`.

### Verification
After making the changes:
1. Rebuild Phase 4 with warnings enabled (`-Wall -Wextra -Wpedantic` or project defaults).
2. Run `test_FileWriter`, `test_PiecePicker`, `test_DownloadSession`, and `exp_download`.
3. Confirm no regressions and no new static-analysis (`cppcheck`) or formatting (`astyle`) issues.
<prompt>

<prompt>
Thoroughly review everything in this project, write your findings to 202612212110_review.md in a way that an AI agent could execute it as a plan.
</prompt>

<prompt>
# Task: Replace hand-rolled STL/Boost equivalents (endian, URL, CIDR, small primitives)

## Role and context

You are implementing a behaviour-preserving refactor in the TorrentTop
project (C++23, header-only, Boost.Asio/Beast/Hash2/Test, CMake >= 3.28).
Work in the workspace root. Do not change wire formats, public APIs,
signatures, exception types, return values, or any `#<6hex>` error code.
Do not push. Commit only at the end, if at all, and report the diff.

Verified baseline (re-verify, do not assume): g++ 15.2.0, CMake 4.2.3,
Boost 1.90. Build: `cmake -S . -B build && cmake --build build -j`.
Tests: `ctest --test-dir build` (11 test_* targets, run from phase dirs).
Full gate: `bash check.sh` (astyle allman/tabs, cppcheck, hex-code
uniqueness via check_hex_codes.py, forbidden C functions, CMake build,
all binaries; exp_announce is skipped unless TORRENTTOP_LIVE_NETWORK=1).
Warnings are -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror.
Boost headers come via Boost::headers; only Boost::unit_test_framework
is linked, and only into test_* targets. The fuzzer target
(fuzz_bencode_parser, -DFUZZER=1) must never link Boost.Test.

## Hard constraints (all workstreams)

1. Characterise before changing: run the baseline gate first, record
   results, and add/keep tests that pin current behaviour before editing
   the code under test.
2. Probe before assuming an API exists. Write throwaway probe programs
   under /tmp (never committed) and record the outcome in your final
   report. If a probe fails, follow the stated fallback for that
   workstream; do not install system packages and do not invent an API.
3. Preserve every `#<6hex>` code. New validation that needs a code must
   use a fresh, unique 6-hex code and pass `python3 check_hex_codes.py`.
   Never embed attacker-controlled text in an exception verbatim; use
   sanitize_for_logging() where the existing code does.
4. Header-only: no new .cpp files, no target renames, no CMake changes
   except the minimal Boost.URL component change allowed in Workstream 2.
5. Format touched files with the exact astyle settings from check.sh
   (allman, tabs) and keep cppcheck clean. No raw new/delete.
6. Out of scope, do not touch: BitField/dynamic_bitset, BencodeParser
   parsing logic, SHA-1 (boost::hash2), sanitize_for_logging logic,
   DepthGuard, announce_all thread pool, FileWriter resize_file,
   collect_local_ips() getifaddrs/inet_ntop, poll() vs steady_timer
   unification in PeerConnection.

## Step 0 - Baseline and probes

- `cmake -S . -B build && cmake --build build -j && ctest --test-dir build`
  and `bash check.sh`. Record pass/fail. If exp_boost_asio fails only
  because there is no live network, note it separately and do not mask it.
- Probe, in /tmp, and record results:
  a. `<bit>`: std::from_bytes / std::to_bytes with std::byte buffers.
  b. `<boost/endian/arithmetic.hpp>`: boost::endian::big_uint32_t /
     big_uint16_t.
  c. `<boost/url.hpp>`: boost::urls::url_view, parse_uri_reference,
     encode / pct_encode_set (check unreserved set and hex case).
  d. `<boost/ip/address.hpp>` / `<boost/asio/ip/address.hpp>`:
     address_v4::is_private(), boost::ip::address_range.
  e. `<boost/algorithm/string.hpp>`: boost::algorithm::to_lower.
  f. `<format>`: std::format("{:02x}", ...) and "{:02X}".

## Workstream 1 - Big-endian 32/16-bit conversion

Goal: eliminate hand-rolled shift/mask endian code; centralise it.

Locations (re-verify with grep for `<< 24`, `<< 8`, `0x80 >>`):
- phase3/PeerProtocol.hpp: read_be32() and append_be32()
  (peer_protocol_detail). Used by decode_message, parse_piece_payload,
  PeerConnection::receive_message/send_have/send_request/send_piece/
  send_cancel, phase3/mock_peer.hpp.
- phase2/TrackerClient.hpp: compact IPv4 port decode
  `(raw[i+4] << 8) | raw[i+5]` and compact IPv6 port decode
  `(raw[i+16] << 8) | raw[i+17]` in parse_response().

Decision tree:
- If <bit> probe passes: implement read_be32/append_be32 via
  std::from_bytes / std::to_bytes (std::endian::big). Add
  read_be16() / append_be16() in the same namespace with the same
  style, and use them for both TrackerClient port decodes.
- Else if Boost.Endian probe passes: implement the same four helpers
  via boost::endian::big_uint32_t / big_uint16_t (memcpy-free
  construction from the byte span; do not reinterpret_cast a
  std::byte* into a big_uint32_t).
- Else: keep the helpers but centralise them (single definition, no
  inline port shifts left in TrackerClient) and report the probe failure.

Rules:
- Keep read_be32/append_be32 names and signatures; mock_peer.hpp and
  tests depend on them. PeerProtocol.hpp includes only the standard
  library, so TrackerClient.hpp may include it for read_be16 without a
  cycle - verify no cycle before doing so; otherwise define read_be16
  locally in TrackerClient's anonymous namespace using the same
  mechanism.
- Preserve all length/range validation around the conversion
  (kMaxMessageLength, payload size checks, port == 0 rejection).
- Tests: add round-trip and boundary tests in
  phase3/test_PeerProtocol.cpp (0, 1, 0x80000000, 0xFFFFFFFF, and
  append->read round-trips for 32- and 16-bit values). Existing
  test_TrackerClient compact-peer tests must pass unchanged.

## Workstream 2 - URL parsing and percent-encoding (keep security validation)

Goal: replace hand-rolled URL splitting and percent-encoding with
Boost.URL where it is safe, without weakening any existing validation.

Locations:
- phase2/HttpTransport.hpp: parse_http_url(), UrlParts, make_request(),
  is_safe_host(), is_safe_port(), is_safe_request_component(), to_lower().
- phase2/TrackerClient.hpp: percent_encode(), build_announce_url().

Decision tree:
- If <boost/url.hpp> probe passes: rewrite parse_http_url() internals
  on boost::urls::url_view / parse_uri_reference, keeping the UrlParts
  struct and the parse_http_url() signature. Boost.URL is header-only
  in Boost 1.90; if the probe shows a compiled library is required,
  add `url` to find_package(Boost COMPONENTS ...) and link Boost::url
  only where needed, keeping the Boost::headers fallback intact.
- If Boost.URL is unavailable: do not install it. Keep parse_http_url()
  but refactor it to use std::from_chars for the port (see Workstream 4)
  and report the probe failure. Do not hand-roll a new URL parser.
- percent_encode(): first add a characterisation test covering all 256
  byte values. Use boost::urls::encode only if the probe proves it
  keeps exactly the RFC 3986 unreserved set (A-Z a-z 0-9 - _ . ~),
  emits uppercase %XX, and encodes byte-by-byte. If it differs in any
  way, keep the manual loop but emit hex via std::format (Workstream 4)
  and report why Boost.URL was not used.

Security validation - MUST be preserved or strengthened, never delegated
to Boost.URL alone. After parsing, re-apply all of these and test each:
- Scheme: only `http://` (case-insensitive). Reject https, other
  schemes, and a missing `://`. Preserve code #89b33e.
- Host: non-empty (empty host must never reach getaddrinfo, which would
  resolve to localhost); only bytes 0x21-0x7E (no control, DEL, space,
  or non-ASCII); bracketed IPv6 only, brackets stripped for the
  resolver, malformed brackets rejected (#3e78d5, #3c2f78). Reject
  userinfo (`@` in the authority) and fragments (`#`) explicitly - the
  current code does not, and Boost.URL will parse them, so add this
  check with fresh unique hex codes.
- Port: digits only, 1-5 digits, value 1-65535. Reject service names,
  empty, 0, and >65535. Do not trust Boost.URL's port() alone.
- Path/query: default `/` when absent; always starts with `/`; reject
  control/DEL/space/non-ASCII bytes (is_safe_request_component) before
  splicing into the wire request. HttpTransport must not decode or
  re-encode the path - preserve it verbatim apart from the leading `/`.
- Host header: bracket IPv6 literals, include the port unless it is 80.
  Keep the Beast serializer path in make_request() (no
  Content-Length: 0, exactly the existing five headers).
- build_announce_url(): preserve parameter order
  info_hash, peer_id, port, uploaded, downloaded, left, compact=1,
  then event; preserve `?` vs `&` separator when announce_url already
  contains `?`; preserve std::to_string for integers; info_hash and
  peer_id are raw 20 bytes percent-encoded byte-by-byte (not hex).

Tests: add cases in phase2/test_HttpTransport.cpp for http/https,
missing scheme, empty host, bracketed IPv6 with and without port,
malformed IPv6, ports 0/65535/65536/99999/abc/empty, userinfo,
fragment, missing leading slash, control character in path. Add cases
in phase2/test_TrackerClient.cpp for percent_encode over all 256
values, unreserved punctuation, and build_announce_url order/separator/
event. Existing tests must pass unchanged.

## Workstream 3 - Private/loopback CIDR checks + compact-IPv4 inconsistency

Goal: remove hand-rolled CIDR mask tables where a library predicate or
range type expresses the same ranges, and make compact IPv4 peers use
the same address_v4::to_string() path as peers6 already uses.

Locations:
- phase3/PeerConnection.hpp: is_private_or_loopback(),
  is_private_v4(), normalize_address(), is_self_connect(), connect().
- phase2/TrackerClient.hpp: normalize_peer_ip(), compact IPv4 peer
  formatting in parse_response() (manual std::to_string(a)+"."+...),
  peers6 formatting (already boost::asio::ip::make_address_v6().to_string()).

Decision tree:
- If address_v4::is_private() exists: use it only after verifying it
  covers the same set as the current tests expect (127/8, 0/8, 10/8,
  172.16/12, 192.168/16, 169.254/16, 100.64/10, 224/4, 240/4). If it
  covers only RFC 1918, combine it with explicit checks for the
  remaining ranges - do not silently drop 0/8, 169.254/16, 100.64/10,
  224/4, or 240/4.
- Else if boost::ip::address_range exists: express each CIDR as a
  static constexpr address_range<address_v4> / address_range<address_v6>
  table and use contains(). This is the preferred fallback; it removes
  all mask arithmetic while preserving exact semantics.
- Else: keep the mask checks but centralise them in one table-driven
  helper and report the probe failure.

Rules:
- Preserve semantics exactly: unparseable/hostname input -> true
  (private); v4-mapped IPv6 unwrapped before checking
  (::ffff:127.0.0.1 private, ::ffff:8.8.8.8 public); IPv6
  is_loopback/is_unspecified/is_multicast kept; fc00::/7 and fe80::/10
  kept (via range table or is_private() if verified).
- Preserve connect() validation order: parse with make_address first,
  then private check, then self-connect check, before opening a socket.
- Compact IPv4 fix: build the address from address_v4::bytes_type
  (std::copy_n from the 4 raw bytes) and call to_string(), mirroring
  the peers6 code. Decode the port with read_be16 from Workstream 1.
  Preserve port == 0 rejection and kMaxPeersPerResponse.
- normalize_peer_ip() v4-mapped extraction: replace the manual
  v6_bytes[12+i] loop with std::copy_n / std::ranges::copy, or with
  make_address_v4(v4_mapped, v6) as PeerConnection already does.
  Verify equivalence with tests.
- Do not touch collect_local_ips().

Tests: phase3/test_PeerConnection.cpp range and boundary tests
(172.15/172.32, 100.63/100.128, 169.253, ::ffff:8.8.8.8, 2001:db8::1)
must pass unchanged. Add compact-IPv4 formatting tests in
phase2/test_TrackerClient.cpp (e.g. 192.168.1.1, 10.0.0.1) and a
v4-mapped normalisation test if not already present.

## Workstream 4 - Small primitives

Goal: replace duplicated hand-rolled helpers with std/Boost equivalents
or a single shared definition. Do this last, after Workstreams 1-3.

- phase3/exp_peer.cpp hex_of(): use std::format("{:02x}", ...) per
  byte (lowercase, zero-padded, 40 chars for a 20-byte hash). Verify
  exp_peer output is unchanged.
- Hex tables duplicated in phase2/Logging.hpp (sanitize_for_logging),
  phase2/TrackerClient.hpp (percent_encode), phase3/exp_peer.cpp:
  eliminate them via std::format - "{:02X}" for sanitize_for_logging
  (\xNN, uppercase) and percent_encode (%XX, uppercase). Preserve
  sanitize_for_logging exactly: \r -> \\r, \n -> \\n, other bytes
  < 0x20 or == 0x7F -> \xNN, printable bytes unchanged.
- phase2/HttpTransport.hpp is_safe_port(): replace the manual digit
  loop with std::from_chars (as in BencodeParser::parse_raw_integer).
  Preserve: empty -> false, >5 digits -> false, digits only, value
  1-65535, leading zeros accepted ("080" -> 80). Test via the public
  parse_http_url / make_request API.
- phase2/HttpTransport.hpp to_lower(): use boost::algorithm::to_lower
  if the probe passes; otherwise keep the std::tolower loop with the
  unsigned-char cast. It is only used for ASCII scheme and header
  names - do not introduce locale-dependent behaviour.
- Deduplicate byte/string helpers into one shared definition in
  phase1/BencodeParser.hpp (e.g. bencode_detail::bytes_to_string over
  std::span<const std::byte> and string_to_bytes over std::string_view,
  plus make_key): replace the copies in phase3/TorrentInfo.hpp
  (bytes_to_string, make_key), phase2/TrackerClient.hpp (to_bytes,
  make_key), phase3/PeerProtocol.hpp (bytes_to_string), and the
  string_to_bytes copies in phase3/exp_peer.cpp and
  phase4/exp_download.cpp. Preserve NUL handling (use size, not
  c-string termination, except make_key which takes a C string).
- phase1/exp_read_torrent.cpp readFileData(): replace seekg/tellg/read
  with std::istreambuf_iterator, checking the stream state. Experiment
  only; preserve binary mode and return type.
- Optional, only if time permits: phase2/exp_boost_asio.cpp
  parse_content_length() std::stoul -> std::from_chars (skip leading
  whitespace first; from_chars does not). Do not change behaviour.

## Verification and final report

Per workstream: build, run the affected test_* binaries from their
phase dirs, and run `ctest --test-dir build -R <target>`.
At the end: `bash check.sh` end-to-end. Report:
- probe results for Step 0 and which decision-tree branch was taken
  in each workstream;
- files changed and tests added;
- full gate result (note any live-network-only failure separately);
- any behaviour intentionally left unchanged and why.
</prompt>

<prompt>
Critically review everything in this project, especially items that have been touched in phase 6. Write your findings in a way that an AI agent can process the comments into a markdown file notes/202612302330_review.md.
After you found something noteworthy, write that down already, don't keep the entire review in context.
</prompt>
