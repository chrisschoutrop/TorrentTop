#ifndef PEER_SERVER_CONNECTION_HPP
#define PEER_SERVER_CONNECTION_HPP

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <boost/asio.hpp>

#if defined(__unix__) || defined(__APPLE__)
#include <poll.h>
#include <sys/socket.h>
#endif

#include "MseHandshake.hpp"

#include "../phase3/PeerConnection.hpp"
#include "../phase3/PeerProtocol.hpp"

// Server-side counterpart of PeerConnection: wraps an accepted
// boost::asio::ip::tcp::socket (moved in by the accept loop) and speaks
// the same BEP-3 wire protocol. The deadline pattern mirrors the Unix
// poll(2) path of PeerConnection; on non-Unix platforms the constructor
// throws #6a5a01 (the Asio steady_timer path is not mirrored here).
class PeerServerConnection
{
	public:
		explicit PeerServerConnection(boost::asio::ip::tcp::socket socket, PeerConfig config = {})
			: m_socket(std::move(socket)), m_config(std::move(config))
		{
#if !defined(__unix__) && !defined(__APPLE__)
			throw std::runtime_error("#6a5a01: PeerServerConnection is only supported on Unix platforms");
#endif
			boost::system::error_code ec;
			m_socket.non_blocking(true, ec);

			if (ec)
			{
				close();
				throw std::runtime_error("#6a5a02: failed to set accepted socket non-blocking");
			}
		}

		~PeerServerConnection()
		{
			close();
		}

		PeerServerConnection(const PeerServerConnection&) = delete;
		PeerServerConnection& operator=(const PeerServerConnection&) = delete;

		// The socket keeps referencing the io_context it was accepted
		// on (the SeedServer's), which outlives every handler thread;
		// the connection deliberately owns no io_context of its own.
		PeerServerConnection(PeerServerConnection&& other) noexcept
			: m_socket(std::move(other.m_socket)), m_config(std::move(other.m_config)), m_remote_peer_id(std::move(other.m_remote_peer_id)), m_send_stream(std::move(other.m_send_stream)), m_receive_stream(std::move(other.m_receive_stream))
		{
			other.close();
		}

		PeerServerConnection& operator=(PeerServerConnection&& other) noexcept
		{
			if (this != &other)
			{
				close();
				m_socket = std::move(other.m_socket);
				m_config = std::move(other.m_config);
				m_remote_peer_id = std::move(other.m_remote_peer_id);
				m_send_stream = std::move(other.m_send_stream);
				m_receive_stream = std::move(other.m_receive_stream);
				other.close();
			}

			return *this;
		}

		// Detects MSE/PE vs plaintext by peeking at the first incoming
		// byte: 0x13 (the plaintext handshake's pstrlen) runs the
		// plaintext handshake; anything else is treated as the start of
		// a Diffie-Hellman public key and runs the MSE/PE responder
		// side. A malformed prefix that matches neither is rejected
		// with #6c4a01.
		void handshake(const std::array<std::byte, 20>& info_hash, const std::string& peer_id)
		{
			std::array<std::byte, 1> first{};
			read_exact_raw(first);

			if (static_cast<uint8_t>(first[0]) == kProtocolStringLength)
			{
				std::array<std::byte, kHandshakeLength> reply{};
				reply[0] = first[0];
				read_exact_raw(std::span<std::byte>(reply).subspan(1));

				const RemoteHandshake remote = parse_handshake(reply, info_hash);
				m_remote_peer_id = remote.peer_id;

				const std::vector<std::byte> hs = build_handshake(info_hash, peer_id);
				write_exact(hs);
				return;
			}

			// MSE/PE responder side: the peeked byte is the first byte
			// of Ya. Feed it back through a one-byte prefix reader so
			// the handshake sees the full stream.
			std::array<std::byte, 1> prefix = first;
			bool prefix_consumed = false;
			const auto read_with_prefix = [this, &prefix, &prefix_consumed](std::span<std::byte> dst) -> void
			{
				if (!prefix_consumed && !dst.empty())
				{
					dst[0] = prefix[0];
					prefix_consumed = true;

					if (dst.size() > 1)
					{
						read_exact_raw(std::span<std::byte>(dst).subspan(1));
					}

					return;
				}

				read_exact_raw(dst);
			};

			const auto [session, initial_data] = mse_responder_handshake(info_hash,
			                                     [this](std::span<const std::byte> data)
			{
				write_exact_raw(data);
			},
			read_with_prefix);

			if (initial_data.size() != kHandshakeLength)
			{
				close();
				throw std::runtime_error("#6c4a01: MSE/PE initial payload data is not a BitTorrent handshake");
			}

			const RemoteHandshake remote = parse_handshake(initial_data, info_hash);
			m_remote_peer_id = remote.peer_id;

			if (session.encrypted)
			{
				m_send_stream = session.send_stream;
				m_receive_stream = session.receive_stream;
			}

			const std::vector<std::byte> hs = build_handshake(info_hash, peer_id);
			write_exact(hs);
		}

		const std::string& remote_peer_id() const
		{
			return m_remote_peer_id;
		}

		std::optional<WireMessage> receive_message()
		{
			std::array<std::byte, 4> len_buf{};
			read_exact(len_buf);

			const uint32_t declared = peer_protocol_detail::read_be32(len_buf);

			if (declared == 0)
			{
				return std::nullopt; // keep-alive
			}

			if (declared > kMaxMessageLength)
			{
				close();
				throw std::runtime_error("#6a5a03: peer sent oversized message length prefix");
			}

			std::vector<std::byte> frame;
			frame.resize(static_cast<size_t>(4) + static_cast<size_t>(declared));

			for (size_t i = 0; i < static_cast<size_t>(4); ++i)
			{
				frame[i] = len_buf[i];
			}

			read_exact(std::span<std::byte>(frame.data() + 4, static_cast<size_t>(declared)));
			return decode_message(frame);
		}

		// Waits until the given absolute deadline for one message.
		// Returns the message, or nullopt when the peer sent a
		// keep-alive. Returns std::nullopt with `timed_out` set when
		// the deadline expires with no data; the socket is left open
		// so the caller can send a keep-alive and retry. Throws on
		// disconnect or protocol errors.
		std::optional<WireMessage> try_receive_message(std::chrono::steady_clock::time_point deadline, bool& timed_out)
		{
			timed_out = false;

			if (!wait_readable(deadline))
			{
				timed_out = true;
				return std::nullopt;
			}

			std::array<std::byte, 4> len_buf{};
			read_exact(len_buf, deadline);

			const uint32_t declared = peer_protocol_detail::read_be32(len_buf);

			if (declared == 0)
			{
				return std::nullopt; // keep-alive
			}

			if (declared > kMaxMessageLength)
			{
				close();
				throw std::runtime_error("#075580: peer sent oversized message length prefix");
			}

			std::vector<std::byte> frame;
			frame.resize(static_cast<size_t>(4) + static_cast<size_t>(declared));

			for (size_t i = 0; i < static_cast<size_t>(4); ++i)
			{
				frame[i] = len_buf[i];
			}

			read_exact(std::span<std::byte>(frame.data() + 4, static_cast<size_t>(declared)), deadline);
			return decode_message(frame);
		}

		static void send_message(boost::asio::ip::tcp::socket& socket, std::chrono::milliseconds timeout, MsgId id, std::span<const std::byte> payload)
		{
			const std::vector<std::byte> frame = encode_message(id, payload);
			write_exact(socket, timeout, frame);
		}

		// Writes a zero-length keep-alive frame directly: encode_message()
		// rejects zero-length frames, so the four zero bytes are written raw.
		static void send_keepalive(boost::asio::ip::tcp::socket& socket, std::chrono::milliseconds timeout)
		{
			const std::array<std::byte, 4> frame{};
			write_exact(socket, timeout, frame);
		}

		void send_message(MsgId id, std::span<const std::byte> payload)
		{
			std::vector<std::byte> frame = encode_message(id, payload);

			if (m_send_stream.has_value())
			{
				m_send_stream->crypt(frame);
			}

			write_exact(m_socket, m_config.timeout, frame);
		}

		void send_keepalive()
		{
			std::array<std::byte, 4> frame{};

			if (m_send_stream.has_value())
			{
				m_send_stream->crypt(frame);
			}

			write_exact(m_socket, m_config.timeout, frame);
		}

		void send_choke()
		{
			send_message(MsgId::Choke, {});
		}

		void send_unchoke()
		{
			send_message(MsgId::Unchoke, {});
		}

		void send_interested(bool interested)
		{
			send_message(interested ? MsgId::Interested : MsgId::NotInterested, {});
		}

		void send_have(uint32_t piece_index)
		{
			std::vector<std::byte> payload;
			peer_protocol_detail::append_be32(payload, piece_index);
			send_message(MsgId::Have, payload);
		}

		void send_bitfield(const BitField& bf)
		{
			const std::vector<std::byte> bytes = bf.to_bytes();
			send_message(MsgId::Bitfield, bytes);
		}

		void send_request(uint32_t index, uint32_t offset, uint32_t length)
		{
			if (length == 0 || length > kMaxBlockSize)
			{
				throw std::invalid_argument("#9a3c89: request block length must be in 1..16384");
			}

			std::vector<std::byte> payload;
			payload.reserve(static_cast<size_t>(12));
			peer_protocol_detail::append_be32(payload, index);
			peer_protocol_detail::append_be32(payload, offset);
			peer_protocol_detail::append_be32(payload, length);
			send_message(MsgId::Request, payload);
		}

		void send_piece(uint32_t index, uint32_t begin, std::span<const std::byte> block)
		{
			std::vector<std::byte> payload;
			payload.reserve(static_cast<size_t>(8) + block.size());
			peer_protocol_detail::append_be32(payload, index);
			peer_protocol_detail::append_be32(payload, begin);
			payload.insert(payload.end(), block.begin(), block.end());
			send_message(MsgId::Piece, payload);
		}

		void send_cancel(uint32_t index, uint32_t offset, uint32_t length)
		{
			std::vector<std::byte> payload;
			payload.reserve(static_cast<size_t>(12));
			peer_protocol_detail::append_be32(payload, index);
			peer_protocol_detail::append_be32(payload, offset);
			peer_protocol_detail::append_be32(payload, length);
			send_message(MsgId::Cancel, payload);
		}

		void close()
		{
			if (m_socket.is_open())
			{
				boost::system::error_code ec;
				m_socket.close(ec);
			}
		}

	private:
		std::chrono::steady_clock::time_point operation_deadline() const
		{
			return std::chrono::steady_clock::now() + m_config.timeout;
		}

#if defined(__unix__) || defined(__APPLE__)
		// Polls for readability until the deadline. Returns false on
		// expiry without closing the socket (unlike wait_for_fd), so
		// the caller can send a keep-alive and retry.
		bool wait_readable(std::chrono::steady_clock::time_point deadline)
		{
			const int fd = m_socket.native_handle();
			struct pollfd pfd {};
			pfd.fd = fd;
			pfd.events = POLLIN;

			while (true)
			{
				const auto remaining = deadline - std::chrono::steady_clock::now();

				if (remaining <= std::chrono::milliseconds(0))
				{
					return false;
				}

				int64_t timeout_ms = std::chrono::duration_cast<std::chrono::milliseconds>(remaining).count();

				if (timeout_ms <= 0)
				{
					timeout_ms = 1; // sub-millisecond remainder: poll once briefly
				}

				timeout_ms = std::clamp<int64_t>(timeout_ms, 0, std::numeric_limits<int>::max());
				const int rc = ::poll(&pfd, 1, static_cast<int>(timeout_ms));

				if (rc == 0)
				{
					return false;
				}

				if (rc < 0)
				{
					if (errno == EINTR)
					{
						continue; // retry until the deadline expires
					}

					close();
					throw std::runtime_error("#6a5a04: poll() failed on peer socket");
				}

				return true;
			}
		}

		static void wait_for_fd(boost::asio::ip::tcp::socket& socket, short events, std::chrono::steady_clock::time_point deadline, const char* timeout_err)
		{
			const int fd = socket.native_handle();
			struct pollfd pfd {};
			pfd.fd = fd;
			pfd.events = events;

			while (true)
			{
				const auto remaining = deadline - std::chrono::steady_clock::now();

				if (remaining <= std::chrono::milliseconds(0))
				{
					boost::system::error_code close_ec;
					socket.close(close_ec);
					throw std::runtime_error(timeout_err);
				}

				int64_t timeout_ms = std::chrono::duration_cast<std::chrono::milliseconds>(remaining).count();

				if (timeout_ms <= 0)
				{
					timeout_ms = 1; // sub-millisecond remainder: poll once briefly
				}

				timeout_ms = std::clamp<int64_t>(timeout_ms, 0, std::numeric_limits<int>::max());
				const int rc = ::poll(&pfd, 1, static_cast<int>(timeout_ms));

				if (rc == 0)
				{
					boost::system::error_code close_ec;
					socket.close(close_ec);
					throw std::runtime_error(timeout_err);
				}

				if (rc < 0)
				{
					if (errno == EINTR)
					{
						continue; // retry until the deadline expires
					}

					boost::system::error_code close_ec;
					socket.close(close_ec);
					throw std::runtime_error("#21d695: poll() failed on peer socket");
				}

				return;
			}
		}

		void read_exact_raw(std::span<std::byte> dst)
		{
			read_exact_raw(dst, operation_deadline());
		}

		void read_exact_raw(std::span<std::byte> dst, std::chrono::steady_clock::time_point deadline)
		{
			size_t total = 0;

			while (total < dst.size())
			{
				wait_for_fd(m_socket, POLLIN, deadline, "#6a5a05: peer read timed out");
				boost::system::error_code ec;
				const size_t n = m_socket.read_some(boost::asio::buffer(dst.data() + total, dst.size() - total), ec);

				if (ec == boost::asio::error::would_block || ec == boost::asio::error::try_again)
				{
					continue; // spurious wakeup: retry until the deadline expires
				}

				if (ec || n == 0)
				{
					close();
					throw std::runtime_error("#6a5a06: peer connection closed during read");
				}

				total += n;
			}
		}

		static void write_exact(boost::asio::ip::tcp::socket& socket, std::chrono::milliseconds timeout, std::span<const std::byte> src)
		{
			const auto deadline = std::chrono::steady_clock::now() + timeout;
			size_t total = 0;

			while (total < src.size())
			{
				wait_for_fd(socket, POLLOUT, deadline, "#6a5a07: peer write timed out");
				boost::system::error_code ec;
				const size_t n = socket.write_some(boost::asio::buffer(src.data() + total, src.size() - total), ec);

				if (ec == boost::asio::error::would_block || ec == boost::asio::error::try_again)
				{
					continue; // spurious wakeup: retry until the deadline expires
				}

				if (ec || n == 0)
				{
					boost::system::error_code close_ec;
					socket.close(close_ec);
					throw std::runtime_error("#6a5a08: peer connection closed during write");
				}

				total += n;
			}
		}

		void write_exact_raw(std::span<const std::byte> src)
		{
			write_exact(m_socket, m_config.timeout, src);
		}

		// Payload-stream I/O: when MSE/PE negotiated RC4, the continued
		// streams (already past their 1024-byte drop) transform the data
		// in place before/after the raw socket transfer. When no streams
		// are installed, these are byte-for-byte the raw operations.
		void read_exact(std::span<std::byte> dst)
		{
			read_exact_raw(dst);

			if (m_receive_stream.has_value())
			{
				m_receive_stream->crypt(dst);
			}
		}

		void read_exact(std::span<std::byte> dst, std::chrono::steady_clock::time_point deadline)
		{
			read_exact_raw(dst, deadline);

			if (m_receive_stream.has_value())
			{
				m_receive_stream->crypt(dst);
			}
		}

		void write_exact(std::span<const std::byte> src)
		{
			if (m_send_stream.has_value())
			{
				std::vector<std::byte> encrypted(src.begin(), src.end());
				m_send_stream->crypt(encrypted);
				write_exact_raw(encrypted);
			}
			else
			{
				write_exact_raw(src);
			}
		}
#endif

		boost::asio::ip::tcp::socket m_socket;
		PeerConfig m_config;
		std::string m_remote_peer_id;
		// MSE/PE payload streams, installed by handshake() when RC4 was
		// negotiated. Empty for plaintext connections.
		std::optional<Rc4> m_send_stream;
		std::optional<Rc4> m_receive_stream;
};

#endif // PEER_SERVER_CONNECTION_HPP
