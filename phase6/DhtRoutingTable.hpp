#ifndef DHT_ROUTING_TABLE_HPP
#define DHT_ROUTING_TABLE_HPP

#include "DhtWire.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

// Kademlia routing table (BEP 5, v1 simplification).
// The table starts as a single bucket covering 0..2^160. A bucket holds at
// most k = 8 nodes. When a bucket containing the node's own id is full, it
// splits in half and the nodes are redistributed. A full bucket not
// containing the node's own id rejects new nodes. Good/questionable/bad
// node states and 15-minute freshness are not implemented in v1: every
// inserted node is treated as good.

class DhtRoutingTable
{
	public:
		static constexpr size_t kBucketSize = 8;
		static constexpr size_t kAlpha = 3;

		explicit DhtRoutingTable(const NodeId& self) : m_self(self)
		{
			m_buckets.push_back(Bucket{0, 0, {}});
		}

		void insert(const DhtNode& node)
		{
			if (node.id == m_self)
			{
				return;
			}

			size_t index = bucket_index_for(node.id);

			if (has_node(m_buckets[index], node.id))
			{
				return;
			}

			if (m_buckets[index].nodes.size() < kBucketSize)
			{
				m_buckets[index].nodes.push_back(node);
				return;
			}

			if (!in_range(m_buckets[index], m_self))
			{
				return; // full bucket not containing self: reject
			}

			split_bucket(index);
			insert(node);
		}

		std::vector<DhtNode> closest(const NodeId& target, size_t count) const
		{
			std::vector<DhtNode> all;

			for (const Bucket& bucket : m_buckets)
			{
				all.insert(all.end(), bucket.nodes.begin(), bucket.nodes.end());
			}

			std::sort(all.begin(), all.end(), [&target](const DhtNode & a, const DhtNode & b)
			{
				return distance_less(a.id, b.id, target);
			});

			if (all.size() > count)
			{
				all.resize(count);
			}

			return all;
		}

		size_t bucket_count() const
		{
			return m_buckets.size();
		}

	private:
		// A bucket covers all ids sharing the first prefix_length bits,
		// whose value (right-aligned) is prefix_bits.
		struct Bucket
		{
			size_t prefix_length;
			uint64_t prefix_bits;
			std::vector<DhtNode> nodes;
		};

		NodeId m_self;
		std::vector<Bucket> m_buckets;

		static uint64_t prefix_of(const NodeId& id, size_t prefix_length)
		{
			uint64_t value = 0;

			for (size_t i = 0; i < prefix_length; ++i)
			{
				const size_t byte_index = i / 8;
				const size_t bit_index = 7 - (i % 8);
				const bool bit = (std::to_integer<uint8_t>(id[byte_index]) >> bit_index) & 1U;
				value = (value << 1) | static_cast<uint64_t>(bit);
			}

			return value;
		}

		static bool in_range(const Bucket& bucket, const NodeId& id)
		{
			return prefix_of(id, bucket.prefix_length) == bucket.prefix_bits;
		}

		static bool has_node(const Bucket& bucket, const NodeId& id)
		{
			return std::any_of(bucket.nodes.begin(), bucket.nodes.end(), [&id](const DhtNode & node)
			{
				return node.id == id;
			});
		}

		size_t bucket_index_for(const NodeId& id) const
		{
			const auto it = std::find_if(m_buckets.begin(), m_buckets.end(), [&id](const Bucket & bucket)
			{
				return in_range(bucket, id);
			});

			if (it == m_buckets.end())
			{
				return 0; // unreachable: buckets partition the whole id space
			}

			return static_cast<size_t>(std::distance(m_buckets.begin(), it));
		}

		void split_bucket(size_t index)
		{
			// Index-based access only: push_back may reallocate m_buckets.
			const size_t new_length = m_buckets[index].prefix_length + 1;
			const uint64_t base = m_buckets[index].prefix_bits << 1;
			std::vector<DhtNode> nodes = std::move(m_buckets[index].nodes);
			m_buckets[index].prefix_length = new_length;
			m_buckets[index].prefix_bits = base;
			m_buckets[index].nodes.clear();

			Bucket upper;
			upper.prefix_length = new_length;
			upper.prefix_bits = base | 1U;
			m_buckets.push_back(std::move(upper));

			for (const DhtNode& node : nodes)
			{
				if (prefix_of(node.id, new_length) == base)
				{
					m_buckets[index].nodes.push_back(node);
				}
				else
				{
					m_buckets.back().nodes.push_back(node);
				}
			}
		}

		static bool distance_less(const NodeId& a, const NodeId& b, const NodeId& target)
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
};

#endif
