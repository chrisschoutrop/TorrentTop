#include "MultiPeerSession.hpp"

#include "../phase3/mock_peer.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <vector>

#define BOOST_TEST_MODULE test_MultiPeerSession
#include <boost/test/unit_test.hpp>

namespace fs = std::filesystem;

namespace
{
std::vector<std::byte> make_content(size_t size, uint8_t seed)
{
	std::vector<std::byte> content(size);

	for (size_t i = 0; i < size; ++i)
	{
		content[i] = static_cast<std::byte>((static_cast<unsigned int>(i) * 7u + seed) & 0xFFu);
	}

	return content;
}

TorrentInfo make_info(const std::vector<std::byte>& content, uint64_t piece_length)
{
	TorrentInfo info;
	info.piece_length = piece_length;
	info.is_multi_file = false;
	info.files = {TorrentFile{{"data.bin"}, static_cast<uint64_t>(content.size())}};
	info.total_size = static_cast<uint64_t>(content.size());
	info.name = "data.bin";

	for (size_t offset = 0; offset < content.size(); offset += static_cast<size_t>(piece_length))
	{
		const size_t length = std::min(static_cast<size_t>(piece_length), content.size() - offset);
		const std::array<std::byte, 20> hash = compute_info_hash(std::span<const std::byte>(content).subspan(offset, length));
		info.pieces.insert(info.pieces.end(), hash.begin(), hash.end());
	}

	return info;
}

std::vector<std::byte> read_file(const fs::path& path)
{
	std::ifstream stream(path, std::ios::in | std::ios::binary);
	BOOST_REQUIRE(stream.good());
	stream.seekg(0, std::ios::end);
	const std::streamoff size = stream.tellg();
	BOOST_REQUIRE(size >= 0);
	stream.seekg(0, std::ios::beg);
	std::vector<std::byte> data(static_cast<size_t>(size));
	stream.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(size));
	BOOST_REQUIRE(stream.good());
	return data;
}

struct TempDir
{
	fs::path path;

	explicit TempDir(const std::string& tag)
		: path(fs::temp_directory_path() / ("torrenttop_multipeer_" + tag))
	{
		fs::remove_all(path);
		fs::create_directories(path);
	}

	~TempDir()
	{
		std::error_code ec;
		fs::remove_all(path, ec);
	}

	TempDir(const TempDir&) = delete;
	TempDir& operator=(const TempDir&) = delete;
};
}

BOOST_AUTO_TEST_CASE(test_two_peers_disjoint_pieces)
{
	TempDir dir("two");
	const std::vector<std::byte> content = make_content(1200, 3);
	const TorrentInfo info = make_info(content, 512);

	// Peer A serves pieces 0 and 1; peer B serves pieces 1 and 2.
	MockPeerConfig cfg_a;
	cfg_a.piece_length = 512;
	cfg_a.pieces.push_back(std::vector<std::byte>(content.begin(), content.begin() + 512));
	cfg_a.pieces.push_back(std::vector<std::byte>(content.begin() + 512, content.begin() + 1024));
	cfg_a.piece_indices = {0, 1};
	mock_peer server_a(cfg_a);

	MockPeerConfig cfg_b;
	cfg_b.piece_length = 512;
	cfg_b.pieces.push_back(std::vector<std::byte>(content.begin() + 512, content.begin() + 1024));
	cfg_b.pieces.push_back(std::vector<std::byte>(content.begin() + 1024, content.end()));
	cfg_b.piece_indices = {1, 2};
	mock_peer server_b(cfg_b);

	PeerConfig peer_cfg;
	peer_cfg.allow_private_peers = true;
	// Short read timeout: the idle worker notices completion via the
	// timeout path, so the default 5 s would stall the test.
	peer_cfg.timeout = std::chrono::milliseconds(200);

	MultiPeerSession session(info, dir.path, peer_cfg, PiecePicker::Strategy::Sequential, 42);
	session.download_from_peers({Peer{"127.0.0.1", server_a.port()}, Peer{"127.0.0.1", server_b.port()}});

	BOOST_CHECK(session.is_complete());
	BOOST_CHECK_EQUAL(session.pieces_verified(), static_cast<size_t>(3));
	BOOST_CHECK(read_file(dir.path / "data.bin") == content);
}

BOOST_AUTO_TEST_CASE(test_single_peer_regression)
{
	TempDir dir("single");
	const std::vector<std::byte> content = make_content(1200, 5);
	const TorrentInfo info = make_info(content, 512);

	MockPeerConfig cfg;
	cfg.piece_length = 512;
	cfg.pieces.push_back(std::vector<std::byte>(content.begin(), content.begin() + 512));
	cfg.pieces.push_back(std::vector<std::byte>(content.begin() + 512, content.begin() + 1024));
	cfg.pieces.push_back(std::vector<std::byte>(content.begin() + 1024, content.end()));
	mock_peer server(cfg);

	PeerConfig peer_cfg;
	peer_cfg.allow_private_peers = true;

	MultiPeerSession session(info, dir.path, peer_cfg, PiecePicker::Strategy::Sequential, 42);
	session.download_from_peers({Peer{"127.0.0.1", server.port()}});

	BOOST_CHECK(session.is_complete());
	BOOST_CHECK(read_file(dir.path / "data.bin") == content);
}

BOOST_AUTO_TEST_CASE(test_pipelining_no_duplicate_requests)
{
	TempDir dir("pipe");
	// 40000 bytes at piece_length 16384 => 3 pieces, 3 blocks total.
	const std::vector<std::byte> content = make_content(40000, 7);
	const TorrentInfo info = make_info(content, 16384);

	MockPeerConfig cfg;
	cfg.piece_length = 16384;
	cfg.pieces.push_back(std::vector<std::byte>(content.begin(), content.begin() + 16384));
	cfg.pieces.push_back(std::vector<std::byte>(content.begin() + 16384, content.begin() + 32768));
	cfg.pieces.push_back(std::vector<std::byte>(content.begin() + 32768, content.end()));
	cfg.request_delay = std::chrono::milliseconds(10);
	mock_peer server(cfg);

	PeerConfig peer_cfg;
	peer_cfg.allow_private_peers = true;

	MultiPeerSession session(info, dir.path, peer_cfg, PiecePicker::Strategy::Sequential, 42, 3, 4);
	session.download_from_peers({Peer{"127.0.0.1", server.port()}});

	BOOST_CHECK(session.is_complete());
	BOOST_CHECK_EQUAL(server.request_count(), static_cast<size_t>(3));
	BOOST_CHECK(read_file(dir.path / "data.bin") == content);
}

BOOST_AUTO_TEST_CASE(test_rescan_refetches_corrupted_piece)
{
	TempDir dir("rescan");
	const std::vector<std::byte> content = make_content(1200, 9);
	const TorrentInfo info = make_info(content, 512);

	MockPeerConfig cfg;
	cfg.piece_length = 512;
	cfg.pieces.push_back(std::vector<std::byte>(content.begin(), content.begin() + 512));
	cfg.pieces.push_back(std::vector<std::byte>(content.begin() + 512, content.begin() + 1024));
	cfg.pieces.push_back(std::vector<std::byte>(content.begin() + 1024, content.end()));
	mock_peer server(cfg);

	PeerConfig peer_cfg;
	peer_cfg.allow_private_peers = true;
	peer_cfg.timeout = std::chrono::milliseconds(200);

	MultiPeerSession session(info, dir.path, peer_cfg, PiecePicker::Strategy::Sequential, 42);
	session.download_from_peers({Peer{"127.0.0.1", server.port()}});
	BOOST_CHECK(session.is_complete());
	BOOST_CHECK(server.request_count() > static_cast<size_t>(0));

	// Corrupt piece 0 on disk: zero its first 16 bytes so the resume
	// scan no longer hashes it as present.
	{
		std::fstream stream(dir.path / "data.bin", std::ios::in | std::ios::out | std::ios::binary);
		BOOST_REQUIRE(stream.good());
		const char zeros[16] = {};
		stream.write(zeros, sizeof(zeros));
		BOOST_REQUIRE(stream.good());
	}

	// Reuse the SAME session: rescan() must drop piece 0 from `have`
	// and the next download must re-fetch it.
	session.rescan();
	BOOST_CHECK(!session.is_complete());
	session.download_from_peers({Peer{"127.0.0.1", server.port()}});

	BOOST_CHECK(session.is_complete());
	BOOST_CHECK_EQUAL(session.pieces_verified(), static_cast<size_t>(3));
	// The corrupted piece was re-fetched: the file matches the
	// original content byte for byte again.
	BOOST_CHECK(read_file(dir.path / "data.bin") == content);
}

BOOST_AUTO_TEST_CASE(test_peer_dropping_mid_download_does_not_abort)
{
	TempDir dir("drop");
	const std::vector<std::byte> content = make_content(1200, 11);
	const TorrentInfo info = make_info(content, 512);

	// Peer A serves all three pieces but drops the connection after
	// its first request; peer B serves all three pieces reliably.
	MockPeerConfig cfg_a;
	cfg_a.piece_length = 512;
	cfg_a.pieces.push_back(std::vector<std::byte>(content.begin(), content.begin() + 512));
	cfg_a.pieces.push_back(std::vector<std::byte>(content.begin() + 512, content.begin() + 1024));
	cfg_a.pieces.push_back(std::vector<std::byte>(content.begin() + 1024, content.end()));
	cfg_a.drop_after_requests = 1;
	mock_peer server_a(cfg_a);

	MockPeerConfig cfg_b;
	cfg_b.piece_length = 512;
	cfg_b.pieces.push_back(std::vector<std::byte>(content.begin(), content.begin() + 512));
	cfg_b.pieces.push_back(std::vector<std::byte>(content.begin() + 512, content.begin() + 1024));
	cfg_b.pieces.push_back(std::vector<std::byte>(content.begin() + 1024, content.end()));
	mock_peer server_b(cfg_b);

	PeerConfig peer_cfg;
	peer_cfg.allow_private_peers = true;
	peer_cfg.timeout = std::chrono::milliseconds(200);

	MultiPeerSession session(info, dir.path, peer_cfg, PiecePicker::Strategy::Sequential, 42);
	session.download_from_peers({Peer{"127.0.0.1", server_a.port()}, Peer{"127.0.0.1", server_b.port()}});

	BOOST_CHECK(session.is_complete());
	BOOST_CHECK_EQUAL(session.pieces_verified(), static_cast<size_t>(3));
	BOOST_CHECK(read_file(dir.path / "data.bin") == content);
}

BOOST_AUTO_TEST_CASE(test_all_peers_dead_surfaces_error)
{
	TempDir dir("all_dead");
	// One 5-block piece: a peer that drops after one request can
	// never deliver it, because the partial piece is reset on
	// reconnect and block 0 is re-requested from scratch.
	const std::vector<std::byte> content = make_content(81920, 13);
	const TorrentInfo info = make_info(content, 81920);

	// Both peers drop after their first request on every connection:
	// every worker exhausts its retry budget, so the session must
	// surface an error instead of hanging or reporting success.
	MockPeerConfig cfg;
	cfg.piece_length = 81920;
	cfg.pieces.push_back(content);
	cfg.drop_after_requests = 1;
	mock_peer server_a(cfg);
	mock_peer server_b(cfg);

	PeerConfig peer_cfg;
	peer_cfg.allow_private_peers = true;
	peer_cfg.timeout = std::chrono::milliseconds(200);

	MultiPeerSession session(info, dir.path, peer_cfg, PiecePicker::Strategy::Sequential, 42);
	BOOST_CHECK_THROW(session.download_from_peers({Peer{"127.0.0.1", server_a.port()}, Peer{"127.0.0.1", server_b.port()}}), std::runtime_error);
	BOOST_CHECK(!session.is_complete());
}

BOOST_AUTO_TEST_CASE(test_rescan_after_complete_keeps_complete)
{
	TempDir dir("rescan_complete");
	const std::vector<std::byte> content = make_content(1200, 9);
	const TorrentInfo info = make_info(content, 512);

	MockPeerConfig cfg;
	cfg.piece_length = 512;
	cfg.pieces.push_back(std::vector<std::byte>(content.begin(), content.begin() + 512));
	cfg.pieces.push_back(std::vector<std::byte>(content.begin() + 512, content.begin() + 1024));
	cfg.pieces.push_back(std::vector<std::byte>(content.begin() + 1024, content.end()));
	mock_peer server(cfg);

	PeerConfig peer_cfg;
	peer_cfg.allow_private_peers = true;
	peer_cfg.timeout = std::chrono::milliseconds(200);

	MultiPeerSession session(info, dir.path, peer_cfg, PiecePicker::Strategy::Sequential, 42);
	session.download_from_peers({Peer{"127.0.0.1", server.port()}});
	BOOST_CHECK(session.is_complete());
	const size_t requests_after_download = server.request_count();

	// A rescan after completion trusts the pieces this session
	// verified and must not drop any of them (or re-fetch anything).
	session.rescan();
	BOOST_CHECK(session.is_complete());
	BOOST_CHECK_EQUAL(session.pieces_verified(), static_cast<size_t>(3));
	BOOST_CHECK_EQUAL(server.request_count(), requests_after_download);
}

BOOST_AUTO_TEST_CASE(test_empty_peer_list_rejected)
{
	TempDir dir("empty");
	const std::vector<std::byte> content = make_content(512, 1);
	const TorrentInfo info = make_info(content, 512);

	PeerConfig peer_cfg;
	peer_cfg.allow_private_peers = true;

	MultiPeerSession session(info, dir.path, peer_cfg);
	BOOST_CHECK_THROW(session.download_from_peers({}), std::invalid_argument);
}
