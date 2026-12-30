#ifndef UI_STATE_HPP
#define UI_STATE_HPP

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>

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
			m_state = state;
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
