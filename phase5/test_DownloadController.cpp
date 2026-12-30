#include "DownloadController.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <boost/asio.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "../phase2/HttpTransport.hpp"
#include "../phase2/local_test_server.hpp"
#include "../phase3/mock_peer.hpp"
#include "../phase6/DhtClient.hpp"
#include "../phase6/mock_dht_node.hpp"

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

		// Same torrent but with info.private = 1 (BEP 27). "private"
		// sorts after "pieces", so it is appended after the pieces
		// entry inside the info dict.
		static TorrentInfo build_torrent_private(const std::vector<std::byte>& content, uint64_t piece_length,
		        const std::string& name, const std::string& announce_url)
		{
			std::string info = "d";
			info += bencode_string("length") + bencode_int(static_cast<int64_t>(content.size()));
			info += bencode_string("name") + bencode_string(name);
			info += bencode_string("piece length") + bencode_int(static_cast<int64_t>(piece_length));
			info += bencode_string("pieces") + bencode_bytes(piece_hashes(content, piece_length));
			info += bencode_string("private") + bencode_int(1);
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
			config.dht = false; // DHT is opt-in per test (no client by default)
			return config;
		}

		// DhtClient bootstrapped from a single mock node, with a short
		// transport timeout so a dropping mock cannot stall a test.
		static std::unique_ptr<DhtClient> make_dht_client(uint16_t bootstrap_port)
		{
			DhtConfig dht_config;
			dht_config.transport = DhtTransport::Config(std::chrono::milliseconds(200), 65536);
			dht_config.bootstrap_nodes = {{"127.0.0.1", bootstrap_port}};
			return std::make_unique<DhtClient>(std::move(dht_config));
		}

		// NodeId with the first byte set (rest zero), for mock DHT nodes.
		static NodeId make_node_id(uint8_t first_byte)
		{
			NodeId id{};
			id[0] = static_cast<std::byte>(first_byte);
			return id;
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

		// Same, but with two compact peers (127.0.0.1:port_a, 127.0.0.1:port_b).
		static std::string tracker_response_for_two_peers(uint16_t port_a, uint16_t port_b)
		{
			std::string body = "d8:intervali3600e5:peers12:";
			const char peers_bytes[] = {static_cast<char>(0x7f), static_cast<char>(0x00), static_cast<char>(0x00),
			                            static_cast<char>(0x01), static_cast<char>((port_a >> 8) & 0xff),
			                            static_cast<char>(port_a & 0xff), static_cast<char>(0x7f),
			                            static_cast<char>(0x00), static_cast<char>(0x00), static_cast<char>(0x01),
			                            static_cast<char>((port_b >> 8) & 0xff), static_cast<char>(port_b & 0xff)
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

		// Multi-connection tracker fixture: unlike local_test_server
		// (single-shot), this serves the same response to every
		// connection and records each request, so one controller can
		// run_once() repeatedly against the same URL (Tasks 6 and 8).
		struct MultiTrackerServer
		{
			std::string m_port;
			std::vector < std::string > m_requests;
			mutable std::mutex m_mutex;
			boost::asio::io_context m_io;
			boost::asio::ip::tcp::acceptor m_acceptor;
			std::thread m_thread;
			std::string m_response;
			std::atomic < bool > m_stop{false};

			explicit MultiTrackerServer(const std::string & response)
				: m_acceptor(m_io), m_response(response)
			{
				boost::system::error_code ec;
				const auto addr = boost::asio::ip::make_address("127.0.0.1", ec);
				BOOST_REQUIRE(!ec);
				m_acceptor.open(boost::asio::ip::tcp::v4(), ec);
				BOOST_REQUIRE(!ec);
				m_acceptor.set_option(boost::asio::socket_base::reuse_address(true));
				m_acceptor.bind(boost::asio::ip::tcp::endpoint(addr, 0), ec);
				BOOST_REQUIRE(!ec);
				m_acceptor.listen(16, ec);
				BOOST_REQUIRE(!ec);
				const auto ep = m_acceptor.local_endpoint(ec);
				BOOST_REQUIRE(!ec);
				m_port = std::to_string(ep.port());
				m_thread = std::thread([this]()
				{
					serve_loop();
				});
			}

			~MultiTrackerServer()
			{
				// Do not close the acceptor here: serve_loop() polls a
				// non-blocking accept() and closes the acceptor itself
				// once m_stop is observed (closing concurrently with a
				// blocking accept() is a data race on Linux).
				m_stop.store(true);

				if (m_thread.joinable())
				{
					m_thread.join();
				}
			}

			const std::string & port() const
			{
				return m_port;
			}

			std::vector < std::string > requests() const
			{
				std::lock_guard < std::mutex > lock(m_mutex);
				return m_requests;
			}

			void serve_loop()
			{
				boost::system::error_code ec;
				m_acceptor.non_blocking(true, ec);

				while (!m_stop.load())
				{
					boost::asio::ip::tcp::socket socket(m_io);
					boost::system::error_code accept_ec;
					m_acceptor.accept(socket, accept_ec);

					if (accept_ec == boost::asio::error::would_block || accept_ec == boost::asio::error::try_again)
					{
						std::this_thread::sleep_for(std::chrono::milliseconds(5));
						continue;
					}

					if (accept_ec || m_stop.load())
					{
						break;
					}

					std::string request;
					char buf[4096];

					while (request.find("\r\n\r\n") == std::string::npos)
					{
						const auto n = socket.read_some(boost::asio::buffer(buf), ec);

						if (ec || n == 0)
						{
							break;
						}

						request.append(buf, n);
					}

					{
						std::lock_guard < std::mutex > lock(m_mutex);
						m_requests.push_back(request);
					}

					boost::system::error_code send_ec;
					boost::asio::write(socket, boost::asio::buffer(m_response), send_ec);
					socket.shutdown(boost::asio::ip::tcp::socket::shutdown_both, ec);
					socket.close(ec);
				}

				// Close the acceptor on the serve thread itself, after the
				// accept loop has exited.
				boost::system::error_code close_ec;
				m_acceptor.close(close_ec);
			}
		};

		static void test_success_path()
		{
			TempDir dir("success");
			const std::vector < std::byte > content = make_content(90000);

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
			std::atomic < bool > stop_requested{false};
			DownloadController controller(info, dir.path, make_config(), make_tracker(), store, stop_requested);

			const UiState final_state = controller.run_once();

			BOOST_CHECK_EQUAL(final_state.state, "complete");
			BOOST_CHECK_EQUAL(final_state.pieces_verified, static_cast < size_t > (3));
			BOOST_CHECK_EQUAL(final_state.piece_count, static_cast < size_t > (3));
			BOOST_CHECK_EQUAL(final_state.bytes_verified, static_cast < uint64_t > (90000));
			BOOST_CHECK_EQUAL(final_state.total_size, static_cast < uint64_t > (90000));
			BOOST_CHECK_EQUAL(final_state.peer_count, static_cast < size_t > (1));
			BOOST_CHECK(final_state.last_error.empty());
			BOOST_CHECK_EQUAL(store.snapshot().state, "complete");

			// Discovery and peer activity are recorded in the
			// activity log for the TUI to display.
			const UiState snapshot = store.snapshot();
			BOOST_CHECK(std::any_of(snapshot.activity.begin(), snapshot.activity.end(),
			                        [](const std::string & entry)
			{
				return entry == "tracker returned 1 peer(s)";
			}));
			BOOST_CHECK(std::any_of(snapshot.activity.begin(), snapshot.activity.end(),
			                        [](const std::string & entry)
			{
				return entry.rfind("connecting to peer 127.0.0.1:", 0) == 0;
			}));

			const std::vector < std::byte > on_disk = read_file(dir.path / "download.bin");
			BOOST_CHECK(std::equal(on_disk.begin(), on_disk.end(), content.begin()));
		}

		static void test_empty_announce_urls()
		{
			TempDir dir("no_announce");
			const std::vector < std::byte > content = make_content(1000);
			const TorrentInfo info = build_torrent_no_announce(content, 512, "download.bin");
			BOOST_CHECK(info.announce_urls.empty());

			// No tracker URLs and DHT disabled: nothing to discover
			// peers from, so the run errors instead of announcing.
			UiStateStore store;
			std::atomic < bool > stop_requested{false};
			DownloadController controller(info, dir.path, make_config(), make_tracker(), store, stop_requested);

			const UiState final_state = controller.run_once();

			BOOST_CHECK_EQUAL(final_state.state, "error");
			BOOST_CHECK_EQUAL(final_state.last_error, "no peers discovered");
			BOOST_CHECK_EQUAL(store.snapshot().state, "error");
		}

		static void test_trackerless_torrent_uses_dht()
		{
			TempDir dir("trackerless_dht");
			const std::vector < std::byte > content = make_content(1000);
			const TorrentInfo info = build_torrent_no_announce(content, 512, "download.bin");
			BOOST_CHECK(info.announce_urls.empty());

			// A mock peer serving the torrent, discovered only via
			// the DHT: the mock DHT node answers get_peers with
			// the peer's address, and no tracker is consulted.
			MockPeerConfig mock_cfg;
			mock_cfg.pieces = split_pieces(content, 512);
			mock_peer peer(mock_cfg);

			MockDhtNodeConfig dht_config;
			dht_config.node_id = make_node_id(0x42);
			dht_config.canned_peers = {{"127.0.0.1", peer.port()}};
			mock_dht_node dht(dht_config);

			DownloadConfig config = make_config();
			config.dht = true;
			UiStateStore store;
			std::atomic < bool > stop_requested{false};
			DownloadController controller(info, dir.path, config, make_tracker(), store, stop_requested,
			                              make_dht_client(dht.port()));

			const UiState final_state = controller.run_once();

			BOOST_CHECK_EQUAL(final_state.state, "complete");
			BOOST_CHECK_EQUAL(dht.request_count(), static_cast < size_t > (1));
			BOOST_CHECK_EQUAL(dht.received_requests().front().query, "get_peers");
		}

		static void test_pre_seeded_complete_output()
		{
			TempDir dir("preseeded");
			const std::vector < std::byte > content = make_content(90000);

			MockPeerConfig mock_cfg;
			mock_cfg.pieces = split_pieces(content, 32768);
			mock_peer peer(mock_cfg);

			local_test_server server(http_response(tracker_response_for_peer(peer.port())));
			const TorrentInfo info = build_torrent(content, 32768, "download.bin",
			                                       "http://127.0.0.1:" + server.port() + "/announce");

			// Seed the output directory with a complete download first.
			{
				UiStateStore seed_store;
				std::atomic < bool > seed_stop{false};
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
			std::atomic < bool > stop_requested{false};
			DownloadController controller(fresh_info, dir.path, make_config(), make_tracker(), store, stop_requested);

			const UiState final_state = controller.run_once();

			BOOST_CHECK_EQUAL(final_state.state, "complete");
			BOOST_CHECK_EQUAL(final_state.pieces_verified, static_cast < size_t > (3));
			BOOST_CHECK_EQUAL(fresh_peer.request_count(), static_cast < size_t > (0));
		}

		static void test_stop_before_run_once()
		{
			TempDir dir("stop");
			const std::vector < std::byte > content = make_content(90000);

			MockPeerConfig mock_cfg;
			mock_cfg.pieces = split_pieces(content, 32768);
			mock_peer peer(mock_cfg);

			local_test_server server(http_response(tracker_response_for_peer(peer.port())));
			const TorrentInfo info = build_torrent(content, 32768, "download.bin",
			                                       "http://127.0.0.1:" + server.port() + "/announce");

			UiStateStore store;
			std::atomic < bool > stop_requested{true};
			DownloadController controller(info, dir.path, make_config(), make_tracker(), store, stop_requested);

			const UiState final_state = controller.run_once();

			BOOST_CHECK_EQUAL(final_state.state, "stopped");
			BOOST_CHECK_EQUAL(peer.request_count(), static_cast < size_t > (0));
		}

		static void test_announce_failure_reason()
		{
			TempDir dir("failure_reason");
			const std::vector < std::byte > content = make_content(1000);

			// The tracker answers 200 with a "failure reason" body: this is
			// a tracker-level error, not an exception.
			local_test_server server(http_response("d14:failure reason16:invalid infohashe"));
			const TorrentInfo info = build_torrent(content, 512, "download.bin",
			                                       "http://127.0.0.1:" + server.port() + "/announce");

			UiStateStore store;
			std::atomic < bool > stop_requested{false};
			DownloadController controller(info, dir.path, make_config(), make_tracker(), store, stop_requested);

			const UiState final_state = controller.run_once();

			BOOST_CHECK_EQUAL(final_state.state, "error");
			BOOST_CHECK_EQUAL(final_state.last_error, "invalid infohash");
		}

		static void test_rescan_refetches_deleted_piece()
		{
			TempDir dir("rescan");
			const std::vector < std::byte > content = make_content(90000);

			MockPeerConfig mock_cfg;
			mock_cfg.pieces = split_pieces(content, 32768);
			mock_peer peer(mock_cfg);

			MultiTrackerServer server(http_response(tracker_response_for_peer(peer.port())));
			const TorrentInfo info = build_torrent(content, 32768, "download.bin",
			                                       "http://127.0.0.1:" + server.port() + "/announce");

			UiStateStore store;
			std::atomic < bool > stop_requested{false};
			DownloadController controller(info, dir.path, make_config(), make_tracker(), store, stop_requested);

			BOOST_CHECK_EQUAL(controller.run_once().state, "complete");
			// request_count() counts block requests (2 per full piece,
			// 2 for the tail piece), not pieces.
			const size_t first_run_requests = peer.request_count();
			BOOST_CHECK(first_run_requests > static_cast < size_t > (0));

			// Corrupt piece 0 on disk: zero its first 16 bytes so the
			// resume scan no longer hashes it as present.
			{
				std::fstream stream(dir.path / "download.bin", std::ios::in | std::ios::out | std::ios::binary);
				BOOST_REQUIRE(stream.good());
				const char zeros[16] = {};
				stream.write(zeros, sizeof(zeros));
				BOOST_REQUIRE(stream.good());
			}

			// Re-run on the SAME controller. The reused session must
			// re-scan and re-fetch the damaged piece.
			const UiState final_state = controller.run_once();

			BOOST_CHECK_EQUAL(final_state.state, "complete");
			BOOST_CHECK_EQUAL(final_state.pieces_verified, static_cast < size_t > (3));
			BOOST_CHECK_EQUAL(final_state.bytes_verified, static_cast < uint64_t > (90000));
			const size_t second_run_requests = peer.request_count();
			BOOST_CHECK_NE(second_run_requests, first_run_requests);

			const std::vector < std::byte > on_disk = read_file(dir.path / "download.bin");
			BOOST_CHECK(std::equal(on_disk.begin(), on_disk.end(), content.begin()));
		}

		static void test_session_constructor_throw_returns_error()
		{
			TempDir dir("session_throw");
			const std::vector < std::byte > content = make_content(90000);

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
			std::atomic < bool > stop_requested{false};
			DownloadController controller(info, dir.path, config, make_tracker(), store, stop_requested);

			const UiState final_state = controller.run_once();

			BOOST_CHECK_EQUAL(final_state.state, "error");
			BOOST_CHECK(!final_state.last_error.empty());
			BOOST_CHECK_EQUAL(final_state.pieces_verified, static_cast < size_t > (0));
			BOOST_CHECK_EQUAL(final_state.bytes_verified, static_cast < uint64_t > (0));
			BOOST_CHECK_EQUAL(final_state.piece_count, static_cast < size_t > (3));
			BOOST_CHECK_EQUAL(final_state.total_size, static_cast < uint64_t > (90000));
			BOOST_CHECK_EQUAL(peer.request_count(), static_cast < size_t > (0));
		}

		static void test_reannounce_after_complete_sends_completed()
		{
			TempDir dir("reannounce_completed");
			const std::vector < std::byte > content = make_content(90000);

			MockPeerConfig mock_cfg;
			mock_cfg.pieces = split_pieces(content, 32768);
			mock_peer peer(mock_cfg);

			MultiTrackerServer server(http_response(tracker_response_for_peer(peer.port())));
			const TorrentInfo info = build_torrent(content, 32768, "download.bin",
			                                       "http://127.0.0.1:" + server.port() + "/announce");

			UiStateStore store;
			std::atomic < bool > stop_requested{false};
			DownloadController controller(info, dir.path, make_config(), make_tracker(), store, stop_requested);

			BOOST_CHECK_EQUAL(controller.run_once().state, "complete");
			BOOST_CHECK_EQUAL(controller.run_once().state, "complete");

			const std::vector < std::string > requests = server.requests();
			BOOST_REQUIRE_EQUAL(requests.size(), static_cast < size_t > (2));
			BOOST_CHECK(requests[0].find("event=started") != std::string::npos);
			BOOST_CHECK(requests[0].find("event=completed") == std::string::npos);
			BOOST_CHECK(requests[1].find("event=completed") != std::string::npos);
			BOOST_CHECK(requests[1].find("event=started") == std::string::npos);
		}

		static void test_last_min_interval_recorded()
		{
			TempDir dir("min_interval");
			const std::vector < std::byte > content = make_content(1000);

			MockPeerConfig mock_cfg;
			mock_cfg.pieces = split_pieces(content, 512);
			mock_peer peer(mock_cfg);

			// Same shape as tracker_response_for_peer(), but with
			// interval=1800 instead of 3600.
			std::string body = "d8:intervali1800e5:peers6:";
			const char peers_bytes[] = {static_cast < char > (0x7f), static_cast < char>(0x00), static_cast < char > (0x00),
			                            static_cast < char > (0x01), static_cast < char>((peer.port() >> 8) & 0xff),
			                            static_cast < char > (peer.port() & 0xff)
			                           };
			body.append(peers_bytes, sizeof(peers_bytes));
			body += "e";

			local_test_server server(http_response(body));
			const TorrentInfo info = build_torrent(content, 512, "download.bin",
			                                       "http://127.0.0.1:" + server.port() + "/announce");

			UiStateStore store;
			std::atomic < bool > stop_requested{false};
			DownloadController controller(info, dir.path, make_config(), make_tracker(), store, stop_requested);

			BOOST_CHECK_EQUAL(controller.last_min_interval(), static_cast < int64_t > (0));
			BOOST_CHECK_EQUAL(controller.run_once().state, "complete");
			BOOST_CHECK_EQUAL(controller.last_min_interval(), static_cast < int64_t > (1800));
		}

		static void test_failure_reason_control_bytes_sanitized()
		{
			TempDir dir("failure_reason_sanitize");
			const std::vector < std::byte > content = make_content(1000);

			// "failure reason" value with a raw ESC byte (0x1b) followed
			// by "[31m": bencoded with the raw byte in the string value.
			// TrackerClient::parse_response() must escape it to \x1B
			// before it reaches last_error.
			std::string reason = "bad";
			reason += static_cast < char > (0x1b);
			reason += "[31m";
			const std::string body = "d14:failure reason" + std::to_string(reason.size()) + ":" + reason + "e";

			local_test_server server(http_response(body));
			const TorrentInfo info = build_torrent(content, 512, "download.bin",
			                                       "http://127.0.0.1:" + server.port() + "/announce");

			UiStateStore store;
			std::atomic < bool > stop_requested{false};
			DownloadController controller(info, dir.path, make_config(), make_tracker(), store, stop_requested);

			const UiState final_state = controller.run_once();

			BOOST_CHECK_EQUAL(final_state.state, "error");
			BOOST_CHECK_EQUAL(final_state.last_error, "bad\\x1B[31m");
			BOOST_CHECK(final_state.last_error.find(static_cast < char > (0x1b)) == std::string::npos);
		}

		static void test_zero_peers_returned()
		{
			TempDir dir("zero_peers");
			const std::vector < std::byte > content = make_content(1000);

			// Valid response with an interval but no "peers" key at all.
			local_test_server server(http_response("d8:intervali3600ee"));
			const TorrentInfo info = build_torrent(content, 512, "download.bin",
			                                       "http://127.0.0.1:" + server.port() + "/announce");

			UiStateStore store;
			std::atomic < bool > stop_requested{false};
			DownloadController controller(info, dir.path, make_config(), make_tracker(), store, stop_requested);

			const UiState final_state = controller.run_once();

			BOOST_CHECK_EQUAL(final_state.state, "error");
			BOOST_CHECK(!final_state.last_error.empty());
		}

		static void test_stop_requested_pointer_mismatch()
		{
			TempDir dir("stop_pointer_mismatch");
			const std::vector < std::byte > content = make_content(90000);

			MockPeerConfig mock_cfg;
			mock_cfg.pieces = split_pieces(content, 32768);
			mock_peer peer(mock_cfg);

			local_test_server server(http_response(tracker_response_for_peer(peer.port())));
			const TorrentInfo info = build_torrent(content, 32768, "download.bin",
			                                       "http://127.0.0.1:" + server.port() + "/announce");

			// The config points at a different flag, set to true, while
			// the constructor's authoritative flag is false. ensure_session()
			// must reset the config pointer to the constructor flag, so the
			// session downloads normally instead of stopping on the stray
			// flag (which run_once()'s stop/error mapping would not see).
			std::atomic < bool > other_flag{true};
			DownloadConfig config = make_config();
			config.stop_requested = &other_flag;

			UiStateStore store;
			std::atomic < bool > stop_requested{false};
			DownloadController controller(info, dir.path, config, make_tracker(), store, stop_requested);

			const UiState final_state = controller.run_once();

			BOOST_CHECK_EQUAL(final_state.state, "complete");
			BOOST_CHECK_EQUAL(final_state.pieces_verified, static_cast < size_t > (3));
			BOOST_CHECK_EQUAL(final_state.bytes_verified, static_cast < uint64_t > (90000));
			BOOST_CHECK(peer.request_count() > static_cast < size_t > (0));

			const std::vector < std::byte > on_disk = read_file(dir.path / "download.bin");
			BOOST_CHECK(std::equal(on_disk.begin(), on_disk.end(), content.begin()));
		}

		static void test_run_once_while_running_returns_snapshot()
		{
			TempDir dir("running_guard");
			const std::vector < std::byte > content = make_content(90000);

			// Silent peer: accepts the handshake but never replies, so the
			// first run_once() blocks in download_from_peers() until the
			// 200 ms peer timeout fires.
			MockPeerConfig mock_cfg;
			mock_cfg.handshake = MockPeerConfig::HandshakeMode::Silent;
			mock_cfg.pieces = split_pieces(content, 32768);
			mock_peer peer(mock_cfg);

			local_test_server server(http_response(tracker_response_for_peer(peer.port())));
			const TorrentInfo info = build_torrent(content, 32768, "download.bin",
			                                       "http://127.0.0.1:" + server.port() + "/announce");

			DownloadConfig config = make_config();
			config.peer_config.timeout = std::chrono::milliseconds(200);

			UiStateStore store;
			std::atomic < bool > stop_requested{false};
			DownloadController controller(info, dir.path, config, make_tracker(), store, stop_requested);

			UiState first_result;
			std::atomic < bool > first_done{false};
			std::thread first_thread([&controller, &first_result, &first_done]()
			{
				first_result = controller.run_once();
				first_done.store(true);
			});

			// Wait until the first run is in flight (state "downloading"
			// is published before download_from_peers() blocks).
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);

			while (store.snapshot().state != "downloading" && std::chrono::steady_clock::now() < deadline)
			{
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}

			BOOST_REQUIRE_EQUAL(store.snapshot().state, "downloading");
			BOOST_CHECK(!first_done.load());

			const size_t requests_before = peer.request_count();
			const UiState expected = store.snapshot();

			const auto start = std::chrono::steady_clock::now();
			const UiState second_result = controller.run_once();
			const auto elapsed = std::chrono::duration_cast < std::chrono::milliseconds > (std::chrono::steady_clock::now() - start);

			// The guarded call must return immediately with the current
			// snapshot, without starting a second announce/download.
			BOOST_CHECK(elapsed < std::chrono::milliseconds(100));
			BOOST_CHECK(!first_done.load());
			BOOST_CHECK_EQUAL(second_result.state, expected.state);
			BOOST_CHECK_EQUAL(second_result.pieces_verified, expected.pieces_verified);
			BOOST_CHECK_EQUAL(second_result.bytes_verified, expected.bytes_verified);
			BOOST_CHECK_EQUAL(peer.request_count(), requests_before);

			first_thread.join();
			BOOST_CHECK(first_done.load());
			BOOST_CHECK_EQUAL(first_result.state, "error");
			BOOST_CHECK(!first_result.last_error.empty());
		}

		static void test_announce_transport_failure()
		{
			TempDir dir("announce_transport_failure");
			const std::vector < std::byte > content = make_content(1000);

			// Port 1 on loopback is closed: the announce fails at the
			// transport layer (connection refused), so announce_all()
			// records an error and returns no peers.
			const TorrentInfo info = build_torrent(content, 512, "download.bin", "http://127.0.0.1:1/announce");

			HttpTransport::Config http_config;
			http_config.connect_timeout = std::chrono::milliseconds(200);
			http_config.read_timeout = std::chrono::milliseconds(200);
			http_config.request_timeout = std::chrono::milliseconds(1000);
			TrackerClient tracker{HttpTransport(http_config)};

			UiStateStore store;
			std::atomic < bool > stop_requested{false};
			DownloadController controller(info, dir.path, make_config(), tracker, store, stop_requested);

			const UiState final_state = controller.run_once();

			BOOST_CHECK_EQUAL(final_state.state, "error");
			BOOST_CHECK(!final_state.last_error.empty());
			BOOST_CHECK_EQUAL(store.snapshot().state, "error");
		}

		static void test_multi_peer_download_completes()
		{
			TempDir dir("multi_peer");
			const std::vector < std::byte > content = make_content(90000);

			// Peer A holds pieces 0 and 1, peer B holds pieces 1 and 2:
			// neither alone can complete the download, so success
			// proves the multi-peer path ran both workers.
			MockPeerConfig cfg_a;
			cfg_a.pieces.push_back(std::vector < std::byte > (content.begin(), content.begin() + 32768));
			cfg_a.pieces.push_back(std::vector < std::byte > (content.begin() + 32768, content.begin() + 65536));
			cfg_a.piece_indices = {0, 1};
			mock_peer peer_a(cfg_a);

			MockPeerConfig cfg_b;
			cfg_b.pieces.push_back(std::vector < std::byte > (content.begin() + 32768, content.begin() + 65536));
			cfg_b.pieces.push_back(std::vector < std::byte > (content.begin() + 65536, content.end()));
			cfg_b.piece_indices = {1, 2};
			mock_peer peer_b(cfg_b);

			local_test_server server(http_response(tracker_response_for_two_peers(peer_a.port(), peer_b.port())));
			const TorrentInfo info = build_torrent(content, 32768, "download.bin",
			                                       "http://127.0.0.1:" + server.port() + "/announce");

			DownloadConfig config = make_config();
			config.max_peers = 2;
			config.peer_config.timeout = std::chrono::milliseconds(200);

			UiStateStore store;
			std::atomic < bool > stop_requested{false};
			DownloadController controller(info, dir.path, config, make_tracker(), store, stop_requested);

			const UiState final_state = controller.run_once();

			BOOST_CHECK_EQUAL(final_state.state, "complete");
			BOOST_CHECK_EQUAL(final_state.pieces_verified, static_cast < size_t > (3));
			BOOST_CHECK_EQUAL(final_state.piece_count, static_cast < size_t > (3));
			BOOST_CHECK_EQUAL(final_state.bytes_verified, static_cast < uint64_t > (90000));
			BOOST_CHECK_EQUAL(final_state.peer_count, static_cast < size_t > (2));
			BOOST_CHECK(final_state.last_error.empty());
			BOOST_CHECK_EQUAL(store.snapshot().state, "complete");

			const std::vector < std::byte > on_disk = read_file(dir.path / "download.bin");
			BOOST_CHECK(std::equal(on_disk.begin(), on_disk.end(), content.begin()));
		}

		static void test_seeding_after_complete()
		{
			TempDir dir("seeding");
			const std::vector < std::byte > content = make_content(90000);

			MockPeerConfig mock_cfg;
			mock_cfg.pieces = split_pieces(content, 32768);
			mock_peer peer(mock_cfg);

			local_test_server server(http_response(tracker_response_for_peer(peer.port())));
			const TorrentInfo info = build_torrent(content, 32768, "download.bin",
			                                       "http://127.0.0.1:" + server.port() + "/announce");

			DownloadConfig config = make_config();
			config.seed = true;
			config.peer_config.listen_port = 0; // ephemeral: no fixed-port collision

			UiStateStore store;
			std::atomic < bool > stop_requested{false};
			DownloadController controller(info, dir.path, config, make_tracker(), store, stop_requested);

			const UiState final_state = controller.run_once();

			BOOST_CHECK_EQUAL(final_state.state, "seeding");
			BOOST_CHECK_EQUAL(final_state.pieces_verified, static_cast < size_t > (3));
			BOOST_CHECK_EQUAL(store.snapshot().state, "seeding");

			// The bind happens on the seed thread, so poll briefly
			// for the ephemeral port to appear.
			const auto port_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);

			while (controller.seed_port() == 0 && std::chrono::steady_clock::now() < port_deadline)
			{
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}

			BOOST_REQUIRE_NE(controller.seed_port(), static_cast < uint16_t > (0));

			// A second DownloadSession downloads byte-exact from the
			// controller's seed server.
			TempDir client_dir("seeding_client");
			DownloadConfig client_config = make_config();
			client_config.peer_config.timeout = std::chrono::milliseconds(2000);
			DownloadSession client(info, client_dir.path, client_config);
			client.download_from_peer("127.0.0.1", controller.seed_port());

			BOOST_CHECK(client.is_complete());
			const std::vector < std::byte > on_disk = read_file(client_dir.path / "download.bin");
			BOOST_CHECK(std::equal(on_disk.begin(), on_disk.end(), content.begin()));
			BOOST_CHECK_GT(controller.uploaded_bytes(), static_cast < uint64_t > (0));
		}

		static void test_seed_disabled_keeps_complete()
		{
			TempDir dir("seed_disabled");
			const std::vector < std::byte > content = make_content(90000);

			MockPeerConfig mock_cfg;
			mock_cfg.pieces = split_pieces(content, 32768);
			mock_peer peer(mock_cfg);

			local_test_server server(http_response(tracker_response_for_peer(peer.port())));
			const TorrentInfo info = build_torrent(content, 32768, "download.bin",
			                                       "http://127.0.0.1:" + server.port() + "/announce");

			DownloadConfig config = make_config();
			config.seed = false;

			UiStateStore store;
			std::atomic < bool > stop_requested{false};
			DownloadController controller(info, dir.path, config, make_tracker(), store, stop_requested);

			const UiState final_state = controller.run_once();

			BOOST_CHECK_EQUAL(final_state.state, "complete");
			BOOST_CHECK_EQUAL(controller.seed_port(), static_cast < uint16_t > (0));
			BOOST_CHECK_EQUAL(controller.uploaded_bytes(), static_cast < uint64_t > (0));
		}

		// DHT get_peers() peers are merged after the tracker peers
		// (deduplicated by ip:port) and the download completes from
		// the DHT-discovered peer when the tracker returns none.
		static void test_dht_peers_merged_after_tracker()
		{
			TempDir dir("dht_merge");
			const std::vector < std::byte > content = make_content(90000);

			MockPeerConfig mock_cfg;
			mock_cfg.pieces = split_pieces(content, 32768);
			mock_peer peer(mock_cfg);

			MockDhtNodeConfig dht_cfg;
			dht_cfg.node_id = make_node_id(0x10);
			dht_cfg.canned_peers = {{"127.0.0.1", peer.port()}};
			mock_dht_node dht_node(dht_cfg);

			// Tracker returns no peers: the download must come from
			// the DHT-discovered peer alone.
			local_test_server server(http_response("d8:intervali3600e5:peers0:e"));
			const TorrentInfo info = build_torrent(content, 32768, "download.bin",
			                                       "http://127.0.0.1:" + server.port() + "/announce");

			DownloadConfig config = make_config();
			config.dht = true;

			UiStateStore store;
			std::atomic < bool > stop_requested{false};
			DownloadController controller(info, dir.path, config, make_tracker(), store, stop_requested,
			                              make_dht_client(dht_node.port()));

			const UiState final_state = controller.run_once();

			BOOST_CHECK_EQUAL(final_state.state, "complete");
			BOOST_CHECK_EQUAL(final_state.pieces_verified, static_cast < size_t > (3));
			BOOST_CHECK_EQUAL(final_state.peer_count, static_cast < size_t > (1));
			BOOST_CHECK_EQUAL(dht_node.request_count(), static_cast < size_t > (1));
			const std::vector < DhtRequest > requests = dht_node.received_requests();
			BOOST_REQUIRE_EQUAL(requests.size(), static_cast < size_t > (1));
			BOOST_CHECK_EQUAL(requests[0].query, "get_peers");

			const std::vector < std::byte > on_disk = read_file(dir.path / "download.bin");
			BOOST_CHECK(std::equal(on_disk.begin(), on_disk.end(), content.begin()));
		}

		// A private torrent (BEP 27) never queries the DHT, even
		// with DHT enabled and a client supplied.
		static void test_private_torrent_skips_dht()
		{
			TempDir dir("private_dht");
			const std::vector < std::byte > content = make_content(90000);

			MockPeerConfig mock_cfg;
			mock_cfg.pieces = split_pieces(content, 32768);
			mock_peer peer(mock_cfg);

			MockDhtNodeConfig dht_cfg;
			dht_cfg.node_id = make_node_id(0x10);
			dht_cfg.canned_peers = {{"127.0.0.1", peer.port()}};
			mock_dht_node dht_node(dht_cfg);

			local_test_server server(http_response(tracker_response_for_peer(peer.port())));
			const TorrentInfo info = build_torrent_private(content, 32768, "download.bin",
			                         "http://127.0.0.1:" + server.port() + "/announce");
			BOOST_REQUIRE(info.is_private);

			DownloadConfig config = make_config();
			config.dht = true;

			UiStateStore store;
			std::atomic < bool > stop_requested{false};
			DownloadController controller(info, dir.path, config, make_tracker(), store, stop_requested,
			                              make_dht_client(dht_node.port()));

			const UiState final_state = controller.run_once();

			BOOST_CHECK_EQUAL(final_state.state, "complete");
			BOOST_CHECK_EQUAL(dht_node.request_count(), static_cast < size_t > (0));
		}

		// When seeding starts after a DHT-enabled run, the
		// controller announces to the DHT with the seed port.
		static void test_seeding_announces_to_dht()
		{
			TempDir dir("dht_seed");
			const std::vector < std::byte > content = make_content(90000);

			MockPeerConfig mock_cfg;
			mock_cfg.pieces = split_pieces(content, 32768);
			mock_peer peer(mock_cfg);

			MockDhtNodeConfig dht_cfg;
			dht_cfg.node_id = make_node_id(0x10);
			dht_cfg.canned_peers = {{"127.0.0.1", peer.port()}};
			dht_cfg.token = "tok1";
			mock_dht_node dht_node(dht_cfg);

			local_test_server server(http_response(tracker_response_for_peer(peer.port())));
			const TorrentInfo info = build_torrent(content, 32768, "download.bin",
			                                       "http://127.0.0.1:" + server.port() + "/announce");

			DownloadConfig config = make_config();
			config.seed = true;
			config.dht = true;
			config.peer_config.listen_port = 0; // ephemeral: no fixed-port collision

			UiStateStore store;
			std::atomic < bool > stop_requested{false};
			DownloadController controller(info, dir.path, config, make_tracker(), store, stop_requested,
			                              make_dht_client(dht_node.port()));

			const UiState final_state = controller.run_once();

			BOOST_CHECK_EQUAL(final_state.state, "seeding");
			BOOST_REQUIRE_NE(controller.seed_port(), static_cast < uint16_t > (0));

			// get_peers (during the run) then announce_peer (on seed).
			const std::vector < DhtRequest > requests = dht_node.received_requests();
			BOOST_REQUIRE_EQUAL(requests.size(), static_cast < size_t > (2));
			BOOST_CHECK_EQUAL(requests[0].query, "get_peers");
			BOOST_CHECK_EQUAL(requests[1].query, "announce_peer");
			const auto port_it = requests[1].arguments.find(bencode_detail::make_key("port"));
			BOOST_REQUIRE(port_it != requests[1].arguments.end());
			BOOST_CHECK(port_it->second.is_int());
			BOOST_CHECK_EQUAL(port_it->second.get_int(), static_cast < int64_t > (controller.seed_port()));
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

BOOST_AUTO_TEST_CASE(test_trackerless_torrent_uses_dht)
{
	test_DownloadController::test_trackerless_torrent_uses_dht();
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

BOOST_AUTO_TEST_CASE(test_rescan_refetches_deleted_piece)
{
	test_DownloadController::test_rescan_refetches_deleted_piece();
}

BOOST_AUTO_TEST_CASE(test_session_constructor_throw_returns_error)
{
	test_DownloadController::test_session_constructor_throw_returns_error();
}

BOOST_AUTO_TEST_CASE(test_zero_peers_returned)
{
	test_DownloadController::test_zero_peers_returned();
}

BOOST_AUTO_TEST_CASE(test_stop_requested_pointer_mismatch)
{
	test_DownloadController::test_stop_requested_pointer_mismatch();
}

BOOST_AUTO_TEST_CASE(test_last_min_interval_recorded)
{
	test_DownloadController::test_last_min_interval_recorded();
}

BOOST_AUTO_TEST_CASE(test_failure_reason_control_bytes_sanitized)
{
	test_DownloadController::test_failure_reason_control_bytes_sanitized();
}

BOOST_AUTO_TEST_CASE(test_reannounce_after_complete_sends_completed)
{
	test_DownloadController::test_reannounce_after_complete_sends_completed();
}

BOOST_AUTO_TEST_CASE(test_run_once_while_running_returns_snapshot)
{
	test_DownloadController::test_run_once_while_running_returns_snapshot();
}

BOOST_AUTO_TEST_CASE(test_announce_transport_failure)
{
	test_DownloadController::test_announce_transport_failure();
}

BOOST_AUTO_TEST_CASE(test_multi_peer_download_completes)
{
	test_DownloadController::test_multi_peer_download_completes();
}

BOOST_AUTO_TEST_CASE(test_seeding_after_complete)
{
	test_DownloadController::test_seeding_after_complete();
}

BOOST_AUTO_TEST_CASE(test_seed_disabled_keeps_complete)
{
	test_DownloadController::test_seed_disabled_keeps_complete();
}

BOOST_AUTO_TEST_CASE(test_dht_peers_merged_after_tracker)
{
	test_DownloadController::test_dht_peers_merged_after_tracker();
}

BOOST_AUTO_TEST_CASE(test_private_torrent_skips_dht)
{
	test_DownloadController::test_private_torrent_skips_dht();
}

BOOST_AUTO_TEST_CASE(test_seeding_announces_to_dht)
{
	test_DownloadController::test_seeding_announces_to_dht();
}
