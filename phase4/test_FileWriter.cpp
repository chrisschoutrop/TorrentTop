#include "FileWriter.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#define BOOST_TEST_MODULE test_FileWriter
#include <boost/test/unit_test.hpp>

namespace fs = std::filesystem;

class test_FileWriter
{
	public:
		// Unique temp subdir per test, removed via RAII.
		struct TempDir
		{
			fs::path path;

			explicit TempDir(const std::string& tag)
				: path(fs::temp_directory_path() / ("torrenttop_filewriter_" + tag))
			{
				fs::remove_all(path);
				fs::create_directories(path);
			}

			~TempDir()
			{
				std::error_code ec;
				fs::remove_all(path, ec);
			}

			TempDir(const TempDir&) = delete;
			TempDir& operator=(const TempDir&) = delete;
		};

		static std::vector<std::byte> make_content(size_t size)
		{
			std::vector<std::byte> content(size);

			for (size_t i = 0; i < size; ++i)
			{
				content[i] = static_cast<std::byte>((i * static_cast<size_t>(7) + static_cast<size_t>(3)) % static_cast<size_t>(256));
			}

			return content;
		}

		// TorrentInfo with real per-piece SHA-1 hashes for content, plus the
		// given file list. total_size is the sum of file lengths.
		static TorrentInfo make_info(const std::vector<std::byte>& content, uint64_t piece_length, std::vector<TorrentFile> files, bool is_multi_file)
		{
			TorrentInfo info;
			info.piece_length = piece_length;
			info.is_multi_file = is_multi_file;
			info.files = std::move(files);

			for (const TorrentFile& file : info.files)
			{
				info.total_size += file.length;
			}

			// Guarded: a zero piece_length (used by the constructor-reject
			// test) would otherwise never advance the offset.
			if (piece_length > 0)
			{
				for (size_t offset = 0; offset < content.size(); offset += static_cast<size_t>(piece_length))
				{
					const size_t remaining = content.size() - offset;
					const size_t piece_size = std::min(static_cast<size_t>(piece_length), remaining);
					const std::array<std::byte, 20> hash = compute_info_hash(std::span<const std::byte>(content).subspan(offset, piece_size));
					info.pieces.insert(info.pieces.end(), hash.begin(), hash.end());
				}
			}

			return info;
		}

		static std::vector<std::byte> read_file(const fs::path& path)
		{
			std::ifstream stream(path, std::ios::in | std::ios::binary);
			BOOST_REQUIRE(stream.good());
			stream.seekg(0, std::ios::end);
			const std::streamoff size = stream.tellg();
			BOOST_REQUIRE(size >= 0);
			stream.seekg(0, std::ios::beg);
			std::vector<std::byte> data(static_cast<size_t>(size));
			stream.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(size));
			BOOST_REQUIRE(stream.good());
			return data;
		}

		static void write_all_pieces(FileWriter& writer, const TorrentInfo& info, const std::vector<std::byte>& content)
		{
			for (size_t index = 0; index < info.piece_count(); ++index)
			{
				const size_t offset = static_cast<size_t>(index) * static_cast<size_t>(info.piece_length);
				const size_t length = static_cast<size_t>(info.piece_size(static_cast<uint64_t>(index)));
				writer.write_piece(index, std::span<const std::byte>(content).subspan(offset, length));
			}
		}

		static void test_single_file()
		{
			TempDir dir("single");
			const std::vector<std::byte> content = make_content(1200);
			TorrentInfo info = make_info(content, 512, {TorrentFile{{"data.bin"}, 1200}}, false);
			info.name = "data.bin";

			FileWriter writer(info, dir.path);
			write_all_pieces(writer, info, content);

			const fs::path out = dir.path / "data.bin";
			BOOST_CHECK_EQUAL(fs::file_size(out), static_cast<uintmax_t>(1200));
			BOOST_CHECK(read_file(out) == content);
		}

		static void test_multi_file_spanning_piece()
		{
			TempDir dir("multi");
			// Piece length 512: piece 1 spans the 300/700 file boundary.
			const std::vector<std::byte> content = make_content(1000);
			TorrentInfo info = make_info(content, 512, {TorrentFile{{"a.bin"}, 300}, TorrentFile{{"sub", "b.bin"}, 700}}, true);
			info.name = "bundle";

			FileWriter writer(info, dir.path);
			write_all_pieces(writer, info, content);

			const std::vector<std::byte> first = read_file(dir.path / "bundle" / "a.bin");
			const std::vector<std::byte> second = read_file(dir.path / "bundle" / "sub" / "b.bin");
			BOOST_CHECK_EQUAL(first.size(), static_cast<size_t>(300));
			BOOST_CHECK_EQUAL(second.size(), static_cast<size_t>(700));
			BOOST_CHECK(std::equal(first.begin(), first.end(), content.begin()));
			BOOST_CHECK(std::equal(second.begin(), second.end(), content.begin() + 300));
		}

		static void test_preallocation()
		{
			TempDir dir("prealloc");
			const std::vector<std::byte> content = make_content(1000);
			TorrentInfo info = make_info(content, 512, {TorrentFile{{"a.bin"}, 300}, TorrentFile{{"b.bin"}, 700}}, true);
			info.name = "bundle";

			FileWriter writer(info, dir.path);

			BOOST_CHECK(fs::exists(dir.path / "bundle" / "a.bin"));
			BOOST_CHECK(fs::exists(dir.path / "bundle" / "b.bin"));
			BOOST_CHECK_EQUAL(fs::file_size(dir.path / "bundle" / "a.bin"), static_cast<uintmax_t>(300));
			BOOST_CHECK_EQUAL(fs::file_size(dir.path / "bundle" / "b.bin"), static_cast<uintmax_t>(700));
		}

		static void test_zero_length_file()
		{
			TempDir dir("zero");
			const std::vector<std::byte> content = make_content(1000);
			TorrentInfo info = make_info(content, 512, {TorrentFile{{"a.bin"}, 400}, TorrentFile{{".gitkeep"}, 0}, TorrentFile{{"b.bin"}, 600}}, true);
			info.name = "bundle";

			FileWriter writer(info, dir.path);
			BOOST_CHECK(fs::exists(dir.path / "bundle" / ".gitkeep"));
			BOOST_CHECK_EQUAL(fs::file_size(dir.path / "bundle" / ".gitkeep"), static_cast<uintmax_t>(0));

			write_all_pieces(writer, info, content);
			const std::vector<std::byte> first = read_file(dir.path / "bundle" / "a.bin");
			const std::vector<std::byte> second = read_file(dir.path / "bundle" / "b.bin");
			BOOST_CHECK(std::equal(first.begin(), first.end(), content.begin()));
			BOOST_CHECK(std::equal(second.begin(), second.end(), content.begin() + 400));
		}

		static void test_write_piece_errors()
		{
			TempDir dir("errors");
			const std::vector<std::byte> content = make_content(1200);
			TorrentInfo info = make_info(content, 512, {TorrentFile{{"data.bin"}, 1200}}, false);
			info.name = "data.bin";
			FileWriter writer(info, dir.path);

			BOOST_CHECK_THROW(writer.write_piece(99, std::span<const std::byte>(content).subspan(0, 512)), std::invalid_argument);
			BOOST_CHECK_THROW(writer.write_piece(0, std::span<const std::byte>(content).subspan(0, 100)), std::invalid_argument);
		}

		static void test_constructor_rejects()
		{
			TempDir dir("reject");
			const std::vector<std::byte> content = make_content(100);

			TorrentInfo dotdot = make_info(content, 512, {TorrentFile{{".."}, 100}}, false);
			BOOST_CHECK_THROW(FileWriter(dotdot, dir.path), std::invalid_argument);

			TorrentInfo slash = make_info(content, 512, {TorrentFile{{"a/b"}, 100}}, false);
			BOOST_CHECK_THROW(FileWriter(slash, dir.path), std::invalid_argument);

			TorrentInfo empty_path = make_info(content, 512, {TorrentFile{{}, 100}}, false);
			BOOST_CHECK_THROW(FileWriter(empty_path, dir.path), std::invalid_argument);

			TorrentInfo empty_files = make_info(content, 512, {}, false);
			BOOST_CHECK_THROW(FileWriter(empty_files, dir.path), std::invalid_argument);

			TorrentInfo zero_piece_length = make_info(content, 0, {TorrentFile{{"data.bin"}, 100}}, false);
			BOOST_CHECK_THROW(FileWriter(zero_piece_length, dir.path), std::invalid_argument);

			TorrentInfo duplicate_path = make_info(content, 512,
			{TorrentFile{{"a.bin"}, 100}, TorrentFile{{"a.bin"}, 200}},
			false);
			BOOST_CHECK_THROW(FileWriter(duplicate_path, dir.path), std::invalid_argument);
		}

		static void test_constructor_does_not_truncate_existing_data()
		{
			TempDir dir("no_truncate");
			const std::vector<std::byte> content = make_content(1200);
			TorrentInfo info = make_info(content, 512, {TorrentFile{{"data.bin"}, 1200}}, false);
			info.name = "data.bin";

			{
				FileWriter writer(info, dir.path);
				write_all_pieces(writer, info, content);
			}

			// Reconstructing on the same directory must not truncate the
			// already-written data: the resume scan must still see every
			// piece as present.
			FileWriter resumed(info, dir.path);
			BOOST_CHECK(read_file(dir.path / "data.bin") == content);

			const BitField scanned = resumed.scan_existing();

			for (size_t i = 0; i < scanned.size(); ++i)
			{
				BOOST_CHECK(scanned.get_bit(i));
			}
		}

		static void test_scan_existing()
		{
			TempDir dir("scan");
			const std::vector<std::byte> content = make_content(1200);
			TorrentInfo info = make_info(content, 512, {TorrentFile{{"data.bin"}, 1200}}, false);
			info.name = "data.bin";
			FileWriter writer(info, dir.path);

			// Freshly preallocated (zero-filled) tree: all bits clear.
			BitField fresh = writer.scan_existing();
			BOOST_CHECK_EQUAL(fresh.size(), static_cast<size_t>(3));

			for (size_t i = 0; i < fresh.size(); ++i)
			{
				BOOST_CHECK(!fresh.get_bit(i));
			}

			// Write a subset: exactly those bits set.
			writer.write_piece(0, std::span<const std::byte>(content).subspan(0, 512));
			writer.write_piece(2, std::span<const std::byte>(content).subspan(1024, 176));
			BitField subset = writer.scan_existing();
			BOOST_CHECK(subset.get_bit(0));
			BOOST_CHECK(!subset.get_bit(1));
			BOOST_CHECK(subset.get_bit(2));

			// Write all: all bits set.
			writer.write_piece(1, std::span<const std::byte>(content).subspan(512, 512));
			BitField all = writer.scan_existing();

			for (size_t i = 0; i < all.size(); ++i)
			{
				BOOST_CHECK(all.get_bit(i));
			}
		}

		static void test_scan_existing_stop_requested()
		{
			TempDir dir("scan_stop");
			const std::vector<std::byte> content = make_content(1200);
			TorrentInfo info = make_info(content, 512, {TorrentFile{{"data.bin"}, 1200}}, false);
			info.name = "data.bin";
			FileWriter writer(info, dir.path);
			write_all_pieces(writer, info, content);

			// A set stop flag aborts the scan immediately with #f2a1b3
			// instead of hashing the whole file.
			std::atomic<bool> stop_requested{true};
			BOOST_CHECK_THROW(writer.scan_existing(&stop_requested), std::runtime_error);

			// A clear flag scans normally.
			stop_requested.store(false);
			BitField scanned = writer.scan_existing(&stop_requested);

			for (size_t i = 0; i < scanned.size(); ++i)
			{
				BOOST_CHECK(scanned.get_bit(i));
			}
		}

		static void test_scan_existing_cache_detects_external_write()
		{
			TempDir dir("scan_cache");
			const std::vector<std::byte> content = make_content(1200);
			TorrentInfo info = make_info(content, 512, {TorrentFile{{"data.bin"}, 1200}}, false);
			info.name = "data.bin";
			FileWriter writer(info, dir.path);
			write_all_pieces(writer, info, content);

			// First scan verifies everything on disk and caches the
			// result keyed by the files' (mtime, size) snapshot.
			BitField first = writer.scan_existing();

			for (size_t i = 0; i < first.size(); ++i)
			{
				BOOST_CHECK(first.get_bit(i));
			}

			// A second scan over unchanged files returns the cached
			// result without re-hashing.
			BitField cached = writer.scan_existing();

			for (size_t i = 0; i < cached.size(); ++i)
			{
				BOOST_CHECK(cached.get_bit(i));
			}

			// Corrupt piece 0 on disk (external write, mtime bump):
			// the next scan must re-verify and drop the piece.
			{
				std::fstream stream(dir.path / "data.bin", std::ios::in | std::ios::out | std::ios::binary);
				BOOST_REQUIRE(stream.good());
				const char zeros[16] = {};
				stream.write(zeros, sizeof(zeros));
				BOOST_REQUIRE(stream.good());
			}

			BitField reverified = writer.scan_existing();
			BOOST_CHECK(!reverified.get_bit(0));
			BOOST_CHECK(reverified.get_bit(1));
			BOOST_CHECK(reverified.get_bit(2));
		}

		static void test_scan_existing_missing_file()
		{
			TempDir dir("scan_missing");
			const std::vector<std::byte> content = make_content(1000);
			TorrentInfo info = make_info(content, 512, {TorrentFile{{"a.bin"}, 600}, TorrentFile{{"b.bin"}, 400}}, true);
			info.name = "bundle";
			FileWriter writer(info, dir.path);
			write_all_pieces(writer, info, content);

			// Delete the second file: pieces touching it clear, others set.
			fs::remove(dir.path / "bundle" / "b.bin");
			BitField scanned = writer.scan_existing();
			BOOST_CHECK(scanned.get_bit(0));
			BOOST_CHECK(!scanned.get_bit(1));
			BOOST_CHECK(!scanned.get_bit(2));
		}

		static void test_read_piece_and_block()
		{
			TempDir dir("read");
			const std::vector<std::byte> content = make_content(1200);
			TorrentInfo info = make_info(content, 512, {TorrentFile{{"data.bin"}, 1200}}, false);
			info.name = "data.bin";

			FileWriter writer(info, dir.path);
			write_all_pieces(writer, info, content);

			// read_piece round-trips a written piece.
			std::vector<std::byte> buffer(static_cast<size_t>(info.piece_size(1)));
			BOOST_REQUIRE(writer.read_piece(1, buffer));
			BOOST_CHECK(std::equal(buffer.begin(), buffer.end(), content.begin() + static_cast<std::ptrdiff_t>(512)));

			// read_block returns the exact slice.
			std::vector<std::byte> block(100);
			BOOST_REQUIRE(writer.read_block(1, 50, block));
			BOOST_CHECK(std::equal(block.begin(), block.end(), content.begin() + static_cast<std::ptrdiff_t>(512 + 50)));

			// Out-of-range index / begin beyond piece end returns false.
			BOOST_CHECK(!writer.read_block(info.piece_count(), 0, block));
			BOOST_CHECK(!writer.read_block(1, static_cast<uint32_t>(info.piece_size(1)), block));
			BOOST_CHECK(!writer.read_block(1, static_cast<uint32_t>(info.piece_size(1)) - 1, block));
		}
};

BOOST_AUTO_TEST_CASE(test_single_file)
{
	test_FileWriter::test_single_file();
}

BOOST_AUTO_TEST_CASE(test_multi_file_spanning_piece)
{
	test_FileWriter::test_multi_file_spanning_piece();
}

BOOST_AUTO_TEST_CASE(test_preallocation)
{
	test_FileWriter::test_preallocation();
}

BOOST_AUTO_TEST_CASE(test_zero_length_file)
{
	test_FileWriter::test_zero_length_file();
}

BOOST_AUTO_TEST_CASE(test_write_piece_errors)
{
	test_FileWriter::test_write_piece_errors();
}

BOOST_AUTO_TEST_CASE(test_constructor_rejects)
{
	test_FileWriter::test_constructor_rejects();
}

BOOST_AUTO_TEST_CASE(test_constructor_does_not_truncate_existing_data)
{
	test_FileWriter::test_constructor_does_not_truncate_existing_data();
}

BOOST_AUTO_TEST_CASE(test_scan_existing)
{
	test_FileWriter::test_scan_existing();
}

BOOST_AUTO_TEST_CASE(test_read_piece_and_block)
{
	test_FileWriter::test_read_piece_and_block();
}

BOOST_AUTO_TEST_CASE(test_scan_existing_missing_file)
{
	test_FileWriter::test_scan_existing_missing_file();
}

BOOST_AUTO_TEST_CASE(test_scan_existing_stop_requested)
{
	test_FileWriter::test_scan_existing_stop_requested();
}

BOOST_AUTO_TEST_CASE(test_scan_existing_cache_detects_external_write)
{
	test_FileWriter::test_scan_existing_cache_detects_external_write();
}
