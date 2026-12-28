#ifndef DOWNLOAD_CONTROLLER_HPP
#define DOWNLOAD_CONTROLLER_HPP

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "../phase2/Logging.hpp"
#include "../phase2/TrackerClient.hpp"
#include "../phase3/TorrentInfo.hpp"
#include "../phase4/DownloadSession.hpp"
#include "UiState.hpp"

// Headless glue between the tracker/peer core (Phases 2-4) and the UI state
// (UiStateStore). No FTXUI dependency. Owns a TrackerClient by value and a
// DownloadSession (created lazily on the first download attempt, so the
// resume scan in the session constructor never blocks UI startup); holds
// references to the UiStateStore and the caller's stop flag. The controller
// must outlive the worker thread that calls run_once().
//
// The DownloadConfig passed to the constructor is not used verbatim:
// config.on_progress is always replaced by the controller's store sink,
// and config.stop_requested, when non-null, must point at the same
// std::atomic<bool> passed as the constructor's stop_requested argument
// (ensure_session() resets it to that flag if it differs, since
// run_once()'s stop/error mapping depends on it).
class DownloadController
{
	public:
		DownloadController(const TorrentInfo& info, const std::filesystem::path& output_root, DownloadConfig config,
		                   TrackerClient tracker, UiStateStore& store, std::atomic<bool>& stop_requested)
			: m_info(info),
			  m_output_root(output_root),
			  m_config(config),
			  m_tracker(std::move(tracker)),
			  m_store(store),
			  m_stop_requested(stop_requested)
		{
			UiState initial;
			initial.torrent_name = info.name;
			initial.state = "idle";
			initial.piece_count = info.piece_count();
			initial.total_size = info.total_size;
			m_store.update(initial);
		}

		// Smallest positive interval (seconds) reported by the most
		// recent announce_all(), or 0 if no announce has succeeded yet
		// or no tracker reported a positive interval. The worker loop
		// uses it to schedule the next re-announce; 0 means "no
		// scheduling, `r` only".
		int64_t last_min_interval() const
		{
			return m_last_min_interval;
		}

		// Announces to every tracker URL, then downloads from the returned
		// peers. Updates the store at each transition and returns the final
		// state. A call while another run_once() is in flight returns the
		// current snapshot unchanged and starts no second announce/download.
		UiState run_once()
		{
			bool expected = false;

			if (!m_running.compare_exchange_strong(expected, true))
			{
				return m_store.snapshot();
			}

			// RAII: clear the running flag on every exit path.
			struct RunningGuard
			{
				std::atomic<bool>& flag;
				~RunningGuard()
				{
					flag.store(false);
				}
			} guard{m_running};

			UiState state = m_store.snapshot();
			state.torrent_name = m_info.name;
			state.piece_count = m_info.piece_count();
			state.total_size = m_info.total_size;
			state.last_error.clear();

			if (m_info.announce_urls.empty())
			{
				state.state = "error";
				state.last_error = "torrent has no announce URLs";
				m_store.update(state);
				return state;
			}

			state.state = "announcing";
			m_store.update(state);

			MultiAnnounceResult result;

			try
			{
				result = m_tracker.announce_all(m_info.announce_urls, make_announce_request());
			}
			catch (const std::exception& e)
			{
				state.state = "error";
				state.last_error = sanitize_for_logging(e.what());
				m_store.update(state);
				return state;
			}

			// Record the tracker's scheduling hint even when this run
			// goes on to fail below (failure reason, no peers): the
			// worker loop uses it to time the next re-announce.
			m_last_min_interval = result.min_interval;

			// A failure reason is a tracker-level error, not an exception.
			const auto failure_it = std::find_if(result.results.begin(), result.results.end(),
			                                     [](const TrackerResult & tracker_result)
			{
				return tracker_result.response.has_value() && tracker_result.response->failure_reason.has_value();
			});

			if (failure_it != result.results.end())
			{
				state.state = "error";
				// failure_reason is already sanitized upstream by
				// TrackerClient::parse_response() (sanitize_for_logging),
				// so it is safe to store for UI display as-is.
				state.last_error = *failure_it->response->failure_reason;
				m_store.update(state);
				return state;
			}

			if (result.peers.empty())
			{
				state.state = "error";
				state.last_error = "tracker returned no peers";
				m_store.update(state);
				return state;
			}

			state.state = "downloading";
			state.peer_count = result.peers.size();
			m_store.update(state);

			try
			{
				ensure_session();
				// Re-scan on every run: the output directory may have been
				// modified externally between runs (e.g. a piece deleted),
				// and the reused session's `have` bitfield would otherwise
				// stay stale. scan_existing() never throws on missing or
				// corrupt files.
				m_session->scan_existing();
				m_session->download_from_peers(result.peers);
			}
			catch (const std::exception& e)
			{
				// ensure_session() may have thrown before m_session was
				// created; only refresh progress when a session exists,
				// otherwise keep the progress fields set at the top.
				if (m_stop_requested.load())
				{
					state = m_store.snapshot();

					if (m_session != nullptr)
					{
						refresh_progress(state);
					}

					state.state = "stopped";
					m_store.update(state);
					return state;
				}

				state = m_store.snapshot();

				if (m_session != nullptr)
				{
					refresh_progress(state);
				}

				state.state = "error";
				state.last_error = sanitize_for_logging(e.what());
				m_store.update(state);
				return state;
			}

			state = m_store.snapshot();
			refresh_progress(state);

			if (m_session->is_complete())
			{
				m_completed = true;
				state.state = "complete";
				state.last_error.clear();
			}
			else
			{
				state.state = "error";
				state.last_error = "download finished without completing";
			}

			m_store.update(state);
			return state;
		}

	private:
		// Creates the DownloadSession on first use. The session constructor
		// runs a resume scan (SHA-1 over every on-disk piece), which can
		// take seconds for a large pre-allocated output file; doing it here
		// keeps that cost on the worker thread instead of blocking UI
		// startup. Only called from run_once(), which is guarded by
		// m_running, so no synchronization is needed.
		void ensure_session()
		{
			if (m_session)
			{
				return;
			}

			DownloadConfig config = m_config;

			// Install our own progress sink (capturing this and the store
			// by pointer) and point the session at the caller's stop flag
			// if the caller did not already set one.
			config.on_progress = [this](const DownloadProgress & progress)
			{
				UiState state = m_store.snapshot();
				state.pieces_verified = progress.pieces_verified;
				state.piece_count = progress.piece_count;
				state.bytes_verified = progress.bytes_verified;
				state.total_size = progress.total_size;
				m_store.update(state);
			};

			// The constructor's stop_requested argument is authoritative:
			// run_once()'s stop/error mapping checks m_stop_requested, so
			// a caller-supplied pointer to a different flag would make
			// the two disagree. Always point the session at that flag.
			config.stop_requested = &m_stop_requested;

			m_session = std::make_unique<DownloadSession>(m_info, m_output_root, config);
		}

		// Syncs the progress fields of `state` from the session's `have`
		// bitfield. Needed when download_from_peers() returns without
		// calling download_from_peer() (pre-seeded complete output), so no
		// on_progress emission ever fired.
		void refresh_progress(UiState& state) const
		{
			if (!m_session)
			{
				state.pieces_verified = 0;
				state.bytes_verified = 0;
				state.piece_count = m_info.piece_count();
				state.total_size = m_info.total_size;
				return;
			}

			state.pieces_verified = m_session->pieces_verified();
			state.piece_count = m_info.piece_count();
			state.total_size = m_info.total_size;
			state.bytes_verified = 0;

			const BitField& have = m_session->have_bitfield();

			for (size_t i = 0; i < have.size(); ++i)
			{
				if (have.get_bit(i))
				{
					state.bytes_verified += m_info.piece_size(i);
				}
			}
		}

		// Fixed 20-byte peer id; no listening socket exists in Phase 5, so
		// port = 0 and uploaded/downloaded are 0. "started" is sent until
		// a run completes, then "completed" on re-announces (BEP-3);
		// "stopped" is never sent (no socket to close).
		AnnounceRequest make_announce_request() const
		{
			AnnounceRequest request;

			for (size_t i = 0; i < request.info_hash.size(); ++i)
			{
				request.info_hash[i] = static_cast<uint8_t>(m_info.info_hash[i]);
			}

			const char peer_id_text[] = "TorrentTop-00000001";

			for (size_t i = 0; i < request.peer_id.size(); ++i)
			{
				request.peer_id[i] = static_cast<uint8_t>(peer_id_text[i]);
			}

			request.port = 0;
			request.uploaded = 0;
			request.downloaded = 0;
			request.left = m_info.total_size;
			request.event = m_completed ? AnnounceEvent::Completed : AnnounceEvent::Started;
			return request;
		}

		TorrentInfo m_info;
		std::filesystem::path m_output_root;
		DownloadConfig m_config;
		TrackerClient m_tracker;
		UiStateStore& m_store;
		std::atomic<bool>& m_stop_requested;
		std::unique_ptr<DownloadSession> m_session;
		std::atomic<bool> m_running{false};
		bool m_completed = false;
		int64_t m_last_min_interval = 0;
};

#endif // DOWNLOAD_CONTROLLER_HPP
