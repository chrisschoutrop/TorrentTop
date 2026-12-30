#ifndef DOWNLOAD_SESSION_HPP
#define DOWNLOAD_SESSION_HPP

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "../phase2/TrackerClient.hpp"
#include "../phase3/PeerConnection.hpp"
#include "../phase3/PieceAssembler.hpp"
#include "../phase3/PeerProtocol.hpp"
#include "../phase3/TorrentInfo.hpp"
#include "FileWriter.hpp"
#include "PiecePicker.hpp"

struct DownloadProgress
{
	size_t pieces_verified = 0;
	size_t piece_count = 0;
	uint64_t bytes_verified = 0; // sum of info.piece_size(i) over verified pieces
	uint64_t total_size = 0;
};

struct DownloadConfig
{
	PeerConfig peer_config;
	PiecePicker::Strategy strategy = PiecePicker::Strategy::RarestFirst;
	uint64_t picker_seed = 0;
	int max_corrupt_attempts = 3;
	// >1 selects the multi-peer download path (MultiPeerSession);
	// 1 keeps the legacy single-peer DownloadSession path.
	size_t max_peers = 1;
	// When true and the download completes, the controller starts a
	// SeedServer for the torrent instead of parking in "complete".
	bool seed = false;
	// When true (and the torrent is not private), the controller
	// queries the DHT for peers after the tracker announce and
	// announces to the DHT when seeding starts. Private torrents
	// (BEP 27) never use the DHT regardless of this flag.
	bool dht = true;
	// Optional progress sink, invoked on the download thread. Every
	// invocation is wrapped in try/catch: a throwing sink cannot abort
	// the download.
	std::function<void(const DownloadProgress&)> on_progress;
	// Optional per-peer event sink, invoked on the download thread
	// when a peer attempt starts or fails (e.g. "peer 127.0.0.1:6881
	// failed: #a13e7b: peer read timed out"). Every invocation is
	// wrapped in try/catch: a throwing sink cannot abort the download.
	std::function<void(const std::string&)> on_peer_event;
	// Cooperative cancellation: when non-null and set, download loops
	// throw std::runtime_error (#f2a1b3) at their next check point.
	const std::atomic<bool>* stop_requested = nullptr;
};

// Single-peer, sequential download to disk. Owns a FileWriter,
// PieceAssembler, PiecePicker, and the `have` BitField seeded from a
// resume scan of the output directory. Not thread-safe.
class DownloadSession
{
	public:
		DownloadSession(const TorrentInfo& info, const std::filesystem::path& output_root, DownloadConfig config = {})
			: m_info(info),
			  m_writer(info, output_root),
			  m_assembler(info),
			  m_picker(config.strategy, config.picker_seed),
			  m_config(config),
			  m_have(info.piece_count()),
			  m_corrupt_attempts(info.piece_count(), 0)
		{
			if (config.max_corrupt_attempts < 1)
			{
				throw std::invalid_argument("#3a951e: max_corrupt_attempts must be positive");
			}

			scan_existing();
		}

		// Re-scans the output directory and updates `have` from the
		// pieces whose on-disk bytes hash to the expected SHA-1. Pieces
		// that dropped out of `have` (e.g. damaged on disk between runs)
		// have their assembler state reset: a previously verified piece
		// is marked released, and add_block() would reject any re-fetch
		// of it as Duplicate. The scan honours config.stop_requested and
		// throws #88e5aa / #41fc43 when it is set.
		//
		// FileWriter caches the last scan keyed by a (mtime, size)
		// snapshot of the output files, so a rescan over unchanged
		// files is O(stat) per file instead of a full SHA-1 pass; any
		// write between runs forces a full re-verification.
		BitField scan_existing()
		{
			m_have = m_writer.scan_existing(m_config.stop_requested);

			for (size_t i = 0; i < m_info.piece_count(); ++i)
			{
				if (!m_have.get_bit(i))
				{
					m_assembler.reset_piece(i);
				}
			}

			m_picker.reset_in_flight();
			return m_have;
		}

		// Emits one final progress report before rethrowing, so a caller
		// watching on_progress sees the state at the point of failure.
		// download_from_peers() does not emit its own failure progress.
		void download_from_peer(const std::string& ip, uint16_t port)
		{
			try
			{
				download_from_peer_impl(ip, port);
			}
			catch (...)
			{
				emit_progress();
				throw;
			}
		}

		void download_from_peer_impl(const std::string& ip, uint16_t port)
		{
			// Initial progress, lazily at the top of the call (not in the
			// constructor, which runs before construction completes) so a
			// resume case reports pre-existing pieces.
			emit_progress();

			if (is_complete())
			{
				return; // No socket opened.
			}

			check_stop();

			PeerConnection conn(m_config.peer_config);
			conn.connect(ip, port);
			conn.handshake(m_info.info_hash);

			BitField peer_bf(m_info.piece_count());
			bool choked = true;
			bool got_bitfield = false;

			// Receive until the peer's BitField arrives, recording choke
			// state and any Have updates along the way. BEP-3 allows a
			// peer with zero pieces to omit the Bitfield entirely, so a
			// Choke/Unchoke before any Bitfield ends the wait with
			// peer_bf left all-clear: the picker then finds no eligible
			// pieces and throws #48c0a4, the correct outcome for a
			// zero-piece peer. A peer that sends neither stalls this
			// loop until PeerConnection's read timeout fires.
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
					peer_bf = BitField::from_bytes(msg->payload, m_info.piece_count());
					got_bitfield = true;
				}
				else
				{
					handle_state_message(*msg, peer_bf, choked, false);

					if (msg->id == MsgId::Choke || msg->id == MsgId::Unchoke)
					{
						break; // legal Bitfield omission: peer has no pieces
					}
				}
			}

			m_picker.set_peer_availability(0, peer_bf);
			conn.send_bitfield(m_have);
			conn.send_interested(true);

			while (!is_complete())
			{
				check_stop();

				if (choked)
				{
					// Wait for an Unchoke (or other state updates) without
					// requesting anything.
					const std::optional<WireMessage> msg = conn.receive_message();

					if (!msg.has_value())
					{
						continue; // keep-alive
					}

					handle_state_message(*msg, peer_bf, choked, true);
					continue;
				}

				const std::optional<uint32_t> pick = m_picker.next_piece(m_have);

				if (!pick.has_value())
				{
					throw std::runtime_error("#48c0a4: peer lacks remaining pieces");
				}

				const uint32_t piece_index = *pick;

				// Guard the piece offset (piece_index * piece_length)
				// against uint64_t overflow before piece_size() computes
				// it; piece_length is positive for any parsed torrent.
				if (m_info.piece_length != 0 &&
				        static_cast<uint64_t>(piece_index) > std::numeric_limits<uint64_t>::max() / m_info.piece_length)
				{
					throw std::runtime_error("#9e5d9d: piece offset overflows");
				}

				const uint64_t piece_size = m_info.piece_size(piece_index);
				bool aborted = false;

				for (uint64_t offset = 0; offset < piece_size && !aborted; offset += kBlockSize)
				{
					if (choked)
					{
						// Choked mid-piece: abandon this attempt so the
						// outer loop waits for an Unchoke instead of
						// sending further requests while choked.
						m_assembler.reset_piece(piece_index);
						m_picker.mark_failed(piece_index);
						aborted = true;
						break;
					}

					const uint32_t length = static_cast<uint32_t>(std::min<uint64_t>(kBlockSize, piece_size - offset));
					conn.send_request(piece_index, static_cast<uint32_t>(offset), length);

					// Drain messages until the matching Piece arrives.
					while (true)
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
								throw std::runtime_error("#9cedba: malformed Piece payload");
							}

							if (args.index != piece_index || args.begin != static_cast<uint32_t>(offset))
							{
								throw std::runtime_error("#8b69a0: Piece index/begin does not match request");
							}

							if (m_assembler.add_block(args.index, args.begin, args.block) != PieceAssembler::BlockStatus::Accepted)
							{
								throw std::runtime_error("#ce67da: block rejected by PieceAssembler");
							}

							break;
						}

						handle_state_message(*msg, peer_bf, choked, true);
					}
				}

				if (aborted)
				{
					continue;
				}

				if (m_assembler.is_verified(piece_index))
				{
					// Write before releasing: verified_piece_bytes() is
					// only valid until release_piece().
					m_writer.write_piece(piece_index, m_assembler.verified_piece_bytes(piece_index));
					m_assembler.release_piece(piece_index);
					m_have.set_bit(piece_index);
					conn.send_have(piece_index);
					m_picker.mark_received(piece_index);
					emit_progress();
				}
				else if (m_assembler.is_corrupt(piece_index))
				{
					// Reset before anything else: a corrupt piece keeps
					// its buffer and fill bitset, and release_piece() is
					// a no-op for it, so without the reset the first block
					// of a retry would be rejected as Duplicate.
					m_assembler.reset_piece(piece_index);
					m_picker.mark_failed(piece_index);
					++m_corrupt_attempts[piece_index];

					if (m_corrupt_attempts[piece_index] >= m_config.max_corrupt_attempts)
					{
						throw std::runtime_error("#03fc43: piece failed SHA-1 verification too many times");
					}
				}
				else
				{
					// All blocks were accepted but the piece is neither
					// verified nor corrupt: should not happen, but do not
					// spin forever on it.
					m_picker.mark_failed(piece_index);
					throw std::runtime_error("#0e2f06: piece completed without verification");
				}
			}
		}

		// Tries each peer in order, catching std::exception per peer and
		// continuing; returns as soon as the download is complete. If all
		// peers fail, rethrows the last caught exception. Already-written
		// pieces persist in `have` across peer attempts.
		void download_from_peers(const std::vector<Peer>& peers)
		{
			if (peers.empty())
			{
				throw std::invalid_argument("#201928: download_from_peers called with no peers");
			}

			std::exception_ptr last_error;

			for (const Peer& peer : peers)
			{
				if (is_complete())
				{
					return;
				}

				check_stop();

				report_peer_event("connecting to peer " + peer.ip + ":" + std::to_string(peer.port));

				try
				{
					download_from_peer(peer.ip, peer.port);
				}
				catch (...)
				{
					// A stop request must not be swallowed into a peer
					// fallback: rethrow immediately without resetting
					// picker/assembler state or trying the next peer.
					if (m_config.stop_requested != nullptr && *m_config.stop_requested)
					{
						throw;
					}

					try
					{
						std::rethrow_exception(std::current_exception());
					}
					catch (const std::exception& e)
					{
						report_peer_event("peer " + peer.ip + ":" + std::to_string(peer.port) + " failed: " + e.what());
					}

					// A piece left in-flight by the failed attempt must
					// not stay locked out for the next peer, and any
					// partially assembled piece must be reset so the
					// next peer does not hit BlockStatus::Duplicate
					// when re-requesting it.
					m_picker.reset_in_flight();
					m_picker.clear_peers();

					for (size_t i = 0; i < m_info.piece_count(); ++i)
					{
						if (!m_have.get_bit(i))
						{
							m_assembler.reset_piece(i);
						}
					}

					last_error = std::current_exception();
				}
			}

			if (!is_complete() && last_error != nullptr)
			{
				std::rethrow_exception(last_error);
			}
		}

		bool is_complete() const
		{
			for (size_t i = 0; i < m_have.size(); ++i)
			{
				if (!m_have.get_bit(i))
				{
					return false;
				}
			}

			return true;
		}

		// Count of set bits in `have`, including resumed pieces.
		size_t pieces_verified() const
		{
			size_t count = 0;

			for (size_t i = 0; i < m_have.size(); ++i)
			{
				if (m_have.get_bit(i))
				{
					++count;
				}
			}

			return count;
		}

		const BitField& have_bitfield() const
		{
			return m_have;
		}

	private:
		static constexpr uint64_t kBlockSize = 16384;

		// Throws the dedicated stop exception when the caller-supplied
		// stop flag is set. Checked before connect(), at the top of every
		// receive loop, at the top of the piece loop, and before each
		// peer attempt in download_from_peers().
		void check_stop() const
		{
			if (m_config.stop_requested != nullptr && *m_config.stop_requested)
			{
				throw std::runtime_error("#f2a1b3: download stopped by request");
			}
		}

		// Invokes on_peer_event, swallowing any exception the sink
		// throws so a UI error cannot abort the download.
		void report_peer_event(const std::string& event) const
		{
			if (m_config.on_peer_event == nullptr)
			{
				return;
			}

			try
			{
				m_config.on_peer_event(event);
			}
			catch (...)
			{
				// Intentionally swallowed: peer reporting is best-effort.
			}
		}

		// Builds a DownloadProgress from `have` (bytes_verified is derived
		// from info.piece_size(i) rather than a separate counter that
		// could drift) and invokes on_progress, swallowing any exception
		// the sink throws so a UI error cannot abort the download.
		void emit_progress() const
		{
			if (m_config.on_progress == nullptr)
			{
				return;
			}

			DownloadProgress progress;
			progress.piece_count = m_info.piece_count();
			progress.total_size = m_info.total_size;

			for (size_t i = 0; i < m_have.size(); ++i)
			{
				if (m_have.get_bit(i))
				{
					++progress.pieces_verified;
					progress.bytes_verified += m_info.piece_size(i);
				}
			}

			try
			{
				m_config.on_progress(progress);
			}
			catch (...)
			{
				// Intentionally swallowed: progress reporting is best-effort.
			}
		}

		// Shared Choke/Unchoke/Have handling for the three receive sites
		// in download_from_peer(). Have indices outside the torrent's
		// piece count are ignored (a malicious or buggy peer must not
		// trigger BitField::set_bit's out_of_range). When update_picker
		// is true, a valid Have also refreshes the picker's peer
		// availability; the initial Bitfield loop passes false because
		// the picker is seeded once from the full Bitfield afterwards.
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

					if (static_cast<size_t>(index) < m_info.piece_count())
					{
						peer_bf.set_bit(index);

						if (update_picker)
						{
							m_picker.set_peer_availability(0, peer_bf);
						}
					}
				}

				break;
			}

			default:
				break;
			}
		}

		TorrentInfo m_info;
		FileWriter m_writer;
		PieceAssembler m_assembler;
		PiecePicker m_picker;
		DownloadConfig m_config;
		BitField m_have;
		std::vector<int> m_corrupt_attempts;
};

#endif // DOWNLOAD_SESSION_HPP
