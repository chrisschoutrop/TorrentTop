#ifndef UI_STATE_HPP
#define UI_STATE_HPP

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

// Headless UI state for Phase 5. No FTXUI dependency: the terminal shell
// (phase5/TuiApp.hpp) renders snapshots of this struct, and all non-terminal
// logic (DownloadController) writes to it through UiStateStore.

struct UiState
{
	std::string torrent_name;
	// "idle", "announcing", "downloading", "complete", "seeding",
	// "error", "stopped".
	std::string state = "idle";
	size_t pieces_verified = 0;
	size_t piece_count = 0;
	uint64_t bytes_verified = 0;
	uint64_t total_size = 0;
	size_t peer_count = 0;
	uint64_t uploaded_bytes = 0;
	std::string last_error;
	// Most recent peer-discovery / peer-activity events, newest last,
	// capped at kMaxActivityEntries. Written via
	// UiStateStore::append_activity() so progress updates (which
	// replace the whole state) do not wipe the log.
	std::vector<std::string> activity;
	static constexpr size_t kMaxActivityEntries = 8;
};

// Human-readable byte count: "B" as an integer, then KiB/MiB/GiB/TiB with
// one decimal place. The unit is chosen by threshold (>= 1024 promotes);
// rounding may display e.g. "1024.0 KiB" just below a MiB boundary — no
// promotion on rounding.
inline std::string format_bytes(uint64_t bytes)
{
	if (bytes < 1024)
	{
		return std::to_string(bytes) + " B";
	}

	static constexpr uint64_t kKiB = 1024ULL;
	static constexpr uint64_t kMiB = 1024ULL * 1024ULL;
	static constexpr uint64_t kGiB = 1024ULL * 1024ULL * 1024ULL;
	static constexpr uint64_t kTiB = 1024ULL * 1024ULL * 1024ULL * 1024ULL;

	uint64_t divisor = kKiB;
	const char* unit = "KiB";

	if (bytes >= kTiB)
	{
		divisor = kTiB;
		unit = "TiB";
	}
	else if (bytes >= kGiB)
	{
		divisor = kGiB;
		unit = "GiB";
	}
	else if (bytes >= kMiB)
	{
		divisor = kMiB;
		unit = "MiB";
	}

	// One decimal place via integer arithmetic, split into whole and
	// remainder so bytes * 10 cannot overflow for bytes near UINT64_MAX.
	const uint64_t whole = bytes / divisor;
	const uint64_t rem = bytes % divisor;
	const uint64_t tenths = whole * 10 + (rem * 10 + divisor / 2) / divisor;
	return std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + " " + unit;
}

// Mutex-guarded UiState shared between the worker thread (DownloadController)
// and the UI thread. snapshot() returns by value so callers never hold the
// lock while rendering.
class UiStateStore
{
	public:
		void update(const UiState& state)
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			// Preserve the activity log: callers snapshot, mutate a
			// few fields, and update() back, so a wholesale replace
			// would wipe entries appended between snapshot and
			// update (e.g. discovery lines appended before the
			// "downloading" transition).
			UiState merged = state;
			merged.activity = m_state.activity;
			m_state = std::move(merged);
		}

		// Appends one activity line to the current state's log,
		// dropping the oldest entries beyond UiState::kMaxActivityEntries.
		// Unlike update(), this preserves every other field, so it is
		// safe to call from progress sinks and peer callbacks.
		void append_activity(const std::string& entry)
		{
			std::lock_guard<std::mutex> lock(m_mutex);

			if (m_state.activity.size() >= UiState::kMaxActivityEntries)
			{
				m_state.activity.erase(m_state.activity.begin());
			}

			m_state.activity.push_back(entry);
		}

		UiState snapshot() const
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			return m_state;
		}

	private:
		mutable std::mutex m_mutex;
		UiState m_state;
};

#endif // UI_STATE_HPP
