#ifndef PIECE_PICKER_HPP
#define PIECE_PICKER_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <random>
#include <stdexcept>
#include <vector>

#include "../phase3/PeerProtocol.hpp"

// Pure piece-selection logic: tracks per-peer BitFields, computes
// availability counts, and returns the next piece that is not in `have`,
// not in-flight, and available from at least one stored peer. Knows
// nothing about sockets or files. Not thread-safe.
class PiecePicker
{
	public:
		enum class Strategy
		{
			RarestFirst,
			Sequential,
			Random
		};

		// seed == 0 seeds the RNG from std::random_device; any other value
		// seeds std::mt19937_64 directly for deterministic picks.
		explicit PiecePicker(Strategy strategy, uint64_t seed = 0)
			: m_strategy(strategy)
		{
			if (seed == 0)
			{
				std::random_device device;
				m_rng.seed(device());
			}
			else
			{
				m_rng.seed(seed);
			}
		}

		// Stores or replaces the bitfield for peer_index, resizing the
		// internal vector as needed. The first call fixes the piece count;
		// a later call with a different size() throws.
		void set_peer_availability(size_t peer_index, const BitField& bf)
		{
			if (m_piece_count.has_value() && bf.size() != *m_piece_count)
			{
				throw std::invalid_argument("#7e3a91: peer bitfield size does not match the fixed piece count");
			}

			if (!m_piece_count.has_value())
			{
				m_piece_count = bf.size();
				m_in_flight.assign(bf.size(), false);
			}

			if (peer_index >= m_peers.size())
			{
				// BitField has no default constructor; pad with zeroed
				// bitfields of the fixed piece count (all bits clear, so
				// they contribute nothing to availability counts).
				m_peers.resize(peer_index + 1, BitField(*m_piece_count));
			}

			m_peers[peer_index] = bf;
		}

		// Drops all stored peers, the fixed piece count, and in-flight
		// state, so a fresh peer set with a different piece count can be
		// stored afterwards.
		void clear_peers()
		{
			m_peers.clear();
			m_piece_count.reset();
			m_in_flight.clear();
		}

		// Number of stored peers with bit piece_index set. Zero when no
		// peers are stored or piece_index is out of range.
		size_t availability_count(size_t piece_index) const
		{
			if (!m_piece_count.has_value() || piece_index >= *m_piece_count)
			{
				return 0;
			}

			return static_cast<size_t>(std::count_if(m_peers.begin(), m_peers.end(),
			                           [piece_index](const BitField & peer)
			{
				return peer.get_bit(piece_index);
			}));
		}

		// Returns the next eligible piece and marks it in-flight, or
		// nullopt when no peers are stored or nothing is eligible.
		std::optional<uint32_t> next_piece(const BitField& have)
		{
			return pick(have, std::nullopt);
		}

		// Like next_piece(), but only considers pieces set in the stored
		// bitfield of peer_index, so a worker never requests a piece its
		// peer does not have. Throws when peer_index is out of range.
		std::optional<uint32_t> next_piece_for_peer(const BitField& have, size_t peer_index)
		{
			if (peer_index >= m_peers.size())
			{
				throw std::invalid_argument("#6a4b04: peer_index out of range");
			}

			return pick(have, peer_index);
		}

		// Clears the in-flight flag. Idempotent and never throws, including
		// for out-of-range indices.
		void mark_received(uint32_t index)
		{
			clear_in_flight(index);
		}

		void mark_failed(uint32_t index)
		{
			clear_in_flight(index);
		}

		void reset_in_flight()
		{
			std::fill(m_in_flight.begin(), m_in_flight.end(), false);
		}

		// True iff some piece is not in have, not in-flight, and has
		// availability > 0. False when no peers are stored or have has a
		// mismatched size.
		bool has_work(const BitField& have) const
		{
			if (m_peers.empty() || !m_piece_count.has_value() || have.size() != *m_piece_count)
			{
				return false;
			}

			for (size_t i = 0; i < *m_piece_count; ++i)
			{
				if (is_eligible(i, have))
				{
					return true;
				}
			}

			return false;
		}

	private:
		// Shared strategy implementation. When peer_index is set, only
		// pieces set in that peer's stored bitfield are eligible.
		std::optional<uint32_t> pick(const BitField& have, std::optional<size_t> peer_index)
		{
			if (m_piece_count.has_value() && have.size() != *m_piece_count)
			{
				throw std::invalid_argument("#5b8d2f: have bitfield size does not match the fixed piece count");
			}

			if (m_peers.empty())
			{
				return std::nullopt;
			}

			switch (m_strategy)
			{
			case Strategy::Sequential:
			{
				for (size_t i = 0; i < *m_piece_count; ++i)
				{
					if (is_eligible_for_peer(i, have, peer_index))
					{
						m_in_flight[i] = true;
						return static_cast<uint32_t>(i);
					}
				}

				return std::nullopt;
			}

			case Strategy::RarestFirst:
			{
				std::optional<uint32_t> best;
				size_t best_availability = 0;

				for (size_t i = 0; i < *m_piece_count; ++i)
				{
					if (!is_eligible_for_peer(i, have, peer_index))
					{
						continue;
					}

					const size_t availability = availability_count(i);

					// Strictly lower wins, so ties keep the lowest index.
					if (!best.has_value() || availability < best_availability)
					{
						best = static_cast<uint32_t>(i);
						best_availability = availability;
					}
				}

				if (best.has_value())
				{
					m_in_flight[*best] = true;
				}

				return best;
			}

			case Strategy::Random:
			{
				std::vector<uint32_t> eligible;

				for (size_t i = 0; i < *m_piece_count; ++i)
				{
					if (is_eligible_for_peer(i, have, peer_index))
					{
						eligible.push_back(static_cast<uint32_t>(i));
					}
				}

				if (eligible.empty())
				{
					return std::nullopt;
				}

				std::uniform_int_distribution<size_t> distribution(0, eligible.size() - 1);
				const uint32_t chosen = eligible[distribution(m_rng)];
				m_in_flight[chosen] = true;
				return chosen;
			}
			}

			return std::nullopt;
		}

		bool is_eligible(size_t index, const BitField& have) const
		{
			return is_eligible_for_peer(index, have, std::nullopt);
		}

		bool is_eligible_for_peer(size_t index, const BitField& have, std::optional<size_t> peer_index) const
		{
			if (have.get_bit(index) || m_in_flight[index])
			{
				return false;
			}

			if (peer_index.has_value())
			{
				return m_peers[*peer_index].get_bit(index);
			}

			return availability_count(index) > 0;
		}

		void clear_in_flight(uint32_t index)
		{
			if (static_cast<size_t>(index) < m_in_flight.size())
			{
				m_in_flight[index] = false;
			}
		}

		Strategy m_strategy;
		std::mt19937_64 m_rng;
		std::vector<BitField> m_peers;
		std::optional<size_t> m_piece_count;
		std::vector<bool> m_in_flight;
};

#endif // PIECE_PICKER_HPP
