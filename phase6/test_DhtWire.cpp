#include "DhtWire.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

#include <boost/asio.hpp>
#include <boost/asio/ip/udp.hpp>

#define BOOST_TEST_MODULE test_DhtWire
#include <boost/test/unit_test.hpp>

namespace
{
NodeId make_id(uint8_t fill)
{
	NodeId id{};
	id.fill(static_cast<std::byte>(fill));
	return id;
}

Bytes id_to_bytes(const NodeId& id)
{
	return Bytes(id.begin(), id.end());
}

Dict make_response_dict(const std::string& transaction_id, const std::string& type, const Dict& payload)
{
	Dict dict;
	dict[bencode_detail::make_key("t")] = BencodeValue(bencode_detail::string_to_bytes(transaction_id));
	dict[bencode_detail::make_key("y")] = BencodeValue(bencode_detail::string_to_bytes(type));

	if (type == "r")
	{
		dict[bencode_detail::make_key("r")] = BencodeValue(payload);
	}
	else
	{
		dict[bencode_detail::make_key("e")] = BencodeValue(payload);
	}

	return dict;
}

std::vector<std::byte> encode_response(const std::string& transaction_id, const std::string& type, const Dict& payload)
{
	return encode_dict(make_response_dict(transaction_id, type, payload));
}
}

BOOST_AUTO_TEST_CASE(test_compact_peers_round_trip)
{
	const std::vector<Peer> peers = {{"192.168.1.1", 6881}, {"10.0.0.2", 51413}, {"127.0.0.1", 1}};
	const std::vector<std::byte> encoded = encode_compact_peers(peers);
	BOOST_CHECK_EQUAL(encoded.size(), static_cast<size_t>(18));
	BOOST_CHECK_EQUAL(std::to_integer<uint8_t>(encoded[0]), 192);
	BOOST_CHECK_EQUAL(std::to_integer<uint8_t>(encoded[1]), 168);
	BOOST_CHECK_EQUAL(std::to_integer<uint8_t>(encoded[4]), 0x1A); // 6881 >> 8
	BOOST_CHECK_EQUAL(std::to_integer<uint8_t>(encoded[5]), 0xE1); // 6881 & 0xFF
	const std::vector<Peer> decoded = decode_compact_peers(encoded);
	BOOST_REQUIRE_EQUAL(decoded.size(), peers.size());

	for (size_t i = 0; i < peers.size(); ++i)
	{
		BOOST_CHECK_EQUAL(decoded[i].ip, peers[i].ip);
		BOOST_CHECK_EQUAL(decoded[i].port, peers[i].port);
	}
}

BOOST_AUTO_TEST_CASE(test_compact_peers_empty)
{
	BOOST_CHECK(encode_compact_peers({}).empty());
	BOOST_CHECK(decode_compact_peers({}).empty());
}

BOOST_AUTO_TEST_CASE(test_compact_peers_rejects_non_ipv4)
{
	BOOST_CHECK_THROW(encode_compact_peers({{"::1", 6881}}), std::invalid_argument);
	BOOST_CHECK_THROW(encode_compact_peers({{"not-an-ip", 6881}}), std::invalid_argument);
}

BOOST_AUTO_TEST_CASE(test_compact_peers_rejects_truncated)
{
	std::vector<std::byte> blob(5, std::byte(0));
	BOOST_CHECK_THROW(decode_compact_peers(blob), std::invalid_argument);
	blob.resize(7);
	BOOST_CHECK_THROW(decode_compact_peers(blob), std::invalid_argument);
}

BOOST_AUTO_TEST_CASE(test_compact_peers_rejects_too_many)
{
	std::vector<Peer> peers(kMaxCompactPeers + 1, Peer{"127.0.0.1", 6881});
	BOOST_CHECK_THROW(encode_compact_peers(peers), std::invalid_argument);
	std::vector<std::byte> blob((kMaxCompactPeers + 1) * 6, std::byte(0));
	BOOST_CHECK_THROW(decode_compact_peers(blob), std::invalid_argument);
}

BOOST_AUTO_TEST_CASE(test_compact_nodes_round_trip)
{
	const std::vector<DhtNode> nodes = {{make_id(0x11), "192.168.0.1", 6881}, {make_id(0x22), "10.1.2.3", 51413}};
	const std::vector<std::byte> encoded = encode_compact_nodes(nodes);
	BOOST_CHECK_EQUAL(encoded.size(), static_cast<size_t>(52));
	BOOST_CHECK_EQUAL(std::to_integer<uint8_t>(encoded[0]), 0x11);
	BOOST_CHECK_EQUAL(std::to_integer<uint8_t>(encoded[20]), 192);
	BOOST_CHECK_EQUAL(std::to_integer<uint8_t>(encoded[24]), 0x1A);
	const std::vector<DhtNode> decoded = decode_compact_nodes(encoded);
	BOOST_REQUIRE_EQUAL(decoded.size(), nodes.size());

	for (size_t i = 0; i < nodes.size(); ++i)
	{
		BOOST_CHECK(decoded[i].id == nodes[i].id);
		BOOST_CHECK_EQUAL(decoded[i].ip, nodes[i].ip);
		BOOST_CHECK_EQUAL(decoded[i].port, nodes[i].port);
	}
}

BOOST_AUTO_TEST_CASE(test_compact_nodes_rejects_truncated_and_too_many)
{
	std::vector<std::byte> blob(25, std::byte(0));
	BOOST_CHECK_THROW(decode_compact_nodes(blob), std::invalid_argument);
	blob.resize(27);
	BOOST_CHECK_THROW(decode_compact_nodes(blob), std::invalid_argument);
	std::vector<DhtNode> nodes(kMaxCompactNodes + 1, DhtNode{make_id(0x01), "127.0.0.1", 6881});
	BOOST_CHECK_THROW(encode_compact_nodes(nodes), std::invalid_argument);
	std::vector<std::byte> big((kMaxCompactNodes + 1) * 26, std::byte(0));
	BOOST_CHECK_THROW(decode_compact_nodes(big), std::invalid_argument);
}

BOOST_AUTO_TEST_CASE(test_build_request_shape)
{
	Dict arguments;
	arguments[bencode_detail::make_key("id")] = BencodeValue(id_to_bytes(make_id(0xAB)));
	const std::vector<std::byte> encoded = build_request("xy", "ping", arguments);
	Parser parser(encoded);
	const BencodeValue parsed = parser.parse();
	BOOST_REQUIRE(parsed.is_dict());
	const Dict& dict = parsed.get_dict();
	BOOST_CHECK(bencode_detail::bytes_to_string(dict.at(bencode_detail::make_key("t")).get_bytes()) == "xy");
	BOOST_CHECK(bencode_detail::bytes_to_string(dict.at(bencode_detail::make_key("y")).get_bytes()) == "q");
	BOOST_CHECK(bencode_detail::bytes_to_string(dict.at(bencode_detail::make_key("q")).get_bytes()) == "ping");
	BOOST_CHECK(bencode_detail::bytes_to_string(dict.at(bencode_detail::make_key("v")).get_bytes()) == kDhtClientVersion);
	BOOST_CHECK(dict.at(bencode_detail::make_key("a")).get_dict().at(bencode_detail::make_key("id")).get_bytes() == id_to_bytes(make_id(0xAB)));
}

BOOST_AUTO_TEST_CASE(test_parse_response_success)
{
	Dict payload;
	payload[bencode_detail::make_key("id")] = BencodeValue(id_to_bytes(make_id(0x33)));
	const std::vector<std::byte> encoded = encode_response("ab", "r", payload);
	const DhtResponse response = parse_response(encoded, "ab");
	BOOST_CHECK_EQUAL(response.transaction_id, "ab");
	BOOST_CHECK(!response.error_message.has_value());
	BOOST_CHECK(response.values.at(bencode_detail::make_key("id")).get_bytes() == id_to_bytes(make_id(0x33)));
}

BOOST_AUTO_TEST_CASE(test_parse_response_rejects_wrong_transaction_id)
{
	const std::vector<std::byte> encoded = encode_response("ab", "r", Dict{});
	BOOST_CHECK_THROW(parse_response(encoded, "zz"), std::invalid_argument);
}

BOOST_AUTO_TEST_CASE(test_parse_response_rejects_bad_shapes)
{
	BOOST_CHECK_THROW(parse_response(encode_bytes(bencode_detail::string_to_bytes("x")), "ab"), std::invalid_argument);
	Dict no_type;
	no_type[bencode_detail::make_key("t")] = BencodeValue(bencode_detail::string_to_bytes("ab"));
	BOOST_CHECK_THROW(parse_response(encode_dict(no_type), "ab"), std::invalid_argument);
	Dict bad_type;
	bad_type[bencode_detail::make_key("t")] = BencodeValue(bencode_detail::string_to_bytes("ab"));
	bad_type[bencode_detail::make_key("y")] = BencodeValue(bencode_detail::string_to_bytes("q"));
	BOOST_CHECK_THROW(parse_response(encode_dict(bad_type), "ab"), std::invalid_argument);
	Dict no_payload;
	no_payload[bencode_detail::make_key("t")] = BencodeValue(bencode_detail::string_to_bytes("ab"));
	no_payload[bencode_detail::make_key("y")] = BencodeValue(bencode_detail::string_to_bytes("r"));
	BOOST_CHECK_THROW(parse_response(encode_dict(no_payload), "ab"), std::invalid_argument);
}

BOOST_AUTO_TEST_CASE(test_parse_response_error_sanitized)
{
	Dict payload;
	payload[bencode_detail::make_key("msg")] = BencodeValue(bencode_detail::string_to_bytes("bad\nrequest\r\n\x01"));
	const std::vector<std::byte> encoded = encode_response("ab", "e", payload);
	const DhtResponse response = parse_response(encoded, "ab");
	BOOST_REQUIRE(response.error_message.has_value());
	BOOST_CHECK_EQUAL(*response.error_message, "bad\\nrequest\\r\\n\\x01");
	BOOST_CHECK(response.values.empty());
}

BOOST_AUTO_TEST_CASE(test_make_transaction_id_length)
{
	for (int i = 0; i < 20; ++i)
	{
		const std::string id = make_transaction_id();
		BOOST_CHECK_GE(id.size(), static_cast<size_t>(2));
		BOOST_CHECK_LE(id.size(), static_cast<size_t>(4));
	}
}

BOOST_AUTO_TEST_CASE(test_transport_round_trip_loopback)
{
	boost::asio::io_context io;
	boost::asio::ip::udp::socket server(io);
	server.open(boost::asio::ip::udp::v4());
	server.bind(boost::asio::ip::udp::endpoint(boost::asio::ip::address_v4::loopback(), 0));
	const uint16_t port = server.local_endpoint().port();
	std::thread responder([&]()
	{
		std::vector<std::byte> buffer(65536);
		boost::asio::ip::udp::endpoint remote;
		const size_t received = server.receive_from(boost::asio::buffer(buffer.data(), buffer.size()), remote);
		Dict payload;
		payload[bencode_detail::make_key("id")] = BencodeValue(id_to_bytes(make_id(0x44)));
		const std::vector<std::byte> reply = encode_response("tid1", "r", payload);
		server.send_to(boost::asio::buffer(reply.data(), reply.size()), remote);
		(void)received;
	});

	DhtTransport transport(DhtTransport::Config(std::chrono::milliseconds(2000)));
	const std::vector<std::byte> request = build_request("tid1", "ping", Dict{});
	const std::optional<DhtResponse> response = transport.send_and_wait("127.0.0.1", port, request, "tid1");
	responder.join();
	BOOST_REQUIRE(response.has_value());
	BOOST_CHECK_EQUAL(response->transaction_id, "tid1");
	BOOST_CHECK(response->values.at(bencode_detail::make_key("id")).get_bytes() == id_to_bytes(make_id(0x44)));
}

BOOST_AUTO_TEST_CASE(test_transport_timeout_returns_nullopt)
{
	DhtTransport transport(DhtTransport::Config(std::chrono::milliseconds(200)));
	const std::vector<std::byte> request = build_request("tid2", "ping", Dict{});
	const auto start = std::chrono::steady_clock::now();
	const std::optional<DhtResponse> response = transport.send_and_wait("127.0.0.1", 9, request, "tid2");
	const auto elapsed = std::chrono::steady_clock::now() - start;
	BOOST_CHECK(!response.has_value());
	BOOST_CHECK(elapsed < std::chrono::seconds(5));
}
