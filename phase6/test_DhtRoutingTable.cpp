#include "DhtRoutingTable.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#define BOOST_TEST_MODULE test_DhtRoutingTable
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
	return DhtNode{id, "127.0.0.1", port};
}
}

BOOST_AUTO_TEST_CASE(test_empty_table)
{
	DhtRoutingTable table(make_id(0x00));
	BOOST_CHECK_EQUAL(table.bucket_count(), static_cast<size_t>(1));
	BOOST_CHECK(table.closest(make_id(0xFF), 8).empty());
}

BOOST_AUTO_TEST_CASE(test_insert_and_closest_order)
{
	DhtRoutingTable table(make_id(0x00));
	table.insert(make_node(make_id(0x80)));
	table.insert(make_node(make_id(0x40)));
	table.insert(make_node(make_id(0x01)));
	table.insert(make_node(make_id(0xC0)));

	const std::vector<DhtNode> nearest = table.closest(make_id(0x00), 8);
	BOOST_REQUIRE_EQUAL(nearest.size(), static_cast<size_t>(4));
	BOOST_CHECK(nearest[0].id == make_id(0x01));
	BOOST_CHECK(nearest[1].id == make_id(0x40));
	BOOST_CHECK(nearest[2].id == make_id(0x80));
	BOOST_CHECK(nearest[3].id == make_id(0xC0));

	const std::vector<DhtNode> top_two = table.closest(make_id(0x00), 2);
	BOOST_REQUIRE_EQUAL(top_two.size(), static_cast<size_t>(2));
	BOOST_CHECK(top_two[0].id == make_id(0x01));
	BOOST_CHECK(top_two[1].id == make_id(0x40));
}

BOOST_AUTO_TEST_CASE(test_self_insertion_is_noop)
{
	DhtRoutingTable table(make_id(0x55));
	table.insert(make_node(make_id(0x55)));
	BOOST_CHECK(table.closest(make_id(0x55), 8).empty());
}

BOOST_AUTO_TEST_CASE(test_duplicate_insertion_is_noop)
{
	DhtRoutingTable table(make_id(0x00));
	table.insert(make_node(make_id(0x10)));
	table.insert(make_node(make_id(0x10), 9999));
	const std::vector<DhtNode> nearest = table.closest(make_id(0x00), 8);
	BOOST_REQUIRE_EQUAL(nearest.size(), static_cast<size_t>(1));
	BOOST_CHECK_EQUAL(nearest[0].port, 6881u);
}

BOOST_AUTO_TEST_CASE(test_full_bucket_without_self_rejects)
{
	// Self is 0x00 (first bit 0). Fill the single bucket with 8 high-half
	// nodes, then a low-half insert splits it; the high half is now full
	// and does not contain self, so a 9th high-half node is rejected.
	DhtRoutingTable table(make_id(0x00));

	for (uint8_t i = 0; i < 8; ++i)
	{
		table.insert(make_node(make_id(0x80, i)));
	}

	table.insert(make_node(make_id(0x10)));
	BOOST_CHECK_EQUAL(table.bucket_count(), static_cast<size_t>(2));
	const size_t before = table.closest(make_id(0xFF), 100).size();
	table.insert(make_node(make_id(0x80, 0xFF)));
	BOOST_CHECK_EQUAL(table.closest(make_id(0xFF), 100).size(), before);
	BOOST_CHECK_EQUAL(table.bucket_count(), static_cast<size_t>(2));
}

BOOST_AUTO_TEST_CASE(test_full_bucket_with_self_splits)
{
	// Self is 0x00. Fill the single bucket with 8 nodes, then a 9th
	// insert splits it into 0x00..0x7F and 0x80..0xFF.
	DhtRoutingTable table(make_id(0x00));

	for (uint8_t i = 0; i < 8; ++i)
	{
		table.insert(make_node(make_id(0x10, i)));
	}

	BOOST_CHECK_EQUAL(table.bucket_count(), static_cast<size_t>(1));
	table.insert(make_node(make_id(0x90)));
	BOOST_CHECK_EQUAL(table.bucket_count(), static_cast<size_t>(2));
	const std::vector<DhtNode> all = table.closest(make_id(0x00), 100);
	BOOST_REQUIRE_EQUAL(all.size(), static_cast<size_t>(9));
	BOOST_CHECK(all.back().id == make_id(0x90));
}

BOOST_AUTO_TEST_CASE(test_split_redistributes_nodes)
{
	// Self is 0x00. Insert 4 nodes in the low half and 4 in the high
	// half, then a 9th node in the low half: the split must keep all
	// 9 nodes and closest() must still return them in distance order.
	DhtRoutingTable table(make_id(0x00));

	for (uint8_t i = 0; i < 4; ++i)
	{
		table.insert(make_node(make_id(0x10, i)));
	}

	for (uint8_t i = 0; i < 4; ++i)
	{
		table.insert(make_node(make_id(0x90, i)));
	}

	table.insert(make_node(make_id(0x20)));
	BOOST_CHECK_EQUAL(table.bucket_count(), static_cast<size_t>(2));
	const std::vector<DhtNode> all = table.closest(make_id(0x00), 100);
	BOOST_REQUIRE_EQUAL(all.size(), static_cast<size_t>(9));
	BOOST_CHECK(all[0].id == make_id(0x10, 0));
	BOOST_CHECK(all[4].id == make_id(0x20));
	BOOST_CHECK(all.back().id == make_id(0x90, 3));
}

BOOST_AUTO_TEST_CASE(test_repeated_splits)
{
	// Self is 0x00. Fill the single bucket with 8 nodes in 0x10..0x1F,
	// then a high-half insert splits it once. A 0x20 insert splits the
	// low half, and since all 8 original nodes land in 0x00..0x1F, that
	// bucket splits again: 4 buckets total.
	DhtRoutingTable table(make_id(0x00));

	for (uint8_t i = 0; i < 8; ++i)
	{
		table.insert(make_node(make_id(0x10, i)));
	}

	table.insert(make_node(make_id(0x90))); // first split
	BOOST_CHECK_EQUAL(table.bucket_count(), static_cast<size_t>(2));
	table.insert(make_node(make_id(0x20)));
	BOOST_CHECK_EQUAL(table.bucket_count(), static_cast<size_t>(4));
	const std::vector<DhtNode> all = table.closest(make_id(0x00), 100);
	BOOST_REQUIRE_EQUAL(all.size(), static_cast<size_t>(10));
}
