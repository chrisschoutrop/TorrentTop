#ifndef DOWNLOAD_CONTROLLER_HPP
#define DOWNLOAD_CONTROLLER_HPP

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "../phase2/Logging.hpp"
#include "../phase2/TrackerClient.hpp"
#include "../phase3/PeerConnection.hpp"
#include "../phase3/TorrentInfo.hpp"
#include "../phase4/DownloadSession.hpp"
#include "../phase6/DhtClient.hpp"
#include "../phase6/MultiPeerSession.hpp"
#include "../phase6/SeedServer.hpp"
#include "UiState.hpp"

// Headless glue between the tracker/peer core (Phases 2-4) and the UI state
// (UiStateStore). No FTXUI dependency. Owns a TrackerClient by value and a
// DownloadSession (created lazily on the first download attempt, so the
// resume scan in the session constructor never blocks UI startup); holds
// references to the UiStateStore and the caller's stop flag. The controller
// must outlive the worker thread that calls run_once().
//
// With DownloadConfig::max_peers > 1 the download instead uses a fresh
// MultiPeerSession per run (its constructor re-scans the output directory,
// so no explicit re-scan is needed). When DownloadConfig::seed is set and a
// run completes, a SeedServer is started on a dedicated thread owned by
// the controller and the state becomes "seeding" instead of "complete".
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
		// The optional DhtClient is owned by the controller and used
		// only when DownloadConfig::dht is set and the torrent is not
		// private (BEP 27). Callers that pass no client (all existing
		// tests) get tracker-only behaviour.
		DownloadController(const TorrentInfo& info, const std::filesystem::path& output_root, DownloadConfig config,
		                   TrackerClient tracker, UiStateStore& store, std::atomic<bool>& stop_requested,
		                   std::unique_ptr<DhtClient> dht = nullptr)
			: m_info(info),
			  m_output_root(output_root),
			  m_config(config),
			  m_tracker(std::move(tracker)),
			  m_store(store),
			  m_stop_requested(stop_requested),
			  m_dht(std::move(dht))
		{
			UiState initial;
			initial.torrent_name = info.name;
			initial.state = "idle";
			initial.piece_count = info.piece_count();
			initial.total_size = info.total_size;
			m_store.update(initial);
		}

		// Stops and joins the seed thread (if any) before the members it
		// captures are destroyed.
		~DownloadController()
		{
			stop_seeding();
		}

		DownloadController(const DownloadController&) = delete;
		DownloadController& operator=(const DownloadController&) = delete;

		// Port the SeedServer is actually listening on (0 when no seed
		// server is running). The bind may use an ephemeral port, so
		// callers must read this rather than the configured listen port.
		uint16_t seed_port() const
		{
			std::lock_guard<std::mutex> lock(m_seed_mutex);
			return m_seed_server ? m_seed_server->port() : 0;
		}

		// Bytes served by the seed server since it started (0 when no
		// seed server is running).
		uint64_t uploaded_bytes() const
		{
			std::lock_guard<std::mutex> lock(m_seed_mutex);
			return m_seed_server ? m_seed_server->uploaded_bytes() : 0;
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

			// Torrents without announce URLs (e.g. trackerless
			// releases) are still discoverable via the DHT, so
			// skip the tracker announce and fall through to the
			// DHT lookup below instead of erroring out.
			MultiAnnounceResult result;

			if (!m_info.announce_urls.empty())
			{
				state.state = "announcing";
				m_store.update(state);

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

			// DHT peer discovery (BEP 5): after the tracker announce,
			// merge get_peers() results after the tracker peers,
			// deduplicated by ip:port. Private torrents (BEP 27) and
			// --no-dht never query the DHT; DHT errors are non-fatal.
			std::vector<Peer> peers = result.peers;

			if (!m_info.announce_urls.empty())
			{
				m_store.append_activity("tracker returned " + std::to_string(peers.size()) + " peer(s)");
			}

			if (dht_enabled())
			{
				try
				{
					const std::vector<Peer> dht_peers = m_dht->get_peers(m_info.info_hash);
					size_t added = 0;

					for (const Peer& dht_peer : dht_peers)
					{
						const bool duplicate = std::any_of(peers.begin(), peers.end(), [&dht_peer](const Peer & peer)
						{
							return peer.ip == dht_peer.ip && peer.port == dht_peer.port;
						});

						if (!duplicate)
						{
							peers.push_back(dht_peer);
							++added;
						}
					}

					m_store.append_activity("DHT returned " + std::to_string(dht_peers.size()) + " peer(s), " +
					                        std::to_string(added) + " new");
				}
				catch (const std::exception& e)
				{
					// Non-fatal: fall back to the tracker peers alone.
					m_store.append_activity(std::string("DHT lookup failed: ") + sanitize_for_logging(e.what()));
				}
			}

			if (peers.empty())
			{
				state.state = "error";
				state.last_error = m_info.announce_urls.empty() ? "no peers discovered" : "tracker returned no peers";
				m_store.update(state);
				return state;
			}

			state.state = "downloading";
			state.peer_count = peers.size();
			m_store.update(state);

			bool complete = false;

			try
			{
				if (m_config.max_peers > 1)
				{
					// Reuse one session across runs: constructing a
					// fresh MultiPeerSession re-hashes the entire
					// preallocated output file, which is CPU-bound
					// and ignores the stop flag. rescan() refreshes
					// `have` instead, so a piece deleted between runs
					// is re-fetched without a full re-construction.
					// The peer list is capped at max_peers.
					ensure_multi_session();
					m_multi_session->rescan();
					const std::vector<Peer> capped_peers(peers.begin(),
					                                     peers.begin() + std::min(peers.size(), m_config.max_peers));
					m_multi_session->download_from_peers(capped_peers);
					complete = m_multi_session->is_complete();
					m_multi_pieces_verified = m_multi_session->pieces_verified();
					m_multi_bytes_verified = m_multi_session->bytes_verified();
				}
				else
				{
					ensure_session();
					// Re-scan on every run: the output directory may have been
					// modified externally between runs (e.g. a piece deleted),
					// and the reused session's `have` bitfield would otherwise
					// stay stale. scan_existing() never throws on missing or
					// corrupt files.
					m_session->scan_existing();
					m_session->download_from_peers(peers);
					complete = m_session->is_complete();
				}
			}
			catch (const std::exception& e)
			{
				// ensure_session() may have thrown before m_session was
				// created; only refresh progress when a session exists,
				// otherwise keep the progress fields set at the top.
				if (m_stop_requested.load())
				{
					state = m_store.snapshot();

					if (m_config.max_peers > 1)
					{
						state.pieces_verified = m_multi_pieces_verified;
						state.bytes_verified = m_multi_bytes_verified;
					}
					else if (m_session != nullptr)
					{
						refresh_progress(state);
					}

					state.state = "stopped";
					m_store.update(state);
					return state;
				}

				state = m_store.snapshot();

				if (m_config.max_peers > 1)
				{
					state.pieces_verified = m_multi_pieces_verified;
					state.bytes_verified = m_multi_bytes_verified;
				}
				else if (m_session != nullptr)
				{
					refresh_progress(state);
				}

				state.state = "error";
				state.last_error = sanitize_for_logging(e.what());
				m_store.update(state);
				return state;
			}

			state = m_store.snapshot();

			if (m_config.max_peers > 1)
			{
				state.pieces_verified = m_multi_pieces_verified;
				state.bytes_verified = m_multi_bytes_verified;
				state.piece_count = m_info.piece_count();
				state.total_size = m_info.total_size;
			}
			else
			{
				refresh_progress(state);
			}

			if (complete)
			{
				m_completed = true;
				state.last_error.clear();

				if (m_config.seed && start_seeding())
				{
					state.state = "seeding";
				}
				else
				{
					state.state = "complete";
				}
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
		// DHT is used only when enabled in the config, a client was
		// supplied, and the torrent is not private (BEP 27: private
		// torrents use only their tracker for peer discovery).
		bool dht_enabled() const
		{
			return m_config.dht && m_dht != nullptr && !m_info.is_private;
		}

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

			config.on_peer_event = [this](const std::string & event)
			{
				m_store.append_activity(sanitize_for_logging(event));
			};

			// The constructor's stop_requested argument is authoritative:
			// run_once()'s stop/error mapping checks m_stop_requested, so
			// a caller-supplied pointer to a different flag would make
			// the two disagree. Always point the session at that flag.
			config.stop_requested = &m_stop_requested;

			m_session = std::make_unique<DownloadSession>(m_info, m_output_root, config);
		}

		// Lazily creates the persistent multi-peer session. The
		// constructor runs the initial resume scan; subsequent runs
		// call rescan() instead of re-constructing.
		void ensure_multi_session()
		{
			if (m_multi_session)
			{
				return;
			}

			m_multi_session = std::make_unique<MultiPeerSession>(m_info, m_output_root, m_config.peer_config,
			                  m_config.strategy, m_config.picker_seed,
			                  m_config.max_corrupt_attempts, 1, &m_stop_requested,
			                  [this](const std::string & event)
			{
				m_store.append_activity(sanitize_for_logging(event));
			});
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

		// Starts the SeedServer on a dedicated thread owned by the
		// controller. Returns false (leaving the caller to report
		// "complete") when construction fails (e.g. the output
		// directory is no longer complete, or the listen port is
		// taken). The server's stop_requested is the controller's
		// flag, so a process-wide stop shuts it down without an
		// explicit stop_seeding() call.
		bool start_seeding()
		{
			// The lock covers only construction and thread spawn: the
			// DHT announce below polls seed_port(), which locks the
			// same (non-recursive) mutex.
			{
				std::lock_guard<std::mutex> lock(m_seed_mutex);

				if (m_seed_server)
				{
					return true;
				}

				SeedConfig seed_config;
				seed_config.bind_address = "0.0.0.0";
				seed_config.listen_port = m_config.peer_config.listen_port;
				seed_config.peer_config = m_config.peer_config;
				seed_config.stop_requested = &m_stop_requested;
				// Must be exactly 20 bytes (build_handshake rejects others).
				seed_config.peer_id = "TorrentTop-000000001";

				try
				{
					m_seed_server = std::make_unique<SeedServer>(m_info, m_output_root, seed_config);
				}
				catch (const std::exception&)
				{
					m_seed_server.reset();
					return false;
				}

				m_seed_thread = std::thread([this]()
				{
					try
					{
						m_seed_server->run();
					}
					catch (const std::exception&)
					{
						// A bind/accept failure after construction leaves
						// the controller in "complete" state; the next
						// run_once() retries start_seeding().
						std::lock_guard<std::mutex> reset_lock(m_seed_mutex);
						m_seed_server.reset();
					}
				});
			}

			// Announce to the DHT once the seed server has bound its
			// port (the bind happens on the seed thread). Non-fatal:
			// announce_peer() returns false when no token was issued
			// by a get_peers lookup, and the seed server keeps serving
			// regardless.
			if (dht_enabled())
			{
				const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);

				while (seed_port() == 0 && std::chrono::steady_clock::now() < deadline)
				{
					std::this_thread::sleep_for(std::chrono::milliseconds(5));
				}

				const uint16_t port = seed_port();

				if (port != 0)
				{
					try
					{
						m_dht->announce_peer(m_info.info_hash, port);
					}
					catch (const std::exception&)
					{
						// Non-fatal.
					}
				}
			}

			return true;
		}

		// Stops the seed server and joins its thread. Safe to call
		// repeatedly and from the destructor.
		void stop_seeding()
		{
			std::unique_ptr<SeedServer> server;
			std::thread thread;

			{
				std::lock_guard<std::mutex> lock(m_seed_mutex);
				server = std::move(m_seed_server);
				thread = std::move(m_seed_thread);
			}

			if (server)
			{
				server->stop();
			}

			if (thread.joinable())
			{
				thread.join();
			}
		}

		// Fixed 20-byte peer id. The listen port is the real one only
		// while a seed server is running (otherwise 0, as in Phase 5);
		// left is 0 once complete; uploaded/downloaded come from the
		// seed server and the last download session. "started" is sent
		// until a run completes, then "completed" on re-announces
		// (BEP-3); "stopped" is never sent.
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

			request.port = seed_port();
			request.uploaded = uploaded_bytes();
			request.downloaded = m_completed ? m_info.total_size : 0;
			request.left = m_completed ? 0 : m_info.total_size;
			request.event = m_completed ? AnnounceEvent::Completed : AnnounceEvent::Started;
			return request;
		}

		TorrentInfo m_info;
		std::filesystem::path m_output_root;
		DownloadConfig m_config;
		TrackerClient m_tracker;
		UiStateStore& m_store;
		std::atomic<bool>& m_stop_requested;
		std::unique_ptr<DhtClient> m_dht;
		std::unique_ptr<DownloadSession> m_session;
		std::unique_ptr<MultiPeerSession> m_multi_session;
		std::atomic<bool> m_running{false};
		bool m_completed = false;
		int64_t m_last_min_interval = 0;
		// Progress from the most recent MultiPeerSession run (the
		// session itself is stack-scoped to run_once()).
		size_t m_multi_pieces_verified = 0;
		uint64_t m_multi_bytes_verified = 0;
		// Seed server owned by the controller; guarded by m_seed_mutex
		// because the seed thread may reset it on a run() failure.
		mutable std::mutex m_seed_mutex;
		std::unique_ptr<SeedServer> m_seed_server;
		std::thread m_seed_thread;
};

#endif // DOWNLOAD_CONTROLLER_HPP
