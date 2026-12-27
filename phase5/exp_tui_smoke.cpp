#include "DownloadController.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "../phase2/HttpTransport.hpp"
#include "../phase2/local_test_server.hpp"
#include "../phase3/mock_peer.hpp"

namespace fs = std::filesystem;

namespace
{
constexpr uint64_t kTotalSize = 90000;
constexpr uint64_t kPieceLength = 32768; // 3 pieces, short last piece

std::vector<std::byte> make_content(size_t size)
{
	std::vector<std::byte> content(size);

	for (size_t i = 0; i < size; ++i)
	{
		content[i] = static_cast<std::byte>((i * static_cast<size_t>(7) + static_cast<size_t>(3)) % static_cast<size_t>(256));
	}

	return content;
}

std::string bencode_int(int64_t value)
{
	return "i" + std::to_string(value) + "e";
}

std::string bencode_string(const std::string& value)
{
	return std::to_string(value.size()) + ":" + value;
}

std::string bencode_bytes(std::span<const std::byte> value)
{
	const std::string prefix = std::to_string(value.size()) + ":";
	std::string out = prefix;
	out.resize(prefix.size() + value.size());

	std::transform(value.begin(), value.end(), out.begin() + static_cast<std::ptrdiff_t>(prefix.size()),
	               [](std::byte b)
	{
		return static_cast<char>(b);
	});

	return out;
}

std::vector<std::byte> piece_hashes(const std::vector<std::byte>& content, uint64_t piece_length)
{
	std::vector<std::byte> hashes;

	for (size_t offset = 0; offset < content.size(); offset += static_cast<size_t>(piece_length))
	{
		const size_t len = std::min(static_cast<size_t>(piece_length), content.size() - offset);
		const std::array<std::byte, 20> hash = compute_info_hash(std::span<const std::byte>(content).subspan(offset, len));
		hashes.insert(hashes.end(), hash.begin(), hash.end());
	}

	return hashes;
}

std::vector<std::vector<std::byte>> split_pieces(const std::vector<std::byte>& content)
{
	std::vector<std::vector<std::byte>> pieces;

	for (size_t offset = 0; offset < content.size(); offset += static_cast<size_t>(kPieceLength))
	{
		const size_t len = std::min(static_cast<size_t>(kPieceLength), content.size() - offset);
		pieces.emplace_back(content.begin() + static_cast<std::ptrdiff_t>(offset),
		                    content.begin() + static_cast<std::ptrdiff_t>(offset + len));
	}

	return pieces;
}

// Synthetic single-file torrent whose top-level "announce" points at the
// given tracker URL (must be set before the server exists, so callers pass
// the URL once the local_test_server is constructed).
TorrentInfo build_synthetic_torrent(const std::vector<std::byte>& content, const std::string& announce_url)
{
	std::string info = "d";
	info += bencode_string("length") + bencode_int(static_cast<int64_t>(content.size()));
	info += bencode_string("name") + bencode_string("download.bin");
	info += bencode_string("piece length") + bencode_int(static_cast<int64_t>(kPieceLength));
	info += bencode_string("pieces") + bencode_bytes(piece_hashes(content, kPieceLength));
	info += "e";

	std::string torrent = "d";
	torrent += bencode_string("announce") + bencode_string(announce_url);
	torrent += bencode_string("info") + info;
	torrent += "e";

	return parse_torrent(bencode_detail::string_to_bytes(torrent));
}

std::vector<std::byte> read_file(const fs::path& path)
{
	std::ifstream stream(path, std::ios::in | std::ios::binary);

	if (!stream.good())
	{
		throw std::runtime_error("#f3a1b2: cannot open output file for verification");
	}

	stream.seekg(0, std::ios::end);
	const std::streamoff size = stream.tellg();
	stream.seekg(0, std::ios::beg);
	std::vector<std::byte> data(static_cast<size_t>(size));
	stream.read(reinterpret_cast<char*>(data.data()), size);

	if (!stream.good())
	{
		throw std::runtime_error("#e4b2c3: cannot read output file for verification");
	}

	return data;
}

// Unique temp subdir, removed via RAII.
struct TempDir
{
	fs::path path;

	explicit TempDir(const std::string & tag)
		: path(fs::temp_directory_path() / tag)
	{
		fs::remove_all(path);
		fs::create_directories(path);
	}

	~TempDir()
	{
		std::error_code ec;
		fs::remove_all(path, ec);
	}
};

// Bencoded tracker response: interval + one compact peer (127.0.0.1:port).
std::string tracker_response_for_peer(uint16_t port)
{
	std::string body = "d8:intervali3600e5:peers6:";
	const char peers_bytes[] = {static_cast < char > (0x7f), static_cast < char>(0x00), static_cast < char > (0x00),
	                            static_cast < char > (0x01), static_cast < char>((port >> 8) & 0xff),
	                            static_cast < char > (port & 0xff)
	                           };
	body.append(peers_bytes, sizeof(peers_bytes));
	body += "e";
	return body;
}

std::string http_response(const std::string& body)
{
	return "HTTP/1.1 200 OK\r\n"
	       "Content-Type: text/plain\r\n"
	       "Content-Length: " + std::to_string(body.size()) + "\r\n"
	       "\r\n" + body;
}
}

int main()
{
	try
	{
		const std::vector < std::byte > content = make_content(static_cast < size_t > (kTotalSize));

		// Construction order is fixed: mock peer first (its port is then
		// known), then the single-shot tracker server returning that peer,
		// then the synthetic torrent with the server's announce URL.
		MockPeerConfig mock_cfg;
		mock_cfg.pieces = split_pieces(content);
		mock_peer peer(mock_cfg);

		local_test_server server(http_response(tracker_response_for_peer(peer.port())));
		const TorrentInfo info = build_synthetic_torrent(content, "http://127.0.0.1:" + server.port() + "/announce");

		DownloadConfig config;
		config.peer_config.allow_private_peers = true; // local test peer on loopback
		config.peer_config.timeout = std::chrono::milliseconds(2000);

		HttpTransport::Config http_config;
		http_config.connect_timeout = std::chrono::milliseconds(2000);
		http_config.read_timeout = std::chrono::milliseconds(2000);
		http_config.request_timeout = std::chrono::milliseconds(5000);

		TempDir dir("torrenttop_exp_tui_smoke");
		UiStateStore store;
		std::atomic < bool > stop_requested{false};

		DownloadController controller(info, dir.path, config, TrackerClient(HttpTransport(http_config)), store, stop_requested);
		const UiState final_state = controller.run_once();

		if (final_state.state != "complete")
		{
			throw std::runtime_error("#d5c3a4: expected final state \"complete\", got \"" + final_state.state + "\" (" + final_state.last_error + ")");
		}

		if (final_state.pieces_verified != final_state.piece_count || final_state.piece_count != info.piece_count())
		{
			throw std::runtime_error("#c6b2d5: pieces_verified " + std::to_string(final_state.pieces_verified) + " != piece_count " + std::to_string(final_state.piece_count));
		}

		if (final_state.bytes_verified != final_state.total_size || final_state.total_size != info.total_size)
		{
			throw std::runtime_error("#b7a1e6: bytes_verified " + std::to_string(final_state.bytes_verified) + " != total_size " + std::to_string(final_state.total_size));
		}

		const std::vector < std::byte > on_disk = read_file(dir.path / "download.bin");

		if (on_disk.size() != content.size() || !std::equal(on_disk.begin(), on_disk.end(), content.begin()))
		{
			throw std::runtime_error("#a8f2c7: output file bytes do not match source content");
		}

		std::cout << "exp_tui_smoke OK: " << final_state.pieces_verified << "/" << final_state.piece_count
		          << " pieces verified, " << format_bytes(final_state.bytes_verified) << " written\n";
		return 0;
	}
	catch (const std::exception& e)
	{
		std::cerr << "exp_tui_smoke failed: " << e.what() << '\n';
		return 1;
	}
}
