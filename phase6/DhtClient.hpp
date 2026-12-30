#ifndef DHT_CLIENT_HPP
#define DHT_CLIENT_HPP

#include "DhtRoutingTable.hpp"
#include "DhtWire.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <random>
#include <string>
#include <utility>
#include <vector>

// BEP 5 DHT client (v1): ping and iterative find_node lookups over UDP.
// Every outgoing query carries the sender's own 20-byte id. The BEP 5
// BitTorrent Protocol Extension (reserved-flag last bit + 0x09 PORT
// message) is not implemented in v1; the routing table is seeded only
// from torrent nodes, bootstrap nodes, and query responses.

struct DhtConfig
{
	DhtTransport::Config transport;
	std::vector<std::pair<std::string, uint16_t>> bootstrap_nodes;
	size_t max_peers = 50;
};

class DhtClient
{
	public:
		// Upper bound on queries issued by one find_node()/get_peers()
		// lookup, so a peer returning fresh nodes forever cannot spin
		// the lookup indefinitely.
		static constexpr size_t kMaxLookupQueries = 64;

		explicit DhtClient(DhtConfig config) : m_config(std::move(config)), m_transport(m_config.transport), m_routing_table(m_self_id)
		{
			std::random_device random;
			std::generate(m_self_id.begin(), m_self_id.end(), [&random]()
			{
				return static_cast<std::byte>(random() & 0xFF);
			});
		}

		bool ping(const DhtNode & node)
		{
			Dict arguments;
			arguments[bencode_detail::make_key("id")] = BencodeValue(Bytes(m_self_id.begin(), m_self_id.end()));
			const std::string transaction_id = make_transaction_id();
			const std::vector<std::byte> request = build_request(transaction_id, "ping", arguments);
			const std::optional<DhtResponse> response = m_transport.send_and_wait(node.ip, node.port, request, transaction_id);

			if (!response.has_value() || response->error_message.has_value())
			{
				return false;
			}

			m_routing_table.insert(node);
			return true;
		}

		std::vector<DhtNode> find_node(const NodeId & target)
		{
			std::vector<DhtNode> shortlist = seed_shortlist(target);
			std::vector<DhtNode> queried;
			// Nodes learned from responses: responders plus every node
			// merged from a returned `nodes` blob. Unqueried bootstrap
			// seeds (unknown id) are not results.
			std::vector<DhtNode> known;

			// Hard cap on queries per lookup: a misbehaving peer
			// returning fresh nodes forever must not spin the
			// lookup indefinitely.
			while (queried.size() < kMaxLookupQueries)
			{
				std::sort(shortlist.begin(), shortlist.end(), [&target](const DhtNode & a, const DhtNode & b)
				{
					return distance_less(a.id, b.id, target);
				});

				const auto next_it = std::find_if(shortlist.begin(), shortlist.end(), [&queried](const DhtNode & candidate)
				{
					return !already_queried(queried, candidate);
				});

				if (next_it == shortlist.end())
				{
					break;
				}

				const DhtNode node = *next_it;
				queried.push_back(node);

				Dict arguments;
				arguments[bencode_detail::make_key("id")] = BencodeValue(Bytes(m_self_id.begin(), m_self_id.end()));
				arguments[bencode_detail::make_key("target")] = BencodeValue(Bytes(target.begin(), target.end()));
				const std::optional<DhtResponse> response = query_node(node, "find_node", arguments);

				if (!response.has_value() || response->error_message.has_value())
				{
					continue;
				}

				const DhtNode responder = adopt_responder_id(node, *response);
				m_routing_table.insert(responder);

				if (!already_in(known, responder))
				{
					known.push_back(responder);
				}

				for (const DhtNode& returned_node : decode_nodes_blob(*response))
				{
					if (!already_in(known, returned_node))
					{
						known.push_back(returned_node);
					}

					if (!already_queried(queried, returned_node) && !already_in(shortlist, returned_node))
					{
						shortlist.push_back(returned_node);
					}
				}

				if (k_closest_queried(shortlist, queried))
				{
					break;
				}
			}

			std::sort(known.begin(), known.end(), [&target](const DhtNode & a, const DhtNode & b)
			{
				return distance_less(a.id, b.id, target);
			});

			if (known.size() > DhtRoutingTable::kBucketSize)
			{
				known.resize(DhtRoutingTable::kBucketSize);
			}

			return known;
		}

		std::vector<Peer> get_peers(const std::array<std::byte, 20> & info_hash)
		{
			std::vector<DhtNode> shortlist = seed_shortlist(info_hash);
			std::vector<DhtNode> queried;
			std::vector<Peer> peers;

			// Hard cap on queries per lookup: a misbehaving peer
			// returning fresh nodes forever must not spin the
			// lookup indefinitely.
			while (queried.size() < kMaxLookupQueries)
			{
				std::sort(shortlist.begin(), shortlist.end(), [&info_hash](const DhtNode & a, const DhtNode & b)
				{
					return distance_less(a.id, b.id, info_hash);
				});

				const auto next_it = std::find_if(shortlist.begin(), shortlist.end(), [&queried](const DhtNode & candidate)
				{
					return !already_queried(queried, candidate);
				});

				if (next_it == shortlist.end())
				{
					break;
				}

				const DhtNode node = *next_it;
				queried.push_back(node);

				Dict arguments;
				arguments[bencode_detail::make_key("id")] = BencodeValue(Bytes(m_self_id.begin(), m_self_id.end()));
				arguments[bencode_detail::make_key("info_hash")] = BencodeValue(Bytes(info_hash.begin(), info_hash.end()));
				const std::optional<DhtResponse> response = query_node(node, "get_peers", arguments);

				if (!response.has_value() || response->error_message.has_value())
				{
					continue;
				}

				const DhtNode responder = adopt_responder_id(node, *response);
				m_routing_table.insert(responder);
				store_token(responder, *response);

				bool got_peers = false;
				const auto values_it = response->values.find(bencode_detail::make_key("values"));

				if (values_it != response->values.end() && values_it->second.is_list())
				{
					for (const BencodeValue& element : values_it->second.get_list())
					{
						if (!element.is_bytes())
						{
							continue;
						}

						try
						{
							const std::vector<Peer> decoded = decode_compact_peers(element.get_bytes());
							peers.insert(peers.end(), decoded.begin(), decoded.end());
							got_peers = got_peers || !decoded.empty();
						}
						catch (const std::exception&)
						{
							// Skip malformed compact peer entries.
						}
					}
				}

				const std::vector<DhtNode> returned_nodes = decode_nodes_blob(*response);
				std::vector<DhtNode> fresh;
				std::copy_if(returned_nodes.begin(), returned_nodes.end(), std::back_inserter(fresh), [&queried, &shortlist](const DhtNode & returned_node)
				{
					return !already_queried(queried, returned_node) && !already_in(shortlist, returned_node);
				});
				shortlist.insert(shortlist.end(), fresh.begin(), fresh.end());

				if (got_peers || k_closest_queried(shortlist, queried))
				{
					break;
				}
			}

			if (m_config.max_peers > 0 && peers.size() > m_config.max_peers)
			{
				peers.resize(m_config.max_peers);
			}

			return peers;
		}

		bool announce_peer(const std::array<std::byte, 20> & info_hash, uint16_t port, bool implied_port = false)
		{
			// Announce only to a node that issued a token during a
			// get_peers lookup; without one, send nothing.
			const std::optional<TokenEntry> entry = closest_token_entry(info_hash);

			if (!entry.has_value())
			{
				return false;
			}

			Dict arguments;
			arguments[bencode_detail::make_key("id")] = BencodeValue(Bytes(m_self_id.begin(), m_self_id.end()));
			arguments[bencode_detail::make_key("info_hash")] = BencodeValue(Bytes(info_hash.begin(), info_hash.end()));
			arguments[bencode_detail::make_key("port")] = BencodeValue(static_cast<int64_t>(port));
			arguments[bencode_detail::make_key("implied_port")] = BencodeValue(implied_port ? static_cast<int64_t>(1) : static_cast<int64_t>(0));
			arguments[bencode_detail::make_key("token")] = BencodeValue(entry->token);
			const std::optional<DhtResponse> response = query_node(entry->node, "announce_peer", arguments);

			if (!response.has_value() || response->error_message.has_value())
			{
				return false;
			}

			m_routing_table.insert(entry->node);
			return true;
		}

		DhtRoutingTable & routing_table()
		{
			return m_routing_table;
		}

		const NodeId & self_id() const
		{
			return m_self_id;
		}

	private:
		struct TokenEntry
		{
			DhtNode node;
			Bytes token;
		};

		DhtConfig m_config;
		DhtTransport m_transport;
		NodeId m_self_id{};
		DhtRoutingTable m_routing_table;
		bool m_bootstrapped = false;
		std::vector<TokenEntry> m_tokens;

		std::vector<DhtNode> seed_shortlist(const NodeId & target)
		{
			std::vector<DhtNode> shortlist = m_routing_table.closest(target, DhtRoutingTable::kBucketSize);

			if (!m_bootstrapped)
			{
				m_bootstrapped = true;

				for (const auto& [host, port] : m_config.bootstrap_nodes)
				{
					DhtNode node;
					node.ip = host;
					node.port = port;
					shortlist.push_back(std::move(node));
				}
			}

			return shortlist;
		}

		std::optional<DhtResponse> query_node(const DhtNode & node, const std::string & query, const Dict & arguments)
		{
			const std::string transaction_id = make_transaction_id();
			const std::vector<std::byte> request = build_request(transaction_id, query, arguments);
			return m_transport.send_and_wait(node.ip, node.port, request, transaction_id);
		}

		// Bootstrap nodes have no known id; adopt the id the
		// responder reports in its response.
		static DhtNode adopt_responder_id(const DhtNode & node, const DhtResponse & response)
		{
			DhtNode responder = node;
			const auto id_it = response.values.find(bencode_detail::make_key("id"));

			if (id_it != response.values.end() && id_it->second.is_bytes() && id_it->second.get_bytes().size() == 20)
			{
				std::copy_n(id_it->second.get_bytes().begin(), 20, responder.id.begin());
			}

			return responder;
		}

		static std::vector<DhtNode> decode_nodes_blob(const DhtResponse & response)
		{
			const auto nodes_it = response.values.find(bencode_detail::make_key("nodes"));

			if (nodes_it == response.values.end() || !nodes_it->second.is_bytes())
			{
				return {};
			}

			try
			{
				return decode_compact_nodes(nodes_it->second.get_bytes());
			}
			catch (const std::exception&)
			{
				return {};
			}
		}

		// True once the k closest shortlist entries have all been
		// queried: no unqueried node can be closer than the k-th
		// closest entry.
		static bool k_closest_queried(const std::vector<DhtNode>& shortlist, const std::vector<DhtNode>& queried)
		{
			size_t queried_closest = 0;

			for (const DhtNode& candidate : shortlist)
			{
				if (queried_closest >= DhtRoutingTable::kBucketSize)
				{
					break;
				}

				if (already_queried(queried, candidate))
				{
					++queried_closest;
				}
				else
				{
					break;
				}
			}

			return queried_closest >= DhtRoutingTable::kBucketSize;
		}

		void store_token(const DhtNode & node, const DhtResponse & response)
		{
			const auto token_it = response.values.find(bencode_detail::make_key("token"));

			if (token_it == response.values.end() || !token_it->second.is_bytes())
			{
				return;
			}

			const auto existing = std::find_if(m_tokens.begin(), m_tokens.end(), [&node](const TokenEntry & entry)
			{
				return same_node(entry.node, node);
			});

			if (existing != m_tokens.end())
			{
				existing->token = token_it->second.get_bytes();
				return;
			}

			m_tokens.push_back(TokenEntry{node, token_it->second.get_bytes()});
		}

		std::optional<TokenEntry> closest_token_entry(const NodeId & target) const
		{
			if (m_tokens.empty())
			{
				return std::nullopt;
			}

			const TokenEntry* best = &m_tokens.front();

			for (const TokenEntry& entry : m_tokens)
			{
				if (distance_less(entry.node.id, best->node.id, target))
				{
					best = &entry;
				}
			}

			return *best;
		}

		static bool distance_less(const NodeId & a, const NodeId & b, const NodeId & target)
		{
			for (size_t i = 0; i < a.size(); ++i)
			{
				const uint8_t da = std::to_integer<uint8_t>(a[i] ^ target[i]);
				const uint8_t db = std::to_integer<uint8_t>(b[i] ^ target[i]);

				if (da != db)
				{
					return da < db;
				}
			}

			return false;
		}

		// Node identity for lookup bookkeeping. Bootstrap seeds have
		// no known id (all-zero), so a responder that adopts a real
		// id from its response must still match the seed it was
		// queried as: when either id is unknown, ip:port alone
		// identifies the node. Comparing ids unconditionally made
		// every adopted responder look unqueried, so find_node() /
		// get_peers() re-queried the same nodes forever.
		static bool same_node(const DhtNode & a, const DhtNode & b)
		{
			if (a.ip != b.ip || a.port != b.port)
			{
				return false;
			}

			const NodeId zero_id{};
			return a.id == zero_id || b.id == zero_id || a.id == b.id;
		}

		static bool already_queried(const std::vector<DhtNode>& queried, const DhtNode & node)
		{
			return std::any_of(queried.begin(), queried.end(), [&node](const DhtNode & other)
			{
				return same_node(other, node);
			});
		}

		static bool already_in(const std::vector<DhtNode>& nodes, const DhtNode & node)
		{
			return std::any_of(nodes.begin(), nodes.end(), [&node](const DhtNode & other)
			{
				return same_node(other, node);
			});
		}

};

#endif
