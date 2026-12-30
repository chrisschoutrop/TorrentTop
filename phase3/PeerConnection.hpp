#ifndef PEER_CONNECTION_HPP
#define PEER_CONNECTION_HPP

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

#if defined(__linux__)
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#endif

#include "../phase6/MseHandshake.hpp"

#include "PeerProtocol.hpp"

// Synchronous single-peer TCP client over Boost.Asio.
// Deadline pattern follows phase2/HttpTransport.hpp: poll(2) per-operation
// deadlines on unix, Asio steady_timer elsewhere.

enum class EncryptionMode
{
	Disabled,
	Preferred,
	Required
};

struct PeerConfig
{
	// Per-operation deadline (connect / each read_exact / each write_exact).
	std::chrono::milliseconds timeout{5000};
	// Idle deadline for receive_message() while waiting for the next
	// message (e.g. while choked or waiting for an Unchoke). 0 (or
	// negative) falls back to `timeout`. A peer that sends nothing
	// for this long is dropped with #a13e7b instead of being waited
	// on indefinitely; real peers send keep-alives every ~120 s.
	std::chrono::milliseconds idle_timeout{0};
	// Overall deadline for the whole connection, measured from connect().
	// 0 (or negative) disables it; when set, every per-operation deadline is
	// clamped to it so a peer trickling bytes cannot keep the connection
	// alive indefinitely.
	std::chrono::milliseconds overall_timeout{0};
	bool allow_private_peers = false;
	std::vector<std::string> local_ips{};
	uint16_t listen_port = 0;
	// Peer id sent in the handshake. Empty falls back to make_peer_id().
	std::string peer_id{};
	// MSE/PE protocol encryption. Disabled keeps the plaintext-only
	// behaviour byte-for-byte; Preferred falls back to plaintext when
	// the peer does not support encryption; Required throws instead.
	EncryptionMode encryption = EncryptionMode::Disabled;
};

inline std::vector<std::string> collect_local_ips()
{
#if defined(__linux__)
	std::vector<std::string> ips;
	struct ifaddrs* ifaddr = nullptr;

	if (::getifaddrs(&ifaddr) != 0 || ifaddr == nullptr)
	{
		return ips;
	}

	for (struct ifaddrs * ifa = ifaddr; ifa != nullptr; ifa = ifa->ifa_next)
	{
		if (ifa->ifa_addr == nullptr)
		{
			continue;
		}

		const int family = ifa->ifa_addr->sa_family;

		if (family == AF_INET)
		{
			char host[INET_ADDRSTRLEN] {};
			const auto* sa_in = reinterpret_cast<const struct sockaddr_in*>(ifa->ifa_addr);

			if (::inet_ntop(AF_INET, &sa_in->sin_addr, host, sizeof(host)) != nullptr)
			{
				ips.emplace_back(host);
			}
		}
		else if (family == AF_INET6)
		{
			char host[INET6_ADDRSTRLEN] {};
			const auto* sa_in6 = reinterpret_cast<const struct sockaddr_in6*>(ifa->ifa_addr);

			if (::inet_ntop(AF_INET6, &sa_in6->sin6_addr, host, sizeof(host)) != nullptr)
			{
				ips.emplace_back(host);
			}
		}
	}

	::freeifaddrs(ifaddr);
	return ips;
#else
	return {};
#endif
}

class PeerConnection
{
	public:
		explicit PeerConnection(PeerConfig config = {})
			: m_config(std::move(config)), m_socket(m_io)
		{
		}

		~PeerConnection()
		{
			close();
		}

		PeerConnection(const PeerConnection&) = delete;
		PeerConnection& operator=(const PeerConnection&) = delete;

		static bool is_private_or_loopback(const std::string& ip)
		{
			boost::system::error_code ec;
			const boost::asio::ip::address addr = boost::asio::ip::make_address(ip, ec);

			if (ec)
			{
				// Non-literal hostnames / unparseable strings are treated as private.
				return true;
			}

			if (addr.is_v6())
			{
				const boost::asio::ip::address_v6 v6 = addr.to_v6();

				if (v6.is_v4_mapped())
				{
					const boost::asio::ip::address_v4 mapped = boost::asio::ip::make_address_v4(boost::asio::ip::v4_mapped, v6);
					return is_private_v4(mapped);
				}

				if (v6.is_loopback())
				{
					return true; // ::1
				}

				if (v6.is_unspecified())
				{
					return true; // ::
				}

				if (v6.is_multicast())
				{
					return true; // ff00::/8
				}

				const auto bytes = v6.to_bytes();

				// fc00::/7 (ULA)
				if ((bytes[0] & 0xFEu) == 0xFCu)
				{
					return true;
				}

				// fe80::/10 (link-local)
				if (bytes[0] == 0xFEu && (bytes[1] & 0xC0u) == 0x80u)
				{
					return true;
				}

				return false;
			}

			return is_private_v4(addr.to_v4());
		}

		static bool is_self_connect(const std::string& ip, uint16_t port, const std::vector<std::string>& local_ips, uint16_t listen_port)
		{
			if (listen_port == 0 || port != listen_port)
			{
				return false;
			}

			const std::optional<boost::asio::ip::address> target = normalize_address(ip);

			if (!target.has_value())
			{
				return false;
			}

			return std::any_of(local_ips.begin(), local_ips.end(), [&target](const std::string & local_ip)
			{
				const std::optional<boost::asio::ip::address> candidate = normalize_address(local_ip);
				return candidate.has_value() && *candidate == *target;
			});
		}

		void connect(const std::string& ip, uint16_t port)
		{
			boost::system::error_code ec;
			const boost::asio::ip::address addr = boost::asio::ip::make_address(ip, ec);

			if (ec)
			{
				throw std::invalid_argument("#3c6f9a: invalid peer IP literal");
			}

			if (!m_config.allow_private_peers && is_private_or_loopback(ip))
			{
				throw std::invalid_argument("#1a4b7c: refusing connection to private or loopback peer");
			}

			if (is_self_connect(ip, port, m_config.local_ips, m_config.listen_port))
			{
				throw std::invalid_argument("#2d5e8f: refusing self-connect to local listen address");
			}

			// close() resets m_deadline, so it must run before the
			// deadline is armed below.
			close();

			// Arm the overall deadline only once the checks above have
			// passed, so a rejected connect() leaves no stale deadline
			// behind for a later handshake()/receive_message().
			m_deadline = std::chrono::steady_clock::time_point::max();

			if (m_config.overall_timeout.count() > 0)
			{
				m_deadline = std::chrono::steady_clock::now() + m_config.overall_timeout;
			}

			const boost::asio::ip::tcp::endpoint endpoint(addr, port);
			connect_with_timeout(endpoint);
			m_last_ip = ip;
			m_last_port = port;
		}

		void handshake(const std::array<std::byte, 20>& info_hash)
		{
			handshake(info_hash, m_config.peer_id.empty() ? make_peer_id() : m_config.peer_id);
		}

		void handshake(const std::array<std::byte, 20>& info_hash, const std::string& peer_id)
		{
			const std::vector<std::byte> hs = build_handshake(info_hash, peer_id);

			if (m_config.encryption == EncryptionMode::Disabled)
			{
				plaintext_handshake(info_hash, hs);
				return;
			}

			// MSE/PE runs before the BitTorrent handshake on the raw TCP
			// stream; the BitTorrent handshake is carried as the
			// initiator's initial payload data IA in step 3.
			MseSession session;

			try
			{
				session = mse_initiator_handshake(info_hash, hs,
				                                  [this](std::span<const std::byte> data)
				{
					write_exact_raw(data);
				},
				[this](std::span<std::byte> data)
				{
					read_exact_raw(data);
				});
			}
			catch (...)
			{
				// A plaintext-only peer drops the connection when it sees
				// the DH public key instead of a handshake. Preferred
				// falls back to a plaintext handshake on a fresh
				// connection; Required fails with a dedicated code.
				if (m_config.encryption == EncryptionMode::Required)
				{
					close();
					throw std::runtime_error("#6c2a07: peer declined MSE/PE encryption but EncryptionMode::Required");
				}

				if (m_last_ip.empty())
				{
					throw;
				}

				connect(m_last_ip, m_last_port);
				plaintext_handshake(info_hash, hs);
				return;
			}

			if (!session.encrypted && m_config.encryption == EncryptionMode::Required)
			{
				close();
				throw std::runtime_error("#6c2a08: peer negotiated plaintext but EncryptionMode::Required");
			}

			if (session.encrypted)
			{
				m_send_stream = session.send_stream;
				m_receive_stream = session.receive_stream;
			}

			// The responder's BitTorrent handshake arrives on the payload
			// stream (encrypted when negotiated, plaintext otherwise).
			std::array<std::byte, kHandshakeLength> reply{};
			read_exact(reply);

			const RemoteHandshake remote = parse_handshake(reply, info_hash);
			m_remote_peer_id = remote.peer_id;
		}

		void plaintext_handshake(const std::array<std::byte, 20>& info_hash, const std::vector<std::byte>& hs)
		{
			write_exact(hs);

			std::array<std::byte, kHandshakeLength> reply{};
			read_exact(reply);

			const RemoteHandshake remote = parse_handshake(reply, info_hash);
			m_remote_peer_id = remote.peer_id;
		}

		const std::string& remote_peer_id() const
		{
			return m_remote_peer_id;
		}

		std::optional<WireMessage> receive_message()
		{
			return receive_message_impl(m_config.idle_timeout.count() > 0 ? m_config.idle_timeout : m_config.timeout);
		}

		// Reads one message, waiting up to `idle_timeout` for the first
		// byte of the length prefix. Once the prefix has arrived the
		// payload is read with the regular per-operation timeout, so a
		// peer trickling a large Piece cannot stretch the idle wait.
		std::optional<WireMessage> receive_message_impl(std::chrono::milliseconds idle_timeout)
		{
			std::array<std::byte, 4> len_buf{};
			read_exact_idle(len_buf, idle_timeout);

			const uint32_t declared = peer_protocol_detail::read_be32(len_buf);

			if (declared == 0)
			{
				return std::nullopt; // keep-alive
			}

			if (declared > kMaxMessageLength)
			{
				close();
				throw std::runtime_error("#4e7a1b: peer sent oversized message length prefix");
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

		void send_message(MsgId id, std::span<const std::byte> payload)
		{
			const std::vector<std::byte> frame = encode_message(id, payload);
			write_exact(frame);
		}

		// Writes a zero-length keep-alive frame directly: encode_message()
		// rejects zero-length frames, so the four zero bytes are written raw.
		void send_keepalive()
		{
			const std::array<std::byte, 4> frame{};
			write_exact(frame);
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
				throw std::invalid_argument("#5f8b2c: request block length must be in 1..16384");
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

			m_deadline = std::chrono::steady_clock::time_point::max();
		}

	private:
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

		// Like read_exact(), but the first byte is waited on for up to
		// `idle_timeout` (clamped to the overall deadline); the rest
		// of the buffer uses the regular per-operation timeout.
		void read_exact_idle(std::span<std::byte> dst, std::chrono::milliseconds idle_timeout)
		{
			const auto deadline = std::chrono::steady_clock::now() + idle_timeout;

			if (m_deadline != std::chrono::steady_clock::time_point::max() && deadline > m_deadline)
			{
				read_exact_raw(dst, m_deadline);
			}
			else
			{
				read_exact_raw(dst, deadline);
			}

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

		// Per-operation deadline clamped to the overall connection deadline
		// (if enabled). Throws #7e702b when the overall deadline has passed.
		std::chrono::steady_clock::time_point operation_deadline()
		{
			const auto deadline = std::chrono::steady_clock::now() + m_config.timeout;

			if (deadline < m_deadline)
			{
				return deadline;
			}

			if (m_deadline != std::chrono::steady_clock::time_point::max() &&
			        std::chrono::steady_clock::now() >= m_deadline)
			{
				close();
				throw std::runtime_error("#6ef9b8: peer connection overall deadline exceeded before operation started");
			}

			return m_deadline;
		}

		// Parses an IP literal, unwrapping v4-mapped IPv6 addresses to IPv4 so
		// that e.g. "::ffff:127.0.0.1" and "127.0.0.1" compare equal.
		static std::optional<boost::asio::ip::address> normalize_address(const std::string& ip)
		{
			boost::system::error_code ec;
			const boost::asio::ip::address addr = boost::asio::ip::make_address(ip, ec);

			if (ec)
			{
				return std::nullopt;
			}

			if (addr.is_v6() && addr.to_v6().is_v4_mapped())
			{
				return boost::asio::ip::make_address_v4(boost::asio::ip::v4_mapped, addr.to_v6());
			}

			return addr;
		}

		static bool is_private_v4(const boost::asio::ip::address_v4& v4)
		{
			// Single table-driven helper for all non-public IPv4 ranges.
			// address_v4::is_private() and boost::ip::address_range do not
			// exist in this Boost 1.90 install (probe-verified), so the mask
			// checks are centralised here instead of duplicated.
			static constexpr std::pair<uint32_t, uint32_t> kRanges[] =
			{
				{0x7F000000u, 0xFF000000u}, // 127.0.0.0/8 (loopback)
				{0x00000000u, 0xFF000000u}, // 0.0.0.0/8 ("this network")
				{0x0A000000u, 0xFF000000u}, // 10.0.0.0/8
				{0xAC100000u, 0xFFF00000u}, // 172.16.0.0/12
				{0xC0A80000u, 0xFFFF0000u}, // 192.168.0.0/16
				{0xA9FE0000u, 0xFFFF0000u}, // 169.254.0.0/16 (link-local)
				{0x64400000u, 0xFFC00000u}, // 100.64.0.0/10 (CGNAT)
				{0xE0000000u, 0xF0000000u}, // 224.0.0.0/4 (multicast)
				{0xF0000000u, 0xF0000000u}, // 240.0.0.0/4 (reserved / broadcast)
			};

			const uint32_t addr = v4.to_uint();

			return std::any_of(std::begin(kRanges), std::end(kRanges), [addr](const std::pair<uint32_t, uint32_t>& range)
			{
				return (addr & range.second) == range.first;
			});
		}

#if defined(__unix__) || defined(__APPLE__)
		void wait_for_fd(short events, std::chrono::steady_clock::time_point deadline, const char* timeout_err)
		{
			const int fd = m_socket.native_handle();
			struct pollfd pfd {};
			pfd.fd = fd;
			pfd.events = events;

			// When the clamped deadline expires, report the overall-deadline
			// code if the overall deadline is the one that passed.
			auto throw_timeout = [&]()
			{
				// operation_deadline() returns m_deadline when the overall
				// deadline is the binding constraint, so waiting on that
				// deadline means its expiry is an overall-deadline expiry --
				// even if poll() returned a fraction of a millisecond early.
				// Decide before close(): close() resets m_deadline.
				const bool overall_expired = m_deadline != std::chrono::steady_clock::time_point::max() && deadline == m_deadline;
				close();

				if (overall_expired)
				{
					throw std::runtime_error("#7e702b: peer connection overall deadline exceeded");
				}

				throw std::runtime_error(timeout_err);
			};

			while (true)
			{
				const auto remaining = deadline - std::chrono::steady_clock::now();

				if (remaining <= std::chrono::milliseconds(0))
				{
					throw_timeout();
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
					throw_timeout();
				}

				if (rc < 0)
				{
					if (errno == EINTR)
					{
						continue; // retry until the deadline expires
					}

					close();
					throw std::runtime_error("#6a9c3d: poll() failed on peer socket");
				}

				return;
			}
		}

		void connect_with_timeout(const boost::asio::ip::tcp::endpoint& endpoint)
		{
			const auto deadline = operation_deadline();
			boost::system::error_code ec;
			m_socket.open(endpoint.protocol(), ec);

			if (ec)
			{
				throw std::runtime_error("#7b0d4e: failed to open peer socket");
			}

			m_socket.non_blocking(true, ec);

			if (ec)
			{
				close();
				throw std::runtime_error("#e7f8a9: failed to set peer socket non-blocking");
			}

			m_socket.connect(endpoint, ec);

			if (ec == boost::asio::error::in_progress || ec == boost::asio::error::would_block)
			{
				wait_for_fd(POLLOUT, deadline, "#8c1e5f: peer TCP connect timed out");
				int so_error = 0;
				socklen_t opt_len = sizeof(so_error);

				if (::getsockopt(m_socket.native_handle(), SOL_SOCKET, SO_ERROR, &so_error, &opt_len) != 0 || so_error != 0)
				{
					close();
					throw std::runtime_error("#9d2f6a: peer TCP connect failed");
				}
			}
			else if (ec)
			{
				close();
				throw std::runtime_error("#c1b676: peer TCP connect failed");
			}

			// Socket stays non-blocking so read_exact/write_exact can poll
			// against the overall operation deadline.
		}

		void read_exact_raw(std::span<std::byte> dst)
		{
			read_exact_raw(dst, operation_deadline());
		}

		// Reads exactly dst.size() bytes, waiting up to `deadline` for
		// the first byte and then using the regular per-operation
		// deadline for the remainder. Used by receive_message_impl()
		// so the idle wait (PeerConfig::idle_timeout) only governs
		// the gap between messages, not a trickling payload.
		void read_exact_raw(std::span<std::byte> dst, std::chrono::steady_clock::time_point deadline)
		{
			size_t total = 0;

			while (total < dst.size())
			{
				wait_for_fd(POLLIN, total == 0 ? deadline : operation_deadline(), "#a13e7b: peer read timed out");
				boost::system::error_code ec;
				const size_t n = m_socket.read_some(boost::asio::buffer(dst.data() + total, dst.size() - total), ec);

				if (ec == boost::asio::error::would_block || ec == boost::asio::error::try_again)
				{
					continue; // spurious wakeup: retry until the deadline expires
				}

				if (ec || n == 0)
				{
					close();
					throw std::runtime_error("#b24f8c: peer connection closed during read");
				}

				total += n;
			}
		}

		void write_exact_raw(std::span<const std::byte> src)
		{
			const auto deadline = operation_deadline();
			size_t total = 0;

			while (total < src.size())
			{
				wait_for_fd(POLLOUT, deadline, "#c35a9d: peer write timed out");
				boost::system::error_code ec;
				const size_t n = m_socket.write_some(boost::asio::buffer(src.data() + total, src.size() - total), ec);

				if (ec == boost::asio::error::would_block || ec == boost::asio::error::try_again)
				{
					continue; // spurious wakeup: retry until the deadline expires
				}

				if (ec || n == 0)
				{
					close();
					throw std::runtime_error("#d46b0e: peer connection closed during write");
				}

				total += n;
			}
		}
#else
		void connect_with_timeout(const boost::asio::ip::tcp::endpoint& endpoint)
		{
			boost::system::error_code connect_ec = boost::asio::error::would_block;
			boost::asio::steady_timer timer(m_io, operation_deadline() - std::chrono::steady_clock::now());
			bool timed_out = false;

			timer.async_wait([&](const boost::system::error_code & ec)
			{
				if (!ec)
				{
					timed_out = true;
					close();
				}
			});

			m_socket.async_connect(endpoint, [&](const boost::system::error_code & ec)
			{
				connect_ec = ec;
				timer.cancel();
			});

			m_io.restart();
			m_io.run();

			if (timed_out)
			{
				throw std::runtime_error("#c6e073: peer TCP connect timed out");
			}

			if (connect_ec)
			{
				close();
				throw std::runtime_error("#bbf9c6: peer TCP connect failed");
			}
		}

		void read_exact_raw(std::span<std::byte> dst)
		{
			read_exact_raw(dst, operation_deadline());
		}

		// Reads exactly dst.size() bytes, waiting up to `deadline` for
		// the first byte and then using the regular per-operation
		// deadline for the remainder. Used by receive_message_impl()
		// so the idle wait (PeerConfig::idle_timeout) only governs
		// the gap between messages, not a trickling payload.
		void read_exact_raw(std::span<std::byte> dst, std::chrono::steady_clock::time_point deadline)
		{
			boost::system::error_code io_ec = boost::asio::error::would_block;
			boost::asio::steady_timer timer(m_io, deadline - std::chrono::steady_clock::now());
			bool timed_out = false;

			timer.async_wait([&](const boost::system::error_code & ec)
			{
				if (!ec)
				{
					timed_out = true;
					close();
				}
			});

			boost::asio::async_read(m_socket, boost::asio::buffer(dst.data(), dst.size()),
			                        [&](const boost::system::error_code & ec, size_t)
			{
				io_ec = ec;
				timer.cancel();
			});

			m_io.restart();
			m_io.run();

			if (timed_out)
			{
				throw std::runtime_error("#4a5113: peer read timed out");
			}

			if (io_ec)
			{
				close();
				throw std::runtime_error("#ff1291: peer connection closed during read");
			}
		}

		void write_exact_raw(std::span<const std::byte> src)
		{
			boost::system::error_code io_ec = boost::asio::error::would_block;
			boost::asio::steady_timer timer(m_io, operation_deadline() - std::chrono::steady_clock::now());
			bool timed_out = false;

			timer.async_wait([&](const boost::system::error_code & ec)
			{
				if (!ec)
				{
					timed_out = true;
					close();
				}
			});

			boost::asio::async_write(m_socket, boost::asio::buffer(src.data(), src.size()),
			                         [&](const boost::system::error_code & ec, size_t)
			{
				io_ec = ec;
				timer.cancel();
			});

			m_io.restart();
			m_io.run();

			if (timed_out)
			{
				throw std::runtime_error("#b18872: peer write timed out");
			}

			if (io_ec)
			{
				close();
				throw std::runtime_error("#59c445: peer connection closed during write");
			}
		}
#endif

		PeerConfig m_config;
		boost::asio::io_context m_io;
		boost::asio::ip::tcp::socket m_socket;
		std::string m_remote_peer_id;
		std::chrono::steady_clock::time_point m_deadline{std::chrono::steady_clock::time_point::max()};
		// Last endpoint passed to connect(), for the Preferred plaintext
		// fallback retry in handshake().
		std::string m_last_ip;
		uint16_t m_last_port = 0;
		// MSE/PE payload streams, installed by handshake() when RC4 was
		// negotiated. Empty for plaintext connections.
		std::optional<Rc4> m_send_stream;
		std::optional<Rc4> m_receive_stream;
};

#endif // PEER_CONNECTION_HPP