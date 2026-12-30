#include "SeedServer.hpp"

#include "../phase3/PeerConnection.hpp"
#include "../phase4/DownloadSession.hpp"
#include "../phase4/FileWriter.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#define BOOST_TEST_MODULE test_SeedServer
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
		: path(fs::temp_directory_path() / ("torrenttop_seed_" + tag))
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

// Writes every piece of content to disk through FileWriter, so the
// resume scan in SeedServer's constructor sees a complete torrent.
void seed_dir(const fs::path& dir, const TorrentInfo& info, const std::vector<std::byte>& content)
{
	FileWriter writer(info, dir);

	for (size_t offset = 0; offset < content.size(); offset += static_cast<size_t>(info.piece_length))
	{
		const size_t length = std::min(static_cast<size_t>(info.piece_length), content.size() - offset);
		writer.write_piece(offset / static_cast<size_t>(info.piece_length), std::span<const std::byte>(content).subspan(offset, length));
	}
}

SeedConfig make_seed_config()
{
	SeedConfig config;
	config.bind_address = "127.0.0.1";
	config.listen_port = 0;
	config.peer_config.timeout = std::chrono::milliseconds(2000);
	return config;
}

// Runs server.run() on a thread; the destructor stops and joins it.
struct ServerRunner
{
	SeedServer& server;
	std::thread thread;

	explicit ServerRunner(SeedServer& server_)
		: server(server_), thread([ & server_]()
	{
		server_.run();
	})
	{
	}

	~ServerRunner()
	{
		server.stop();

		if (thread.joinable())
		{
			thread.join();
		}
	}

	ServerRunner(const ServerRunner&) = delete;
	ServerRunner& operator=(const ServerRunner&) = delete;
};

// Polls until the server reports a bound port (run() sets it once
// listening) or the deadline passes.
void wait_for_port(const SeedServer& server)
{
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);

	while (server.port() == 0 && std::chrono::steady_clock::now() < deadline)
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}

	BOOST_REQUIRE(server.port() != 0);
}
}

BOOST_AUTO_TEST_CASE(test_download_from_seed_server)
{
	TempDir seed_dir_path("seed");
	TempDir download_dir("download");
	const std::vector<std::byte> content = make_content(1200, 3);
	const TorrentInfo info = make_info(content, 512);
	seed_dir(seed_dir_path.path, info, content);

	SeedServer server(info, seed_dir_path.path, make_seed_config());
	ServerRunner runner(server);
	wait_for_port(server);

	DownloadConfig config;
	config.peer_config.allow_private_peers = true;
	DownloadSession session(info, download_dir.path, config);
	session.download_from_peer("127.0.0.1", server.port());

	BOOST_CHECK(session.is_complete());
	BOOST_CHECK(read_file(download_dir.path / "data.bin") == content);
	BOOST_CHECK(server.uploaded_bytes() > 0);
}

BOOST_AUTO_TEST_CASE(test_encrypted_download_from_seed_server)
{
	TempDir seed_dir_path("seed");
	TempDir download_dir("download");
	const std::vector<std::byte> content = make_content(1200, 3);
	const TorrentInfo info = make_info(content, 512);
	seed_dir(seed_dir_path.path, info, content);

	SeedServer server(info, seed_dir_path.path, make_seed_config());
	ServerRunner runner(server);
	wait_for_port(server);

	DownloadConfig config;
	config.peer_config.allow_private_peers = true;
	config.peer_config.encryption = EncryptionMode::Required;
	DownloadSession session(info, download_dir.path, config);
	session.download_from_peer("127.0.0.1", server.port());

	BOOST_CHECK(session.is_complete());
	BOOST_CHECK(read_file(download_dir.path / "data.bin") == content);
	BOOST_CHECK(server.uploaded_bytes() > 0);
}

BOOST_AUTO_TEST_CASE(test_out_of_range_request_ignored)
{
	TempDir seed_dir_path("oor");
	const std::vector<std::byte> content = make_content(1200, 4);
	const TorrentInfo info = make_info(content, 512);
	seed_dir(seed_dir_path.path, info, content);

	SeedConfig config = make_seed_config();
	// Server timeout must outlast the client's 500 ms probe window,
	// otherwise the server closes the socket before the client can
	// send the follow-up valid request.
	config.peer_config.timeout = std::chrono::milliseconds(2000);
	SeedServer server(info, seed_dir_path.path, config);
	ServerRunner runner(server);
	wait_for_port(server);

	PeerConfig peer_cfg;
	peer_cfg.allow_private_peers = true;
	peer_cfg.timeout = std::chrono::milliseconds(500);
	PeerConnection conn(peer_cfg);
	conn.connect("127.0.0.1", server.port());
	conn.handshake(info.info_hash);

	// Drain the server's bitfield.
	const std::optional<WireMessage> bitfield = conn.receive_message();
	BOOST_REQUIRE(bitfield.has_value());
	BOOST_CHECK(bitfield->id == MsgId::Bitfield);

	conn.send_interested(true);

	// Drain the unchoke.
	const std::optional<WireMessage> unchoke = conn.receive_message();
	BOOST_REQUIRE(unchoke.has_value());
	BOOST_CHECK(unchoke->id == MsgId::Unchoke);

	// Out-of-range index: no Piece, and the connection stays usable.
	// (Probing with a read timeout would close the client socket, so
	// instead send a valid request right after and assert the first
	// Piece received is for the valid request, not the bad one.)
	conn.send_request(99, 0, 512);
	conn.send_request(0, 0, 512);
	const std::optional<WireMessage> piece = conn.receive_message();
	BOOST_REQUIRE(piece.has_value());
	BOOST_CHECK(piece->id == MsgId::Piece);
	PieceArgs args;
	BOOST_REQUIRE(parse_piece_payload(piece->payload, args));
	BOOST_CHECK_EQUAL(args.index, static_cast<uint32_t>(0));
	BOOST_CHECK_EQUAL(args.begin, static_cast<uint32_t>(0));
	BOOST_CHECK_EQUAL(args.block.size(), static_cast<size_t>(512));
	BOOST_CHECK(std::equal(args.block.begin(), args.block.end(), content.begin()));
}

BOOST_AUTO_TEST_CASE(test_incomplete_output_dir_rejected)
{
	TempDir dir("incomplete");
	const std::vector<std::byte> content = make_content(1200, 5);
	const TorrentInfo info = make_info(content, 512);

	BOOST_CHECK_THROW(SeedServer(info, dir.path, make_seed_config()), std::runtime_error);
}

BOOST_AUTO_TEST_CASE(test_stop_returns_promptly)
{
	TempDir seed_dir_path("stop");
	const std::vector<std::byte> content = make_content(512, 6);
	const TorrentInfo info = make_info(content, 512);
	seed_dir(seed_dir_path.path, info, content);

	SeedServer server(info, seed_dir_path.path, make_seed_config());
	std::thread thread([&server]()
	{
		server.run();
	});
	wait_for_port(server);

	const auto start = std::chrono::steady_clock::now();
	server.stop();
	thread.join();
	const auto elapsed = std::chrono::steady_clock::now() - start;
	BOOST_CHECK(elapsed < std::chrono::seconds(2));
}

BOOST_AUTO_TEST_CASE(test_keepalive_after_idle)
{
	TempDir seed_dir_path("keepalive");
	const std::vector<std::byte> content = make_content(512, 7);
	const TorrentInfo info = make_info(content, 512);
	seed_dir(seed_dir_path.path, info, content);

	SeedConfig config = make_seed_config();
	config.keepalive_interval = std::chrono::milliseconds(100);
	SeedServer server(info, seed_dir_path.path, config);
	ServerRunner runner(server);
	wait_for_port(server);

	PeerConfig peer_cfg;
	peer_cfg.allow_private_peers = true;
	peer_cfg.timeout = std::chrono::milliseconds(2000);
	PeerConnection conn(peer_cfg);
	conn.connect("127.0.0.1", server.port());
	conn.handshake(info.info_hash);

	// Drain the server's bitfield.
	const std::optional<WireMessage> bitfield = conn.receive_message();
	BOOST_REQUIRE(bitfield.has_value());
	BOOST_CHECK(bitfield->id == MsgId::Bitfield);

	conn.send_interested(true);

	// Drain the unchoke.
	const std::optional<WireMessage> unchoke = conn.receive_message();
	BOOST_REQUIRE(unchoke.has_value());
	BOOST_CHECK(unchoke->id == MsgId::Unchoke);

	// Idle: the server sends a keep-alive (nullopt) and the connection
	// stays usable for a valid request.
	BOOST_CHECK(!conn.receive_message().has_value());
	conn.send_request(0, 0, 512);
	const std::optional<WireMessage> piece = conn.receive_message();
	BOOST_REQUIRE(piece.has_value());
	BOOST_CHECK(piece->id == MsgId::Piece);
}
