#ifndef PEER_PROTOCOL_HPP
#define PEER_PROTOCOL_HPP

#include "../phase1/BencodeParser.hpp"

#include <boost/endian/arithmetic.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

// Phase 3, step 2: BEP-3 wire protocol primitives. Pure functions over byte
// spans -- no sockets. The connection layer (PeerConnection.hpp) owns all I/O
// and calls into these helpers; zero-length keep-alive frames are handled there
// before decode_message is ever invoked.

namespace peer_protocol_detail
{
// Big-endian 32/16-bit conversion via Boost.Endian. The byte span is copied
// into the endian type's own storage (never reinterpret_cast into it), and
// append_* copies the type's bytes out one by one. Callers keep all length
// and range validation around these helpers.
inline uint32_t read_be32(std::span<const std::byte> b)
{
	boost::endian::big_uint32_t value;

	for (size_t i = 0; i < 4; ++i)
	{
		value.data()[i] = static_cast<unsigned char>(b[i]);
	}

	return static_cast<uint32_t>(value.value());
}

inline void append_be32(std::vector<std::byte>& out, uint32_t value)
{
	const boost::endian::big_uint32_t encoded(value);

	for (size_t i = 0; i < 4; ++i)
	{
		out.push_back(static_cast<std::byte>(encoded.data()[i]));
	}
}

inline uint16_t read_be16(std::span<const std::byte> b)
{
	boost::endian::big_uint16_t value;

	for (size_t i = 0; i < 2; ++i)
	{
		value.data()[i] = static_cast<unsigned char>(b[i]);
	}

	return static_cast<uint16_t>(value.value());
}

inline void append_be16(std::vector<std::byte>& out, uint16_t value)
{
	const boost::endian::big_uint16_t encoded(value);

	for (size_t i = 0; i < 2; ++i)
	{
		out.push_back(static_cast<std::byte>(encoded.data()[i]));
	}
}
}

// BEP-3 constants. "BitTorrent protocol" is exactly 19 bytes, so the handshake's
// leading pstrlen byte is 0x13 (NOT 0x1c).
inline constexpr size_t kHandshakeLength = 68;
inline constexpr const char* kProtocolString = "BitTorrent protocol";
inline constexpr size_t kProtocolStringLength = 19;
inline constexpr uint32_t kMaxMessageLength = 1048576; // 1 MiB
inline constexpr uint32_t kMaxBlockSize = 16384;

enum class MsgId : uint8_t
{
	Choke = 0,
	Unchoke = 1,
	Interested = 2,
	NotInterested = 3,
	Have = 4,
	Bitfield = 5,
	Request = 6,
	Piece = 7,
	Cancel = 8
};

struct WireMessage
{
	MsgId id{};
	std::vector<std::byte> payload;
};

// Build the 68-byte handshake: pstrlen + protocol string + 8 reserved zero bytes
// + info hash + peer id. Throws std::invalid_argument if peer_id is not exactly
// 20 bytes (#5e6f7a).
inline std::vector<std::byte> build_handshake(const std::array<std::byte, 20>& info_hash, const std::string& peer_id)
{
	if (peer_id.size() != static_cast<size_t>(20))
	{
		throw std::invalid_argument("#5e6f7a: peer id must be exactly 20 bytes");
	}

	std::vector<std::byte> out;
	out.reserve(kHandshakeLength);
	out.push_back(static_cast<std::byte>(kProtocolStringLength)); // pstrlen = 19 -> 0x13
	std::transform(kProtocolString, kProtocolString + kProtocolStringLength, std::back_inserter(out), [](char c)
	{
		return static_cast<std::byte>(c);
	});
	out.insert(out.end(), static_cast<size_t>(8), std::byte{0}); // reserved, must be zero
	out.insert(out.end(), info_hash.begin(), info_hash.end());
	std::transform(peer_id.begin(), peer_id.end(), std::back_inserter(out), [](char c)
	{
		return static_cast<std::byte>(c);
	});

	return out;
}

struct RemoteHandshake
{
	std::array<std::byte, 20> info_hash{};
	std::string peer_id;
};

// Parse a 68-byte handshake received from the remote peer. Rejects with distinct
// codes: wrong size (#8b9ca1), protocol length byte mismatch (#5fa131), protocol
// string mismatch (#c2d3e4), and an info hash that does not match expected_info_hash
// (#7a8b9c).
inline RemoteHandshake parse_handshake(std::span<const std::byte> data, const std::array<std::byte, 20>& expected_info_hash)
{
	if (data.size() != kHandshakeLength)
	{
		throw std::invalid_argument("#8b9ca1: handshake must be exactly 68 bytes");
	}

	if (static_cast<size_t>(data[0]) != kProtocolStringLength)
	{
		throw std::invalid_argument("#5fa131: handshake protocol length byte mismatch");
	}

	for (size_t i = 0; i < kProtocolStringLength; ++i)
	{
		if (data[1 + i] != static_cast<std::byte>(kProtocolString[i]))
		{
			throw std::invalid_argument("#c2d3e4: handshake protocol string mismatch");
		}
	}

	const size_t info_offset = 1 + kProtocolStringLength + static_cast<size_t>(8); // 28

	for (size_t i = 0; i < static_cast<size_t>(20); ++i)
	{
		if (data[info_offset + i] != expected_info_hash[i])
		{
			throw std::invalid_argument("#7a8b9c: handshake info hash mismatch");
		}
	}

	RemoteHandshake out;

	for (size_t i = 0; i < static_cast<size_t>(20); ++i)
	{
		out.info_hash[i] = data[info_offset + i];
	}

	const size_t peer_offset = info_offset + static_cast<size_t>(20); // 48
	out.peer_id = bencode_detail::bytes_to_string(data.subspan(peer_offset, static_cast<size_t>(20)));
	return out;
}

// Encode one BEP-3 message frame: 4-byte big-endian length (1 + payload.size())
// + id byte + payload. Note that a zero-length payload here is a normal
// no-payload message (e.g. Choke); true keep-alives are zero-length FRAMES and
// are written directly by the connection layer, never through this function.
// Payloads whose size would make 1 + payload.size() exceed kMaxMessageLength
// are rejected (#8e9fa0) so the length prefix can never truncate to uint32_t.
inline std::vector<std::byte> encode_message(MsgId id, std::span<const std::byte> payload)
{
	if (payload.size() >= static_cast<size_t>(kMaxMessageLength))
	{
		throw std::invalid_argument("#8e9fa0: message payload exceeds the 1 MiB cap");
	}

	std::vector<std::byte> out;
	out.reserve(static_cast<size_t>(5) + payload.size());
	peer_protocol_detail::append_be32(out, static_cast<uint32_t>(static_cast<size_t>(1) + payload.size()));
	out.push_back(static_cast<std::byte>(static_cast<uint8_t>(id)));

	out.insert(out.end(), payload.begin(), payload.end());

	return out;
}

// Decode one complete BEP-3 frame, including its 4-byte big-endian length prefix.
// Rejects with distinct codes: declared length > kMaxMessageLength (#3f4a5b), a
// frame shorter than its prefix or whose size does not match the declared length
// prefix (#2b3c4d / #c61ca2), and message ids > 8 (#9c0d1e). Zero-length frames are
// keep-alives handled by the
// connection layer before this is called; if one reaches here it is rejected with
// #6d7e8f.
inline WireMessage decode_message(std::span<const std::byte> frame)
{
	if (frame.size() < static_cast<size_t>(4))
	{
		throw std::invalid_argument("#2b3c4d: frame shorter than the 4-byte length prefix");
	}

	const uint32_t declared = peer_protocol_detail::read_be32(frame.subspan(0, 4));

	if (declared > kMaxMessageLength)
	{
		throw std::invalid_argument("#3f4a5b: message length exceeds the 1 MiB cap");
	}

	const size_t expected_size = static_cast<size_t>(4) + declared;

	if (frame.size() != expected_size)
	{
		throw std::invalid_argument("#c61ca2: frame size does not match the declared length prefix");
	}

	if (declared == 0)
	{
		throw std::invalid_argument("#6d7e8f: zero-length frames are keep-alives handled by the connection layer");
	}

	const uint8_t raw_id = static_cast<uint8_t>(frame[4]);

	if (raw_id > static_cast<uint8_t>(MsgId::Cancel))
	{
		throw std::invalid_argument("#9c0d1e: unknown message id");
	}

	WireMessage out;
	out.id = static_cast<MsgId>(raw_id);
	const size_t payload_len = declared - 1; // declared includes the id byte
	out.payload.resize(payload_len);

	for (size_t i = 0; i < payload_len; ++i)
	{
		out.payload[i] = frame[5 + i];
	}

	return out;
}

// BEP-3 bitfield with MSB-first bit ordering: bit i lives in byte i/8 at mask
// 0x80 >> (i % 8), so piece 0 is the most significant bit of byte 0.
class BitField
{
	public:
		explicit BitField(size_t bits) : m_bits(bits), m_bytes((bits + static_cast<size_t>(7)) / static_cast<size_t>(8), std::byte{0}) {}

		void set_bit(size_t i)
		{
			if (i >= m_bits)
			{
				throw std::out_of_range("#4e5f6a: bit index out of range");
			}

			m_bytes[i / static_cast<size_t>(8)] |= static_cast<std::byte>(static_cast<unsigned int>(0x80) >> (i % static_cast<size_t>(8)));
		}

		// Out-of-range reads as "not present" instead of throwing.
		bool get_bit(size_t i) const
		{
			if (i >= m_bits)
			{
				return false;
			}

			return (m_bytes[i / static_cast<size_t>(8)] & static_cast<std::byte>(static_cast<unsigned int>(0x80) >> (i % static_cast<size_t>(8)))) != std::byte{0};
		}

		size_t size() const
		{
			return m_bits;
		}

		std::vector<std::byte> to_bytes() const
		{
			const std::vector<std::byte> result = m_bytes; // by-value per the wire API; copy avoids returning a member reference
			return result;
		}

		// Rebuild a bitfield from wire bytes. The explicit bit_count (piece count) is
		// required because the byte length alone cannot determine it: spare trailing
		// bits in the last byte are accepted and masked to zero, so to_bytes() always
		// emits canonical zeroed spares per BEP-3. Whole extra bytes beyond
		// ceil(bit_count/8) are likewise ignored; fewer than that many bytes is an
		// error (#b1c2d3).
		static BitField from_bytes(std::span<const std::byte> bytes, size_t bit_count)
		{
			const size_t required = (bit_count + static_cast<size_t>(7)) / static_cast<size_t>(8);

			if (bytes.size() < required)
			{
				throw std::invalid_argument("#b1c2d3: too few bytes for the requested bit count");
			}

			BitField out(bit_count);

			for (size_t i = 0; i < required; ++i)
			{
				out.m_bytes[i] = bytes[i];
			}

			const size_t rem = bit_count % static_cast<size_t>(8);

			if (rem != 0)
			{
				const unsigned int mask = (0xFFu << (static_cast<size_t>(8) - rem)) & 0xFFu;
				out.m_bytes[required - 1] &= static_cast<std::byte>(mask);
			}

			return out;
		}

	private:
		size_t m_bits;
		std::vector<std::byte> m_bytes;
};

// Parsed arguments of a BEP-3 Piece message: <index (4B)><begin (4B)><block>.
struct PieceArgs
{
	uint32_t index = 0;
	uint32_t begin = 0;
	std::span<const std::byte> block{};
};

// Parse the payload of a Piece message. Returns false (and leaves out untouched)
// if payload.size() < 8. Callers must then check index/begin against what they
// requested before using block.
inline bool parse_piece_payload(std::span<const std::byte> payload, PieceArgs& out)
{
	if (payload.size() < static_cast<size_t>(8))
	{
		return false;
	}

	out.index = peer_protocol_detail::read_be32(payload.subspan(0, 4));
	out.begin = peer_protocol_detail::read_be32(payload.subspan(4, 4));
	out.block = payload.subspan(8);
	return true;
}

// Placeholder peer id: exactly 20 bytes. BEP-10 extension flags are out of scope
// for Phase 3, so the first byte is a plain '-' rather than an extension prefix.
inline std::string make_peer_id()
{
	return "-TorrentTop v1      "; // exactly 20 bytes
}

#endif
