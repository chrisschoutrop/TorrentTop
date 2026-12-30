#!/usr/bin/env bash
set -euo pipefail

# CONSTANTS
ASTYLE_SETTINGS="--style=allman --pad-oper --suffix=none --indent=tab --indent-classes --lineend=linux --mode=c --convert-tabs --break-blocks"
# Directories to ignore
PRUNE_DIRS=( -name ".git" -o -name "build" -o -name "build-fuzz" -o -name "cmake-build-*" -o -name "third_party" -o -name "external" )

# Helper function to find source files while skipping pruned directories
find_files() {
    find . \( "${PRUNE_DIRS[@]}" \) -prune -o -type f \( "$@" \) -print0
}

echo "=== Checking for forbidden .c or .h files ==="
# Read null-delimited results into a bash array
mapfile -d '' forbidden_files < <(find_files -name "*.c" -o -name "*.h")

if (( ${#forbidden_files[@]} > 0 )); then
    echo "ERROR: Found C-style .c or .h files:" >&2
    printf '  %s\n' "${forbidden_files[@]}" >&2
    exit 1
fi
echo "OK: No .c or .h files found."

echo "=== Checking formatting with astyle on .cpp and .hpp files ==="
# --dry-run --error-on-changes: check only, fail on unformatted files instead of fixing them silently.
# Note: Adjust astyle flags (or add --options=your_astylerc) as needed
find_files -name "*.cpp" -o -name "*.hpp" | xargs -0 -r astyle --dry-run --error-on-changes $ASTYLE_SETTINGS

echo "=== Running cppcheck on .cpp and .hpp files ==="
# --error-exitcode=1 ensures the script fails if cppcheck finds an issue
find_files -name "*.cpp" -o -name "*.hpp" | xargs -0 -r cppcheck \
    --enable=warning,style,performance,portability \
    --error-exitcode=1 \
    --std=c++23 \
    --suppress=missingIncludeSystem \
    --suppress=unusedFunction \
    --suppress=unusedStructMember \
    --suppress=assertWithSideEffect \
    --suppress=unreadVariable

echo "=== Checking duplicated hex codes ==="
python3 check_hex_codes.py

echo "=== Checking for dangerous C functions and non-RAII patterns ==="
FORBIDDEN_REGEX='\b(strcpy|strncpy|strcat|strncat|sprintf|vsprintf|gets|scanf|fscanf|sscanf|strtok|atoi|atol|atof|system|tmpnam|tempnam|new|delete|auto_ptr)\s*\('

if find_files -name "*.cpp" -o -name "*.hpp" | xargs -0 -r grep -En "$FORBIDDEN_REGEX"; then
    echo "ERROR: Found dangerous C functions or non-RAII manual resource management." >&2
    exit 1
fi

echo "=== Building with CMake ==="
cmake -S . -B build
cmake --build build -j

echo "=== Check that all are OK ==="
# Run each binary from its source dir (exp_read_torrent needs a relative .torrent path).
# A failure is reported and the script exits non-zero; set -e must not abort early.
if ! timeout 120s bash -c "cd phase1 && ../build/bin/test_BencodeParser"; then
    echo "ERROR in test_BencodeParser" >&2
    exit 1
fi
if ! timeout 120s bash -c "cd phase1 && ../build/bin/exp_sha_hash"; then
    echo "ERROR in exp_sha_hash" >&2
    exit 1
fi
if ! timeout 120s bash -c "cd phase1 && ../build/bin/exp_read_torrent"; then
    echo "ERROR in exp_read_torrent" >&2
    exit 1
fi
if ! timeout 120s bash -c "cd phase2 && ../build/bin/test_HttpTransport"; then
    echo "ERROR in test_HttpTransport" >&2
    exit 1
fi
if ! timeout 120s bash -c "cd phase2 && ../build/bin/test_TrackerClient"; then
    echo "ERROR in test_TrackerClient" >&2
    exit 1
fi
if ! timeout 120s bash -c "cd phase3 && ../build/bin/test_TorrentInfo"; then
    echo "ERROR in test_TorrentInfo" >&2
    exit 1
fi
if ! timeout 120s bash -c "cd phase3 && ../build/bin/test_PeerProtocol"; then
    echo "ERROR in test_PeerProtocol" >&2
    exit 1
fi
if ! timeout 120s bash -c "cd phase3 && ../build/bin/test_PeerConnection"; then
    echo "ERROR in test_PeerConnection" >&2
    exit 1
fi
if ! timeout 120s bash -c "cd phase3 && ../build/bin/test_PieceAssembler"; then
    echo "ERROR in test_PieceAssembler" >&2
    exit 1
fi
if ! timeout 120s bash -c "cd phase3 && ../build/bin/exp_peer"; then
    echo "ERROR in exp_peer" >&2
    exit 1
fi
if ! timeout 120s bash -c "cd phase4 && ../build/bin/test_FileWriter"; then
    echo "ERROR in test_FileWriter" >&2
    exit 1
fi
if ! timeout 120s bash -c "cd phase4 && ../build/bin/test_PiecePicker"; then
    echo "ERROR in test_PiecePicker" >&2
    exit 1
fi
if ! timeout 120s bash -c "cd phase4 && ../build/bin/test_DownloadSession"; then
    echo "ERROR in test_DownloadSession" >&2
    exit 1
fi
if ! timeout 120s bash -c "cd phase4 && ../build/bin/exp_download"; then
    echo "ERROR in exp_download" >&2
    exit 1
fi
if ! timeout 120s bash -c "cd phase5 && ../build/bin/test_UiState"; then
    echo "ERROR in test_UiState" >&2
    exit 1
fi
if ! timeout 120s bash -c "cd phase5 && ../build/bin/test_DownloadController"; then
    echo "ERROR in test_DownloadController" >&2
    exit 1
fi
if ! timeout 120s bash -c "cd phase5 && ../build/bin/test_TuiApp"; then
    echo "ERROR in test_TuiApp" >&2
    exit 1
fi
if ! timeout 120s bash -c "cd phase5 && ../build/bin/test_CliOptions"; then
    echo "ERROR in test_CliOptions" >&2
    exit 1
fi
if ! timeout 120s bash -c "cd phase5 && ../build/bin/exp_tui_smoke"; then
    echo "ERROR in exp_tui_smoke" >&2
    exit 1
fi
# exp_boost_asio connects to tracker.opentrackr.org (live network); keep the default gate hermetic.
if [ "${TORRENTTOP_LIVE_NETWORK:-0}" = "1" ]; then
    if ! timeout 120s bash -c "cd phase2 && ../build/bin/exp_boost_asio"; then
        echo "ERROR in exp_boost_asio" >&2
        exit 1
    fi
else
    echo "SKIP: exp_boost_asio (live network); set TORRENTTOP_LIVE_NETWORK=1 to run it."
fi
# exp_announce hits a live tracker (opentracker.i2p.rocks); keep the default gate hermetic.
if [ "${TORRENTTOP_LIVE_NETWORK:-0}" = "1" ]; then
    if ! timeout 120s bash -c "cd phase2 && ../build/bin/exp_announce"; then
        echo "ERROR in exp_announce" >&2
        exit 1
    fi
else
    echo "SKIP: exp_announce (live network); set TORRENTTOP_LIVE_NETWORK=1 to run it."
fi

if ! timeout 120s bash -c "cd phase6 && ../build/bin/test_DhtClient"; then
	echo "ERROR in test_DhtClient" >&2
	exit 1
fi
if ! timeout 120s bash -c "cd phase6 && ../build/bin/test_DhtRoutingTable"; then
	echo "ERROR in test_DhtRoutingTable" >&2
	exit 1
fi
if ! timeout 120s bash -c "cd phase6 && ../build/bin/test_DhtWire"; then
	echo "ERROR in test_DhtWire" >&2
	exit 1
fi
if ! timeout 120s bash -c "cd phase6 && ../build/bin/test_BencodeEncoder"; then
	echo "ERROR in test_BencodeEncoder" >&2
	exit 1
fi
if ! timeout 120s bash -c "cd phase6 && ../build/bin/test_PieceState"; then
	echo "ERROR in test_PieceState" >&2
	exit 1
fi
if ! timeout 120s bash -c "cd phase6 && ../build/bin/test_MultiPeerSession"; then
	echo "ERROR in test_MultiPeerSession" >&2
	exit 1
fi
if ! timeout 120s bash -c "cd phase6 && ../build/bin/test_SeedServer"; then
	echo "ERROR in test_SeedServer" >&2
	exit 1
fi
if ! timeout 120s bash -c "cd phase6 && ../build/bin/test_Rc4"; then
	echo "ERROR in test_Rc4" >&2
	exit 1
fi
if ! timeout 120s bash -c "cd phase6 && ../build/bin/exp_multi_peer"; then
	echo "ERROR in exp_multi_peer" >&2
	exit 1
fi
if ! timeout 120s bash -c "cd phase6 && ../build/bin/exp_seed"; then
	echo "ERROR in exp_seed" >&2
	exit 1
fi
if ! timeout 120s bash -c "cd phase6 && ../build/bin/exp_dht"; then
	echo "ERROR in exp_dht" >&2
	exit 1
fi
if ! timeout 120s bash -c "cd phase6 && ../build/bin/exp_encrypted"; then
	echo "ERROR in exp_encrypted" >&2
	exit 1
fi

# Fuzzer smoke check: build fuzz_bencode_parser with Clang in a separate
# build dir and run it briefly. Skipped when Clang is absent.
if command -v clang++ >/dev/null 2>&1; then
    echo "=== Fuzzer smoke check (fuzz_bencode_parser, 10s) ==="
    cmake -S . -B build-fuzz -DCMAKE_CXX_COMPILER=clang++ -DTORRENTTOP_BUILD_FUZZERS=ON -DTORRENTTOP_ASAN=OFF
    cmake --build build-fuzz --target fuzz_bencode_parser -j
    FUZZ_CORPUS=$(mktemp -d)
    if ! timeout 60s ./build-fuzz/bin/fuzz_bencode_parser "$FUZZ_CORPUS" -max_total_time=10; then
        echo "ERROR in fuzz_bencode_parser smoke check" >&2
        rm -rf "$FUZZ_CORPUS"
        exit 1
    fi
    rm -rf "$FUZZ_CORPUS"
else
    echo "SKIP: fuzzer smoke check (clang++ not found)."
fi

echo "=== End of checks ==="