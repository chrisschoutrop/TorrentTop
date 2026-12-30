#include "DhtClient.hpp"
#include "mock_dht_node.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#define BOOST_TEST_MODULE test_DhtClient
#include <boost/test/unit_test.hpp>

namespace
{
NodeId make_id(uint8_t first_byte, uint8_t second_byte = 0)
{
	NodeId id{};
	id[0] = static_cast<std::byte>(first_byte);
	id[1] = static_cast<std::byte>(second_byte);
	return id;
}

DhtNode make_node(const NodeId& id, uint16_t port = 6881)
{
	DhtNode node;
	node.id = id;
	node.ip = "127.0.0.1";
	node.port = port;
	return node;
}

DhtConfig make_config(std::vector<std::pair<std::string, uint16_t>> bootstrap_nodes = {})
{
	DhtConfig config;
	config.transport = DhtTransport::Config(std::chrono::milliseconds(200), 65536);
	config.bootstrap_nodes = std::move(bootstrap_nodes);
	return config;
}

bool contains_id(const std::vector<DhtNode>& nodes, const NodeId& id)
{
	return std::any_of(nodes.begin(), nodes.end(), [&id](const DhtNode & node)
	{
		return node.id == id;
	});
}
}

BOOST_AUTO_TEST_CASE(test_ping_mock_succeeds)
{
	MockDhtNodeConfig mock_config;
	mock_config.node_id = make_id(0x42);
	mock_dht_node mock(mock_config);
	DhtClient client(make_config({{"127.0.0.1", mock.port()}}));
	BOOST_CHECK(client.ping(make_node(make_id(0x42), mock.port())));
	BOOST_CHECK_EQUAL(mock.request_count(), static_cast<size_t>(1));
	const std::vector<DhtRequest> requests = mock.received_requests();
	BOOST_REQUIRE_EQUAL(requests.size(), static_cast<size_t>(1));
	BOOST_CHECK_EQUAL(requests[0].query, "ping");
	const auto id_it = requests[0].arguments.find(bencode_detail::make_key("id"));
	BOOST_REQUIRE(id_it != requests[0].arguments.end());
	BOOST_CHECK(id_it->second.is_bytes());
	BOOST_CHECK_EQUAL(id_it->second.get_bytes().size(), static_cast<size_t>(20));
	BOOST_CHECK(id_it->second.get_bytes() == Bytes(client.self_id().begin(), client.self_id().end()));
}

BOOST_AUTO_TEST_CASE(test_ping_closed_port_returns_false)
{
	DhtClient client(make_config());
	BOOST_CHECK(!client.ping(make_node(make_id(0x01), 9)));
}

BOOST_AUTO_TEST_CASE(test_find_node_returns_canned_nodes_and_inserts_responder)
{
	MockDhtNodeConfig mock_config;
	mock_config.node_id = make_id(0x10);
	mock_config.canned_nodes = {make_node(make_id(0x01), 6881), make_node(make_id(0x02), 6882), make_node(make_id(0x03), 6883)};
	mock_dht_node mock(mock_config);
	DhtClient client(make_config({{"127.0.0.1", mock.port()}}));
	const std::vector<DhtNode> result = client.find_node(make_id(0x00));
	BOOST_CHECK(contains_id(result, make_id(0x01)));
	BOOST_CHECK(contains_id(result, make_id(0x02)));
	BOOST_CHECK(contains_id(result, make_id(0x03)));
	BOOST_CHECK(contains_id(client.routing_table().closest(make_id(0x00), 8), make_id(0x10)));
}

BOOST_AUTO_TEST_CASE(test_find_node_terminates_when_responder_returns_itself)
{
	// Regression: bootstrap seeds have no known id, so a responder
	// that adopts a real id from its response must still match the
	// seed it was queried as. Before the fix, same_node() compared
	// ids unconditionally, the adopted responder looked unqueried,
	// and find_node() re-queried it forever (100% CPU, unkillable
	// via SIGINT because the worker thread never returned).
	MockDhtNodeConfig mock_config;
	mock_config.node_id = make_id(0x10);
	mock_dht_node mock(mock_config);
	mock_config.canned_nodes = {make_node(make_id(0x10), mock.port())};
	mock_dht_node self_returning(mock_config);

	DhtClient client(make_config({{"127.0.0.1", self_returning.port()}}));
	const std::vector<DhtNode> result = client.find_node(make_id(0x00));
	BOOST_CHECK(contains_id(result, make_id(0x10)));
	BOOST_CHECK_EQUAL(self_returning.request_count(), static_cast<size_t>(1));
}

BOOST_AUTO_TEST_CASE(test_find_node_skips_dropping_mock)
{
	MockDhtNodeConfig dropping_config;
	dropping_config.node_id = make_id(0x80);
	dropping_config.drop_responses = true;
	mock_dht_node dropping(dropping_config);

	MockDhtNodeConfig good_config;
	good_config.node_id = make_id(0x10);
	good_config.canned_nodes = {make_node(make_id(0x01), 6881)};
	mock_dht_node good(good_config);

	DhtClient client(make_config({{"127.0.0.1", dropping.port()}, {"127.0.0.1", good.port()}}));
	const std::vector<DhtNode> result = client.find_node(make_id(0x00));
	BOOST_CHECK(contains_id(result, make_id(0x01)));
	BOOST_CHECK_EQUAL(dropping.request_count(), static_cast<size_t>(1));
}

BOOST_AUTO_TEST_CASE(test_find_node_ignores_wrong_transaction_id)
{
	MockDhtNodeConfig mock_config;
	mock_config.node_id = make_id(0x10);
	mock_config.canned_nodes = {make_node(make_id(0x01), 6881)};
	mock_config.corrupt_transaction_id = true;
	mock_dht_node mock(mock_config);
	DhtClient client(make_config({{"127.0.0.1", mock.port()}}));
	const std::vector<DhtNode> result = client.find_node(make_id(0x00));
	BOOST_CHECK(result.empty());
	BOOST_CHECK_EQUAL(mock.request_count(), static_cast<size_t>(1));
}

BOOST_AUTO_TEST_CASE(test_get_peers_returns_canned_peers_and_stores_token)
{
	MockDhtNodeConfig mock_config;
	mock_config.node_id = make_id(0x10);
	mock_config.canned_peers = {{"192.168.1.1", 6881}, {"10.0.0.2", 51413}};
	mock_config.token = "tok1";
	mock_dht_node mock(mock_config);
	DhtClient client(make_config({{"127.0.0.1", mock.port()}}));
	const std::vector<Peer> peers = client.get_peers(make_id(0x00));
	BOOST_REQUIRE_EQUAL(peers.size(), static_cast<size_t>(2));
	BOOST_CHECK_EQUAL(peers[0].ip, "192.168.1.1");
	BOOST_CHECK_EQUAL(peers[0].port, 6881);
	BOOST_CHECK_EQUAL(peers[1].ip, "10.0.0.2");
	BOOST_CHECK_EQUAL(peers[1].port, 51413);
	BOOST_CHECK_EQUAL(mock.request_count(), static_cast<size_t>(1));
	const std::vector<DhtRequest> requests = mock.received_requests();
	BOOST_REQUIRE_EQUAL(requests.size(), static_cast<size_t>(1));
	BOOST_CHECK_EQUAL(requests[0].query, "get_peers");
	const auto id_it = requests[0].arguments.find(bencode_detail::make_key("id"));
	BOOST_REQUIRE(id_it != requests[0].arguments.end());
	BOOST_CHECK(id_it->second.is_bytes());
	BOOST_CHECK_EQUAL(id_it->second.get_bytes().size(), static_cast<size_t>(20));
	const auto hash_it = requests[0].arguments.find(bencode_detail::make_key("info_hash"));
	BOOST_REQUIRE(hash_it != requests[0].arguments.end());
	BOOST_CHECK(hash_it->second.is_bytes());
	BOOST_CHECK_EQUAL(hash_it->second.get_bytes().size(), static_cast<size_t>(20));
	BOOST_CHECK(requests[0].arguments.find(bencode_detail::make_key("token")) == requests[0].arguments.end());
}

BOOST_AUTO_TEST_CASE(test_announce_peer_with_stored_token_succeeds)
{
	MockDhtNodeConfig mock_config;
	mock_config.node_id = make_id(0x10);
	mock_config.canned_peers = {{"192.168.1.1", 6881}};
	mock_config.token = "tok1";
	mock_dht_node mock(mock_config);
	DhtClient client(make_config({{"127.0.0.1", mock.port()}}));
	BOOST_REQUIRE(!client.get_peers(make_id(0x00)).empty());
	BOOST_CHECK(client.announce_peer(make_id(0x00), 6881, true));
	BOOST_CHECK_EQUAL(mock.request_count(), static_cast<size_t>(2));
	const std::vector<DhtRequest> requests = mock.received_requests();
	BOOST_REQUIRE_EQUAL(requests.size(), static_cast<size_t>(2));
	BOOST_CHECK_EQUAL(requests[1].query, "announce_peer");
	const auto port_it = requests[1].arguments.find(bencode_detail::make_key("port"));
	BOOST_REQUIRE(port_it != requests[1].arguments.end());
	BOOST_CHECK(port_it->second.is_int());
	BOOST_CHECK_EQUAL(port_it->second.get_int(), static_cast<int64_t>(6881));
	const auto implied_it = requests[1].arguments.find(bencode_detail::make_key("implied_port"));
	BOOST_REQUIRE(implied_it != requests[1].arguments.end());
	BOOST_CHECK(implied_it->second.is_int());
	BOOST_CHECK_EQUAL(implied_it->second.get_int(), static_cast<int64_t>(1));
	const auto token_it = requests[1].arguments.find(bencode_detail::make_key("token"));
	BOOST_REQUIRE(token_it != requests[1].arguments.end());
	BOOST_CHECK(token_it->second.is_bytes());
	BOOST_CHECK_EQUAL(bencode_detail::bytes_to_string(token_it->second.get_bytes()), "tok1");
}

BOOST_AUTO_TEST_CASE(test_announce_peer_without_token_sends_nothing)
{
	MockDhtNodeConfig mock_config;
	mock_config.node_id = make_id(0x10);
	mock_dht_node mock(mock_config);
	DhtClient client(make_config({{"127.0.0.1", mock.port()}}));
	BOOST_CHECK(!client.announce_peer(make_id(0x00), 6881));
	BOOST_CHECK_EQUAL(mock.request_count(), static_cast<size_t>(0));
}

BOOST_AUTO_TEST_CASE(test_get_peers_error_response_returns_collected)
{
	MockDhtNodeConfig mock_config;
	mock_config.node_id = make_id(0x10);
	mock_config.error_responses = true;
	mock_dht_node mock(mock_config);
	DhtClient client(make_config({{"127.0.0.1", mock.port()}}));
	const std::vector<Peer> peers = client.get_peers(make_id(0x00));
	BOOST_CHECK(peers.empty());
	BOOST_CHECK_EQUAL(mock.request_count(), static_cast<size_t>(1));
}
