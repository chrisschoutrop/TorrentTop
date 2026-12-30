// Experiment: BEP 5 DHT client against two local mock DHT nodes.
// The first node answers find_node with the second node's id; the
// second answers get_peers with canned peers. Asserts the client
// discovers the canned peers through the iterative lookup.

#include "DhtClient.hpp"
#include "mock_dht_node.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <utility>
#include <vector>

namespace
{
NodeId make_id(uint8_t first_byte, uint8_t second_byte = 0)
{
	NodeId id{};
	id[0] = static_cast<std::byte>(first_byte);
	id[1] = static_cast<std::byte>(second_byte);
	return id;
}

DhtNode make_node(const NodeId& id, uint16_t port)
{
	DhtNode node;
	node.id = id;
	node.ip = "127.0.0.1";
	node.port = port;
	return node;
}
}

int main()
{
	try
	{
		MockDhtNodeConfig second_config;
		second_config.node_id = make_id(0x20);
		second_config.canned_peers = {{"192.168.1.1", 6881}, {"10.0.0.2", 51413}};
		second_config.token = "tok1";
		mock_dht_node second(second_config);

		MockDhtNodeConfig first_config;
		first_config.node_id = make_id(0x10);
		first_config.canned_nodes = {make_node(make_id(0x20), second.port())};
		mock_dht_node first(first_config);

		DhtConfig config;
		config.transport = DhtTransport::Config(std::chrono::milliseconds(2000), 65536);
		config.bootstrap_nodes = {{"127.0.0.1", first.port()}};
		DhtClient client(config);

		const std::vector<DhtNode> found = client.find_node(make_id(0x00));

		if (found.empty())
		{
			throw std::runtime_error("#6b7a01: find_node returned no nodes");
		}

		const std::vector<Peer> peers = client.get_peers(make_id(0x00));

		if (peers.size() != 2)
		{
			throw std::runtime_error("#6b7a02: get_peers did not return the two canned peers");
		}

		if (peers[0].ip != "192.168.1.1" || peers[0].port != 6881 || peers[1].ip != "10.0.0.2" || peers[1].port != 51413)
		{
			throw std::runtime_error("#6b7a03: get_peers returned unexpected peers");
		}

		std::cout << "exp_dht OK: find_node returned " << found.size() << " node(s), get_peers returned "
		          << peers.size() << " peer(s)\n";
		return 0;
	}
	catch (const std::exception& e)
	{
		std::cerr << "exp_dht failed: " << e.what() << '\n';
		return 1;
	}
}
