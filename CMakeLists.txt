# TorrentTop — single top-level build.
# Replaces phase1/compile_run.sh and phase2/compile_run.sh (see cmake_transition.md).
cmake_minimum_required(VERSION 3.28)

project(TorrentTop CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# All binaries land in build/bin (names identical to the old .out files).
# Run them from their phase dir: exp_read_torrent reads a relative .torrent path.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

option(TORRENTTOP_ASAN "Build with -O0 -g3 -fsanitize=address,undefined (reproduces old compile_run.sh flags)" ON)
option(TORRENTTOP_BUILD_FUZZERS "Build fuzz_bencode_parser (requires Clang; separate build dir recommended)" OFF)

# Boost is used header-only through the imported target Boost::headers (official
# Boost CMake package, config mode). Opt in explicitly where CMP0167 exists so the
# FindBoost removal does not produce a dev warning.
if(POLICY CMP0167)
    cmake_policy(SET CMP0167 NEW)
endif()
find_package(Boost REQUIRED COMPONENTS unit_test_framework)

# FTXUI 5.0 (libftxui-dev): imported targets ftxui::screen, ftxui::dom,
# ftxui::component. The config sets no INTERFACE_INCLUDE_DIRECTORIES —
# headers live in the default /usr/include, so no SYSTEM marking is
# needed or possible (plan_phase5.md, Step 5).
# Verified 2026-12-28: `dpkg -l libftxui-dev` reports 5.0.0-2build1
# (amd64); `ls /usr/lib/*/cmake/ftxui/` lists ftxui-config.cmake,
# ftxui-config-version.cmake, ftxui-targets.cmake and
# ftxui-targets-release.cmake.
find_package(ftxui REQUIRED)

# Fallback for CMake versions whose find module lacks the Boost::headers target:
# expose the system include dir instead (cmake_transition.md, decision 3).
if(TARGET Boost::headers)
    set(TORRENTTOP_BOOST_TARGET Boost::headers)
else()
    add_library(TorrentTop_BoostHeaders INTERFACE)
    target_include_directories(TorrentTop_BoostHeaders SYSTEM INTERFACE ${Boost_INCLUDE_DIRS})
    set(TORRENTTOP_BOOST_TARGET TorrentTop_BoostHeaders)
endif()

if(NOT CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    message(FATAL_ERROR "TorrentTop requires GCC or Clang (got ${CMAKE_CXX_COMPILER_ID})")
endif()

# Exact warning set from the old compile_run.sh scripts.
set(TORRENTTOP_WARNING_FLAGS -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror)

if(TORRENTTOP_ASAN)
    # Reproduce the old scripts byte-for-byte: no build-type flags, exact set below.
    set(CMAKE_BUILD_TYPE "" CACHE STRING "Build type (ignored when TORRENTTOP_ASAN=ON)" FORCE)
    set(TORRENTTOP_SANITIZER_FLAGS -O0 -g3 -fsanitize=address,undefined -fno-omit-frame-pointer)
else()
    if(NOT CMAKE_BUILD_TYPE OR CMAKE_BUILD_TYPE STREQUAL "")
        set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
    endif()
endif()

# The 21 regular executables — target names must stay identical to the old binaries.
add_executable(test_BencodeParser phase1/test_BencodeParser.cpp)
add_executable(exp_sha_hash phase1/exp_sha_hash.cpp)
add_executable(exp_read_torrent phase1/exp_read_torrent.cpp)
add_executable(test_HttpTransport phase2/test_HttpTransport.cpp)
add_executable(test_TrackerClient phase2/test_TrackerClient.cpp)
add_executable(exp_boost_asio phase2/exp_boost_asio.cpp)
add_executable(exp_announce phase2/exp_announce.cpp)
add_executable(test_TorrentInfo phase3/test_TorrentInfo.cpp)
add_executable(test_PeerProtocol phase3/test_PeerProtocol.cpp)
add_executable(test_PeerConnection phase3/test_PeerConnection.cpp)
add_executable(test_PieceAssembler phase3/test_PieceAssembler.cpp)
add_executable(exp_peer phase3/exp_peer.cpp)
add_executable(test_FileWriter phase4/test_FileWriter.cpp)
add_executable(test_PiecePicker phase4/test_PiecePicker.cpp)
add_executable(test_DownloadSession phase4/test_DownloadSession.cpp)
add_executable(exp_download phase4/exp_download.cpp)
add_executable(test_UiState phase5/test_UiState.cpp)
add_executable(test_DownloadController phase5/test_DownloadController.cpp)
add_executable(test_TuiApp phase5/test_TuiApp.cpp)
add_executable(test_CliOptions phase5/test_CliOptions.cpp)
add_executable(exp_tui_smoke phase5/exp_tui_smoke.cpp)
add_executable(torrenttop phase5/torrenttop.cpp)
add_executable(test_DhtClient phase6/test_DhtClient.cpp)
add_executable(test_DhtRoutingTable phase6/test_DhtRoutingTable.cpp)
add_executable(test_DhtWire phase6/test_DhtWire.cpp)
add_executable(test_BencodeEncoder phase6/test_BencodeEncoder.cpp)
add_executable(test_PieceState phase6/test_PieceState.cpp)
add_executable(test_MultiPeerSession phase6/test_MultiPeerSession.cpp)
add_executable(test_SeedServer phase6/test_SeedServer.cpp)
add_executable(test_Rc4 phase6/test_Rc4.cpp)
add_executable(exp_multi_peer phase6/exp_multi_peer.cpp)
add_executable(exp_seed phase6/exp_seed.cpp)
add_executable(exp_dht phase6/exp_dht.cpp)
add_executable(exp_encrypted phase6/exp_encrypted.cpp)

set(TORRENTTOP_TARGETS
    test_BencodeParser
    exp_sha_hash
    exp_read_torrent
    test_HttpTransport
    test_TrackerClient
    exp_boost_asio
    exp_announce
    test_TorrentInfo
    test_PeerProtocol
    test_PeerConnection
    test_PieceAssembler
    exp_peer
    test_FileWriter
    test_PiecePicker
    test_DownloadSession
    exp_download
    test_UiState
    test_DownloadController
    test_TuiApp
    test_CliOptions
    exp_tui_smoke
    torrenttop
    test_DhtClient
    test_DhtRoutingTable
    test_DhtWire
    test_BencodeEncoder
    test_PieceState
    test_MultiPeerSession
    test_SeedServer
    test_Rc4
    exp_multi_peer
    exp_seed
    exp_dht
    exp_encrypted
)

foreach(t IN LISTS TORRENTTOP_TARGETS)
    target_compile_options(${t} PRIVATE ${TORRENTTOP_WARNING_FLAGS})
    if(TORRENTTOP_ASAN)
        # Sanitizers must be passed at link time as well: the old scripts handed the
        # same flag string to g++ for compile+link in a single step.
        target_compile_options(${t} PRIVATE ${TORRENTTOP_SANITIZER_FLAGS})
        target_link_options(${t} PRIVATE ${TORRENTTOP_SANITIZER_FLAGS})
    endif()
    target_link_libraries(${t} PRIVATE ${TORRENTTOP_BOOST_TARGET})
endforeach()

# Boost.Test (linked framework) for the 14 unit-test executables only. The fuzzer
# target must NOT link it: its build is guarded by -DFUZZER=1 and provides no main().
target_link_libraries(test_BencodeParser PRIVATE Boost::unit_test_framework)
target_link_libraries(test_HttpTransport PRIVATE Boost::unit_test_framework)
target_link_libraries(test_TrackerClient PRIVATE Boost::unit_test_framework)
target_link_libraries(test_TorrentInfo PRIVATE Boost::unit_test_framework)
target_link_libraries(test_PeerProtocol PRIVATE Boost::unit_test_framework)
target_link_libraries(test_PeerConnection PRIVATE Boost::unit_test_framework)
target_link_libraries(test_PieceAssembler PRIVATE Boost::unit_test_framework)
target_link_libraries(test_FileWriter PRIVATE Boost::unit_test_framework)
target_link_libraries(test_PiecePicker PRIVATE Boost::unit_test_framework)
target_link_libraries(test_DownloadSession PRIVATE Boost::unit_test_framework)
target_link_libraries(test_UiState PRIVATE Boost::unit_test_framework)
target_link_libraries(test_DownloadController PRIVATE Boost::unit_test_framework)
target_link_libraries(test_TuiApp PRIVATE Boost::unit_test_framework)
target_link_libraries(test_CliOptions PRIVATE Boost::unit_test_framework)
target_link_libraries(test_DhtClient PRIVATE Boost::unit_test_framework)
target_link_libraries(test_DhtRoutingTable PRIVATE Boost::unit_test_framework)
target_link_libraries(test_DhtWire PRIVATE Boost::unit_test_framework)
target_link_libraries(test_BencodeEncoder PRIVATE Boost::unit_test_framework)
target_link_libraries(test_PieceState PRIVATE Boost::unit_test_framework)
target_link_libraries(test_MultiPeerSession PRIVATE Boost::unit_test_framework)
target_link_libraries(test_SeedServer PRIVATE Boost::unit_test_framework)
target_link_libraries(test_Rc4 PRIVATE Boost::unit_test_framework)

# FTXUI for the terminal shell only (plan_phase5.md, Step 5); test_TuiApp
# includes TuiApp.hpp and needs the same libraries.
target_link_libraries(torrenttop PRIVATE ftxui::screen ftxui::dom ftxui::component)
target_link_libraries(test_TuiApp PRIVATE ftxui::screen ftxui::dom ftxui::component)

# ctest: only the test_* executables. exp_announce hits live network and stays out.
enable_testing()
add_test(NAME test_BencodeParser COMMAND test_BencodeParser)
set_tests_properties(test_BencodeParser PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase1)
add_test(NAME test_HttpTransport COMMAND test_HttpTransport)
set_tests_properties(test_HttpTransport PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase2)
add_test(NAME test_TrackerClient COMMAND test_TrackerClient)
set_tests_properties(test_TrackerClient PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase2)
add_test(NAME test_TorrentInfo COMMAND test_TorrentInfo)
set_tests_properties(test_TorrentInfo PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase3)
add_test(NAME test_PeerProtocol COMMAND test_PeerProtocol)
set_tests_properties(test_PeerProtocol PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase3)
add_test(NAME test_PeerConnection COMMAND test_PeerConnection)
set_tests_properties(test_PeerConnection PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase3)
add_test(NAME test_PieceAssembler COMMAND test_PieceAssembler)
set_tests_properties(test_PieceAssembler PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase3)
add_test(NAME test_FileWriter COMMAND test_FileWriter)
set_tests_properties(test_FileWriter PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase4)
add_test(NAME test_PiecePicker COMMAND test_PiecePicker)
set_tests_properties(test_PiecePicker PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase4)
add_test(NAME test_DownloadSession COMMAND test_DownloadSession)
set_tests_properties(test_DownloadSession PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase4)
add_test(NAME test_UiState COMMAND test_UiState)
set_tests_properties(test_UiState PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase5)
add_test(NAME test_DownloadController COMMAND test_DownloadController)
set_tests_properties(test_DownloadController PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase5)
add_test(NAME test_TuiApp COMMAND test_TuiApp)
set_tests_properties(test_TuiApp PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase5)
add_test(NAME test_CliOptions COMMAND test_CliOptions)
set_tests_properties(test_CliOptions PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase5)
add_test(NAME test_DhtClient COMMAND test_DhtClient)
set_tests_properties(test_DhtClient PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase6)
add_test(NAME test_DhtRoutingTable COMMAND test_DhtRoutingTable)
set_tests_properties(test_DhtRoutingTable PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase6)
add_test(NAME test_DhtWire COMMAND test_DhtWire)
set_tests_properties(test_DhtWire PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase6)
add_test(NAME test_BencodeEncoder COMMAND test_BencodeEncoder)
set_tests_properties(test_BencodeEncoder PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase6)
add_test(NAME test_PieceState COMMAND test_PieceState)
set_tests_properties(test_PieceState PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase6)
add_test(NAME test_MultiPeerSession COMMAND test_MultiPeerSession)
set_tests_properties(test_MultiPeerSession PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase6)
add_test(NAME test_SeedServer COMMAND test_SeedServer)
set_tests_properties(test_SeedServer PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase6)
add_test(NAME test_Rc4 COMMAND test_Rc4)
set_tests_properties(test_Rc4 PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/phase6)

# libFuzzer target: separate sanitizer set, must NOT inherit the ASan/UBSan flags above.
if(TORRENTTOP_BUILD_FUZZERS)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang|AppleClang")
        message(FATAL_ERROR "TORRENTTOP_BUILD_FUZZERS requires Clang or AppleClang (got ${CMAKE_CXX_COMPILER_ID})")
    endif()
    add_executable(fuzz_bencode_parser phase1/test_BencodeParser.cpp)
    target_compile_options(fuzz_bencode_parser PRIVATE
        -DFUZZER=1
        -Wall -Wextra -Wpedantic
        -O3 -g
        -fsanitize=fuzzer,address,signed-integer-overflow
    )
    # libFuzzer must be linked with the same sanitizer set.
    target_link_options(fuzz_bencode_parser PRIVATE -fsanitize=fuzzer,address,signed-integer-overflow)
    target_link_libraries(fuzz_bencode_parser PRIVATE ${TORRENTTOP_BOOST_TARGET})
endif()
