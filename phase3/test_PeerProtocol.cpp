#include "PeerProtocol.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#define BOOST_TEST_MODULE test_PeerProtocol
#include <boost/test/unit_test.hpp>

class test_PeerProtocol
{
	public:
		static std::vector<std::byte> convert_string_to_bytes(const std::string& inputs_string)
		{
			std::vector<std::byte> bytes;
			bytes.resize(inputs_string.size());

			for (size_t i_char = 0; i_char < inputs_string.size(); ++i_char)
			{
				bytes[i_char] = static_cast<std::byte>(inputs_string[i_char]);
			}

			return bytes;
		}

		static std::array<std::byte, 20> raw_to_hash(const char* raw)
		{
			std::array<std::byte, 20> out{};

			for (size_t i = 0; i < 20; ++i)
			{
				out[i] = static_cast<std::byte>(raw[i]);
			}

			return out;
		}

		static void expect_error_code(const std::string& what, const char* code_hex)
		{
			const std::string expected = std::string("#") + code_hex;
			BOOST_CHECK_EQUAL(what.rfind(expected, 0), static_cast<size_t>(0));
		}

		template <typename Fn>
		static void expect_throw_code(const Fn& throwing_fn, const char* code_hex)
		{
			try
			{
				throwing_fn();
				BOOST_FAIL("expected exception was not thrown");
			}
			catch (const std::invalid_argument& e)
			{
				expect_error_code(e.what(), code_hex);
			}
			catch (const std::out_of_range& e)
			{
				expect_error_code(e.what(), code_hex);
			}
		}

		static void test_handshake_round_trip()
		{
			const std::array<std::byte, 20> info_hash = raw_to_hash("\x9b\x52\x12\x19\xbc\x48\x55\x01\x40\xa6\x66\xf7\x4a\x29\x04\x8e\xd7\x8e\x93\x3b");
			const std::string peer_id = make_peer_id();

			BOOST_CHECK_EQUAL(peer_id.size(), static_cast<size_t>(20));
			BOOST_CHECK_EQUAL(peer_id, "-TorrentTop v1      ");

			const std::vector<std::byte> hs = build_handshake(info_hash, peer_id);
			BOOST_CHECK_EQUAL(hs.size(), kHandshakeLength);

			// Regression guard: "BitTorrent protocol" is 19 bytes -> pstrlen byte 0x13.
			BOOST_CHECK_EQUAL(static_cast<unsigned int>(hs[0]), static_cast<unsigned int>(std::byte{0x13}));

			const RemoteHandshake parsed = parse_handshake(hs, info_hash);
			BOOST_CHECK(parsed.info_hash == info_hash);
			BOOST_CHECK_EQUAL(parsed.peer_id, peer_id);
		}

		static void test_handshake_rejections()
		{
			const std::array<std::byte, 20> info_hash = raw_to_hash("\x01\x02\x03\x04\x05\x06\x07\x08\x09\x0a\x0b\x0c\x0d\x0e\x0f\x10\x11\x12\x13\x14");
			const std::vector<std::byte> hs = build_handshake(info_hash, make_peer_id());

			// Truncated input (67 bytes).
			std::span<const std::byte> truncated(hs.data(), static_cast<size_t>(67));
			expect_throw_code([&] { parse_handshake(truncated, info_hash); }, "8b9ca1");

			// Oversized input (69 bytes) is rejected the same way.
			std::vector<std::byte> oversized = hs;
			oversized.push_back(std::byte{0});
			expect_throw_code([&] { parse_handshake(oversized, info_hash); }, "8b9ca1");

			// Wrong protocol string (flip one byte inside the 19-byte name).
			std::vector<std::byte> bad_proto = hs;
			bad_proto[5] ^= std::byte{0x01};
			expect_throw_code([&] { parse_handshake(bad_proto, info_hash); }, "c2d3e4");

			// Wrong protocol length byte (the 0x1c regression the plan calls out).
			std::vector<std::byte> bad_len = hs;
			bad_len[0] = std::byte{0x1C};
			expect_throw_code([&] { parse_handshake(bad_len, info_hash); }, "5fa131");

			// Info hash mismatch.
			const std::array<std::byte, 20> other_hash = raw_to_hash("\xff\xfe\xfd\xfc\xfb\xfa\xf9\xf8\xf7\xf6\xf5\xf4\xf3\xf2\xf1\xf0\xef\xee\xed\xec");
			expect_throw_code([&] { parse_handshake(hs, other_hash); }, "7a8b9c");

			// Non-20-byte peer ids are rejected at build time.
			expect_throw_code([&] { build_handshake(info_hash, "short"); }, "5e6f7a");
			expect_throw_code([&] { build_handshake(info_hash, std::string(21, 'x')); }, "5e6f7a");
		}

		static void test_message_round_trip_all_ids()
		{
			const std::vector<std::byte> payload = convert_string_to_bytes("\xde\xad\xbe\xef\x00\x01\x02\x03");

			for (uint8_t raw_id = 0; raw_id <= static_cast<uint8_t>(MsgId::Cancel); ++raw_id)
			{
				const MsgId id = static_cast<MsgId>(raw_id);
				const std::vector<std::byte> frame = encode_message(id, payload);

				// Frame layout: 4-byte BE length (1 + payload.size()) + id + payload.
				BOOST_CHECK_EQUAL(frame.size(), static_cast<size_t>(5) + payload.size());
				BOOST_CHECK_EQUAL(static_cast<unsigned int>(frame[0]), 0u);
				BOOST_CHECK_EQUAL(static_cast<unsigned int>(frame[1]), 0u);
				BOOST_CHECK_EQUAL(static_cast<unsigned int>(frame[2]), 0u);
				const unsigned int expected_len_byte = static_cast<unsigned int>(payload.size()) + 1u;
				BOOST_CHECK_EQUAL(static_cast<unsigned int>(frame[3]), expected_len_byte);
				BOOST_CHECK(frame[4] == static_cast<std::byte>(raw_id));

				const WireMessage decoded = decode_message(frame);
				BOOST_CHECK(decoded.id == id);
				BOOST_CHECK(decoded.payload == payload);
			}

			// No-payload message (e.g. Choke): declared length is 1, not a keep-alive.
			const std::vector<std::byte> choke_frame = encode_message(MsgId::Choke, {});
			BOOST_CHECK_EQUAL(choke_frame.size(), static_cast<size_t>(5));

			const WireMessage decoded_choke = decode_message(choke_frame);
			BOOST_CHECK(decoded_choke.id == MsgId::Choke);
			BOOST_CHECK(decoded_choke.payload.empty());
		}

		static void test_decode_rejections()
		{
			// Oversized length prefix (0x7FFFFFFF, as a malicious peer would send).
			std::vector<std::byte> oversized;
			peer_protocol_detail::append_be32(oversized, 0x7FFFFFFFu);
			expect_throw_code([&] { decode_message(oversized); }, "3f4a5b");

			// Frame shorter than the declared length (size mismatch).
			std::vector<std::byte> short_frame;
			peer_protocol_detail::append_be32(short_frame, 10u);
			short_frame.push_back(std::byte{static_cast<uint8_t>(MsgId::Have)});
			expect_throw_code([&] { decode_message(short_frame); }, "c61ca2");

			// Frame longer than the declared length prefix.
			std::vector<std::byte> long_frame;
			peer_protocol_detail::append_be32(long_frame, 1u);
			long_frame.push_back(std::byte{static_cast<uint8_t>(MsgId::Choke)});
			long_frame.push_back(std::byte{0});
			expect_throw_code([&] { decode_message(long_frame); }, "c61ca2");

			// Frame shorter than 4 bytes.
			std::span<const std::byte> tiny(short_frame.data(), static_cast<size_t>(2));
			expect_throw_code([&] { decode_message(tiny); }, "2b3c4d");

			// Unknown message id (9): declared length 1 = the id byte alone.
			std::vector<std::byte> unknown_id;
			peer_protocol_detail::append_be32(unknown_id, 1u);
			unknown_id.push_back(std::byte{9});
			expect_throw_code([&] { decode_message(unknown_id); }, "9c0d1e");

			// Zero-length frame (keep-alive) is the connection layer's job.
			std::vector<std::byte> keepalive;
			peer_protocol_detail::append_be32(keepalive, 0u);
			expect_throw_code([&] { decode_message(keepalive); }, "6d7e8f");

			// encode_message rejects payloads that would push the frame past the cap.
			std::vector<std::byte> max_payload(static_cast<size_t>(kMaxMessageLength), std::byte{0});
			expect_throw_code([&] { encode_message(MsgId::Choke, max_payload); }, "8e9fa0");
		}

		static void test_parse_piece_payload()
		{
			// A 7-byte payload is rejected.
			const std::vector<std::byte> too_short = convert_string_to_bytes("1234567");
			PieceArgs args{};
			BOOST_CHECK(!parse_piece_payload(too_short, args));

			// Exactly 8 bytes: valid with an empty block.
			std::vector<std::byte> header_only;
			peer_protocol_detail::append_be32(header_only, 7u);
			peer_protocol_detail::append_be32(header_only, 16384u);
			BOOST_CHECK(parse_piece_payload(header_only, args));
			BOOST_CHECK_EQUAL(args.index, 7u);
			BOOST_CHECK_EQUAL(args.begin, 16384u);
			BOOST_CHECK(args.block.empty());

			// Full payload: index/begin parsed big-endian, block is the remainder.
			const std::vector<std::byte> block = convert_string_to_bytes("\xaa\xbb\xcc\xdd");
			std::vector<std::byte> full;
			peer_protocol_detail::append_be32(full, 0x01020304u);
			peer_protocol_detail::append_be32(full, 0x05060708u);

			full.insert(full.end(), block.begin(), block.end());

			BOOST_CHECK(parse_piece_payload(full, args));
			BOOST_CHECK_EQUAL(args.index, 0x01020304u);
			BOOST_CHECK_EQUAL(args.begin, 0x05060708u);
			BOOST_REQUIRE_EQUAL(args.block.size(), block.size());

			for (size_t i = 0; i < block.size(); ++i)
			{
				BOOST_CHECK(args.block[i] == block[i]);
			}
		}

		static void test_bitfield_msb_ordering()
		{
			// MSB-first across the byte boundary: piece 7 is the LSB of byte 0,
			// piece 8 is the MSB of byte 1.
			BitField bf(static_cast<size_t>(16));
			bf.set_bit(0);
			bf.set_bit(7);
			bf.set_bit(8);

			const std::vector<std::byte> bytes = bf.to_bytes();
			BOOST_CHECK_EQUAL(bytes.size(), static_cast<size_t>(2));
			BOOST_CHECK_EQUAL(static_cast<unsigned int>(bytes[0]), 0x81u);
			BOOST_CHECK_EQUAL(static_cast<unsigned int>(bytes[1]), 0x80u);

			// The 3-piece case from the plan: one byte, size() == 3.
			BitField bf3(static_cast<size_t>(3));
			BOOST_CHECK_EQUAL(bf3.size(), static_cast<size_t>(3));
			BOOST_REQUIRE_EQUAL(bf3.to_bytes().size(), static_cast<size_t>(1));

			for (size_t i = 0; i < static_cast<size_t>(3); ++i)
			{
				bf3.set_bit(i);
			}

			BOOST_CHECK_EQUAL(static_cast<unsigned int>(bf3.to_bytes()[0]), 0xE0u);
			BOOST_CHECK(bf3.get_bit(0));
			BOOST_CHECK(bf3.get_bit(1));
			BOOST_CHECK(bf3.get_bit(2));
			BOOST_CHECK(!bf3.get_bit(3)); // out-of-range reads as "not present"

			// from_bytes with an explicit bit_count: spare trailing bits are ignored.
			const std::vector<std::byte> wire = {std::byte{0xFF}};
			const BitField parsed = BitField::from_bytes(wire, static_cast<size_t>(3));
			BOOST_CHECK_EQUAL(parsed.size(), static_cast<size_t>(3));
			// Non-zero spare trailing bits are masked to zero (canonical BEP-3 output).
			BOOST_REQUIRE_EQUAL(parsed.to_bytes().size(), static_cast<size_t>(1));
			BOOST_CHECK_EQUAL(static_cast<unsigned int>(parsed.to_bytes()[0]), 0xE0u);
			BOOST_CHECK(parsed.get_bit(0));
			BOOST_CHECK(parsed.get_bit(1));
			BOOST_CHECK(parsed.get_bit(2));

			// Too few bytes for the requested bit count.
			const std::vector<std::byte> one_byte = {std::byte{0x80}};
			expect_throw_code([&] { BitField::from_bytes(one_byte, static_cast<size_t>(9)); }, "b1c2d3");

			// set_bit out of range.
			expect_throw_code([&] { bf3.set_bit(3); }, "4e5f6a");
		}

		static void test_endian_helpers()
		{
			// read_be32: boundary values, big-endian byte order.
			const std::vector<std::byte> zero{std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0}};
			BOOST_CHECK_EQUAL(peer_protocol_detail::read_be32(zero), 0u);
			const std::vector<std::byte> one{std::byte{0}, std::byte{0}, std::byte{0}, std::byte{1}};
			BOOST_CHECK_EQUAL(peer_protocol_detail::read_be32(one), 1u);
			const std::vector<std::byte> high_bit{std::byte{0x80}, std::byte{0}, std::byte{0}, std::byte{0}};
			BOOST_CHECK_EQUAL(peer_protocol_detail::read_be32(high_bit), 0x80000000u);
			const std::vector<std::byte> all_ff{std::byte{0xFF}, std::byte{0xFF}, std::byte{0xFF}, std::byte{0xFF}};
			BOOST_CHECK_EQUAL(peer_protocol_detail::read_be32(all_ff), 0xFFFFFFFFu);
			const std::vector<std::byte> mixed{std::byte{0x12}, std::byte{0x34}, std::byte{0x56}, std::byte{0x78}};
			BOOST_CHECK_EQUAL(peer_protocol_detail::read_be32(mixed), 0x12345678u);

			// append_be32: exact wire bytes, then append->read round-trips.
			std::vector<std::byte> out;
			peer_protocol_detail::append_be32(out, 0x12345678u);
			BOOST_REQUIRE_EQUAL(out.size(), static_cast<size_t>(4));
			BOOST_CHECK_EQUAL(static_cast<unsigned int>(out[0]), 0x12u);
			BOOST_CHECK_EQUAL(static_cast<unsigned int>(out[1]), 0x34u);
			BOOST_CHECK_EQUAL(static_cast<unsigned int>(out[2]), 0x56u);
			BOOST_CHECK_EQUAL(static_cast<unsigned int>(out[3]), 0x78u);

			for (const uint32_t value :
			        {
			            0u, 1u, 0x80000000u, 0xFFFFFFFFu, 0x01020304u
			        })
			{
				std::vector<std::byte> buf;
				peer_protocol_detail::append_be32(buf, value);
				BOOST_CHECK_EQUAL(peer_protocol_detail::read_be32(buf), value);
			}

			// read_be16 / append_be16: boundary values and round-trips.
			const std::vector<std::byte> be16_zero{std::byte{0}, std::byte{0}};
			BOOST_CHECK_EQUAL(peer_protocol_detail::read_be16(be16_zero), static_cast<uint16_t>(0));
			const std::vector<std::byte> be16_one{std::byte{0}, std::byte{1}};
			BOOST_CHECK_EQUAL(peer_protocol_detail::read_be16(be16_one), static_cast<uint16_t>(1));
			const std::vector<std::byte> be16_high{std::byte{0x80}, std::byte{0}};
			BOOST_CHECK_EQUAL(peer_protocol_detail::read_be16(be16_high), static_cast<uint16_t>(0x8000));
			const std::vector<std::byte> be16_max{std::byte{0xFF}, std::byte{0xFF}};
			BOOST_CHECK_EQUAL(peer_protocol_detail::read_be16(be16_max), static_cast<uint16_t>(0xFFFF));

			std::vector<std::byte> be16_out;
			peer_protocol_detail::append_be16(be16_out, static_cast<uint16_t>(0xABCD));
			BOOST_REQUIRE_EQUAL(be16_out.size(), static_cast<size_t>(2));
			BOOST_CHECK_EQUAL(static_cast<unsigned int>(be16_out[0]), 0xABu);
			BOOST_CHECK_EQUAL(static_cast<unsigned int>(be16_out[1]), 0xCDu);

			for (const uint16_t value :
			        {
			            static_cast<uint16_t>(0), static_cast<uint16_t>(1), static_cast<uint16_t>(0x8000), static_cast<uint16_t>(0xFFFF), static_cast<uint16_t>(6881)
			        })
			{
				std::vector<std::byte> buf;
				peer_protocol_detail::append_be16(buf, value);
				BOOST_CHECK_EQUAL(peer_protocol_detail::read_be16(buf), value);
			}
		}

		static void test_bitfield_round_trip()
		{
			BitField original(static_cast<size_t>(17)); // spans 3 bytes, last byte mostly spare
			original.set_bit(0);
			original.set_bit(7);
			original.set_bit(8);
			original.set_bit(16);

			const std::vector<std::byte> wire = original.to_bytes();
			BOOST_CHECK_EQUAL(wire.size(), static_cast<size_t>(3));

			const BitField restored = BitField::from_bytes(wire, static_cast<size_t>(17));
			BOOST_CHECK(restored.to_bytes() == wire);

			for (size_t i = 0; i < static_cast<size_t>(17); ++i)
			{
				BOOST_CHECK_EQUAL(restored.get_bit(i), original.get_bit(i));
			}
		}
};

BOOST_AUTO_TEST_CASE(test_handshake_round_trip)
{
	test_PeerProtocol::test_handshake_round_trip();
}

BOOST_AUTO_TEST_CASE(test_handshake_rejections)
{
	test_PeerProtocol::test_handshake_rejections();
}

BOOST_AUTO_TEST_CASE(test_message_round_trip_all_ids)
{
	test_PeerProtocol::test_message_round_trip_all_ids();
}

BOOST_AUTO_TEST_CASE(test_decode_rejections)
{
	test_PeerProtocol::test_decode_rejections();
}

BOOST_AUTO_TEST_CASE(test_parse_piece_payload)
{
	test_PeerProtocol::test_parse_piece_payload();
}

BOOST_AUTO_TEST_CASE(test_bitfield_msb_ordering)
{
	test_PeerProtocol::test_bitfield_msb_ordering();
}

BOOST_AUTO_TEST_CASE(test_endian_helpers)
{
	test_PeerProtocol::test_endian_helpers();
}

BOOST_AUTO_TEST_CASE(test_bitfield_round_trip)
{
	test_PeerProtocol::test_bitfield_round_trip();
}
