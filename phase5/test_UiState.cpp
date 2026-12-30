#include "UiState.hpp"

#include <cstdint>
#include <string>
#include <thread>
#include <vector>

#define BOOST_TEST_MODULE test_UiState
#include <boost/test/unit_test.hpp>

BOOST_AUTO_TEST_CASE(test_format_bytes_boundaries)
{
	BOOST_CHECK_EQUAL(format_bytes(0), "0 B");
	BOOST_CHECK_EQUAL(format_bytes(1023), "1023 B");
	BOOST_CHECK_EQUAL(format_bytes(1024), "1.0 KiB");
	BOOST_CHECK_EQUAL(format_bytes(1536), "1.5 KiB");
	// Rounding may display 1024.0 KiB just below a MiB boundary: no promotion on rounding.
	BOOST_CHECK_EQUAL(format_bytes(1048575), "1024.0 KiB");
	BOOST_CHECK_EQUAL(format_bytes(1048576), "1.0 MiB");
	BOOST_CHECK_EQUAL(format_bytes(1099511627776ULL), "1.0 TiB");
}

BOOST_AUTO_TEST_CASE(test_format_bytes_units)
{
	BOOST_CHECK_EQUAL(format_bytes(1073741824ULL), "1.0 GiB");
	BOOST_CHECK_EQUAL(format_bytes(2048), "2.0 KiB");
	BOOST_CHECK_EQUAL(format_bytes(2621440), "2.5 MiB");
	BOOST_CHECK_EQUAL(format_bytes(5497558138880ULL), "5.0 TiB");
}

BOOST_AUTO_TEST_CASE(test_format_bytes_uint64_max)
{
	// bytes * 10 would overflow uint64_t here; the whole/remainder
	// split must still produce the exact rounded value.
	BOOST_CHECK_EQUAL(format_bytes(UINT64_MAX), "16777216.0 TiB");
}

BOOST_AUTO_TEST_CASE(test_ui_state_store_append_activity)
{
	UiStateStore store;

	UiState state;
	state.torrent_name = "download.bin";
	state.state = "downloading";
	state.pieces_verified = 1;
	store.update(state);

	store.append_activity("connecting to peer 127.0.0.1:6881");
	store.append_activity("DHT returned 2 peer(s), 2 new");

	const UiState snapshot = store.snapshot();
	BOOST_CHECK_EQUAL(snapshot.state, "downloading");
	BOOST_CHECK_EQUAL(snapshot.pieces_verified, static_cast<size_t>(1));
	BOOST_REQUIRE_EQUAL(snapshot.activity.size(), static_cast<size_t>(2));
	BOOST_CHECK_EQUAL(snapshot.activity[0], "connecting to peer 127.0.0.1:6881");
	BOOST_CHECK_EQUAL(snapshot.activity[1], "DHT returned 2 peer(s), 2 new");

	// The log is capped: appending beyond kMaxActivityEntries drops
	// the oldest entries, newest last.
	for (size_t i = 0; i < UiState::kMaxActivityEntries + 2; ++i)
	{
		store.append_activity("entry " + std::to_string(i));
	}

	const UiState capped = store.snapshot();
	BOOST_REQUIRE_EQUAL(capped.activity.size(), UiState::kMaxActivityEntries);
	BOOST_CHECK_EQUAL(capped.activity.front(), "entry 2");
	BOOST_CHECK_EQUAL(capped.activity.back(), "entry " + std::to_string(UiState::kMaxActivityEntries + 1));
}

BOOST_AUTO_TEST_CASE(test_ui_state_store_round_trip)
{
	UiStateStore store;

	// Default state before any update.
	const UiState initial = store.snapshot();
	BOOST_CHECK_EQUAL(initial.state, "idle");
	BOOST_CHECK_EQUAL(initial.pieces_verified, static_cast<size_t>(0));
	BOOST_CHECK_EQUAL(initial.total_size, static_cast<uint64_t>(0));

	UiState state;
	state.torrent_name = "download.bin";
	state.state = "downloading";
	state.pieces_verified = 2;
	state.piece_count = 3;
	state.bytes_verified = 65536;
	state.total_size = 90000;
	state.peer_count = 1;
	state.last_error = "";

	store.update(state);

	const UiState snapshot = store.snapshot();
	BOOST_CHECK_EQUAL(snapshot.torrent_name, "download.bin");
	BOOST_CHECK_EQUAL(snapshot.state, "downloading");
	BOOST_CHECK_EQUAL(snapshot.pieces_verified, static_cast<size_t>(2));
	BOOST_CHECK_EQUAL(snapshot.piece_count, static_cast<size_t>(3));
	BOOST_CHECK_EQUAL(snapshot.bytes_verified, static_cast<uint64_t>(65536));
	BOOST_CHECK_EQUAL(snapshot.total_size, static_cast<uint64_t>(90000));
	BOOST_CHECK_EQUAL(snapshot.peer_count, static_cast<size_t>(1));
	BOOST_CHECK(snapshot.last_error.empty());
}

BOOST_AUTO_TEST_CASE(test_ui_state_store_concurrent_update_snapshot)
{
	UiStateStore store;
	constexpr int kIterations = 2000;

	// Seed a consistent initial state so every snapshot the reader sees
	// (including one taken before any writer runs) satisfies the
	// invariants asserted below.
	{
		UiState seed;
		seed.torrent_name = "seed";
		seed.state = "downloading";
		seed.pieces_verified = 0;
		seed.piece_count = static_cast<size_t>(kIterations);
		seed.bytes_verified = 0;
		seed.total_size = static_cast<uint64_t>(kIterations) * 10;
		store.update(seed);
	}

	std::vector<std::thread> workers;

	for (int t = 0; t < 4; ++t)
	{
		workers.emplace_back([&store, t]()
		{
			for (int i = 0; i < kIterations; ++i)
			{
				UiState state;
				state.torrent_name = "worker" + std::to_string(t);
				state.state = "downloading";
				state.pieces_verified = static_cast<size_t>(i);
				state.piece_count = static_cast<size_t>(kIterations);
				state.bytes_verified = static_cast<uint64_t>(i) * 10;
				state.total_size = static_cast<uint64_t>(kIterations) * 10;
				store.update(state);
			}
		});
	}

	for (int i = 0; i < kIterations; ++i)
	{
		const UiState snapshot = store.snapshot();
		BOOST_CHECK(snapshot.pieces_verified <= static_cast<size_t>(kIterations - 1));
		// Every snapshot must be internally consistent: it must come from
		// a single update(), not a torn mix of two writers' fields.
		BOOST_CHECK_EQUAL(snapshot.bytes_verified, static_cast<uint64_t>(snapshot.pieces_verified) * 10);
		BOOST_CHECK_EQUAL(snapshot.total_size, static_cast<uint64_t>(kIterations) * 10);
	}

	for (std::thread& worker : workers)
	{
		worker.join();
	}

	// After all writers finish, the store holds a complete, consistent state.
	const UiState final_state = store.snapshot();
	BOOST_CHECK_EQUAL(final_state.state, "downloading");
	BOOST_CHECK_EQUAL(final_state.piece_count, static_cast<size_t>(kIterations));
}
