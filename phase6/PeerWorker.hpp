#ifndef PEER_WORKER_HPP
#define PEER_WORKER_HPP

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "../phase2/TrackerClient.hpp"
#include "../phase3/PeerConnection.hpp"
#include "../phase3/PieceAssembler.hpp"
#include "../phase3/PeerProtocol.hpp"
#include "../phase3/TorrentInfo.hpp"
#include "../phase4/FileWriter.hpp"
#include "../phase4/PiecePicker.hpp"
#include "PieceState.hpp"

// Shared state for one multi-peer download. All fields are guarded by
// `mutex` except `stop_requested` (atomic) and `info` (immutable).
// `assembler` and `writer` are not thread-safe, so every access takes
// the mutex; the mutex is held only for the short critical sections
// (pick, mark, add_block, write_piece), never across socket I/O.
struct SharedDownloadState
{
	TorrentInfo info;
	FileWriter writer;
	PieceAssembler assembler;
	PieceState piece_state;
	MultiPeerPicker picker;
	BitField have;
	mutable std::mutex mutex;
	std::atomic<bool> stop_requested{false};
	std::vector<int> corrupt_attempts;
	int max_corrupt_attempts = 3;
	size_t max_outstanding_blocks = 1;
	// Optional caller-owned stop flag (e.g. the controller's), checked
	// alongside stop_requested so an external stop aborts workers.
	const std::atomic<bool>* external_stop_requested = nullptr;
	// Optional per-peer event sink, invoked from worker threads when a
	// worker starts or fails (e.g. "peer 127.0.0.1:6881 failed:
	// #a13e7b: peer read timed out"). Invocations are wrapped in
	// try/catch by the workers: a throwing sink cannot abort a
	// download. Must be thread-safe when set.
	std::function<void(const std::string&)> on_peer_event;

	SharedDownloadState(const TorrentInfo& torrent, const std::filesystem::path& output_root, PiecePicker::Strategy strategy, uint64_t picker_seed, int max_corrupt_attempts_, size_t max_outstanding_blocks_ = 1, const std::atomic<bool>* external_stop_requested_ = nullptr)
		: info(torrent),
		  writer(torrent, output_root),
		  assembler(torrent),
		  piece_state(torrent),
		  picker(PiecePicker(std::move(strategy), picker_seed)),
		  have(torrent.piece_count()),
		  corrupt_attempts(torrent.piece_count(), 0),
		  max_corrupt_attempts(max_corrupt_attempts_),
		  max_outstanding_blocks(max_outstanding_blocks_),
		  external_stop_requested(external_stop_requested_)
	{
		if (max_corrupt_attempts_ < 1)
		{
			throw std::invalid_argument("#cc87df: max_corrupt_attempts must be positive");
		}

		if (max_outstanding_blocks_ < 1)
		{
			throw std::invalid_argument("#6a4b02: max_outstanding_blocks must be positive");
		}

		have = writer.scan_existing(external_stop_requested_);

		for (size_t i = 0; i < info.piece_count(); ++i)
		{
			if (!have.get_bit(i))
			{
				assembler.reset_piece(i);
			}
		}
	}

	// Re-scans the output directory and refreshes `have` from the
	// pieces whose on-disk bytes hash to the expected SHA-1, mirroring
	// DownloadSession::scan_existing(). Pieces that dropped out of
	// `have` (e.g. damaged on disk between runs) have their assembler
	// and block-level state reset so they can be re-fetched. The scan
	// honours external_stop_requested and throws #88e5aa / #41fc43 when set.
	// Must be called with no worker threads running.
	//
	// FileWriter caches the last scan keyed by a (mtime, size)
	// snapshot of the output files, so a rescan over unchanged files
	// is O(stat) per file instead of a full SHA-1 pass; any write
	// between runs forces a full re-verification.
	void rescan()
	{
		have = writer.scan_existing(external_stop_requested);

		for (size_t i = 0; i < info.piece_count(); ++i)
		{
			if (!have.get_bit(i))
			{
				assembler.reset_piece(i);
				piece_state.reset_piece(i);
			}
		}

		picker.reset_in_flight();
	}

	bool is_complete() const
	{
		for (size_t i = 0; i < have.size(); ++i)
		{
			if (!have.get_bit(i))
			{
				return false;
			}
		}

		return true;
	}
};

// One worker thread per peer. Connects, handshakes, exchanges BitField,
// then loops: pick a block (under the shared mutex), request it, drain
// messages until the matching Piece arrives, feed the assembler, and
// write verified pieces to disk. Any exception is captured in
// `error` and the thread exits; the session joins all workers and
// rethrows the first captured error if the download is incomplete.
class PeerWorker
{
	public:
		PeerWorker(SharedDownloadState& state, Peer peer, PeerConfig peer_config, size_t worker_index)
			: m_state(state), m_peer(std::move(peer)), m_peer_config(std::move(peer_config)), m_worker_index(worker_index)
		{
		}

		PeerWorker(const PeerWorker&) = delete;
		PeerWorker& operator=(const PeerWorker&) = delete;

		void run()
		{
			report_peer_event("connecting to peer " + m_peer.ip + ":" + std::to_string(m_peer.port));

			// A peer that drops mid-download must not abort the whole
			// session: reconnect to the same peer and resume from the
			// shared state (verified pieces stay in `have`; blocks
			// requested but never received are returned to the
			// unrequested pool by release_in_flight()). Only a stop
			// request or exhausting the retry budget ends the worker.
			for (int attempt = 0; attempt <= kMaxReconnectAttempts; ++attempt)
			{
				try
				{
					run_impl();
					return;
				}
				catch (...)
				{
					if (is_stop_requested())
					{
						m_error = std::current_exception();
						report_failure();
						return;
					}

					if (attempt == kMaxReconnectAttempts)
					{
						m_error = std::current_exception();
						report_failure();
						return;
					}

					release_in_flight();
					std::this_thread::sleep_for(kReconnectDelay);
				}
			}
		}

		std::exception_ptr error() const
		{
			return m_error;
		}

	private:
		// Invokes the shared on_peer_event sink, swallowing any
		// exception the sink throws so a UI error cannot abort a
		// worker.
		void report_peer_event(const std::string& event) const
		{
			if (m_state.on_peer_event == nullptr)
			{
				return;
			}

			try
			{
				m_state.on_peer_event(event);
			}
			catch (...)
			{
				// Intentionally swallowed: peer reporting is best-effort.
			}
		}

		void check_stop() const
		{
			if (m_state.stop_requested.load() ||
			        (m_state.external_stop_requested != nullptr && m_state.external_stop_requested->load()))
			{
				throw std::runtime_error("#6a4b03: download stopped by request");
			}
		}

		// Idle wait for a state message while not requesting. A read
		// timeout closes the socket, so it is only tolerated when the
		// download has already completed (another worker finished the
		// last piece); otherwise the error propagates.
		std::optional<WireMessage> wait_idle(PeerConnection& conn)
		{
			try
			{
				return conn.receive_message();
			}
			catch (const std::runtime_error&)
			{
				std::lock_guard<std::mutex> lock(m_state.mutex);

				if (m_state.is_complete())
				{
					return std::nullopt;
				}

				throw;
			}
		}

		void run_impl()
		{
			PeerConnection conn(m_peer_config);
			conn.connect(m_peer.ip, m_peer.port);
			conn.handshake(m_state.info.info_hash);

			BitField peer_bf(m_state.info.piece_count());
			bool choked = true;
			bool got_bitfield = false;

			// Receive until the peer's BitField arrives, recording choke
			// state and any Have updates along the way. A Choke/Unchoke
			// before any Bitfield ends the wait with peer_bf all-clear
			// (legal Bitfield omission for a zero-piece peer).
			while (!got_bitfield)
			{
				check_stop();

				const std::optional<WireMessage> msg = conn.receive_message();

				if (!msg.has_value())
				{
					continue; // keep-alive
				}

				if (msg->id == MsgId::Bitfield)
				{
					peer_bf = BitField::from_bytes(msg->payload, m_state.info.piece_count());
					got_bitfield = true;
				}
				else
				{
					handle_state_message(*msg, peer_bf, choked, false);

					if (msg->id == MsgId::Choke || msg->id == MsgId::Unchoke)
					{
						break;
					}
				}
			}

			{
				std::lock_guard<std::mutex> lock(m_state.mutex);
				m_state.picker.set_peer_availability(m_worker_index, peer_bf);
			}

			BitField have_snapshot(m_state.info.piece_count());
			{
				std::lock_guard<std::mutex> lock(m_state.mutex);
				have_snapshot = m_state.have;
			}

			conn.send_bitfield(have_snapshot);

			conn.send_interested(true);

			while (true)
			{
				check_stop();

				{
					std::lock_guard<std::mutex> lock(m_state.mutex);

					if (m_state.is_complete())
					{
						return;
					}
				}

				if (choked)
				{
					const std::optional<WireMessage> msg = wait_idle(conn);

					if (!msg.has_value())
					{
						continue; // keep-alive or download completed
					}

					handle_state_message(*msg, peer_bf, choked, true);
					continue;
				}

				// Pick a block under the mutex, then release it before
				// any socket I/O. Per-peer picking: only pieces this
				// peer's bitfield advertises are eligible.
				std::optional<std::pair<uint32_t, size_t>> pick;
				{
					std::lock_guard<std::mutex> lock(m_state.mutex);
					pick = m_state.picker.next_block_for_peer(m_state.have, m_state.piece_state, m_worker_index);
				}

				if (!pick.has_value())
				{
					// No eligible piece for this peer right now; wait
					// for a state update instead of spinning.
					const std::optional<WireMessage> msg = wait_idle(conn);

					if (!msg.has_value())
					{
						continue; // keep-alive or download completed
					}

					handle_state_message(*msg, peer_bf, choked, true);
					continue;
				}

				const uint32_t piece_index = pick->first;
				const uint64_t piece_size = m_state.info.piece_size(piece_index);
				const size_t total_blocks = PieceState::block_count(piece_size);

				// Work this piece to completion before picking again:
				// pick() marks the piece in-flight, so a second pick
				// would never return it and its remaining blocks would
				// be stranded. Each round issues up to
				// max_outstanding_blocks requests for unrequested blocks
				// before draining replies; with the default of 1 this
				// is the original one-outstanding-request shape.
				bool piece_done = false;

				while (!piece_done)
				{
					check_stop();

					std::vector<uint32_t> outstanding_begins;
					{
						std::lock_guard<std::mutex> lock(m_state.mutex);

						for (size_t b = 0; b < m_state.max_outstanding_blocks && b < total_blocks; ++b)
						{
							const std::optional<size_t> block = m_state.piece_state.first_unrequested(piece_index);

							if (!block.has_value())
							{
								break;
							}

							m_state.piece_state.mark_requested(piece_index, *block);
							outstanding_begins.push_back(static_cast<uint32_t>(*block) * kMaxBlockSize);
						}
					}

					if (outstanding_begins.empty())
					{
						// No unrequested block remains: another worker
						// completed the piece, or every block is already
						// requested by another worker. Release the
						// in-flight mark and move on.
						std::lock_guard<std::mutex> lock(m_state.mutex);
						m_state.picker.mark_failed(piece_index);
						break;
					}

					for (uint32_t begin : outstanding_begins)
					{
						conn.send_request(piece_index, begin, PieceState::block_length(piece_size, begin / kMaxBlockSize));
					}

					// Drain messages until every outstanding Piece
					// arrives, matching replies by (index, begin).
					size_t received = 0;

					while (received < outstanding_begins.size() && !piece_done)
					{
						check_stop();

						const std::optional<WireMessage> msg = conn.receive_message();

						if (!msg.has_value())
						{
							continue; // keep-alive
						}

						if (msg->id == MsgId::Piece)
						{
							PieceArgs args;

							if (!parse_piece_payload(msg->payload, args))
							{
								throw std::runtime_error("#3a18c0: malformed Piece payload");
							}

							if (args.index != piece_index || std::find(outstanding_begins.begin(), outstanding_begins.end(), args.begin) == outstanding_begins.end())
							{
								throw std::runtime_error("#6a4b01: unexpected Piece index/begin");
							}

							const size_t block_index = args.begin / kMaxBlockSize;
							bool verified = false;
							bool corrupt = false;
							bool complete = false;
							{
								std::lock_guard<std::mutex> lock(m_state.mutex);
								const PieceAssembler::BlockStatus status = m_state.assembler.add_block(args.index, args.begin, args.block);

								if (status == PieceAssembler::BlockStatus::Duplicate)
								{
									// Endgame duplicate: another peer delivered
									// this block first. Not an error.
									m_state.piece_state.mark_received(piece_index, block_index);
									++received;
									continue;
								}

								if (status != PieceAssembler::BlockStatus::Accepted)
								{
									throw std::runtime_error("#d0eac5: block rejected by PieceAssembler");
								}

								m_state.piece_state.mark_received(piece_index, block_index);
								++received;

								if (m_state.piece_state.is_complete(piece_index))
								{
									complete = true;
									verified = m_state.assembler.is_verified(piece_index);
									corrupt = m_state.assembler.is_corrupt(piece_index);
								}
							}

							if (verified)
							{
								{
									std::lock_guard<std::mutex> lock(m_state.mutex);
									m_state.writer.write_piece(piece_index, m_state.assembler.verified_piece_bytes(piece_index));
									m_state.assembler.release_piece(piece_index);
									m_state.have.set_bit(piece_index);
									m_state.picker.mark_received(piece_index);
								}

								conn.send_have(piece_index);
								piece_done = true;
							}
							else if (corrupt)
							{
								std::lock_guard<std::mutex> lock(m_state.mutex);
								m_state.assembler.reset_piece(piece_index);
								m_state.piece_state.reset_piece(piece_index);
								m_state.picker.mark_failed(piece_index);
								++m_state.corrupt_attempts[piece_index];

								if (m_state.corrupt_attempts[piece_index] >= m_state.max_corrupt_attempts)
								{
									throw std::runtime_error("#c980b3: piece failed SHA-1 verification too many times");
								}

								piece_done = true;
							}
							else if (complete)
							{
								// All blocks accepted but neither verified nor
								// corrupt: should not happen, do not spin.
								std::lock_guard<std::mutex> lock(m_state.mutex);
								m_state.picker.mark_failed(piece_index);
								throw std::runtime_error("#aef1d4: piece completed without verification");
							}

							continue;
						}

						handle_state_message(*msg, peer_bf, choked, true);
					}
				}
			}
		}

		// Choke/Unchoke/Have handling. Have indices outside the torrent's
		// piece count are ignored. When update_picker is true, a valid
		// Have also refreshes the picker's peer availability.
		void handle_state_message(const WireMessage& msg, BitField& peer_bf, bool& choked, bool update_picker)
		{
			switch (msg.id)
			{
			case MsgId::Choke:
				choked = true;
				break;

			case MsgId::Unchoke:
				choked = false;
				break;

			case MsgId::Have:
			{
				if (msg.payload.size() == static_cast<size_t>(4))
				{
					const uint32_t index = peer_protocol_detail::read_be32(msg.payload);

					if (static_cast<size_t>(index) < m_state.info.piece_count())
					{
						peer_bf.set_bit(index);

						if (update_picker)
						{
							std::lock_guard<std::mutex> lock(m_state.mutex);
							m_state.picker.set_peer_availability(m_worker_index, peer_bf);
						}
					}
				}

				break;
			}

			default:
				break;
			}
		}

		// Reconnect budget for a peer that drops mid-download: the
		// initial attempt plus this many retries, each after a short
		// pause. A peer that keeps dropping eventually gives up and
		// reports its error; the other workers keep going.
		static constexpr int kMaxReconnectAttempts = 3;
		static constexpr std::chrono::milliseconds kReconnectDelay{250};

		bool is_stop_requested() const
		{
			return m_state.stop_requested.load() ||
			       (m_state.external_stop_requested != nullptr && m_state.external_stop_requested->load());
		}

		// Reports the captured error for the activity log. m_error
		// must already be set.
		void report_failure()
		{
			try
			{
				std::rethrow_exception(m_error);
			}
			catch (const std::exception& e)
			{
				report_peer_event("peer " + m_peer.ip + ":" + std::to_string(m_peer.port) + " failed: " + e.what());
			}
		}

		// Undoes the in-flight state this worker may have left behind
		// when its connection died: every piece not yet in `have` is
		// reset in the assembler and block state, and the picker's
		// in-flight marks are cleared, so the next attempt (this
		// worker's or another's) can re-request those pieces instead
		// of stranding them. Verified pieces in `have` are untouched.
		void release_in_flight()
		{
			std::lock_guard<std::mutex> lock(m_state.mutex);

			for (size_t i = 0; i < m_state.info.piece_count(); ++i)
			{
				if (!m_state.have.get_bit(i))
				{
					m_state.assembler.reset_piece(i);
					m_state.piece_state.reset_piece(i);
				}
			}

			m_state.picker.reset_in_flight();
		}

		SharedDownloadState& m_state;
		Peer m_peer;
		PeerConfig m_peer_config;
		size_t m_worker_index = 0;
		std::exception_ptr m_error;
};

#endif // PEER_WORKER_HPP
