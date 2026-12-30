#ifndef MULTI_PEER_SESSION_HPP
#define MULTI_PEER_SESSION_HPP

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "../phase2/TrackerClient.hpp"
#include "../phase3/PeerConnection.hpp"
#include "../phase3/TorrentInfo.hpp"
#include "../phase4/PiecePicker.hpp"
#include "PeerWorker.hpp"

// Multi-peer download: one PeerWorker thread per peer, sharing a single
// SharedDownloadState. download_from_peers() joins every worker before
// returning or throwing, so no thread outlives the call. If the
// download is incomplete after all workers exit, the first captured
// worker error is rethrown.
class MultiPeerSession
{
	public:
		MultiPeerSession(const TorrentInfo& info, const std::filesystem::path& output_root, PeerConfig peer_config = {}, PiecePicker::Strategy strategy = PiecePicker::Strategy::RarestFirst, uint64_t picker_seed = 0, int max_corrupt_attempts = 3, size_t max_outstanding_blocks = 1, const std::atomic<bool>* stop_requested = nullptr, std::function<void(const std::string&)> on_peer_event = nullptr)
			: m_state(info, output_root, strategy, picker_seed, max_corrupt_attempts, max_outstanding_blocks, stop_requested),
			  m_peer_config(std::move(peer_config))
		{
			m_state.on_peer_event = std::move(on_peer_event);
		}

		void download_from_peers(const std::vector<Peer>& peers)
		{
			if (peers.empty())
			{
				throw std::invalid_argument("#d16241: download_from_peers called with no peers");
			}

			std::vector<std::unique_ptr<PeerWorker>> workers;
			workers.reserve(peers.size());

			for (size_t i = 0; i < peers.size(); ++i)
			{
				workers.push_back(std::make_unique<PeerWorker>(m_state, peers[i], m_peer_config, i));
			}

			std::vector<std::thread> threads(workers.size());

			std::transform(workers.begin(), workers.end(), threads.begin(), [](const std::unique_ptr<PeerWorker>& worker)
			{
				return std::thread([worker = worker.get()]()
				{
					worker->run();
				});
			});

			for (std::thread& thread : threads)
			{
				thread.join();
			}

			bool complete = false;
			{
				std::lock_guard<std::mutex> lock(m_state.mutex);
				complete = m_state.is_complete();
			}

			if (complete)
			{
				return;
			}

			// A stop request is not a peer failure: the caller maps it
			// to a "stopped" state, not an error.
			if (m_state.stop_requested.load() ||
			        (m_state.external_stop_requested != nullptr && m_state.external_stop_requested->load()))
			{
				throw std::runtime_error("#6a4b05: download stopped by request");
			}

			// One peer dropping must not abort the download: workers
			// retry their peer, and the remaining workers keep
			// fetching. Only when every worker has given up and the
			// download is still incomplete is the first worker error
			// surfaced (the caller then re-announces and retries with
			// a fresh peer list).
			for (const std::unique_ptr<PeerWorker>& worker : workers)
			{
				if (worker->error() != nullptr)
				{
					std::rethrow_exception(worker->error());
				}
			}

			throw std::runtime_error("#4c43bc: peers lack remaining pieces");
		}

		bool is_complete() const
		{
			std::lock_guard<std::mutex> lock(m_state.mutex);
			return m_state.is_complete();
		}

		size_t pieces_verified() const
		{
			std::lock_guard<std::mutex> lock(m_state.mutex);
			size_t count = 0;

			for (size_t i = 0; i < m_state.have.size(); ++i)
			{
				if (m_state.have.get_bit(i))
				{
					++count;
				}
			}

			return count;
		}

		// Sum of info.piece_size(i) over verified pieces, mirroring
		// DownloadSession's bytes_verified accounting.
		uint64_t bytes_verified() const
		{
			std::lock_guard<std::mutex> lock(m_state.mutex);
			uint64_t total = 0;

			for (size_t i = 0; i < m_state.have.size(); ++i)
			{
				if (m_state.have.get_bit(i))
				{
					total += m_state.info.piece_size(i);
				}
			}

			return total;
		}

		// Re-scans the output directory and refreshes the shared
		// `have` bitfield, resetting assembler/block state for pieces
		// that no longer hash correctly. Must be called between
		// download_from_peers() runs, with no worker threads running.
		// Throws #88e5aa / #41fc43 when the stop flag is set.
		void rescan()
		{
			m_state.rescan();
		}

		void stop()
		{
			m_state.stop_requested.store(true);
		}

	private:
		SharedDownloadState m_state;
		PeerConfig m_peer_config;
};

#endif // MULTI_PEER_SESSION_HPP
