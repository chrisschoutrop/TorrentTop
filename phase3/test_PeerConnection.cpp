#include "PeerConnection.hpp"
#include "mock_peer.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#define BOOST_TEST_MODULE test_PeerConnection
#include <boost/test/unit_test.hpp>

class test_PeerConnection
{
	public:
		static void expect_error_code(const std::string& what, const char* code_hex)
		{
			const std::string expected = std::string("#") + code_hex;
			BOOST_CHECK_EQUAL(what.rfind(expected, 0), static_cast<size_t>(0));
		}

		template <typename Fn>
		static void expect_throw_code(const Fn& fn, const char* code_hex)
		{
			try
			{
				fn();
				BOOST_FAIL("expected exception was not thrown");
			}
			catch (const std::invalid_argument& e)
			{
				expect_error_code(e.what(), code_hex);
			}
			catch (const std::runtime_error& e)
			{
				expect_error_code(e.what(), code_hex);
			}
		}

		static std::array<std::byte, 20> make_info_hash()
		{
			std::array<std::byte, 20> h{};

			for (size_t i = 0; i < h.size(); ++i)
			{
				h[i] = static_cast<std::byte>(0x10 + i);
			}

			return h;
		}

		static std::vector<std::byte> make_piece(size_t size, uint8_t seed)
		{
			std::vector<std::byte> p(size);

			for (size_t i = 0; i < size; ++i)
			{
				p[i] = static_cast<std::byte>((static_cast<unsigned int>(i) + seed) & 0xFFu);
			}

			return p;
		}

		static void test_security_checks()
		{
			// Pure-function range checks
			BOOST_CHECK(PeerConnection::is_private_or_loopback("127.0.0.1"));
			BOOST_CHECK(PeerConnection::is_private_or_loopback("0.0.0.0"));
			BOOST_CHECK(PeerConnection::is_private_or_loopback("10.0.0.1"));
			BOOST_CHECK(PeerConnection::is_private_or_loopback("172.16.0.1"));
			BOOST_CHECK(PeerConnection::is_private_or_loopback("192.168.1.1"));
			BOOST_CHECK(PeerConnection::is_private_or_loopback("169.254.1.1"));
			BOOST_CHECK(PeerConnection::is_private_or_loopback("::1"));
			BOOST_CHECK(PeerConnection::is_private_or_loopback("fc00::1"));
			BOOST_CHECK(PeerConnection::is_private_or_loopback("fe80::1"));
			BOOST_CHECK(PeerConnection::is_private_or_loopback("::ffff:127.0.0.1"));
			BOOST_CHECK(PeerConnection::is_private_or_loopback("::ffff:10.0.0.1"));
			BOOST_CHECK(PeerConnection::is_private_or_loopback("example.com"));
			BOOST_CHECK(PeerConnection::is_private_or_loopback("224.0.0.1"));
			BOOST_CHECK(PeerConnection::is_private_or_loopback("239.255.255.255"));
			BOOST_CHECK(PeerConnection::is_private_or_loopback("240.0.0.1"));
			BOOST_CHECK(PeerConnection::is_private_or_loopback("255.255.255.255"));
			BOOST_CHECK(!PeerConnection::is_private_or_loopback("8.8.8.8"));
			// Range boundaries: just outside each private range is public.
			BOOST_CHECK(!PeerConnection::is_private_or_loopback("172.15.0.1"));
			BOOST_CHECK(!PeerConnection::is_private_or_loopback("172.32.0.1"));
			BOOST_CHECK(!PeerConnection::is_private_or_loopback("100.63.0.1"));
			BOOST_CHECK(!PeerConnection::is_private_or_loopback("100.128.0.1"));
			BOOST_CHECK(!PeerConnection::is_private_or_loopback("169.253.0.1"));
			BOOST_CHECK(!PeerConnection::is_private_or_loopback("::ffff:8.8.8.8"));
			BOOST_CHECK(!PeerConnection::is_private_or_loopback("2001:db8::1"));

			// Self-connect tuple checks
			const std::vector<std::string> local_ips = {"127.0.0.1", "192.168.1.10"};
			BOOST_CHECK(PeerConnection::is_self_connect("127.0.0.1", 6881, local_ips, 6881));
			BOOST_CHECK(!PeerConnection::is_self_connect("127.0.0.1", 6882, local_ips, 6881));
			BOOST_CHECK(!PeerConnection::is_self_connect("127.0.0.1", 6881, local_ips, 0));

#if defined(__linux__)
			const std::vector<std::string> detected = collect_local_ips();
			BOOST_CHECK(std::find(detected.begin(), detected.end(), "127.0.0.1") != detected.end());
#endif

			// Default config rejects loopback before touching the network.
			MockPeerConfig mcfg;
			mcfg.piece_length = 64;
			mcfg.pieces.push_back(make_piece(64, 1));
			mock_peer server(mcfg);

			PeerConnection default_conn;
			expect_throw_code([&] { default_conn.connect("127.0.0.1", server.port()); }, "1a4b7c");

			// Explicit self-connect rejection when allow_private_peers is true.
			PeerConfig self_cfg;
			self_cfg.allow_private_peers = true;
			self_cfg.local_ips = {"127.0.0.1"};
			self_cfg.listen_port = server.port();
			PeerConnection self_conn(self_cfg);
			expect_throw_code([&] { self_conn.connect("127.0.0.1", server.port()); }, "2d5e8f");

			// Loopback connects when allow_private_peers is true.
			PeerConfig allow_cfg;
			allow_cfg.allow_private_peers = true;
			PeerConnection ok_conn(allow_cfg);
			ok_conn.connect("127.0.0.1", server.port());
		}

		static void test_handshake_variants()
		{
			const std::array<std::byte, 20> info_hash = make_info_hash();

			// Valid handshake
			{
				MockPeerConfig mcfg;
				mcfg.handshake = MockPeerConfig::HandshakeMode::Valid;
				mcfg.piece_length = 64;
				mcfg.pieces.push_back(make_piece(64, 2));
				mock_peer server(mcfg);

				PeerConfig cfg;
				cfg.allow_private_peers = true;
				PeerConnection conn(cfg);
				conn.connect("127.0.0.1", server.port());
				conn.handshake(info_hash);
				BOOST_CHECK_EQUAL(conn.remote_peer_id(), make_peer_id());
			}

			// WrongInfoHash
			{
				MockPeerConfig mcfg;
				mcfg.handshake = MockPeerConfig::HandshakeMode::WrongInfoHash;
				mock_peer server(mcfg);

				PeerConfig cfg;
				cfg.allow_private_peers = true;
				PeerConnection conn(cfg);
				conn.connect("127.0.0.1", server.port());
				expect_throw_code([&] { conn.handshake(info_hash); }, "7a8b9c");
			}

			// WrongProtocol
			{
				MockPeerConfig mcfg;
				mcfg.handshake = MockPeerConfig::HandshakeMode::WrongProtocol;
				mock_peer server(mcfg);

				PeerConfig cfg;
				cfg.allow_private_peers = true;
				PeerConnection conn(cfg);
				conn.connect("127.0.0.1", server.port());
				expect_throw_code([&] { conn.handshake(info_hash); }, "c2d3e4");
			}

			// Silent mode times out promptly
			{
				MockPeerConfig mcfg;
				mcfg.handshake = MockPeerConfig::HandshakeMode::Silent;
				mock_peer server(mcfg);

				PeerConfig cfg;
				cfg.allow_private_peers = true;
				cfg.timeout = std::chrono::milliseconds(500);
				PeerConnection conn(cfg);
				conn.connect("127.0.0.1", server.port());
				expect_throw_code([&] { conn.handshake(info_hash); }, "a13e7b");
			}

			// idle_timeout governs the wait for the next message, not
			// the per-operation timeout: a silent peer with a long
			// timeout but a short idle_timeout fails with #a13e7b
			// promptly, while a peer that answers within the idle
			// window succeeds.
			{
				MockPeerConfig mcfg;
				mcfg.handshake = MockPeerConfig::HandshakeMode::Silent;
				mock_peer server(mcfg);

				PeerConfig cfg;
				cfg.allow_private_peers = true;
				cfg.timeout = std::chrono::milliseconds(5000);
				cfg.idle_timeout = std::chrono::milliseconds(300);
				PeerConnection conn(cfg);
				conn.connect("127.0.0.1", server.port());
				expect_throw_code([&] { conn.handshake(info_hash); }, "a13e7b");
			}

			// Overall deadline clamps the per-operation timeout: a silent peer
			// with a long per-op timeout but a short overall deadline fails
			// with the overall-deadline code, not the per-op read code.
			{
				MockPeerConfig mcfg;
				mcfg.handshake = MockPeerConfig::HandshakeMode::Silent;
				mock_peer server(mcfg);

				PeerConfig cfg;
				cfg.allow_private_peers = true;
				cfg.timeout = std::chrono::milliseconds(5000);
				cfg.overall_timeout = std::chrono::milliseconds(300);
				PeerConnection conn(cfg);
				conn.connect("127.0.0.1", server.port());
				expect_throw_code([&] { conn.handshake(info_hash); }, "7e702b");
			}
		}

		static void test_message_exchange_and_keepalive()
		{
			const std::array<std::byte, 20> info_hash = make_info_hash();
			const std::vector<std::byte> expected_piece = make_piece(128, 7);

			MockPeerConfig mcfg;
			mcfg.handshake = MockPeerConfig::HandshakeMode::Valid;
			mcfg.piece_length = 128;
			mcfg.pieces.push_back(expected_piece);
			mcfg.inject_keepalive_before_piece = true;
			mock_peer server(mcfg);

			PeerConfig cfg;
			cfg.allow_private_peers = true;
			PeerConnection conn(cfg);
			conn.connect("127.0.0.1", server.port());
			conn.handshake(info_hash);

			conn.send_bitfield(BitField(1));
			conn.send_interested(true);

			const std::optional<WireMessage> bf_msg = conn.receive_message();
			BOOST_REQUIRE(bf_msg.has_value());
			BOOST_CHECK(bf_msg->id == MsgId::Bitfield);
			const BitField bf = BitField::from_bytes(bf_msg->payload, 1);
			BOOST_CHECK(bf.get_bit(0));

			const std::optional<WireMessage> unchoke_msg = conn.receive_message();
			BOOST_REQUIRE(unchoke_msg.has_value());
			BOOST_CHECK(unchoke_msg->id == MsgId::Unchoke);

			conn.send_request(0, 0, 128);

			// Injected keep-alive surfaces as nullopt without breaking the loop.
			const std::optional<WireMessage> ka = conn.receive_message();
			BOOST_CHECK(!ka.has_value());

			const std::optional<WireMessage> piece_msg = conn.receive_message();
			BOOST_REQUIRE(piece_msg.has_value());
			BOOST_CHECK(piece_msg->id == MsgId::Piece);

			PieceArgs args{};
			BOOST_REQUIRE(parse_piece_payload(piece_msg->payload, args));
			BOOST_CHECK_EQUAL(args.index, 0u);
			BOOST_CHECK_EQUAL(args.begin, 0u);
			BOOST_REQUIRE_EQUAL(args.block.size(), expected_piece.size());

			for (size_t i = 0; i < expected_piece.size(); ++i)
			{
				BOOST_CHECK(args.block[i] == expected_piece[i]);
			}

			BOOST_CHECK_EQUAL(server.request_count(), static_cast<size_t>(1));
		}

		static void test_encrypted_handshake_and_piece_exchange()
		{
			const std::array<std::byte, 20> info_hash = make_info_hash();
			const std::vector<std::byte> expected_piece = make_piece(128, 7);

			MockPeerConfig mcfg;
			mcfg.handshake = MockPeerConfig::HandshakeMode::Valid;
			mcfg.encryption = MockPeerConfig::EncryptionSupport::Mse;
			mcfg.info_hash = info_hash;
			mcfg.piece_length = 128;
			mcfg.pieces.push_back(expected_piece);
			mock_peer server(mcfg);

			PeerConfig cfg;
			cfg.allow_private_peers = true;
			cfg.encryption = EncryptionMode::Required;
			PeerConnection conn(cfg);
			conn.connect("127.0.0.1", server.port());
			conn.handshake(info_hash);
			BOOST_CHECK_EQUAL(conn.remote_peer_id(), make_peer_id());

			conn.send_bitfield(BitField(1));
			conn.send_interested(true);

			const std::optional<WireMessage> bf_msg = conn.receive_message();
			BOOST_REQUIRE(bf_msg.has_value());
			BOOST_CHECK(bf_msg->id == MsgId::Bitfield);
			const BitField bf = BitField::from_bytes(bf_msg->payload, 1);
			BOOST_CHECK(bf.get_bit(0));

			const std::optional<WireMessage> unchoke_msg = conn.receive_message();
			BOOST_REQUIRE(unchoke_msg.has_value());
			BOOST_CHECK(unchoke_msg->id == MsgId::Unchoke);

			conn.send_request(0, 0, 128);

			const std::optional<WireMessage> piece_msg = conn.receive_message();
			BOOST_REQUIRE(piece_msg.has_value());
			BOOST_CHECK(piece_msg->id == MsgId::Piece);

			PieceArgs args{};
			BOOST_REQUIRE(parse_piece_payload(piece_msg->payload, args));
			BOOST_CHECK_EQUAL(args.index, 0u);
			BOOST_CHECK_EQUAL(args.begin, 0u);
			BOOST_REQUIRE_EQUAL(args.block.size(), expected_piece.size());

			for (size_t i = 0; i < expected_piece.size(); ++i)
			{
				BOOST_CHECK(args.block[i] == expected_piece[i]);
			}

			BOOST_CHECK_EQUAL(server.request_count(), static_cast<size_t>(1));
		}

		static void test_required_encryption_against_plaintext_mock_throws()
		{
			const std::array<std::byte, 20> info_hash = make_info_hash();

			MockPeerConfig mcfg;
			mcfg.handshake = MockPeerConfig::HandshakeMode::Valid;
			mcfg.encryption = MockPeerConfig::EncryptionSupport::PlaintextOnly;
			mcfg.piece_length = 64;
			mcfg.pieces.push_back(make_piece(64, 1));
			mock_peer server(mcfg);

			PeerConfig cfg;
			cfg.allow_private_peers = true;
			cfg.encryption = EncryptionMode::Required;
			PeerConnection conn(cfg);
			conn.connect("127.0.0.1", server.port());
			// The plaintext mock reads the DH public key as a handshake and
			// drops the connection; Required must fail with #6c2a07, not hang.
			expect_throw_code([&] { conn.handshake(info_hash); }, "6c2a07");
		}

		static void test_preferred_encryption_falls_back_to_plaintext()
		{
			const std::array<std::byte, 20> info_hash = make_info_hash();
			const std::vector<std::byte> expected_piece = make_piece(64, 3);

			MockPeerConfig mcfg;
			mcfg.handshake = MockPeerConfig::HandshakeMode::Valid;
			mcfg.encryption = MockPeerConfig::EncryptionSupport::PlaintextOnly;
			mcfg.piece_length = 64;
			mcfg.pieces.push_back(expected_piece);
			mock_peer server(mcfg);

			PeerConfig cfg;
			cfg.allow_private_peers = true;
			cfg.encryption = EncryptionMode::Preferred;
			PeerConnection conn(cfg);
			conn.connect("127.0.0.1", server.port());
			// Preferred against a plaintext-only mock: the MSE/PE attempt
			// fails (the mock drops the DH bytes), so the client falls
			// back to a plaintext handshake on a fresh connection.
			conn.handshake(info_hash);
			BOOST_CHECK_EQUAL(conn.remote_peer_id(), make_peer_id());

			// Drain the mock's initial Bitfield and Unchoke before requesting.
			const std::optional<WireMessage> bf_msg = conn.receive_message();
			BOOST_REQUIRE(bf_msg.has_value());
			BOOST_CHECK(bf_msg->id == MsgId::Bitfield);
			const std::optional<WireMessage> unchoke_msg = conn.receive_message();
			BOOST_REQUIRE(unchoke_msg.has_value());
			BOOST_CHECK(unchoke_msg->id == MsgId::Unchoke);

			conn.send_request(0, 0, 64);
			const std::optional<WireMessage> piece_msg = conn.receive_message();
			BOOST_REQUIRE(piece_msg.has_value());
			BOOST_CHECK(piece_msg->id == MsgId::Piece);
			PieceArgs args{};
			BOOST_REQUIRE(parse_piece_payload(piece_msg->payload, args));
			BOOST_REQUIRE_EQUAL(args.block.size(), expected_piece.size());

			for (size_t i = 0; i < expected_piece.size(); ++i)
			{
				BOOST_CHECK(args.block[i] == expected_piece[i]);
			}
		}

		static void test_custom_peer_id_and_keepalive()
		{
			const std::array<std::byte, 20> info_hash = make_info_hash();
			const std::vector<std::byte> expected_piece = make_piece(64, 9);

			MockPeerConfig mcfg;
			mcfg.handshake = MockPeerConfig::HandshakeMode::Valid;
			mcfg.piece_length = 64;
			mcfg.pieces.push_back(expected_piece);
			mock_peer server(mcfg);

			// Custom peer id via PeerConfig: handshake succeeds.
			{
				PeerConfig cfg;
				cfg.allow_private_peers = true;
				cfg.peer_id = "-TT0001-012345678901";
				PeerConnection conn(cfg);
				conn.connect("127.0.0.1", server.port());
				conn.handshake(info_hash);
				BOOST_CHECK_EQUAL(conn.remote_peer_id(), make_peer_id());
			}

			// Custom peer id via the overload: handshake succeeds.
			{
				PeerConfig cfg;
				cfg.allow_private_peers = true;
				PeerConnection conn(cfg);
				conn.connect("127.0.0.1", server.port());
				conn.handshake(info_hash, "-TT0002-012345678901");
			}

			// A 19-byte peer id throws the existing #5e6f7a code.
			{
				PeerConfig cfg;
				cfg.allow_private_peers = true;
				PeerConnection conn(cfg);
				conn.connect("127.0.0.1", server.port());
				expect_throw_code([&] { conn.handshake(info_hash, "-TT0003-01234567890"); }, "5e6f7a"); // 19 bytes
			}

			// send_keepalive() does not desynchronise the next receive_message().
			{
				PeerConfig cfg;
				cfg.allow_private_peers = true;
				PeerConnection conn(cfg);
				conn.connect("127.0.0.1", server.port());
				conn.handshake(info_hash);
				conn.send_keepalive();
				conn.send_bitfield(BitField(1));
				conn.send_interested(true);

				const std::optional<WireMessage> bf_msg = conn.receive_message();
				BOOST_REQUIRE(bf_msg.has_value());
				BOOST_CHECK(bf_msg->id == MsgId::Bitfield);

				const std::optional<WireMessage> unchoke_msg = conn.receive_message();
				BOOST_REQUIRE(unchoke_msg.has_value());
				BOOST_CHECK(unchoke_msg->id == MsgId::Unchoke);

				conn.send_request(0, 0, 64);
				const std::optional<WireMessage> piece_msg = conn.receive_message();
				BOOST_REQUIRE(piece_msg.has_value());
				BOOST_CHECK(piece_msg->id == MsgId::Piece);
			}
		}

		static void test_oversized_prefix_rejected()
		{
			const std::array<std::byte, 20> info_hash = make_info_hash();

			MockPeerConfig mcfg;
			mcfg.handshake = MockPeerConfig::HandshakeMode::Valid;
			mcfg.misbehavior = MockPeerConfig::Misbehavior::OversizedPrefix;
			mock_peer server(mcfg);

			PeerConfig cfg;
			cfg.allow_private_peers = true;
			PeerConnection conn(cfg);
			conn.connect("127.0.0.1", server.port());
			conn.handshake(info_hash);

			expect_throw_code([&] { conn.receive_message(); }, "4e7a1b");
		}

		static void test_choke_then_unchoke()
		{
			const std::array<std::byte, 20> info_hash = make_info_hash();
			const std::vector<std::byte> expected_piece = make_piece(64, 42);

			MockPeerConfig mcfg;
			mcfg.handshake = MockPeerConfig::HandshakeMode::Valid;
			mcfg.choke_then_unchoke_on_first_request = true;
			mcfg.piece_length = 64;
			mcfg.pieces.push_back(expected_piece);
			mock_peer server(mcfg);

			PeerConfig cfg;
			cfg.allow_private_peers = true;
			PeerConnection conn(cfg);
			conn.connect("127.0.0.1", server.port());
			conn.handshake(info_hash);

			const std::optional<WireMessage> bf_msg = conn.receive_message();
			BOOST_REQUIRE(bf_msg.has_value());
			BOOST_CHECK(bf_msg->id == MsgId::Bitfield);

			const std::optional<WireMessage> choke_msg = conn.receive_message();
			BOOST_REQUIRE(choke_msg.has_value());
			BOOST_CHECK(choke_msg->id == MsgId::Choke);

			conn.send_request(0, 0, 64);

			const std::optional<WireMessage> unchoke_msg = conn.receive_message();
			BOOST_REQUIRE(unchoke_msg.has_value());
			BOOST_CHECK(unchoke_msg->id == MsgId::Unchoke);

			const std::optional<WireMessage> piece_msg = conn.receive_message();
			BOOST_REQUIRE(piece_msg.has_value());
			BOOST_CHECK(piece_msg->id == MsgId::Piece);
		}

		static void test_corrupt_piece_index()
		{
			const std::array<std::byte, 20> info_hash = make_info_hash();
			const std::vector<std::byte> expected_piece = make_piece(64, 99);

			MockPeerConfig mcfg;
			mcfg.handshake = MockPeerConfig::HandshakeMode::Valid;
			mcfg.piece_length = 64;
			mcfg.pieces.push_back(expected_piece);
			mcfg.corrupt_piece_index = 0;
			mock_peer server(mcfg);

			PeerConfig cfg;
			cfg.allow_private_peers = true;
			PeerConnection conn(cfg);
			conn.connect("127.0.0.1", server.port());
			conn.handshake(info_hash);

			// Drain the initial Bitfield + Unchoke.
			BOOST_REQUIRE(conn.receive_message().has_value());
			BOOST_REQUIRE(conn.receive_message().has_value());

			conn.send_request(0, 0, 64);

			const std::optional<WireMessage> piece_msg = conn.receive_message();
			BOOST_REQUIRE(piece_msg.has_value());
			BOOST_CHECK(piece_msg->id == MsgId::Piece);

			PieceArgs args{};
			BOOST_REQUIRE(parse_piece_payload(piece_msg->payload, args));
			BOOST_REQUIRE_EQUAL(args.block.size(), expected_piece.size());
			// The mock flips exactly the first byte of the corrupted piece.
			BOOST_CHECK(args.block[0] != expected_piece[0]);
			BOOST_CHECK(args.block[1] == expected_piece[1]);
		}

		static void test_failed_connect_leaves_no_stale_deadline()
		{
			const std::array<std::byte, 20> info_hash = make_info_hash();

			MockPeerConfig mcfg;
			mcfg.handshake = MockPeerConfig::HandshakeMode::Valid;
			mcfg.piece_length = 64;
			mcfg.pieces.push_back(make_piece(64, 2));
			mock_peer server(mcfg);

			PeerConfig cfg;
			cfg.allow_private_peers = true;
			PeerConnection conn(cfg);

			// Rejected before any socket work: must not arm m_deadline.
			expect_throw_code([&] { conn.connect("not-an-ip", 6881); }, "3c6f9a");

			// The same object must still connect and handshake cleanly.
			conn.connect("127.0.0.1", server.port());
			conn.handshake(info_hash);
			BOOST_CHECK_EQUAL(conn.remote_peer_id(), make_peer_id());
		}
};

BOOST_AUTO_TEST_CASE(test_security_checks)
{
	test_PeerConnection::test_security_checks();
}

BOOST_AUTO_TEST_CASE(test_handshake_variants)
{
	test_PeerConnection::test_handshake_variants();
}

BOOST_AUTO_TEST_CASE(test_message_exchange_and_keepalive)
{
	test_PeerConnection::test_message_exchange_and_keepalive();
}

BOOST_AUTO_TEST_CASE(test_encrypted_handshake_and_piece_exchange)
{
	test_PeerConnection::test_encrypted_handshake_and_piece_exchange();
}

BOOST_AUTO_TEST_CASE(test_required_encryption_against_plaintext_mock_throws)
{
	test_PeerConnection::test_required_encryption_against_plaintext_mock_throws();
}

BOOST_AUTO_TEST_CASE(test_preferred_encryption_falls_back_to_plaintext)
{
	test_PeerConnection::test_preferred_encryption_falls_back_to_plaintext();
}

BOOST_AUTO_TEST_CASE(test_custom_peer_id_and_keepalive)
{
	test_PeerConnection::test_custom_peer_id_and_keepalive();
}

BOOST_AUTO_TEST_CASE(test_oversized_prefix_rejected)
{
	test_PeerConnection::test_oversized_prefix_rejected();
}

BOOST_AUTO_TEST_CASE(test_choke_then_unchoke)
{
	test_PeerConnection::test_choke_then_unchoke();
}

BOOST_AUTO_TEST_CASE(test_corrupt_piece_index)
{
	test_PeerConnection::test_corrupt_piece_index();
}

BOOST_AUTO_TEST_CASE(test_failed_connect_leaves_no_stale_deadline)
{
	test_PeerConnection::test_failed_connect_leaves_no_stale_deadline();
}