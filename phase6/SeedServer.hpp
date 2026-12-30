#ifndef SEED_SERVER_HPP
#define SEED_SERVER_HPP

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <boost/asio.hpp>

#if defined(__unix__) || defined(__APPLE__)
#include <sys/socket.h>
#endif

#include "../phase3/PeerConnection.hpp"
#include "../phase3/PeerProtocol.hpp"
#include "../phase3/TorrentInfo.hpp"
#include "../phase4/FileWriter.hpp"
#include "PeerServerConnection.hpp"

struct SeedConfig
{
	std::string bind_address = "0.0.0.0";
	uint16_t listen_port = 6881;
	PeerConfig peer_config;
	size_t max_connections = 8;
	const std::atomic<bool>* stop_requested = nullptr;
	std::string peer_id;
	// Idle time after which a keep-alive is sent (BEP 3: generally
	// every two minutes). 0 disables keep-alives.
	std::chrono::milliseconds keepalive_interval{120000};
};

// Listening seeder: serves every piece of a complete torrent from disk.
// The constructor runs a resume scan and throws #6a5a09 when the output
// directory does not hold every piece. run() binds, listens, and accepts
// until stop() or the configured stop_requested flag is set; each
// connection is handled on its own thread (bounded by max_connections,
// excess connections are closed immediately). stop() shuts down the
// acceptor and all active sockets so run() returns promptly; run()
// joins all handler threads before returning.
class SeedServer
{
	public:
		SeedServer(const TorrentInfo& info, const std::filesystem::path& output_root, SeedConfig config = {})
			: m_info(info), m_writer(info, output_root), m_config(std::move(config))
		{
			if (m_config.max_connections < 1)
			{
				throw std::invalid_argument("#6a5a0a: max_connections must be positive");
			}

			const BitField have = m_writer.scan_existing(m_config.stop_requested);

			for (size_t i = 0; i < m_info.piece_count(); ++i)
			{
				if (!have.get_bit(i))
				{
					throw std::runtime_error("#6a5a09: cannot seed: output directory is incomplete");
				}
			}
		}

		~SeedServer()
		{
			stop();
		}

		SeedServer(const SeedServer&) = delete;
		SeedServer& operator=(const SeedServer&) = delete;

		uint16_t port() const
		{
			return m_port;
		}

		uint64_t uploaded_bytes() const
		{
			return m_uploaded_bytes.load();
		}

		size_t active_connections() const
		{
			std::lock_guard<std::mutex> lock(m_active_mutex);
			return m_active_sockets.size();
		}

		// Binds, listens, and accepts until stop() or stop_requested is
		// set. Joins all handler threads before returning.
		void run()
		{
			boost::system::error_code ec;
			const boost::asio::ip::address addr = boost::asio::ip::make_address(m_config.bind_address, ec);

			if (ec)
			{
				throw std::invalid_argument("#6a5a0b: invalid bind address");
			}

			m_acceptor = std::make_unique<boost::asio::ip::tcp::acceptor>(m_io, boost::asio::ip::tcp::endpoint(addr, m_config.listen_port));
			m_acceptor->non_blocking(true, ec);

			if (ec)
			{
				throw std::runtime_error("#6a5a0c: failed to set acceptor non-blocking");
			}

			m_port = m_acceptor->local_endpoint().port();

			while (!should_stop())
			{
				boost::asio::ip::tcp::socket socket(m_io);
				boost::system::error_code accept_ec;
				m_acceptor->accept(socket, accept_ec);

				if (accept_ec == boost::asio::error::would_block || accept_ec == boost::asio::error::try_again)
				{
					std::this_thread::sleep_for(std::chrono::milliseconds(5));
					continue;
				}

				if (accept_ec)
				{
					if (should_stop())
					{
						break;
					}

					throw std::runtime_error("#6a5a0d: accept failed");
				}

				if (should_stop())
				{
					boost::system::error_code close_ec;
					socket.close(close_ec);
					break;
				}

				{
					std::lock_guard<std::mutex> lock(m_active_mutex);

					if (m_active_sockets.size() >= m_config.max_connections)
					{
						// Over the connection cap: close immediately.
						boost::system::error_code close_ec;
						socket.close(close_ec);
						continue;
					}

					m_active_sockets.push_back(socket.native_handle());
				}

				m_threads.emplace_back([this, socket = std::move(socket)]() mutable
				{
					handle_connection(std::move(socket));
				});
			}

			{
				std::lock_guard<std::mutex> lock(m_active_mutex);
				m_acceptor.reset();
			}

			for (std::thread& thread : m_threads)
			{
				if (thread.joinable())
				{
					thread.join();
				}
			}

			m_threads.clear();
		}

		// Shuts down the acceptor and all active sockets so run() returns
		// promptly. Safe to call from any thread, including repeatedly.
		void stop()
		{
			m_stop.store(true);

			std::lock_guard<std::mutex> lock(m_active_mutex);

			if (m_acceptor && m_acceptor->is_open())
			{
				boost::system::error_code ec;
				m_acceptor->close(ec);
			}

			for (int fd : m_active_sockets)
			{
				::shutdown(fd, SHUT_RDWR);
			}
		}

	private:
		bool should_stop() const
		{
			return m_stop.load() || (m_config.stop_requested != nullptr && m_config.stop_requested->load());
		}

		void handle_connection(boost::asio::ip::tcp::socket socket)
		{
			// The fd is registered by run() before the thread starts; the
			// handler removes it on exit so stop() never shuts down a
			// closed or reused descriptor.
			struct ActiveGuard
			{
				SeedServer& server;
				int fd;

				~ActiveGuard()
				{
					std::lock_guard<std::mutex> lock(server.m_active_mutex);
					server.m_active_sockets.erase(std::remove(server.m_active_sockets.begin(), server.m_active_sockets.end(), fd), server.m_active_sockets.end());
				}
			};

			const int fd = socket.native_handle();
			ActiveGuard guard{*this, fd};

			try
			{
				PeerServerConnection conn(std::move(socket), m_config.peer_config);
				const std::string peer_id = m_config.peer_id.empty() ? make_peer_id() : m_config.peer_id;
				conn.handshake(m_info.info_hash, peer_id);

				BitField all(m_info.piece_count());

				for (size_t i = 0; i < m_info.piece_count(); ++i)
				{
					all.set_bit(i);
				}

				conn.send_bitfield(all);

				// Wait for Interested before unchoking; other messages
				// (keep-alives, Have, Bitfield) are ignored.
				while (!should_stop())
				{
					const std::optional<WireMessage> msg = conn.receive_message();

					if (!msg.has_value())
					{
						continue; // keep-alive
					}

					if (msg->id == MsgId::Interested)
					{
						break;
					}

					if (msg->id == MsgId::NotInterested)
					{
						return;
					}
				}

				if (should_stop())
				{
					return;
				}

				conn.send_unchoke();

				while (!should_stop())
				{
					const std::optional<WireMessage> msg = receive_with_keepalive(conn);

					if (!msg.has_value())
					{
						continue; // keep-alive
					}

					switch (msg->id)
					{
					case MsgId::Request:
						serve_request(conn, msg->payload);
						break;

					case MsgId::NotInterested:
						return;

					default:
						// Cancel, Have, Bitfield, Choke, Unchoke,
						// Interested, and Piece are ignored: a seeder
						// already has everything, and a Choke from the
						// remote peer does not revoke the right to
						// answer Requests.
						break;
					}
				}
			}
			catch (...)
			{
				// Client disconnects and protocol errors end this
				// connection only; the server keeps serving others.
			}
		}

		// Receives one message, waiting up to keepalive_interval for
		// the peer to speak. On idle expiry a keep-alive is sent and
		// the wait restarts, so an idle connection stays alive without
		// a busy loop. Returns nullopt for a received keep-alive or
		// when the server is stopping.
		std::optional<WireMessage> receive_with_keepalive(PeerServerConnection& conn)
		{
			if (m_config.keepalive_interval.count() <= 0)
			{
				return conn.receive_message();
			}

			while (!should_stop())
			{
				bool timed_out = false;
				const std::optional<WireMessage> msg = conn.try_receive_message(std::chrono::steady_clock::now() + m_config.keepalive_interval, timed_out);

				if (timed_out)
				{
					conn.send_keepalive();
					continue;
				}

				return msg;
			}

			return std::nullopt;
		}

		// Validates a Request against piece_size and kMaxBlockSize and
		// serves it via FileWriter::read_block(). Invalid requests are
		// ignored (no Piece) and the connection stays usable.
		void serve_request(PeerServerConnection& conn, std::span<const std::byte> payload)
		{
			if (payload.size() != static_cast<size_t>(12))
			{
				return;
			}

			const uint32_t index = peer_protocol_detail::read_be32(payload.subspan(0, 4));
			const uint32_t begin = peer_protocol_detail::read_be32(payload.subspan(4, 4));
			const uint32_t length = peer_protocol_detail::read_be32(payload.subspan(8, 4));

			if (static_cast<size_t>(index) >= m_info.piece_count() || length == 0 || length > kMaxBlockSize)
			{
				return;
			}

			const uint64_t piece_size = m_info.piece_size(static_cast<uint64_t>(index));

			if (static_cast<uint64_t>(begin) + static_cast<uint64_t>(length) > piece_size)
			{
				return;
			}

			std::vector<std::byte> block(length);

			if (!m_writer.read_block(index, begin, block))
			{
				return;
			}

			conn.send_piece(index, begin, block);
			m_uploaded_bytes.fetch_add(static_cast<uint64_t>(length));
		}

		TorrentInfo m_info;
		FileWriter m_writer;
		SeedConfig m_config;
		boost::asio::io_context m_io;
		std::unique_ptr<boost::asio::ip::tcp::acceptor> m_acceptor;
		uint16_t m_port = 0;
		std::atomic<bool> m_stop{false};
		std::atomic<uint64_t> m_uploaded_bytes{0};
		mutable std::mutex m_active_mutex;
		std::vector<int> m_active_sockets;
		std::vector<std::thread> m_threads;
};

#endif // SEED_SERVER_HPP
