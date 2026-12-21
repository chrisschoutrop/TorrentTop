#include "PieceAssembler.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#define BOOST_TEST_MODULE test_PieceAssembler
#include <boost/test/unit_test.hpp>

class test_PieceAssembler
{
	public:
		// Deterministic content: byte i depends only on i, so any stored-byte
		// corruption is detectable through the SHA-1 check.
		static std::vector<std::byte> make_content(size_t size)
		{
			std::vector<std::byte> content(size);

			for (size_t i = 0; i < size; ++i)
			{
				content[i] = static_cast<std::byte>((i * static_cast<size_t>(7) + static_cast<size_t>(3)) % static_cast<size_t>(256));
			}

			return content;
		}

		// Build a TorrentInfo whose per-piece hashes are the real SHA-1 of the
		// given content. info_hash is a dummy: PieceAssembler only consults
		// per-piece hashes.
		static TorrentInfo make_info(const std::vector<std::byte>& content, uint64_t piece_length)
		{
			TorrentInfo info;
			info.piece_length = piece_length;
			info.total_size = static_cast<uint64_t>(content.size());

			for (size_t offset = 0; offset < content.size(); offset += static_cast<size_t>(piece_length))
			{
				const size_t remaining = content.size() - offset;
				const size_t piece_size = std::min(static_cast<size_t>(piece_length), remaining);
				const std::array<std::byte, 20> hash = compute_info_hash(std::span<const std::byte>(content).subspan(offset, piece_size));
				info.pieces.insert(info.pieces.end(), hash.begin(), hash.end());
			}

			return info;
		}

		// Span of one block: offset/length are relative to the piece.
		static std::span<const std::byte> block_span(const std::vector<std::byte>& content, uint32_t piece_index, uint32_t offset, size_t length)
		{
			const size_t global_offset = static_cast<size_t>(piece_index) * static_cast<size_t>(512) + static_cast<size_t>(offset);
			return std::span<const std::byte>(content).subspan(global_offset, length);
		}

		static void test_correct_assembly()
		{
			const std::vector<std::byte> content = make_content(1200);
			const TorrentInfo info = make_info(content, 512);
			BOOST_CHECK_EQUAL(info.piece_count(), static_cast<size_t>(3));
			BOOST_CHECK_EQUAL(info.piece_size(2), 176u); // short last piece

			PieceAssembler assembler(info);
			BOOST_CHECK_EQUAL(assembler.memory_usage_bytes(), static_cast<size_t>(0)); // lazy allocation
			BOOST_CHECK_EQUAL(assembler.pieces_verified(), static_cast<size_t>(0));

			BOOST_CHECK(assembler.add_block(0, 0, block_span(content, 0, 0, 256)) == PieceAssembler::BlockStatus::Accepted);
			BOOST_CHECK_EQUAL(assembler.memory_usage_bytes(), static_cast<size_t>(512));
			BOOST_CHECK(!assembler.is_complete(0));
			BOOST_CHECK(!assembler.is_verified(0));

			BOOST_CHECK(assembler.add_block(0, 256, block_span(content, 0, 256, 256)) == PieceAssembler::BlockStatus::Accepted);
			BOOST_CHECK(assembler.is_complete(0));
			BOOST_CHECK(assembler.is_verified(0));
			BOOST_CHECK(!assembler.is_corrupt(0));
			BOOST_CHECK_EQUAL(assembler.pieces_verified(), static_cast<size_t>(1));

			// Short last piece in a single block.
			BOOST_CHECK(assembler.add_block(2, 0, block_span(content, 2, 0, 176)) == PieceAssembler::BlockStatus::Accepted);
			BOOST_CHECK(assembler.is_verified(2));
			BOOST_CHECK_EQUAL(assembler.pieces_verified(), static_cast<size_t>(2));
		}

		static void test_out_of_order_blocks()
		{
			const std::vector<std::byte> content = make_content(1200);
			PieceAssembler assembler(make_info(content, 512));

			BOOST_CHECK(assembler.add_block(1, 256, block_span(content, 1, 256, 256)) == PieceAssembler::BlockStatus::Accepted);
			BOOST_CHECK(!assembler.is_complete(1));
			BOOST_CHECK(assembler.add_block(1, 0, block_span(content, 1, 0, 256)) == PieceAssembler::BlockStatus::Accepted);
			BOOST_CHECK(assembler.is_complete(1));
			BOOST_CHECK(assembler.is_verified(1));
		}

		static void test_duplicate_blocks()
		{
			const std::vector<std::byte> content = make_content(1200);
			PieceAssembler assembler(make_info(content, 512));

			BOOST_CHECK(assembler.add_block(0, 0, block_span(content, 0, 0, 256)) == PieceAssembler::BlockStatus::Accepted);
			BOOST_CHECK(assembler.add_block(0, 0, block_span(content, 0, 0, 256)) == PieceAssembler::BlockStatus::Duplicate);

			// Partial overlap with corrupted bytes must be rejected without
			// touching the stored bytes: the piece still verifies afterwards.
			std::vector<std::byte> corrupted(block_span(content, 0, 128, 128).begin(), block_span(content, 0, 128, 128).end());
			corrupted[0] = static_cast<std::byte>(static_cast<unsigned char>(corrupted[0]) ^ 0xFF);
			BOOST_CHECK(assembler.add_block(0, 128, corrupted) == PieceAssembler::BlockStatus::Duplicate);

			BOOST_CHECK(assembler.add_block(0, 256, block_span(content, 0, 256, 256)) == PieceAssembler::BlockStatus::Accepted);
			BOOST_CHECK(assembler.is_verified(0));

			// A completed piece rejects any further block as a duplicate.
			BOOST_CHECK(assembler.add_block(0, 0, block_span(content, 0, 0, 256)) == PieceAssembler::BlockStatus::Duplicate);
		}

		static void test_out_of_range()
		{
			const std::vector<std::byte> content = make_content(1200);
			PieceAssembler assembler(make_info(content, 512));

			// Index beyond the piece count.
			BOOST_CHECK(assembler.add_block(3, 0, block_span(content, 0, 0, 16)) == PieceAssembler::BlockStatus::OutOfRange);
			BOOST_CHECK(assembler.add_block(100, 0, block_span(content, 0, 0, 16)) == PieceAssembler::BlockStatus::OutOfRange);

			// Offset + size past the end of a full piece.
			BOOST_CHECK(assembler.add_block(0, 500, block_span(content, 0, 0, 16)) == PieceAssembler::BlockStatus::OutOfRange);

			// Offset + size past the end of the short last piece (176 bytes).
			BOOST_CHECK(assembler.add_block(2, 100, block_span(content, 2, 0, 100)) == PieceAssembler::BlockStatus::OutOfRange);
			BOOST_CHECK(assembler.add_block(2, 176, block_span(content, 2, 0, 1)) == PieceAssembler::BlockStatus::OutOfRange);

			// A zero-length block carries no data and allocates nothing.
			BOOST_CHECK(assembler.add_block(0, 0, std::span<const std::byte> {}) == PieceAssembler::BlockStatus::OutOfRange);

			// Rejected blocks allocate nothing.
			BOOST_CHECK_EQUAL(assembler.memory_usage_bytes(), static_cast<size_t>(0));

			// Out-of-range queries report false instead of throwing.
			BOOST_CHECK(!assembler.is_complete(99));
			BOOST_CHECK(!assembler.is_verified(99));
			BOOST_CHECK(!assembler.is_corrupt(99));
		}

		static void test_corrupted_piece()
		{
			const std::vector<std::byte> content = make_content(1200);
			PieceAssembler assembler(make_info(content, 512));

			std::vector<std::byte> bad(block_span(content, 0, 0, 512).begin(), block_span(content, 0, 0, 512).end());
			bad[42] = static_cast<std::byte>(static_cast<unsigned char>(bad[42]) ^ 0x01);

			BOOST_CHECK(assembler.add_block(0, 0, bad) == PieceAssembler::BlockStatus::Accepted);
			BOOST_CHECK(assembler.is_complete(0));
			BOOST_CHECK(assembler.is_corrupt(0));
			BOOST_CHECK(!assembler.is_verified(0));
			BOOST_CHECK_EQUAL(assembler.pieces_verified(), static_cast<size_t>(0));

			// A corrupt piece is complete: further blocks are duplicates.
			BOOST_CHECK(assembler.add_block(0, 0, block_span(content, 0, 0, 16)) == PieceAssembler::BlockStatus::Duplicate);
		}

		static void test_release_piece()
		{
			const std::vector<std::byte> content = make_content(1200);
			PieceAssembler assembler(make_info(content, 512));

			BOOST_CHECK(assembler.add_block(0, 0, block_span(content, 0, 0, 512)) == PieceAssembler::BlockStatus::Accepted);
			BOOST_CHECK(assembler.add_block(1, 0, block_span(content, 1, 0, 256)) == PieceAssembler::BlockStatus::Accepted);
			BOOST_CHECK_EQUAL(assembler.memory_usage_bytes(), static_cast<size_t>(1024));

			// Releasing an unverified piece is a documented no-op.
			assembler.release_piece(1);
			BOOST_CHECK_EQUAL(assembler.memory_usage_bytes(), static_cast<size_t>(1024));

			// Releasing a verified piece frees its buffer; verification state
			// and the verified count survive.
			assembler.release_piece(0);
			BOOST_CHECK_EQUAL(assembler.memory_usage_bytes(), static_cast<size_t>(512));
			BOOST_CHECK(assembler.is_verified(0));
			BOOST_CHECK_EQUAL(assembler.pieces_verified(), static_cast<size_t>(1));

			// Idempotent: a second release changes nothing.
			assembler.release_piece(0);
			BOOST_CHECK_EQUAL(assembler.memory_usage_bytes(), static_cast<size_t>(512));

			// Out-of-range release is a no-op, never throws.
			assembler.release_piece(99);
			BOOST_CHECK_EQUAL(assembler.memory_usage_bytes(), static_cast<size_t>(512));
		}

		static void test_verified_piece_bytes()
		{
			const std::vector<std::byte> content = make_content(1200);
			PieceAssembler assembler(make_info(content, 512));

			// Unverified (partially filled) piece -> empty span.
			BOOST_CHECK(assembler.add_block(0, 0, block_span(content, 0, 0, 256)) == PieceAssembler::BlockStatus::Accepted);
			BOOST_CHECK(assembler.verified_piece_bytes(0).empty());

			BOOST_CHECK(assembler.add_block(0, 256, block_span(content, 0, 256, 256)) == PieceAssembler::BlockStatus::Accepted);
			const std::span<const std::byte> bytes = assembler.verified_piece_bytes(0);
			BOOST_CHECK_EQUAL(bytes.size(), static_cast<size_t>(512));
			BOOST_CHECK(std::equal(bytes.begin(), bytes.end(), content.begin()));

			// After release_piece() the span is empty.
			assembler.release_piece(0);
			BOOST_CHECK(assembler.verified_piece_bytes(0).empty());

			// Out-of-range index -> empty span.
			BOOST_CHECK(assembler.verified_piece_bytes(99).empty());

			// Corrupt piece -> empty span.
			std::vector<std::byte> bad(block_span(content, 1, 0, 512).begin(), block_span(content, 1, 0, 512).end());
			bad[7] = static_cast<std::byte>(static_cast<unsigned char>(bad[7]) ^ 0xFF);
			BOOST_CHECK(assembler.add_block(1, 0, bad) == PieceAssembler::BlockStatus::Accepted);
			BOOST_CHECK(assembler.is_corrupt(1));
			BOOST_CHECK(assembler.verified_piece_bytes(1).empty());
		}

		static void test_reset_piece()
		{
			const std::vector<std::byte> content = make_content(1200);
			PieceAssembler assembler(make_info(content, 512));

			std::vector<std::byte> bad(block_span(content, 0, 0, 512).begin(), block_span(content, 0, 0, 512).end());
			bad[42] = static_cast<std::byte>(static_cast<unsigned char>(bad[42]) ^ 0x01);
			BOOST_CHECK(assembler.add_block(0, 0, bad) == PieceAssembler::BlockStatus::Accepted);
			BOOST_CHECK(assembler.is_corrupt(0));
			BOOST_CHECK_EQUAL(assembler.memory_usage_bytes(), static_cast<size_t>(512));

			assembler.reset_piece(0);
			BOOST_CHECK(!assembler.is_corrupt(0));
			BOOST_CHECK(!assembler.is_verified(0));
			BOOST_CHECK(!assembler.is_complete(0));
			BOOST_CHECK_EQUAL(assembler.memory_usage_bytes(), static_cast<size_t>(0));

			// Re-adding the correct blocks verifies the piece (no Duplicate).
			BOOST_CHECK(assembler.add_block(0, 0, block_span(content, 0, 0, 256)) == PieceAssembler::BlockStatus::Accepted);
			BOOST_CHECK(assembler.add_block(0, 256, block_span(content, 0, 256, 256)) == PieceAssembler::BlockStatus::Accepted);
			BOOST_CHECK(assembler.is_verified(0));

			// Out-of-range reset is a no-op, never throws.
			assembler.reset_piece(99);
		}
};

BOOST_AUTO_TEST_CASE(test_correct_assembly)
{
	test_PieceAssembler::test_correct_assembly();
}

BOOST_AUTO_TEST_CASE(test_out_of_order_blocks)
{
	test_PieceAssembler::test_out_of_order_blocks();
}

BOOST_AUTO_TEST_CASE(test_duplicate_blocks)
{
	test_PieceAssembler::test_duplicate_blocks();
}

BOOST_AUTO_TEST_CASE(test_out_of_range)
{
	test_PieceAssembler::test_out_of_range();
}

BOOST_AUTO_TEST_CASE(test_corrupted_piece)
{
	test_PieceAssembler::test_corrupted_piece();
}

BOOST_AUTO_TEST_CASE(test_release_piece)
{
	test_PieceAssembler::test_release_piece();
}

BOOST_AUTO_TEST_CASE(test_verified_piece_bytes)
{
	test_PieceAssembler::test_verified_piece_bytes();
}

BOOST_AUTO_TEST_CASE(test_reset_piece)
{
	test_PieceAssembler::test_reset_piece();
}
