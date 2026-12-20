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
