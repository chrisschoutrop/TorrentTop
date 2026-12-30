#ifndef MOCK_PEER_HPP
#define MOCK_PEER_HPP

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <thread>
#include <utility>
#include <vector>

#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <boost/asio.hpp>

#include "../phase6/MseHandshake.hpp"

#include "PeerProtocol.hpp"

// Hermetic loopback-only fake BitTorrent peer for Phase 3 tests and demos.
// Modeled on phase2/local_test_server.hpp: binds 127.0.0.1:0, serves in a
// background thread, and closes BOTH the acceptor and the active socket in
// the destructor so join() cannot hang (e.g. during Silent mode).

struct MockPeerConfig
{
	enum class HandshakeMode
	{
		Valid,
		WrongProtocol,
		WrongInfoHash,
		Silent
	};

	enum class Misbehavior
	{
		None,
		OversizedPrefix
	};

	HandshakeMode handshake = HandshakeMode::Valid;
	// BEP-3 allows a zero-piece peer to omit the Bitfield; when set, the
	// initial Choke/Unchoke is sent without one.
	bool omit_bitfield = false;
	bool choke_then_unchoke_on_first_request = false;
	// When >= 0, send one Have for this (possibly out-of-range) piece
	// index right after the Bitfield, before the initial Choke/Unchoke.
	int spurious_have_index = -1;
	int corrupt_piece_index = -1;
	// Unused by the mock (pieces are served from `pieces` directly); kept
	// because test_PeerConnection.cpp sets it for parity with TorrentInfo.
	uint64_t piece_length = 0;
	std::vector<std::vector<std::byte>> pieces;
	// Torrent piece index for each entry of `pieces`. Empty means the
	// identity mapping (local index == torrent index), which is what all
	// pre-Phase-6 tests rely on. A non-empty mapping lets a peer hold a
	// subset of a larger torrent: the Bitfield is sized to the largest
	// mapped index + 1 and requests are served by torrent index.
	std::vector<uint32_t> piece_indices;
	Misbehavior misbehavior = Misbehavior::None;
	enum class EncryptionSupport
	{
		PlaintextOnly,
		Mse
	};

	EncryptionSupport encryption = EncryptionSupport::PlaintextOnly;
	// Info hash of the torrent this mock serves. Required in Mse mode:
	// the MSE/PE responder derives its keys from SKEY (the info hash)
	// before the initiator's initial payload data IA can be decrypted,
	// so the responder must know it a priori (as a real seeder does).
	std::array<std::byte, 20> info_hash{};
	bool inject_keepalive_before_piece = false;
	// Sleep this long before each Piece reply (widens race windows and
	// proves pipelining issues multiple requests before draining).
	std::chrono::milliseconds request_delay{0};
	// When >= 0, close each connection after serving this many
	// requests (simulates a peer dropping mid-download, on every
	// reconnect). -1 disables.
	int drop_after_requests = -1;
};

class mock_peer
{
	public:
		explicit mock_peer(MockPeerConfig config)
			: m_config(std::move(config)),
			  m_acceptor(m_io, boost::asio::ip::tcp::endpoint(boost::asio::ip::make_address("127.0.0.1"), 0)),
			  m_port(m_acceptor.local_endpoint().port())
		{
			m_thread = std::thread([this]()
			{
				serve();
			});
		}

		~mock_peer()
		{
			m_stop.store(true);

			{
				// Shut down (not close) the active socket's fd so a parked
				// read_some() in the serve thread wakes up; the serve thread
				// itself closes the socket, so the fd is never double-closed.
				// The acceptor is deliberately NOT closed here: serve() polls
				// accept() on this thread, and closing the acceptor concurrently
				// with accept() is a data race. serve() exits on m_stop within
				// one 5 ms poll cycle and closes the acceptor itself.
				std::lock_guard<std::mutex> lock(m_socket_mutex);

				if (m_active_fd >= 0)
				{
					::shutdown(m_active_fd, SHUT_RDWR);
				}
			}

			if (m_thread.joinable())
			{
				m_thread.join();
			}
		}

		mock_peer(const mock_peer&) = delete;
		mock_peer& operator=(const mock_peer&) = delete;

		uint16_t port() const
		{
			return m_port;
		}

		size_t request_count() const
		{
			return m_request_count.load();
		}

	private:
		void set_active_fd(int fd)
		{
			std::lock_guard<std::mutex> lock(m_socket_mutex);
			m_active_fd = fd;
		}

		void clear_active_fd()
		{
			std::lock_guard<std::mutex> lock(m_socket_mutex);
			m_active_fd = -1;
		}

		void serve()
		{
			// Non-blocking accept: a blocking accept() is not reliably woken by
			// acceptor.close() from another thread on Linux (the thread stays
			// parked in inet_csk_accept), so poll with a short sleep instead and
			// observe m_stop promptly. The destructor shuts down the active
			// socket as a backstop; the acceptor is closed here, on this thread,
			// once the loop exits.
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

				set_active_fd(socket.native_handle());

				try
				{
					handle_connection(socket);
				}
				catch (...)
				{
					// Early client disconnects are expected in negative tests.
				}

				// Clear before close so the destructor cannot shutdown() a
				// closed or reused file descriptor.
				clear_active_fd();
				boost::system::error_code close_ec;
				socket.close(close_ec);
			}

			// Close the acceptor on the serve thread itself, after the accept
			// loop has exited — never concurrently with accept().
			boost::system::error_code close_ec;
			m_acceptor.close(close_ec);
		}

		static bool is_valid_client_protocol(std::span<const std::byte> hs)
		{
			if (hs.size() != kHandshakeLength)
			{
				return false;
			}

			if (static_cast<size_t>(hs[0]) != kProtocolStringLength)
			{
				return false;
			}

			for (size_t i = 0; i < kProtocolStringLength; ++i)
			{
				if (hs[1 + i] != static_cast<std::byte>(kProtocolString[i]))
				{
					return false;
				}
			}

			return true;
		}

		void handle_connection(boost::asio::ip::tcp::socket & socket)
		{
			// Bound every blocking read/write below with 5 s socket timeouts.
			// Boost.Asio has no receive_timeout/send_timeout socket option
			// (verified against Boost 1.90), and its blocking read_some()
			// polls first, so SO_RCVTIMEO/SO_SNDTIMEO set via setsockopt()
			// never fire through the Asio wrappers. The timeouts therefore
			// only take effect on raw ::read()/::write() on the native fd,
			// which is what this function uses. A timeout surfaces as
			// EAGAIN/EWOULDBLOCK and is treated as a clean disconnect
			// (return), never a throw. The destructor's shutdown() of the
			// active fd still wakes a parked ::read() immediately.
			const int fd = socket.native_handle();
			const struct timeval timeout
			{
				5, 0
			};

			if (::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, static_cast<socklen_t>(sizeof(timeout))) != 0 ||
			        ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, static_cast<socklen_t>(sizeof(timeout))) != 0)
			{
				return;
			}

			const auto read_exact = [fd](std::span<std::byte> dst) -> bool
			{
				size_t done = 0;

				while (done < dst.size())
				{
					const ssize_t n = ::read(fd, dst.data() + done, dst.size() - done);

					if (n > 0)
					{
						done += static_cast<size_t>(n);
						continue;
					}

					if (n < 0 && errno == EINTR)
					{
						continue;
					}

					// EOF, timeout (EAGAIN/EWOULDBLOCK), or any other error:
					// clean disconnect.
					return false;
				}

				return true;
			};

			const auto write_all = [fd](std::span<const std::byte> src) -> bool
			{
				size_t done = 0;

				while (done < src.size())
				{
					// MSG_NOSIGNAL: a client that already disconnected
					// must surface as EPIPE, not kill the process with
					// SIGPIPE (Asio's write suppressed it internally).
					const ssize_t n = ::send(fd, src.data() + done, src.size() - done, MSG_NOSIGNAL);

					if (n > 0)
					{
						done += static_cast<size_t>(n);
						continue;
					}

					if (n < 0 && errno == EINTR)
					{
						continue;
					}

					// Timeout (EAGAIN/EWOULDBLOCK) or any other error:
					// clean disconnect.
					return false;
				}

				return true;
			};

			// MSE/PE responder side: when encryption is enabled, run the
			// MSE/PE handshake first and take the BitTorrent handshake
			// from the initiator's initial payload data IA. The payload
			// stream then uses the continued RC4 streams (no
			// reinitialization). PlaintextOnly keeps the existing
			// behaviour byte-for-byte.
			std::optional<Rc4> send_stream;
			std::optional<Rc4> receive_stream;
			std::array<std::byte, kHandshakeLength> client_hs{};

			if (m_config.encryption == MockPeerConfig::EncryptionSupport::Mse)
			{
				try
				{
					const auto [session, initial_data] = mse_responder_handshake(m_config.info_hash,
					                                     [write_all](std::span<const std::byte> data)
					{
						return write_all(data);
					},
					[read_exact](std::span<std::byte> data)
					{
						return read_exact(data);
					});

					if (initial_data.size() != kHandshakeLength || !is_valid_client_protocol(initial_data))
					{
						return;
					}

					for (size_t i = 0; i < kHandshakeLength; ++i)
					{
						client_hs[i] = initial_data[i];
					}

					if (session.encrypted)
					{
						send_stream = session.send_stream;
						receive_stream = session.receive_stream;
					}
				}
				catch (...)
				{
					return;
				}
			}
			else
			{
				if (!read_exact(client_hs))
				{
					return;
				}

				if (!is_valid_client_protocol(client_hs))
				{
					return;
				}
			}

			// Payload-stream wrappers: encrypt/decrypt in place with the
			// continued RC4 streams when negotiated, otherwise pass
			// through to the raw socket helpers.
			const auto read_frame = [&read_exact, &receive_stream](std::span<std::byte> dst) -> bool
			{
				if (!read_exact(dst))
				{
					return false;
				}

				if (receive_stream.has_value())
				{
					receive_stream->crypt(dst);
				}

				return true;
			};

			const auto write_frame = [&write_all, &send_stream](std::span<const std::byte> src) -> bool
			{
				if (send_stream.has_value())
				{
					std::vector<std::byte> encrypted(src.begin(), src.end());
					send_stream->crypt(encrypted);
					return write_all(encrypted);
				}

				return write_all(src);
			};

			if (m_config.handshake == MockPeerConfig::HandshakeMode::Silent)
			{
				// Keep the socket open without responding until client timeout or shutdown.
				std::array<std::byte, 16> sink{};

				while (!m_stop.load())
				{
					const ssize_t n = ::read(fd, sink.data(), sink.size());

					if (n > 0)
					{
						continue;
					}

					if (n < 0 && errno == EINTR)
					{
						continue;
					}

					break;
				}

				return;
			}

			std::array<std::byte, 20> info_hash{};
			const size_t info_offset = 1 + kProtocolStringLength + static_cast<size_t>(8);

			for (size_t i = 0; i < static_cast<size_t>(20); ++i)
			{
				info_hash[i] = client_hs[info_offset + i];
			}

			std::vector<std::byte> reply_hs = build_handshake(info_hash, make_peer_id());

			if (m_config.handshake == MockPeerConfig::HandshakeMode::WrongProtocol)
			{
				reply_hs[5] ^= std::byte{0x01};
			}
			else if (m_config.handshake == MockPeerConfig::HandshakeMode::WrongInfoHash)
			{
				reply_hs[info_offset] ^= std::byte{0x01};
			}

			if (!write_frame(reply_hs))
			{
				return;
			}

			if (m_config.handshake != MockPeerConfig::HandshakeMode::Valid)
			{
				return;
			}

			if (m_config.misbehavior == MockPeerConfig::Misbehavior::OversizedPrefix)
			{
				std::vector<std::byte> prefix;
				peer_protocol_detail::append_be32(prefix, 0x7FFFFFFFu);

				if (!write_frame(prefix))
				{
					return;
				}

				return;
			}

			if (!m_config.omit_bitfield)
			{
				const size_t bit_count = m_config.piece_indices.empty() ? m_config.pieces.size() : static_cast<size_t>(*std::max_element(m_config.piece_indices.begin(), m_config.piece_indices.end())) + static_cast<size_t>(1);
				BitField bf(bit_count);

				for (size_t i = 0; i < m_config.pieces.size(); ++i)
				{
					bf.set_bit(m_config.piece_indices.empty() ? i : static_cast<size_t>(m_config.piece_indices[i]));
				}

				const std::vector<std::byte> bf_frame = encode_message(MsgId::Bitfield, bf.to_bytes());

				if (!write_frame(bf_frame))
				{
					return;
				}
			}

			if (m_config.spurious_have_index >= 0)
			{
				std::vector<std::byte> have_payload;
				peer_protocol_detail::append_be32(have_payload, static_cast<uint32_t>(m_config.spurious_have_index));
				const std::vector<std::byte> have_frame = encode_message(MsgId::Have, have_payload);

				if (!write_frame(have_frame))
				{
					return;
				}
			}

			bool choked = m_config.choke_then_unchoke_on_first_request;

			if (choked)
			{
				const std::vector<std::byte> choke_frame = encode_message(MsgId::Choke, {});

				if (!write_frame(choke_frame))
				{
					return;
				}
			}
			else
			{
				const std::vector<std::byte> unchoke_frame = encode_message(MsgId::Unchoke, {});

				if (!write_frame(unchoke_frame))
				{
					return;
				}
			}

			size_t connection_requests = 0;

			while (!m_stop.load())
			{
				std::array<std::byte, 4> len_buf{};

				if (!read_frame(len_buf))
				{
					break;
				}

				const uint32_t msg_len = peer_protocol_detail::read_be32(len_buf);

				if (msg_len == 0)
				{
					continue; // keep-alive
				}

				if (msg_len > kMaxMessageLength)
				{
					break;
				}

				std::vector<std::byte> frame;
				frame.resize(static_cast<size_t>(4) + static_cast<size_t>(msg_len));

				for (size_t i = 0; i < static_cast<size_t>(4); ++i)
				{
					frame[i] = len_buf[i];
				}

				if (!read_frame(std::span<std::byte>(frame).subspan(4, static_cast<size_t>(msg_len))))
				{
					break;
				}

				const WireMessage msg = decode_message(frame);

				if (msg.id == MsgId::Cancel)
				{
					continue;
				}

				if (msg.id == MsgId::Request)
				{
					if (msg.payload.size() != static_cast<size_t>(12))
					{
						continue;
					}

					const size_t req_num = m_request_count.fetch_add(1);

					// Intentional: unchoke on the first Request so the choke/unchoke test can proceed.
					if (req_num == 0 && choked)
					{
						const std::vector<std::byte> unchoke_frame = encode_message(MsgId::Unchoke, {});

						if (!write_frame(unchoke_frame))
						{
							return;
						}

						choked = false;
					}

					const std::span<const std::byte> p(msg.payload);
					const uint32_t index = peer_protocol_detail::read_be32(p.subspan(0, 4));
					const uint32_t begin = peer_protocol_detail::read_be32(p.subspan(4, 4));
					const uint32_t req_len = peer_protocol_detail::read_be32(p.subspan(8, 4));

					// Resolve the torrent index to a local piece slot.
					size_t local_index = index;

					if (!m_config.piece_indices.empty())
					{
						const auto it = std::find(m_config.piece_indices.begin(), m_config.piece_indices.end(), index);

						if (it == m_config.piece_indices.end())
						{
							continue;
						}

						local_index = static_cast<size_t>(it - m_config.piece_indices.begin());
					}
					else if (index >= m_config.pieces.size())
					{
						continue;
					}

					const std::vector<std::byte>& piece = m_config.pieces[local_index];

					if (begin > piece.size())
					{
						continue;
					}

					const size_t remaining = piece.size() - static_cast<size_t>(begin);
					const size_t to_send = std::min(static_cast<size_t>(req_len), remaining);

					if (m_config.request_delay.count() > 0)
					{
						std::this_thread::sleep_for(m_config.request_delay);
					}

					if (m_config.inject_keepalive_before_piece)
					{
						const std::array<std::byte, 4> keepalive{std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0}};

						if (!write_frame(keepalive))
						{
							return;
						}
					}

					std::vector<std::byte> piece_payload;
					piece_payload.reserve(static_cast<size_t>(8) + to_send);
					peer_protocol_detail::append_be32(piece_payload, index);
					peer_protocol_detail::append_be32(piece_payload, begin);

					for (size_t i = 0; i < to_send; ++i)
					{
						std::byte b = piece[static_cast<size_t>(begin) + i];

						if (static_cast<int>(index) == m_config.corrupt_piece_index && i == 0)
						{
							b ^= std::byte{0xFF};
						}

						piece_payload.push_back(b);
					}

					const std::vector<std::byte> piece_frame = encode_message(MsgId::Piece, piece_payload);

					if (!write_frame(piece_frame))
					{
						return;
					}

					// Drop the connection after the configured number
					// of requests served on this connection, simulating
					// a peer that goes away mid-download (on every
					// reconnect, so a retrying client sees it again).
					++connection_requests;

					if (m_config.drop_after_requests >= 0 &&
					        static_cast<int>(connection_requests) >= m_config.drop_after_requests)
					{
						return;
					}
				}
			}
		}

		MockPeerConfig m_config;
		boost::asio::io_context m_io;
		boost::asio::ip::tcp::acceptor m_acceptor;
		uint16_t m_port = 0;
		std::atomic<bool> m_stop{false};
		std::atomic<size_t> m_request_count{0};
		std::mutex m_socket_mutex;
		// Native fd of the currently handled socket, kept only so the
		// destructor can shutdown() it and unblock a parked read_some()
		// before join(). The serve thread closes the socket itself.
		int m_active_fd = -1;
		std::thread m_thread;
};

#endif // MOCK_PEER_HPP