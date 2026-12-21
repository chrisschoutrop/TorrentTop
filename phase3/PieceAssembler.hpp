#ifndef PIECE_ASSEMBLER_HPP
#define PIECE_ASSEMBLER_HPP

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <span>
#include <vector>

#include "TorrentInfo.hpp"

// Phase 3, step 4: in-memory piece assembly with SHA-1 verification.
//
// Blocks arrive in arbitrary order (and possibly duplicated) from the
// request/response loop. Each piece gets a dense buffer allocated lazily on
// its first accepted block, sized TorrentInfo::piece_size(index) so the last
// piece may be shorter. A per-byte fill bitset detects overlaps: any block
// touching an already-filled byte is rejected as Duplicate without copying
// any of its bytes, so a duplicate can never corrupt stored data. When the
// last missing byte lands, the piece is hashed immediately (boost::hash2
// sha1_160) and compared against TorrentInfo::piece_hash(index); the piece
// is then either verified or corrupt.
//
// release_piece() frees the buffer of a verified piece only. It is a
// documented no-op (never throws) for unverified, corrupt, out-of-range, or
// already-released pieces, so callers may invoke it unconditionally after
// every completed piece. Verification state survives release, so
// is_verified()/pieces_verified() are unaffected by it.
//
// memory_usage_bytes() counts live piece data buffers only (not the fill
// bitsets), so tests can assert that releasing verified pieces bounds memory.
class PieceAssembler
{
	public:
		enum class BlockStatus
		{
			Accepted,
			Duplicate,
			OutOfRange
		};

		explicit PieceAssembler(const TorrentInfo& info) : m_info(info), m_pieces(info.piece_count())
		{
		}

		BlockStatus add_block(uint32_t piece_index, uint32_t offset, std::span<const std::byte> data)
		{
			if (static_cast<size_t>(piece_index) >= m_pieces.size())
			{
				return BlockStatus::OutOfRange;
			}

			const uint64_t piece_size = m_info.piece_size(piece_index);
			const uint64_t offset64 = static_cast<uint64_t>(offset);

			// A zero-length block carries no data and must not allocate a buffer.
			// Subtraction-safe bounds check: offset64 <= piece_size is tested
			// before the subtraction, so no addition can wrap.
			if (data.empty() || piece_size == 0 || offset64 > piece_size || static_cast<uint64_t>(data.size()) > piece_size - offset64)
			{
				return BlockStatus::OutOfRange;
			}

			PieceState& state = m_pieces[piece_index];

			if (state.released || state.verified || state.corrupt)
			{
				// A completed piece (verified, corrupt, or already released)
				// is fully filled: any further block is a duplicate.
				return BlockStatus::Duplicate;
			}

			if (state.buffer.empty())
			{
				state.buffer.assign(static_cast<size_t>(piece_size), std::byte{0});
				state.fill.assign((static_cast<size_t>(piece_size) + static_cast<size_t>(7)) / static_cast<size_t>(8), std::byte{0});
			}

			// Check the whole block before copying anything: a partial
			// overlap must leave the stored bytes untouched.
			for (size_t i = 0; i < data.size(); ++i)
			{
				if (is_filled(state, static_cast<size_t>(offset) + i))
				{
					return BlockStatus::Duplicate;
				}
			}

			for (size_t i = 0; i < data.size(); ++i)
			{
				state.buffer[static_cast<size_t>(offset) + i] = data[i];
				set_filled(state, static_cast<size_t>(offset) + i);
				++state.filled_count;
			}

			if (state.filled_count == static_cast<size_t>(piece_size))
			{
				verify(state, piece_index);
			}

			return BlockStatus::Accepted;
		}

		bool is_complete(size_t index) const
		{
			if (index >= m_pieces.size())
			{
				return false;
			}

			const PieceState& state = m_pieces[index];
			return state.filled_count == static_cast<size_t>(m_info.piece_size(index)) && m_info.piece_size(index) != 0;
		}

		bool is_verified(size_t index) const
		{
			return index < m_pieces.size() && m_pieces[index].verified;
		}

		bool is_corrupt(size_t index) const
		{
			return index < m_pieces.size() && m_pieces[index].corrupt;
		}

		// Span into the verified piece's buffer. Empty unless the piece is
		// verified and not yet released. Lifetime: valid until
		// release_piece(index) or destruction of the assembler; callers must
		// write or copy the bytes before releasing.
		std::span<const std::byte> verified_piece_bytes(size_t index) const
		{
			if (index >= m_pieces.size())
			{
				return {};
			}

			const PieceState& state = m_pieces[index];

			if (!state.verified || state.released || state.buffer.empty())
			{
				return {};
			}

			return std::span<const std::byte>(state.buffer);
		}

		// Discards a piece's state (buffer, fill bitset, flags) so it can be
		// re-downloaded. Required after a corrupt completion: release_piece()
		// is a no-op for corrupt pieces, so without a reset the first block of
		// a retry would be rejected as Duplicate. No-op (never throws) for
		// out-of-range indices.
		void reset_piece(size_t index)
		{
			if (index >= m_pieces.size())
			{
				return;
			}

			PieceState& state = m_pieces[index];
			state.buffer.clear();
			state.buffer.shrink_to_fit();
			state.fill.clear();
			state.fill.shrink_to_fit();
			state.filled_count = 0;
			state.verified = false;
			state.corrupt = false;
			state.released = false;
		}

		// Frees the buffer of a verified piece. Documented no-op (never
		// throws) for unverified, corrupt, out-of-range, or already-released
		// pieces; idempotent by design.
		void release_piece(size_t index)
		{
			if (index >= m_pieces.size())
			{
				return;
			}

			PieceState& state = m_pieces[index];

			if (!state.verified || state.released)
			{
				return;
			}

			state.buffer.clear();
			state.buffer.shrink_to_fit();
			state.fill.clear();
			state.fill.shrink_to_fit();
			state.released = true;
		}

		size_t memory_usage_bytes() const
		{
			return std::accumulate(m_pieces.begin(), m_pieces.end(), static_cast<size_t>(0), [](size_t total, const PieceState & state)
			{
				return total + (state.released ? static_cast<size_t>(0) : state.buffer.size());
			});
		}

		size_t pieces_verified() const
		{
			return static_cast<size_t>(std::count_if(m_pieces.begin(), m_pieces.end(), [](const PieceState & state)
			{
				return state.verified;
			}));
		}

	private:
		struct PieceState
		{
			std::vector<std::byte> buffer;
			std::vector<std::byte> fill; // per-byte bitset, MSB-first
			size_t filled_count = 0;
			bool verified = false;
			bool corrupt = false;
			bool released = false;
		};

		static bool is_filled(const PieceState& state, size_t byte_index)
		{
			const size_t byte_pos = byte_index / static_cast<size_t>(8);
			const unsigned int mask = static_cast<unsigned int>(0x80) >> (byte_index % static_cast<size_t>(8));
			return (state.fill[byte_pos] & static_cast<std::byte>(mask)) != std::byte{0};
		}

		static void set_filled(PieceState& state, size_t byte_index)
		{
			const size_t byte_pos = byte_index / static_cast<size_t>(8);
			const unsigned int mask = static_cast<unsigned int>(0x80) >> (byte_index % static_cast<size_t>(8));
			state.fill[byte_pos] |= static_cast<std::byte>(mask);
		}

		void verify(PieceState& state, uint32_t piece_index) const
		{
			if (compute_info_hash(state.buffer) == m_info.piece_hash(piece_index))
			{
				state.verified = true;
			}
			else
			{
				state.corrupt = true;
			}
		}

		TorrentInfo m_info;
		std::vector<PieceState> m_pieces;
};

#endif
