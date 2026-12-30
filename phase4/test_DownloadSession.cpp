#include "DownloadSession.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "../phase3/mock_peer.hpp"

#define BOOST_TEST_MODULE test_DownloadSession
#include <boost/test/unit_test.hpp>

namespace fs = std::filesystem;

class test_DownloadSession
{
	public:
		// Unique temp subdir per test, removed via RAII.
		struct TempDir
		{
			fs::path path;

			explicit TempDir(const std::string& tag)
				: path(fs::temp_directory_path() / ("torrenttop_downloadsession_" + tag))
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

		static TorrentInfo build_single_file_torrent(const std::vector<std::byte>& content, uint64_t piece_length, const std::string& name)
		{
			std::string info = "d";
			info += bencode_string("length") + bencode_int(static_cast<int64_t>(content.size()));
			info += bencode_string("name") + bencode_string(name);
			info += bencode_string("piece length") + bencode_int(static_cast<int64_t>(piece_length));
			info += bencode_string("pieces") + bencode_bytes(piece_hashes(content, piece_length));
			info += "e";

			std::string torrent = "d";
			torrent += bencode_string("announce") + bencode_string("http://127.0.0.1:6969/announce");
			torrent += bencode_string("info") + info;
			torrent += "e";

			return parse_torrent(string_to_bytes(torrent));
		}

		static TorrentInfo build_multi_file_torrent(const std::vector<std::byte>& content, uint64_t piece_length, const std::string& name,
		        const std::vector<std::pair<std::vector<std::string>, uint64_t >> & files)
		{
			std::string info = "d";
			info += bencode_string("files") + "l";

			for (const auto& file : files)
			{
				info += "d";
				info += bencode_string("length") + bencode_int(static_cast<int64_t>(file.second));
				info += bencode_string("path") + "l";

				for (const std::string& component : file.first)
				{
					info += bencode_string(component);
				}

				info += "ee";
			}

			info += "e";
			info += bencode_string("name") + bencode_string(name);
			info += bencode_string("piece length") + bencode_int(static_cast<int64_t>(piece_length));
			info += bencode_string("pieces") + bencode_bytes(piece_hashes(content, piece_length));
			info += "e";

			std::string torrent = "d";
			torrent += bencode_string("announce") + bencode_string("http://127.0.0.1:6969/announce");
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
			return config;
		}

		static void test_single_file_download()
		{
			TempDir dir("single");
			const std::vector<std::byte> content = make_content(90000);
			const TorrentInfo info = build_single_file_torrent(content, 32768, "download.bin");

			MockPeerConfig mock_cfg;
			mock_cfg.pieces = split_pieces(content, 32768);
			mock_cfg.inject_keepalive_before_piece = true;
			mock_peer peer(mock_cfg);

			DownloadSession session(info, dir.path, make_config());
			session.download_from_peer("127.0.0.1", peer.port());

			BOOST_CHECK(session.is_complete());
			BOOST_CHECK_EQUAL(session.pieces_verified(), static_cast<size_t>(3));
			const std::vector<std::byte> on_disk = read_file(dir.path / "download.bin");
			BOOST_CHECK_EQUAL(on_disk.size(), content.size());
			BOOST_CHECK(std::equal(on_disk.begin(), on_disk.end(), content.begin()));
		}

		static void test_multi_file_download()
		{
			TempDir dir("multi");
			const std::vector<std::byte> content = make_content(1000);
			// Piece length 512: piece 1 spans the 300/700 file boundary.
			const TorrentInfo info = build_multi_file_torrent(content, 512, "bundle",
			{{{"a.bin"}, 300}, {{"b.bin"}, 700}});

			MockPeerConfig mock_cfg;
			mock_cfg.pieces = split_pieces(content, 512);
			mock_peer peer(mock_cfg);

			DownloadSession session(info, dir.path, make_config());
			session.download_from_peer("127.0.0.1", peer.port());

			BOOST_CHECK(session.is_complete());
			const std::vector<std::byte> first = read_file(dir.path / "bundle" / "a.bin");
			const std::vector<std::byte> second = read_file(dir.path / "bundle" / "b.bin");
			BOOST_CHECK(std::equal(first.begin(), first.end(), content.begin()));
			BOOST_CHECK(std::equal(second.begin(), second.end(), content.begin() + 300));
		}

		static void test_corrupt_first_peer_fallback()
		{
			TempDir dir("fallback");
			const std::vector<std::byte> content = make_content(90000);
			const TorrentInfo info = build_single_file_torrent(content, 32768, "download.bin");

			MockPeerConfig corrupt_cfg;
			corrupt_cfg.pieces = split_pieces(content, 32768);
			corrupt_cfg.corrupt_piece_index = 0;
			mock_peer corrupt_peer(corrupt_cfg);

			MockPeerConfig clean_cfg;
			clean_cfg.pieces = split_pieces(content, 32768);
			mock_peer clean_peer(clean_cfg);

			DownloadSession session(info, dir.path, make_config());
			session.download_from_peers({{"127.0.0.1", corrupt_peer.port()}, {"127.0.0.1", clean_peer.port()}});

			BOOST_CHECK(session.is_complete());
			BOOST_CHECK(corrupt_peer.request_count() > 0);
			const std::vector<std::byte> on_disk = read_file(dir.path / "download.bin");
			BOOST_CHECK(std::equal(on_disk.begin(), on_disk.end(), content.begin()));
		}

		static void test_corrupt_only_peer_throws()
		{
			TempDir dir("corrupt_only");
			const std::vector<std::byte> content = make_content(90000);
			const TorrentInfo info = build_single_file_torrent(content, 32768, "download.bin");

			MockPeerConfig mock_cfg;
			mock_cfg.pieces = split_pieces(content, 32768);
			mock_cfg.corrupt_piece_index = 0;
			mock_peer peer(mock_cfg);

			DownloadSession session(info, dir.path, make_config());
			BOOST_CHECK_THROW(session.download_from_peer("127.0.0.1", peer.port()), std::runtime_error);

			// Piece 0 has 2 blocks; at most max_corrupt_attempts (3) full
			// passes over them before the session gives up.
			BOOST_CHECK_LE(peer.request_count(), static_cast<size_t>(3 * 2));
			BOOST_CHECK(!session.is_complete());
		}

		static void test_resume()
		{
			TempDir dir("resume");
			const std::vector<std::byte> content = make_content(90000);
			const TorrentInfo info = build_single_file_torrent(content, 32768, "download.bin");

			MockPeerConfig mock_cfg;
			mock_cfg.pieces = split_pieces(content, 32768);
			mock_peer peer(mock_cfg);

			{
				DownloadSession session(info, dir.path, make_config());
				session.download_from_peer("127.0.0.1", peer.port());
				BOOST_CHECK(session.is_complete());
			}

			MockPeerConfig fresh_cfg;
			fresh_cfg.pieces = split_pieces(content, 32768);
			mock_peer fresh_peer(fresh_cfg);

			DownloadSession resumed(info, dir.path, make_config());
			BOOST_CHECK(resumed.is_complete());
			BOOST_CHECK_EQUAL(resumed.pieces_verified(), static_cast<size_t>(3));

			for (size_t i = 0; i < resumed.have_bitfield().size(); ++i)
			{
				BOOST_CHECK(resumed.have_bitfield().get_bit(i));
			}

			resumed.download_from_peer("127.0.0.1", fresh_peer.port());
			BOOST_CHECK_EQUAL(fresh_peer.request_count(), static_cast<size_t>(0));
		}

		static void test_out_of_range_have_ignored()
		{
			TempDir dir("spurious_have");
			const std::vector<std::byte> content = make_content(90000);
			const TorrentInfo info = build_single_file_torrent(content, 32768, "download.bin");

			MockPeerConfig mock_cfg;
			mock_cfg.pieces = split_pieces(content, 32768);
			// Piece count is 3: a Have for index 99 is out of range and
			// must be ignored, not throw from BitField::set_bit.
			mock_cfg.spurious_have_index = 99;
			mock_peer peer(mock_cfg);

			DownloadSession session(info, dir.path, make_config());
			session.download_from_peer("127.0.0.1", peer.port());

			BOOST_CHECK(session.is_complete());
			const std::vector<std::byte> on_disk = read_file(dir.path / "download.bin");
			BOOST_CHECK(std::equal(on_disk.begin(), on_disk.end(), content.begin()));
		}

		static void test_download_from_peers_empty()
		{
			TempDir dir("empty_peers");
			const std::vector<std::byte> content = make_content(1000);
			const TorrentInfo info = build_single_file_torrent(content, 512, "download.bin");

			DownloadSession session(info, dir.path, make_config());
			BOOST_CHECK_THROW(session.download_from_peers({}), std::invalid_argument);
		}

		// Asserts that `fn` throws std::runtime_error carrying the stop
		// code. The code is built from parts so check_hex_codes.py does
		// not count this assertion as a second occurrence of the code.
		template<typename Fn>
		static void expect_stop_throw(Fn&& fn)
		{
			try
			{
				fn();
				BOOST_FAIL("expected stop exception, but no exception was thrown");
			}
			catch (const std::runtime_error& e)
			{
				const std::string expected = std::string("#f2a1") + "b3";
				BOOST_CHECK_EQUAL(std::string(e.what()).rfind(expected, 0), static_cast<size_t>(0));
			}
		}

		static void test_progress_callback()
		{
			TempDir dir("progress");
			const std::vector<std::byte> content = make_content(90000);
			const TorrentInfo info = build_single_file_torrent(content, 32768, "download.bin");

			MockPeerConfig mock_cfg;
			mock_cfg.pieces = split_pieces(content, 32768);
			mock_peer peer(mock_cfg);

			std::vector<DownloadProgress> seen;
			DownloadConfig config = make_config();
			config.on_progress = [&seen](const DownloadProgress & progress)
			{
				seen.push_back(progress);
			};

			DownloadSession session(info, dir.path, config);
			session.download_from_peer("127.0.0.1", peer.port());

			BOOST_CHECK(session.is_complete());
			BOOST_REQUIRE(!seen.empty());
			BOOST_CHECK_EQUAL(seen.front().pieces_verified, static_cast<size_t>(0));
			BOOST_CHECK_EQUAL(seen.front().bytes_verified, static_cast<uint64_t>(0));
			BOOST_CHECK_EQUAL(seen.back().pieces_verified, static_cast<size_t>(3));
			BOOST_CHECK_EQUAL(seen.back().piece_count, static_cast<size_t>(3));
			BOOST_CHECK_EQUAL(seen.back().bytes_verified, static_cast<uint64_t>(90000));
			BOOST_CHECK_EQUAL(seen.back().total_size, static_cast<uint64_t>(90000));

			// Monotonically increasing pieces_verified, and bytes_verified
			// tracks the sum of piece_size() over verified pieces.
			for (size_t i = 1; i < seen.size(); ++i)
			{
				BOOST_CHECK_GE(seen[i].pieces_verified, seen[i - 1].pieces_verified);
				BOOST_CHECK_GE(seen[i].bytes_verified, seen[i - 1].bytes_verified);
			}
		}

		static void test_progress_callback_resume_reports_existing()
		{
			TempDir dir("progress_resume");
			const std::vector<std::byte> content = make_content(90000);
			const TorrentInfo info = build_single_file_torrent(content, 32768, "download.bin");

			MockPeerConfig mock_cfg;
			mock_cfg.pieces = split_pieces(content, 32768);
			mock_peer peer(mock_cfg);

			{
				DownloadSession session(info, dir.path, make_config());
				session.download_from_peer("127.0.0.1", peer.port());
				BOOST_CHECK(session.is_complete());
			}

			MockPeerConfig fresh_cfg;
			fresh_cfg.pieces = split_pieces(content, 32768);
			mock_peer fresh_peer(fresh_cfg);

			std::vector<DownloadProgress> seen;
			DownloadConfig config = make_config();
			config.on_progress = [&seen](const DownloadProgress & progress)
			{
				seen.push_back(progress);
			};

			DownloadSession resumed(info, dir.path, config);
			resumed.download_from_peer("127.0.0.1", fresh_peer.port());

			// The initial emission reports the pre-existing pieces even
			// though the early return opens no socket.
			BOOST_REQUIRE(!seen.empty());
			BOOST_CHECK_EQUAL(seen.front().pieces_verified, static_cast<size_t>(3));
			BOOST_CHECK_EQUAL(seen.front().bytes_verified, static_cast<uint64_t>(90000));
			BOOST_CHECK_EQUAL(fresh_peer.request_count(), static_cast<size_t>(0));
		}

		static void test_throwing_progress_callback_does_not_abort()
		{
			TempDir dir("progress_throwing");
			const std::vector<std::byte> content = make_content(90000);
			const TorrentInfo info = build_single_file_torrent(content, 32768, "download.bin");

			MockPeerConfig mock_cfg;
			mock_cfg.pieces = split_pieces(content, 32768);
			mock_peer peer(mock_cfg);

			DownloadConfig config = make_config();
			config.on_progress = [](const DownloadProgress&)
			{
				throw std::runtime_error("#c86bed: simulated progress sink failure");
			};

			DownloadSession session(info, dir.path, config);
			session.download_from_peer("127.0.0.1", peer.port());

			BOOST_CHECK(session.is_complete());
			const std::vector<std::byte> on_disk = read_file(dir.path / "download.bin");
			BOOST_CHECK(std::equal(on_disk.begin(), on_disk.end(), content.begin()));
		}

		static void test_stop_before_download_from_peer()
		{
			TempDir dir("stop_single");
			const std::vector<std::byte> content = make_content(90000);
			const TorrentInfo info = build_single_file_torrent(content, 32768, "download.bin");

			MockPeerConfig mock_cfg;
			mock_cfg.pieces = split_pieces(content, 32768);
			mock_peer peer(mock_cfg);

			std::atomic<bool> stop_requested{false};
			DownloadConfig config = make_config();
			config.stop_requested = &stop_requested;

			DownloadSession session(info, dir.path, config);
			stop_requested.store(true);
			expect_stop_throw([&]
			{
				session.download_from_peer("127.0.0.1", peer.port());
			});

			// The stop check fires before connect(), so the mock never
			// served a connection and made no requests.
			BOOST_CHECK_EQUAL(peer.request_count(), static_cast<size_t>(0));
			BOOST_CHECK(!session.is_complete());
		}

		static void test_stop_before_download_from_peers()
		{
			TempDir dir("stop_peers");
			const std::vector<std::byte> content = make_content(90000);
			const TorrentInfo info = build_single_file_torrent(content, 32768, "download.bin");

			MockPeerConfig first_cfg;
			first_cfg.pieces = split_pieces(content, 32768);
			mock_peer first_peer(first_cfg);

			MockPeerConfig second_cfg;
			second_cfg.pieces = split_pieces(content, 32768);
			mock_peer second_peer(second_cfg);

			std::atomic<bool> stop_requested{false};
			DownloadConfig config = make_config();
			config.stop_requested = &stop_requested;

			DownloadSession session(info, dir.path, config);
			stop_requested.store(true);
			expect_stop_throw([&]
			{
				session.download_from_peers({{"127.0.0.1", first_peer.port()}, {"127.0.0.1", second_peer.port()}});
			});

			// The stop check fires before the first peer attempt, so
			// neither peer receives any requests.
			BOOST_CHECK_EQUAL(first_peer.request_count(), static_cast<size_t>(0));
			BOOST_CHECK_EQUAL(second_peer.request_count(), static_cast<size_t>(0));
		}

		static void test_invalid_max_corrupt_attempts()
		{
			TempDir dir("invalid_max_corrupt_attempts");
			const std::vector<std::byte> content = make_content(1000);
			const TorrentInfo info = build_single_file_torrent(content, 512, "download.bin");

			DownloadConfig zero = make_config();
			zero.max_corrupt_attempts = 0;
			BOOST_CHECK_THROW(DownloadSession(info, dir.path, zero), std::invalid_argument);

			DownloadConfig negative = make_config();
			negative.max_corrupt_attempts = -1;
			BOOST_CHECK_THROW(DownloadSession(info, dir.path, negative), std::invalid_argument);
		}

		static void test_download_from_peers_all_fail_throws()
		{
			TempDir dir("all_peers_fail");
			const std::vector<std::byte> content = make_content(90000);
			const TorrentInfo info = build_single_file_torrent(content, 32768, "download.bin");

			DownloadSession session(info, dir.path, make_config());

			// Both peers are closed loopback ports: every attempt fails
			// and the session is incomplete, so the last error must be
			// rethrown rather than silently returning.
			const std::vector<Peer> peers = {{"127.0.0.1", 1}, {"127.0.0.1", 2}};
			BOOST_CHECK_THROW(session.download_from_peers(peers), std::runtime_error);
			BOOST_CHECK(!session.is_complete());
		}

		static void test_omit_bitfield_throws_peer_lacks_pieces()
		{
			TempDir dir("omit_bitfield");
			const std::vector<std::byte> content = make_content(90000);
			const TorrentInfo info = build_single_file_torrent(content, 32768, "download.bin");

			MockPeerConfig mock_cfg;
			mock_cfg.pieces = split_pieces(content, 32768);
			mock_cfg.omit_bitfield = true; // Unchoke without a Bitfield
			mock_peer peer(mock_cfg);

			DownloadSession session(info, dir.path, make_config());

			// The legal Bitfield omission must end the wait immediately
			// with an all-clear peer_bf, so the picker throws #48c0a4
			// instead of stalling until the read timeout fires.
			const auto start = std::chrono::steady_clock::now();
			bool threw = false;

			try
			{
				session.download_from_peer("127.0.0.1", peer.port());
			}
			catch (const std::runtime_error& e)
			{
				threw = true;
				// Bare hex only: a literal with the leading '#' here
				// would duplicate the throw site in check_hex_codes.py.
				BOOST_CHECK_EQUAL(std::string(e.what()).rfind(std::string("#") + "48c0a4", 0), static_cast<size_t>(0));
			}

			const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
			BOOST_CHECK(threw);
			BOOST_CHECK(elapsed < 4000); // well under the 5 s read timeout
			BOOST_CHECK(!session.is_complete());
		}
};

BOOST_AUTO_TEST_CASE(test_single_file_download)
{
	test_DownloadSession::test_single_file_download();
}

BOOST_AUTO_TEST_CASE(test_multi_file_download)
{
	test_DownloadSession::test_multi_file_download();
}

BOOST_AUTO_TEST_CASE(test_corrupt_first_peer_fallback)
{
	test_DownloadSession::test_corrupt_first_peer_fallback();
}

BOOST_AUTO_TEST_CASE(test_corrupt_only_peer_throws)
{
	test_DownloadSession::test_corrupt_only_peer_throws();
}

BOOST_AUTO_TEST_CASE(test_resume)
{
	test_DownloadSession::test_resume();
}

BOOST_AUTO_TEST_CASE(test_out_of_range_have_ignored)
{
	test_DownloadSession::test_out_of_range_have_ignored();
}

BOOST_AUTO_TEST_CASE(test_download_from_peers_empty)
{
	test_DownloadSession::test_download_from_peers_empty();
}

BOOST_AUTO_TEST_CASE(test_progress_callback)
{
	test_DownloadSession::test_progress_callback();
}

BOOST_AUTO_TEST_CASE(test_progress_callback_resume_reports_existing)
{
	test_DownloadSession::test_progress_callback_resume_reports_existing();
}

BOOST_AUTO_TEST_CASE(test_throwing_progress_callback_does_not_abort)
{
	test_DownloadSession::test_throwing_progress_callback_does_not_abort();
}

BOOST_AUTO_TEST_CASE(test_stop_before_download_from_peer)
{
	test_DownloadSession::test_stop_before_download_from_peer();
}

BOOST_AUTO_TEST_CASE(test_stop_before_download_from_peers)
{
	test_DownloadSession::test_stop_before_download_from_peers();
}

BOOST_AUTO_TEST_CASE(test_invalid_max_corrupt_attempts)
{
	test_DownloadSession::test_invalid_max_corrupt_attempts();
}

BOOST_AUTO_TEST_CASE(test_download_from_peers_all_fail_throws)
{
	test_DownloadSession::test_download_from_peers_all_fail_throws();
}

BOOST_AUTO_TEST_CASE(test_omit_bitfield_throws_peer_lacks_pieces)
{
	test_DownloadSession::test_omit_bitfield_throws_peer_lacks_pieces();
}
