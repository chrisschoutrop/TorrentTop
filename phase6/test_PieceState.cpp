#include "PieceState.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#define BOOST_TEST_MODULE test_PieceState
#include <boost/test/unit_test.hpp>

namespace
{
TorrentInfo make_info(uint64_t piece_length, size_t piece_count)
{
	TorrentInfo info;
	info.piece_length = piece_length;
	info.is_multi_file = false;
	info.files = {TorrentFile{{"data.bin"}, piece_length * static_cast<uint64_t>(piece_count)}};
	info.total_size = piece_length * static_cast<uint64_t>(piece_count);

	for (size_t i = 0; i < piece_count; ++i)
	{
		const std::array<std::byte, 20> hash{};
		info.pieces.insert(info.pieces.end(), hash.begin(), hash.end());
	}

	return info;
}
}

BOOST_AUTO_TEST_CASE(test_block_count_and_length)
{
	BOOST_CHECK_EQUAL(PieceState::block_count(0), static_cast<size_t>(0));
	BOOST_CHECK_EQUAL(PieceState::block_count(16384), static_cast<size_t>(1));
	BOOST_CHECK_EQUAL(PieceState::block_count(16385), static_cast<size_t>(2));
	BOOST_CHECK_EQUAL(PieceState::block_count(32768), static_cast<size_t>(2));
	BOOST_CHECK_EQUAL(PieceState::block_length(16385, 0), 16384u);
	BOOST_CHECK_EQUAL(PieceState::block_length(16385, 1), 1u);
	BOOST_CHECK_EQUAL(PieceState::block_length(16385, 2), 0u);
}

BOOST_AUTO_TEST_CASE(test_mark_transitions)
{
	const TorrentInfo info = make_info(16385, 1);
	PieceState state(info);

	BOOST_CHECK(state.has_unrequested(0));
	BOOST_CHECK(!state.is_complete(0));
	BOOST_CHECK_EQUAL(state.first_unrequested(0).value_or(999), static_cast<size_t>(0));

	BOOST_CHECK(state.mark_requested(0, 0));
	BOOST_CHECK(!state.mark_requested(0, 0)); // already requested
	BOOST_CHECK(state.has_requested(0));
	BOOST_CHECK_EQUAL(state.first_requested(0).value_or(999), static_cast<size_t>(0));

	BOOST_CHECK(state.mark_received(0, 0));
	BOOST_CHECK(!state.mark_received(0, 0)); // already received
	BOOST_CHECK(!state.mark_failed(0, 0)); // received blocks cannot fail
	BOOST_CHECK(!state.is_complete(0)); // block 1 still unrequested

	BOOST_CHECK(state.mark_requested(0, 1));
	BOOST_CHECK(state.mark_failed(0, 1)); // back to unrequested
	BOOST_CHECK(state.has_unrequested(0));
	BOOST_CHECK(!state.has_requested(0));

	BOOST_CHECK(state.mark_requested(0, 1));
	BOOST_CHECK(state.mark_received(0, 1));
	BOOST_CHECK(state.is_complete(0));
	BOOST_CHECK(state.all_complete());

	// Out-of-range piece / block are no-ops.
	BOOST_CHECK(!state.mark_requested(1, 0));
	BOOST_CHECK(!state.mark_received(0, 2));
	BOOST_CHECK(!state.mark_failed(0, 2));
	BOOST_CHECK(!state.has_unrequested(1));
	BOOST_CHECK(!state.first_unrequested(1).has_value());
	BOOST_CHECK(!state.first_requested(1).has_value());
}

BOOST_AUTO_TEST_CASE(test_reset_piece)
{
	const TorrentInfo info = make_info(16385, 2);
	PieceState state(info);

	BOOST_CHECK(state.mark_requested(0, 0));
	BOOST_CHECK(state.mark_received(0, 0));
	BOOST_CHECK(state.mark_requested(0, 1));
	BOOST_CHECK(state.mark_received(0, 1));
	BOOST_CHECK(state.is_complete(0));

	state.reset_piece(0);
	BOOST_CHECK(!state.is_complete(0));
	BOOST_CHECK(state.has_unrequested(0));
	BOOST_CHECK_EQUAL(state.first_unrequested(0).value_or(999), static_cast<size_t>(0));

	state.reset_piece(99); // no-op, never throws
}

BOOST_AUTO_TEST_CASE(test_endgame)
{
	const TorrentInfo info = make_info(16385, 2);
	PieceState state(info);
	Endgame endgame(state);

	BOOST_CHECK(!endgame.active()); // nothing requested yet

	BOOST_CHECK(state.mark_requested(0, 0));
	BOOST_CHECK(!endgame.active()); // piece 1 has no requested block

	BOOST_CHECK(state.mark_requested(1, 0));
	BOOST_CHECK(endgame.active());

	BOOST_CHECK_EQUAL(endgame.duplicate_block(0).value_or(999), static_cast<size_t>(0));
	BOOST_CHECK_EQUAL(endgame.duplicate_block(1).value_or(999), static_cast<size_t>(0));
	BOOST_CHECK(!endgame.duplicate_block(99).has_value());

	BOOST_CHECK(state.mark_received(0, 0));
	BOOST_CHECK(state.mark_received(0, 1));
	BOOST_CHECK(!endgame.duplicate_block(0).has_value()); // complete piece
}

BOOST_AUTO_TEST_CASE(test_multi_peer_picker)
{
	const TorrentInfo info = make_info(16385, 2);
	PieceState state(info);

	PiecePicker picker(PiecePicker::Strategy::Sequential, 42);
	BitField peer_bf(2);
	peer_bf.set_bit(0);
	peer_bf.set_bit(1);
	picker.set_peer_availability(0, peer_bf);
	MultiPeerPicker multi(std::move(picker));

	BitField have(2);
	const std::optional<std::pair<uint32_t, size_t>> first = multi.next_block(have, state);
	BOOST_REQUIRE(first.has_value());
	BOOST_CHECK_EQUAL(first->first, 0u);
	BOOST_CHECK_EQUAL(first->second, static_cast<size_t>(0));

	// Piece 0 is in-flight, so the next pick is piece 1.
	const std::optional<std::pair<uint32_t, size_t>> second = multi.next_block(have, state);
	BOOST_REQUIRE(second.has_value());
	BOOST_CHECK_EQUAL(second->first, 1u);

	// Mark every block received, then clear in-flight: nothing left to pick.
	BOOST_CHECK(state.mark_received(0, 0));
	BOOST_CHECK(state.mark_received(0, 1));
	BOOST_CHECK(state.mark_received(1, 0));
	BOOST_CHECK(state.mark_received(1, 1));
	multi.mark_received(0);
	multi.mark_received(1);
	BOOST_CHECK(!multi.next_block(have, state).has_value());
}
