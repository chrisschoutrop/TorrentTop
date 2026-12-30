#include "PiecePicker.hpp"

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <stdexcept>
#include <vector>

#define BOOST_TEST_MODULE test_PiecePicker
#include <boost/test/unit_test.hpp>

class test_PiecePicker
{
	public:
		static BitField make_bitfield(size_t piece_count, std::initializer_list<size_t> set_bits)
		{
			BitField bf(piece_count);

			for (size_t bit : set_bits)
			{
				bf.set_bit(bit);
			}

			return bf;
		}

		static void test_rarest_first()
		{
			PiecePicker picker(PiecePicker::Strategy::RarestFirst);
			picker.set_peer_availability(0, make_bitfield(3, {0, 1, 2}));
			picker.set_peer_availability(1, make_bitfield(3, {0, 2}));

			// Piece 1 has availability 1, pieces 0 and 2 have availability 2.
			const std::optional<uint32_t> first = picker.next_piece(make_bitfield(3, {}));
			BOOST_REQUIRE(first.has_value());
			BOOST_CHECK_EQUAL(*first, static_cast<uint32_t>(1));

			// Next rarest is piece 0 (tie with piece 2, lowest index wins).
			const std::optional<uint32_t> second = picker.next_piece(make_bitfield(3, {}));
			BOOST_REQUIRE(second.has_value());
			BOOST_CHECK_EQUAL(*second, static_cast<uint32_t>(0));
		}

		static void test_rarest_first_tie_lowest_index()
		{
			PiecePicker picker(PiecePicker::Strategy::RarestFirst);
			picker.set_peer_availability(0, make_bitfield(4, {0, 1, 2, 3}));
			picker.set_peer_availability(1, make_bitfield(4, {1, 3}));

			// Pieces 0 and 2 have availability 1; lowest index wins.
			const std::optional<uint32_t> pick = picker.next_piece(make_bitfield(4, {}));
			BOOST_REQUIRE(pick.has_value());
			BOOST_CHECK_EQUAL(*pick, static_cast<uint32_t>(0));
		}

		static void test_sequential()
		{
			PiecePicker picker(PiecePicker::Strategy::Sequential);
			picker.set_peer_availability(0, make_bitfield(4, {1, 3}));
			picker.set_peer_availability(1, make_bitfield(4, {0, 2, 3}));

			// Lowest eligible index regardless of availability.
			const std::optional<uint32_t> first = picker.next_piece(make_bitfield(4, {}));
			BOOST_REQUIRE(first.has_value());
			BOOST_CHECK_EQUAL(*first, static_cast<uint32_t>(0));

			const std::optional<uint32_t> second = picker.next_piece(make_bitfield(4, {}));
			BOOST_REQUIRE(second.has_value());
			BOOST_CHECK_EQUAL(*second, static_cast<uint32_t>(1));

			// Piece 2 is only in peer 1, piece 3 in both: sequential still
			// takes the lowest index.
			const std::optional<uint32_t> third = picker.next_piece(make_bitfield(4, {}));
			BOOST_REQUIRE(third.has_value());
			BOOST_CHECK_EQUAL(*third, static_cast<uint32_t>(2));
		}

		static void test_random_deterministic()
		{
			PiecePicker first(PiecePicker::Strategy::Random, 42);
			PiecePicker second(PiecePicker::Strategy::Random, 42);

			for (PiecePicker * picker :
			        {
			            &first, &second
			        })
			{
				picker->set_peer_availability(0, make_bitfield(5, {0, 1, 2, 3, 4}));
				picker->set_peer_availability(1, make_bitfield(5, {1, 3}));
			}

			const BitField have = make_bitfield(5, {4});
			const std::optional<uint32_t> first_pick = first.next_piece(have);
			const std::optional<uint32_t> second_pick = second.next_piece(have);
			BOOST_REQUIRE(first_pick.has_value());
			BOOST_REQUIRE(second_pick.has_value());
			BOOST_CHECK_EQUAL(*first_pick, *second_pick);
			BOOST_CHECK(*first_pick != 4);
			BOOST_CHECK(*first_pick < 5);
		}

		static void test_random_picks_are_eligible()
		{
			PiecePicker picker(PiecePicker::Strategy::Random, 7);
			picker.set_peer_availability(0, make_bitfield(6, {0, 2, 4}));
			picker.set_peer_availability(1, make_bitfield(6, {2, 3, 5}));

			const BitField have = make_bitfield(6, {0, 5});
			std::vector<uint32_t> picked;

			// Eligible set is {2, 3, 4}: exactly three picks.
			for (int i = 0; i < 3; ++i)
			{
				const std::optional<uint32_t> pick = picker.next_piece(have);
				BOOST_REQUIRE(pick.has_value());
				BOOST_CHECK(!have.get_bit(*pick));
				BOOST_CHECK(picker.availability_count(*pick) > 0);
				picked.push_back(*pick);
			}

			// All three picks are distinct: each was marked in-flight.
			for (size_t i = 0; i < picked.size(); ++i)
			{
				for (size_t j = i + 1; j < picked.size(); ++j)
				{
					BOOST_CHECK(picked[i] != picked[j]);
				}
			}

			// Eligible set exhausted: pieces 2, 3, 4 were the only ones.
			BOOST_CHECK(!picker.next_piece(have).has_value());
		}

		static void test_in_flight()
		{
			PiecePicker picker(PiecePicker::Strategy::Sequential);
			picker.set_peer_availability(0, make_bitfield(3, {0, 1, 2}));

			const std::optional<uint32_t> first = picker.next_piece(make_bitfield(3, {}));
			BOOST_REQUIRE(first.has_value());
			BOOST_CHECK_EQUAL(*first, static_cast<uint32_t>(0));

			// Second pick skips the in-flight piece 0.
			const std::optional<uint32_t> second = picker.next_piece(make_bitfield(3, {}));
			BOOST_REQUIRE(second.has_value());
			BOOST_CHECK_EQUAL(*second, static_cast<uint32_t>(1));

			// mark_received makes piece 0 eligible again.
			picker.mark_received(0);
			const std::optional<uint32_t> third = picker.next_piece(make_bitfield(3, {}));
			BOOST_REQUIRE(third.has_value());
			BOOST_CHECK_EQUAL(*third, static_cast<uint32_t>(0));

			// mark_failed likewise clears the in-flight flag.
			picker.mark_failed(0);
			const std::optional<uint32_t> fourth = picker.next_piece(make_bitfield(3, {}));
			BOOST_REQUIRE(fourth.has_value());
			BOOST_CHECK_EQUAL(*fourth, static_cast<uint32_t>(0));

			// reset_in_flight clears everything.
			picker.reset_in_flight();
			const std::optional<uint32_t> fifth = picker.next_piece(make_bitfield(3, {}));
			BOOST_REQUIRE(fifth.has_value());
			BOOST_CHECK_EQUAL(*fifth, static_cast<uint32_t>(0));

			// mark_* are idempotent and never throw, even out of range.
			picker.mark_received(0);
			picker.mark_received(0);
			picker.mark_failed(99);
			picker.mark_received(99);
		}

		static void test_have_exclusion()
		{
			PiecePicker picker(PiecePicker::Strategy::Sequential);
			picker.set_peer_availability(0, make_bitfield(3, {0, 1, 2}));

			const BitField have = make_bitfield(3, {0, 1});
			BOOST_CHECK(picker.has_work(have));
			const std::optional<uint32_t> pick = picker.next_piece(have);
			BOOST_REQUIRE(pick.has_value());
			BOOST_CHECK_EQUAL(*pick, static_cast<uint32_t>(2));

			const BitField all_have = make_bitfield(3, {0, 1, 2});
			BOOST_CHECK(!picker.next_piece(all_have).has_value());
			BOOST_CHECK(!picker.has_work(all_have));
		}

		static void test_availability_count()
		{
			PiecePicker picker(PiecePicker::Strategy::RarestFirst);
			BOOST_CHECK_EQUAL(picker.availability_count(0), static_cast<size_t>(0));

			picker.set_peer_availability(0, make_bitfield(4, {0, 1, 2}));
			picker.set_peer_availability(1, make_bitfield(4, {1, 3}));
			picker.set_peer_availability(2, make_bitfield(4, {1}));

			BOOST_CHECK_EQUAL(picker.availability_count(0), static_cast<size_t>(1));
			BOOST_CHECK_EQUAL(picker.availability_count(1), static_cast<size_t>(3));
			BOOST_CHECK_EQUAL(picker.availability_count(2), static_cast<size_t>(1));
			BOOST_CHECK_EQUAL(picker.availability_count(3), static_cast<size_t>(1));
			BOOST_CHECK_EQUAL(picker.availability_count(99), static_cast<size_t>(0));

			// Replacing a peer updates the counts.
			picker.set_peer_availability(2, make_bitfield(4, {0}));
			BOOST_CHECK_EQUAL(picker.availability_count(0), static_cast<size_t>(2));
			BOOST_CHECK_EQUAL(picker.availability_count(1), static_cast<size_t>(2));
		}

		static void test_mismatched_sizes()
		{
			PiecePicker picker(PiecePicker::Strategy::Sequential);
			picker.set_peer_availability(0, make_bitfield(3, {0, 1, 2}));

			BOOST_CHECK_THROW(picker.set_peer_availability(1, make_bitfield(4, {0, 1, 2, 3})), std::invalid_argument);
			BOOST_CHECK_THROW(picker.next_piece(make_bitfield(4, {})), std::invalid_argument);

			// has_work tolerates a mismatched have instead of throwing.
			BOOST_CHECK(!picker.has_work(make_bitfield(4, {})));
		}

		static void test_no_peers()
		{
			PiecePicker picker(PiecePicker::Strategy::Sequential);
			BOOST_CHECK(!picker.next_piece(make_bitfield(3, {})).has_value());
			BOOST_CHECK(!picker.has_work(make_bitfield(3, {})));
		}

		static void test_clear_peers()
		{
			PiecePicker picker(PiecePicker::Strategy::Sequential);
			picker.set_peer_availability(0, make_bitfield(3, {0, 1, 2}));
			BOOST_REQUIRE(picker.next_piece(make_bitfield(3, {})).has_value());

			picker.clear_peers();
			BOOST_CHECK(!picker.next_piece(make_bitfield(3, {})).has_value());
			BOOST_CHECK_EQUAL(picker.availability_count(0), static_cast<size_t>(0));

			// A different piece count is accepted after clearing.
			picker.set_peer_availability(0, make_bitfield(5, {4}));
			const std::optional<uint32_t> pick = picker.next_piece(make_bitfield(5, {}));
			BOOST_REQUIRE(pick.has_value());
			BOOST_CHECK_EQUAL(*pick, static_cast<uint32_t>(4));
		}

		// A sparse first call (peer_index > 0) pads the lower slots with
		// zeroed bitfields, which contribute nothing to availability.
		static void test_sparse_peer_index()
		{
			PiecePicker picker(PiecePicker::Strategy::Sequential);
			picker.set_peer_availability(2, make_bitfield(3, {0, 1, 2}));

			BOOST_CHECK_EQUAL(picker.availability_count(0), static_cast<size_t>(1));
			BOOST_CHECK_EQUAL(picker.availability_count(1), static_cast<size_t>(1));
			BOOST_CHECK_EQUAL(picker.availability_count(2), static_cast<size_t>(1));

			const std::optional<uint32_t> pick = picker.next_piece(make_bitfield(3, {}));
			BOOST_REQUIRE(pick.has_value());
			BOOST_CHECK_EQUAL(*pick, static_cast<uint32_t>(0));
		}

		// A piece available only from peer 1 is picked only when
		// peer_index == 1; in-flight marking prevents a second pick.
		static void test_next_piece_for_peer()
		{
			PiecePicker picker(PiecePicker::Strategy::Sequential);
			picker.set_peer_availability(0, make_bitfield(3, {0}));
			picker.set_peer_availability(1, make_bitfield(3, {1, 2}));

			const BitField have = make_bitfield(3, {});

			// Peer 0 only ever sees piece 0.
			const std::optional<uint32_t> peer0_first = picker.next_piece_for_peer(have, 0);
			BOOST_REQUIRE(peer0_first.has_value());
			BOOST_CHECK_EQUAL(*peer0_first, static_cast<uint32_t>(0));
			BOOST_CHECK(!picker.next_piece_for_peer(have, 0).has_value());

			// Peer 1 sees pieces 1 and 2, in order, each once.
			const std::optional<uint32_t> peer1_first = picker.next_piece_for_peer(have, 1);
			BOOST_REQUIRE(peer1_first.has_value());
			BOOST_CHECK_EQUAL(*peer1_first, static_cast<uint32_t>(1));
			const std::optional<uint32_t> peer1_second = picker.next_piece_for_peer(have, 1);
			BOOST_REQUIRE(peer1_second.has_value());
			BOOST_CHECK_EQUAL(*peer1_second, static_cast<uint32_t>(2));
			BOOST_CHECK(!picker.next_piece_for_peer(have, 1).has_value());

			// Out-of-range peer_index throws.
			BOOST_CHECK_THROW(picker.next_piece_for_peer(have, 2), std::invalid_argument);
		}
};

BOOST_AUTO_TEST_CASE(test_rarest_first)
{
	test_PiecePicker::test_rarest_first();
}

BOOST_AUTO_TEST_CASE(test_rarest_first_tie_lowest_index)
{
	test_PiecePicker::test_rarest_first_tie_lowest_index();
}

BOOST_AUTO_TEST_CASE(test_sequential)
{
	test_PiecePicker::test_sequential();
}

BOOST_AUTO_TEST_CASE(test_random_deterministic)
{
	test_PiecePicker::test_random_deterministic();
}

BOOST_AUTO_TEST_CASE(test_random_picks_are_eligible)
{
	test_PiecePicker::test_random_picks_are_eligible();
}

BOOST_AUTO_TEST_CASE(test_in_flight)
{
	test_PiecePicker::test_in_flight();
}

BOOST_AUTO_TEST_CASE(test_have_exclusion)
{
	test_PiecePicker::test_have_exclusion();
}

BOOST_AUTO_TEST_CASE(test_availability_count)
{
	test_PiecePicker::test_availability_count();
}

BOOST_AUTO_TEST_CASE(test_mismatched_sizes)
{
	test_PiecePicker::test_mismatched_sizes();
}

BOOST_AUTO_TEST_CASE(test_no_peers)
{
	test_PiecePicker::test_no_peers();
}

BOOST_AUTO_TEST_CASE(test_clear_peers)
{
	test_PiecePicker::test_clear_peers();
}

BOOST_AUTO_TEST_CASE(test_sparse_peer_index)
{
	test_PiecePicker::test_sparse_peer_index();
}

BOOST_AUTO_TEST_CASE(test_next_piece_for_peer)
{
	test_PiecePicker::test_next_piece_for_peer();
}
