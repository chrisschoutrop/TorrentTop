#include "DownloadController.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <vector>

#include "../phase2/HttpTransport.hpp"
#include "../phase2/local_test_server.hpp"
#include "../phase3/mock_peer.hpp"

#define BOOST_TEST_MODULE test_DownloadController
#include <boost/test/unit_test.hpp>

namespace fs = std::filesystem;

class test_DownloadController
{
	public:
		// Unique temp subdir per test, removed via RAII.
		struct TempDir
		{
			fs::path path;

			explicit TempDir(const std::string& tag)
				: path(fs::temp_directory_path() / ("torrenttop_downloadcontroller_" + tag))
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

		static std::vector<std::byte> make_content(size_t size)
		{
			std::vector<std::byte> content(size);

			for (size_t i = 0; i < size; ++i)
			{
				content[i] = static_cast<std::byte>((i * static_cast<size_t>(7) + static_cast<size_t>(3)) % static_cast<size_t>(256));
			}

			return content;
		}

		static std::string bencode_int(int64_t value)
		{
			return "i" + std::to_string(value) + "e";
		}

		static std::string bencode_string(const std::string& value)
		{
			return std::to_string(value.size()) + ":" + value;
		}

		static std::string bencode_bytes(std::span<const std::byte> value)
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

		static std::vector<std::byte> string_to_bytes(const std::string& text)
		{
			std::vector<std::byte> bytes;
			bytes.resize(text.size());

			for (size_t i = 0; i < text.size(); ++i)
			{
				bytes[i] = static_cast<std::byte>(text[i]);
			}

			return bytes;
		}

		static std::vector<std::byte> piece_hashes(const std::vector<std::byte>& content, uint64_t piece_length)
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

		static std::vector<std::vector<std::byte>> split_pieces(const std::vector<std::byte>& content, uint64_t piece_length)
		{
			std::vector<std::vector<std::byte>> pieces;

			for (size_t offset = 0; offset < content.size(); offset += static_cast<size_t>(piece_length))
			{
				const size_t len = std::min(static_cast<size_t>(piece_length), content.size() - offset);
				pieces.emplace_back(content.begin() + static_cast<std::ptrdiff_t>(offset),
				                    content.begin() + static_cast<std::ptrdiff_t>(offset + len));
			}

			return pieces;
		}

		// Single-file torrent whose top-level "announce" points at the given
		// tracker URL (must be set before the server exists, so callers pass
		// the URL once the local_test_server is constructed).
		static TorrentInfo build_torrent(const std::vector<std::byte>& content, uint64_t piece_length, const std::string& name,
		                                 const std::string& announce_url)
		{
			std::string info = "d";
			info += bencode_string("length") + bencode_int(static_cast<int64_t>(content.size()));
			info += bencode_string("name") + bencode_string(name);
			info += bencode_string("piece length") + bencode_int(static_cast<int64_t>(piece_length));
			info += bencode_string("pieces") + bencode_bytes(piece_hashes(content, piece_length));
			info += "e";

			std::string torrent = "d";
			torrent += bencode_string("announce") + bencode_string(announce_url);
			torrent += bencode_string("info") + info;
			torrent += "e";

			return parse_torrent(string_to_bytes(torrent));
		}

		// Same torrent but with no top-level "announce" key at all.
		static TorrentInfo build_torrent_no_announce(const std::vector<std::byte>& content, uint64_t piece_length,
		        const std::string& name)
		{
			std::string info = "d";
			info += bencode_string("length") + bencode_int(static_cast<int64_t>(content.size()));
			info += bencode_string("name") + bencode_string(name);
			info += bencode_string("piece length") + bencode_int(static_cast<int64_t>(piece_length));
			info += bencode_string("pieces") + bencode_bytes(piece_hashes(content, piece_length));
			info += "e";

			std::string torrent = "d";
			torrent += bencode_string("info") + info;
			torrent += "e";

			return parse_torrent(string_to_bytes(torrent));
		}

		static std::vector<std::byte> read_file(const fs::path& path)
		{
			std::ifstream stream(path, std::ios::in | std::ios::binary);
			BOOST_REQUIRE(stream.good());
			stream.seekg(0, std::ios::end);
			const std::streamoff size = stream.tellg();
			stream.seekg(0, std::ios::beg);
			std::vector<std::byte> data(static_cast<size_t>(size));
			stream.read(reinterpret_cast<char*>(data.data()), size);
			BOOST_REQUIRE(stream.good());
			return data;
		}

		static DownloadConfig make_config()
		{
			DownloadConfig config;
			config.peer_config.allow_private_peers = true; // loopback mock only
			config.peer_config.timeout = std::chrono::milliseconds(2000);
			return config;
		}

		static TrackerClient make_tracker()
		{
			HttpTransport::Config http_config;
			http_config.connect_timeout = std::chrono::milliseconds(2000);
			http_config.read_timeout = std::chrono::milliseconds(2000);
			http_config.request_timeout = std::chrono::milliseconds(5000);
			return TrackerClient(HttpTransport(http_config));
		}

		// Bencoded tracker response: interval + one compact peer (127.0.0.1:port).
		static std::string tracker_response_for_peer(uint16_t port)
		{
			std::string body = "d8:intervali3600e5:peers6:";
			const char peers_bytes[] = {static_cast<char>(0x7f), static_cast<char>(0x00), static_cast<char>(0x00),
			                            static_cast<char>(0x01), static_cast<char>((port >> 8) & 0xff),
			                            static_cast<char>(port & 0xff)
			                           };
			body.append(peers_bytes, sizeof(peers_bytes));
			body += "e";
			return body;
		}

		static std::string http_response(const std::string& body)
		{
			return "HTTP/1.1 200 OK\r\n"
			       "Content-Type: text/plain\r\n"
			       "Content-Length: " + std::to_string(body.size()) + "\r\n"
			       "\r\n" + body;
		}

		static void test_success_path()
		{
			TempDir dir("success");
			const std::vector<std::byte> content = make_content(90000);

			// Construction order is fixed: mock peer first (its port is then
			// known), then the single-shot tracker server returning that
			// peer, then the synthetic torrent with the server's URL.
			MockPeerConfig mock_cfg;
			mock_cfg.pieces = split_pieces(content, 32768);
			mock_peer peer(mock_cfg);

			local_test_server server(http_response(tracker_response_for_peer(peer.port())));
			const TorrentInfo info = build_torrent(content, 32768, "download.bin",
			                                       "http://127.0.0.1:" + server.port() + "/announce");

			UiStateStore store;
			std::atomic<bool> stop_requested{false};
			DownloadController controller(info, dir.path, make_config(), make_tracker(), store, stop_requested);

			const UiState final_state = controller.run_once();

			BOOST_CHECK_EQUAL(final_state.state, "complete");
			BOOST_CHECK_EQUAL(final_state.pieces_verified, static_cast<size_t>(3));
			BOOST_CHECK_EQUAL(final_state.piece_count, static_cast<size_t>(3));
			BOOST_CHECK_EQUAL(final_state.bytes_verified, static_cast<uint64_t>(90000));
			BOOST_CHECK_EQUAL(final_state.total_size, static_cast<uint64_t>(90000));
			BOOST_CHECK_EQUAL(final_state.peer_count, static_cast<size_t>(1));
			BOOST_CHECK(final_state.last_error.empty());
			BOOST_CHECK_EQUAL(store.snapshot().state, "complete");

			const std::vector<std::byte> on_disk = read_file(dir.path / "download.bin");
			BOOST_CHECK(std::equal(on_disk.begin(), on_disk.end(), content.begin()));
		}

		static void test_empty_announce_urls()
		{
			TempDir dir("no_announce");
			const std::vector<std::byte> content = make_content(1000);
			const TorrentInfo info = build_torrent_no_announce(content, 512, "download.bin");
			BOOST_CHECK(info.announce_urls.empty());

			UiStateStore store;
			std::atomic<bool> stop_requested{false};
			DownloadController controller(info, dir.path, make_config(), make_tracker(), store, stop_requested);

			const UiState final_state = controller.run_once();

			BOOST_CHECK_EQUAL(final_state.state, "error");
			BOOST_CHECK(!final_state.last_error.empty());
			BOOST_CHECK_EQUAL(store.snapshot().state, "error");
		}

		static void test_pre_seeded_complete_output()
		{
			TempDir dir("preseeded");
			const std::vector<std::byte> content = make_content(90000);

			MockPeerConfig mock_cfg;
			mock_cfg.pieces = split_pieces(content, 32768);
			mock_peer peer(mock_cfg);

			local_test_server server(http_response(tracker_response_for_peer(peer.port())));
			const TorrentInfo info = build_torrent(content, 32768, "download.bin",
			                                       "http://127.0.0.1:" + server.port() + "/announce");

			// Seed the output directory with a complete download first.
			{
				UiStateStore seed_store;
				std::atomic<bool> seed_stop{false};
				DownloadController seeder(info, dir.path, make_config(), make_tracker(), seed_store, seed_stop);
				BOOST_CHECK_EQUAL(seeder.run_once().state, "complete");
			}

			// A fresh controller on the same output still announces first,
			// then download_from_peers() returns immediately with zero
			// requests; the final state is "complete".
			MockPeerConfig fresh_cfg;
			fresh_cfg.pieces = split_pieces(content, 32768);
			mock_peer fresh_peer(fresh_cfg);

			local_test_server fresh_server(http_response(tracker_response_for_peer(fresh_peer.port())));
			const TorrentInfo fresh_info = build_torrent(content, 32768, "download.bin",
			                               "http://127.0.0.1:" + fresh_server.port() + "/announce");

			UiStateStore store;
			std::atomic<bool> stop_requested{false};
			DownloadController controller(fresh_info, dir.path, make_config(), make_tracker(), store, stop_requested);

			const UiState final_state = controller.run_once();

			BOOST_CHECK_EQUAL(final_state.state, "complete");
			BOOST_CHECK_EQUAL(final_state.pieces_verified, static_cast<size_t>(3));
			BOOST_CHECK_EQUAL(fresh_peer.request_count(), static_cast<size_t>(0));
		}

		static void test_stop_before_run_once()
		{
			TempDir dir("stop");
			const std::vector<std::byte> content = make_content(90000);

			MockPeerConfig mock_cfg;
			mock_cfg.pieces = split_pieces(content, 32768);
			mock_peer peer(mock_cfg);

			local_test_server server(http_response(tracker_response_for_peer(peer.port())));
			const TorrentInfo info = build_torrent(content, 32768, "download.bin",
			                                       "http://127.0.0.1:" + server.port() + "/announce");

			UiStateStore store;
			std::atomic<bool> stop_requested{true};
			DownloadController controller(info, dir.path, make_config(), make_tracker(), store, stop_requested);

			const UiState final_state = controller.run_once();

			BOOST_CHECK_EQUAL(final_state.state, "stopped");
			BOOST_CHECK_EQUAL(peer.request_count(), static_cast<size_t>(0));
		}

		static void test_announce_failure_reason()
		{
			TempDir dir("failure_reason");
			const std::vector<std::byte> content = make_content(1000);

			// The tracker answers 200 with a "failure reason" body: this is
			// a tracker-level error, not an exception.
			local_test_server server(http_response("d14:failure reason16:invalid infohashe"));
			const TorrentInfo info = build_torrent(content, 512, "download.bin",
			                                       "http://127.0.0.1:" + server.port() + "/announce");

			UiStateStore store;
			std::atomic<bool> stop_requested{false};
			DownloadController controller(info, dir.path, make_config(), make_tracker(), store, stop_requested);

			const UiState final_state = controller.run_once();

			BOOST_CHECK_EQUAL(final_state.state, "error");
			BOOST_CHECK_EQUAL(final_state.last_error, "invalid infohash");
		}

		static void test_session_constructor_throw_returns_error()
		{
			TempDir dir("session_throw");
			const std::vector<std::byte> content = make_content(90000);

			MockPeerConfig mock_cfg;
			mock_cfg.pieces = split_pieces(content, 32768);
			mock_peer peer(mock_cfg);

			local_test_server server(http_response(tracker_response_for_peer(peer.port())));
			const TorrentInfo info = build_torrent(content, 32768, "download.bin",
			                                       "http://127.0.0.1:" + server.port() + "/announce");

			// max_corrupt_attempts = 0 makes the DownloadSession constructor
			// throw std::invalid_argument before touching the filesystem,
			// so ensure_session() fails with m_session still null. The
			// catch path must report "error", not dereference null.
			DownloadConfig config = make_config();
			config.max_corrupt_attempts = 0;

			UiStateStore store;
			std::atomic<bool> stop_requested{false};
			DownloadController controller(info, dir.path, config, make_tracker(), store, stop_requested);

			const UiState final_state = controller.run_once();

			BOOST_CHECK_EQUAL(final_state.state, "error");
			BOOST_CHECK(!final_state.last_error.empty());
			BOOST_CHECK_EQUAL(final_state.pieces_verified, static_cast<size_t>(0));
			BOOST_CHECK_EQUAL(final_state.bytes_verified, static_cast<uint64_t>(0));
			BOOST_CHECK_EQUAL(final_state.piece_count, static_cast<size_t>(3));
			BOOST_CHECK_EQUAL(final_state.total_size, static_cast<uint64_t>(90000));
			BOOST_CHECK_EQUAL(peer.request_count(), static_cast<size_t>(0));
		}

		static void test_zero_peers_returned()
		{
			TempDir dir("zero_peers");
			const std::vector<std::byte> content = make_content(1000);

			// Valid response with an interval but no "peers" key at all.
			local_test_server server(http_response("d8:intervali3600ee"));
			const TorrentInfo info = build_torrent(content, 512, "download.bin",
			                                       "http://127.0.0.1:" + server.port() + "/announce");

			UiStateStore store;
			std::atomic<bool> stop_requested{false};
			DownloadController controller(info, dir.path, make_config(), make_tracker(), store, stop_requested);

			const UiState final_state = controller.run_once();

			BOOST_CHECK_EQUAL(final_state.state, "error");
			BOOST_CHECK(!final_state.last_error.empty());
		}
};

BOOST_AUTO_TEST_CASE(test_success_path)
{
	test_DownloadController::test_success_path();
}

BOOST_AUTO_TEST_CASE(test_empty_announce_urls)
{
	test_DownloadController::test_empty_announce_urls();
}

BOOST_AUTO_TEST_CASE(test_pre_seeded_complete_output)
{
	test_DownloadController::test_pre_seeded_complete_output();
}

BOOST_AUTO_TEST_CASE(test_stop_before_run_once)
{
	test_DownloadController::test_stop_before_run_once();
}

BOOST_AUTO_TEST_CASE(test_announce_failure_reason)
{
	test_DownloadController::test_announce_failure_reason();
}

BOOST_AUTO_TEST_CASE(test_session_constructor_throw_returns_error)
{
	test_DownloadController::test_session_constructor_throw_returns_error();
}

BOOST_AUTO_TEST_CASE(test_zero_peers_returned)
{
	test_DownloadController::test_zero_peers_returned();
}
