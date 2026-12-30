#ifndef PIECE_STATE_HPP
#define PIECE_STATE_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

#include "../phase3/PeerProtocol.hpp"
#include "../phase3/TorrentInfo.hpp"
#include "../phase4/PiecePicker.hpp"

// Per-piece block-level state for multi-peer downloads. A piece is split
// into blocks of kMaxBlockSize bytes (the last block may be shorter);
// each block is tracked as requested / received / failed. The state is
// shared between peer threads through a single mutex in MultiPeerSession
// (see phase6/MultiPeerSession.hpp); this class itself is not thread-safe.
class PieceState
{
	public:
		// Number of blocks in a piece of the given size. A zero-size piece
		// has no blocks.
		static size_t block_count(uint64_t piece_size)
		{
			if (piece_size == 0)
			{
				return 0;
			}

			return static_cast<size_t>((piece_size + static_cast<uint64_t>(kMaxBlockSize) - static_cast<uint64_t>(1)) / static_cast<uint64_t>(kMaxBlockSize));
		}

		// Byte length of block `block_index` in a piece of the given size.
		// Returns 0 for an out-of-range block index.
		static uint32_t block_length(uint64_t piece_size, size_t block_index)
		{
			if (block_index >= block_count(piece_size))
			{
				return 0;
			}

			const uint64_t start = static_cast<uint64_t>(block_index) * static_cast<uint64_t>(kMaxBlockSize);
			return static_cast<uint32_t>(std::min<uint64_t>(static_cast<uint64_t>(kMaxBlockSize), piece_size - start));
		}

		size_t piece_count() const
		{
			return m_pieces.size();
		}

		explicit PieceState(const TorrentInfo& info)
			: m_info(info), m_pieces(info.piece_count())
		{
			for (size_t i = 0; i < m_pieces.size(); ++i)
			{
				m_pieces[i].blocks.assign(block_count(m_info.piece_size(static_cast<uint64_t>(i))), BlockState::Unrequested);
			}
		}

		// Marks a block as requested. Returns false (no-op) for an
		// out-of-range piece or block, or when the block is already
		// requested or received.
		bool mark_requested(size_t piece, size_t block)
		{
			BlockState* b = find(piece, block);

			if (b == nullptr || *b != BlockState::Unrequested)
			{
				return false;
			}

			*b = BlockState::Requested;
			return true;
		}

		// Marks a block as received. Returns false (no-op) for an
		// out-of-range piece or block, or when the block is already
		// received.
		bool mark_received(size_t piece, size_t block)
		{
			BlockState* b = find(piece, block);

			if (b == nullptr || *b == BlockState::Received)
			{
				return false;
			}

			*b = BlockState::Received;
			return true;
		}

		// Marks a block as failed, returning it to the unrequested pool.
		// Returns false (no-op) for an out-of-range piece or block, or
		// when the block is already received.
		bool mark_failed(size_t piece, size_t block)
		{
			BlockState* b = find(piece, block);

			if (b == nullptr || *b == BlockState::Received)
			{
				return false;
			}

			*b = BlockState::Unrequested;
			return true;
		}

		// True iff every block of the piece is received. False for an
		// out-of-range piece or a zero-size piece.
		bool is_complete(size_t piece) const
		{
			if (piece >= m_pieces.size() || m_pieces[piece].blocks.empty())
			{
				return false;
			}

			return std::all_of(m_pieces[piece].blocks.begin(), m_pieces[piece].blocks.end(),
			                   [](BlockState state)
			{
				return state == BlockState::Received;
			});
		}

		// True iff the piece has at least one unrequested block.
		bool has_unrequested(size_t piece) const
		{
			if (piece >= m_pieces.size())
			{
				return false;
			}

			return std::any_of(m_pieces[piece].blocks.begin(), m_pieces[piece].blocks.end(),
			                   [](BlockState state)
			{
				return state == BlockState::Unrequested;
			});
		}

		// Returns the first unrequested block index, or nullopt when the
		// piece is out of range or has no unrequested block.
		std::optional<size_t> first_unrequested(size_t piece) const
		{
			if (piece >= m_pieces.size())
			{
				return std::nullopt;
			}

			for (size_t i = 0; i < m_pieces[piece].blocks.size(); ++i)
			{
				if (m_pieces[piece].blocks[i] == BlockState::Unrequested)
				{
					return i;
				}
			}

			return std::nullopt;
		}

		// True iff the piece has at least one requested block.
		bool has_requested(size_t piece) const
		{
			if (piece >= m_pieces.size())
			{
				return false;
			}

			return std::any_of(m_pieces[piece].blocks.begin(), m_pieces[piece].blocks.end(),
			                   [](BlockState state)
			{
				return state == BlockState::Requested;
			});
		}

		// Returns the first requested block index, or nullopt when the
		// piece is out of range or has no requested block.
		std::optional<size_t> first_requested(size_t piece) const
		{
			if (piece >= m_pieces.size())
			{
				return std::nullopt;
			}

			for (size_t i = 0; i < m_pieces[piece].blocks.size(); ++i)
			{
				if (m_pieces[piece].blocks[i] == BlockState::Requested)
				{
					return i;
				}
			}

			return std::nullopt;
		}

		// Resets every block of the piece to unrequested. No-op (never
		// throws) for out-of-range indices.
		void reset_piece(size_t piece)
		{
			if (piece >= m_pieces.size())
			{
				return;
			}

			std::fill(m_pieces[piece].blocks.begin(), m_pieces[piece].blocks.end(), BlockState::Unrequested);
		}

		// True iff every piece is complete.
		bool all_complete() const
		{
			for (size_t i = 0; i < m_pieces.size(); ++i)
			{
				if (!is_complete(i))
				{
					return false;
				}
			}

			return true;
		}

	private:
		enum class BlockState
		{
			Unrequested,
			Requested,
			Received
		};

		struct Piece
		{
			std::vector<BlockState> blocks;
		};

		BlockState* find(size_t piece, size_t block)
		{
			if (piece >= m_pieces.size() || block >= m_pieces[piece].blocks.size())
			{
				return nullptr;
			}

			return &m_pieces[piece].blocks[block];
		}

		TorrentInfo m_info;
		std::vector<Piece> m_pieces;
};

// Endgame mode: once every piece is either complete or has at least one
// requested block, duplicate requests are allowed so the last blocks
// arrive as fast as possible. The first peer to deliver a block wins;
// duplicates are dropped by PieceAssembler.
class Endgame
{
	public:
		explicit Endgame(const PieceState& state)
			: m_state(state)
		{
		}

		bool active() const
		{
			for (size_t i = 0; i < m_state.piece_count(); ++i)
			{
				if (!m_state.is_complete(i) && !m_state.has_requested(i))
				{
					return false;
				}
			}

			return true;
		}

		// Returns the first requested block of the first incomplete piece,
		// or nullopt when endgame is not active or no incomplete piece has
		// a requested block.
		std::optional<size_t> duplicate_block(size_t piece) const
		{
			if (!active() || m_state.is_complete(piece))
			{
				return std::nullopt;
			}

			return m_state.first_requested(piece);
		}

	private:
		const PieceState& m_state;
};

// PiecePicker extension for multi-peer downloads: picks a piece that is
// not in `have`, not in-flight, and available from at least one stored
// peer, then returns its first unrequested block. The picker itself
// tracks in-flight pieces; block-level state lives in PieceState.
class MultiPeerPicker
{
	public:
		explicit MultiPeerPicker(PiecePicker picker)
			: m_picker(std::move(picker))
		{
		}

		void set_peer_availability(size_t peer_index, const BitField& bf)
		{
			m_picker.set_peer_availability(peer_index, bf);
		}

		// Returns the next (piece, block) to request, or nullopt when no
		// piece is eligible or the picked piece has no unrequested block.
		std::optional<std::pair<uint32_t, size_t>> next_block(const BitField& have, const PieceState& state)
		{
			return next_block_for_peer(have, state, std::nullopt);
		}

		// Like next_block(), but only considers pieces set in the stored
		// bitfield of peer_index, so a worker never requests a piece its
		// peer does not have. Throws when peer_index is out of range.
		std::optional<std::pair<uint32_t, size_t>> next_block_for_peer(const BitField& have, const PieceState& state, std::optional<size_t> peer_index)
		{
			const std::optional<uint32_t> piece = peer_index.has_value() ? m_picker.next_piece_for_peer(have, *peer_index) : m_picker.next_piece(have);

			if (!piece.has_value())
			{
				return std::nullopt;
			}

			const std::optional<size_t> block = state.first_unrequested(*piece);

			if (!block.has_value())
			{
				m_picker.mark_failed(*piece);
				return std::nullopt;
			}

			return std::make_pair(*piece, *block);
		}

		void mark_received(uint32_t piece)
		{
			m_picker.mark_received(piece);
		}

		void mark_failed(uint32_t piece)
		{
			m_picker.mark_failed(piece);
		}

		void reset_in_flight()
		{
			m_picker.reset_in_flight();
		}

		bool has_work(const BitField& have) const
		{
			return m_picker.has_work(have);
		}

	private:
		PiecePicker m_picker;
};

#endif // PIECE_STATE_HPP
