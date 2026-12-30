#ifndef FILE_WRITER_HPP
#define FILE_WRITER_HPP

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <numeric>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#include "../phase3/PeerProtocol.hpp"
#include "../phase3/TorrentInfo.hpp"

// Writes verified pieces to disk according to a TorrentInfo file list and
// scans the output tree for resume. Header-only, open-per-operation: no
// persistent file handles, no flush() method. write_piece() is synchronous:
// data is visible to other processes as soon as it returns.
class FileWriter
{
	public:
		// Validates the file list (hand-built TorrentInfo bypasses
		// parse_torrent(), so validation is repeated here before any
		// filesystem call), then creates directories and preallocates every
		// file to its full length. Existing files are never truncated, so
		// resume data survives construction.
		FileWriter(const TorrentInfo& info, const std::filesystem::path& output_root)
			: m_info(info), m_output_root(output_root)
		{
			if (info.piece_length == 0)
			{
				throw std::invalid_argument("#f1a2b4: TorrentInfo piece_length must be positive");
			}

			if (info.files.empty())
			{
				throw std::invalid_argument("#a3b179: TorrentInfo has no files");
			}

			// Validate everything before touching the filesystem.
			for (const TorrentFile& file : info.files)
			{
				if (file.path.empty())
				{
					throw std::invalid_argument("#1c8031: file entry has an empty path");
				}

				for (const std::string& component : file.path)
				{
					validate_component(component);
				}
			}

			if (info.is_multi_file)
			{
				validate_component(info.name);
			}

			// Single-file torrents: info.name is unused here (files[0].path
			// already carries it and was validated above), so it is not
			// validated again.

			// Resolve on-disk paths and cumulative offsets. Single-file
			// torrents already carry {name} in files[0].path, so info.name
			// is prepended only for multi-file torrents.
			uint64_t offset = 0;

			for (const TorrentFile& file : info.files)
			{
				std::filesystem::path path = m_output_root;

				if (m_info.is_multi_file)
				{
					path /= m_info.name;
				}

				path = std::accumulate(file.path.begin(), file.path.end(), path,
				                       [](std::filesystem::path base, const std::string & component)
				{
					base /= component;
					return base;
				});

				m_entries.push_back(Entry{path, offset, file.length});

				if (file.length > std::numeric_limits<uint64_t>::max() - offset)
				{
					throw std::invalid_argument("#06671a: file offsets overflow");
				}

				offset += file.length;
			}

			// Two entries resolving to the same on-disk path would make
			// the second create_and_preallocate() resize the first file
			// to a different length, corrupting the resume layout.
			// File lists are small, so a pairwise check is fine.
			for (size_t i = 0; i < m_entries.size(); ++i)
			{
				const bool duplicate = std::ranges::any_of(
				                           std::ranges::subrange(m_entries.begin() + static_cast<std::ptrdiff_t>(i + 1), m_entries.end()),
				                           [&](const Entry & other)
				{
					return other.path == m_entries[i].path;
				});

				if (duplicate)
				{
					throw std::invalid_argument("#ef8dac: duplicate output path");
				}
			}

			for (const Entry& entry : m_entries)
			{
				create_and_preallocate(entry);
			}
		}

		// Writes one verified piece, mapping its global byte range across
		// files in torrent order (a piece may span file boundaries).
		void write_piece(size_t index, std::span<const std::byte> data)
		{
			if (index >= m_info.piece_count())
			{
				throw std::invalid_argument("#bdd640: write_piece index out of range");
			}

			const uint64_t piece_size = m_info.piece_size(static_cast<uint64_t>(index));

			if (data.size() != static_cast<size_t>(piece_size))
			{
				throw std::invalid_argument("#466852: write_piece data size does not match piece size");
			}

			const uint64_t piece_start = static_cast<uint64_t>(index) * m_info.piece_length;
			const uint64_t piece_end = piece_start + piece_size;

			for (const Entry& entry : m_entries)
			{
				if (entry.length == 0)
				{
					continue;
				}

				const uint64_t file_end = entry.offset + entry.length;

				if (file_end <= piece_start || entry.offset >= piece_end)
				{
					continue;
				}

				const uint64_t sub_start = std::max(piece_start, entry.offset);
				const uint64_t sub_end = std::min(piece_end, file_end);
				const uint64_t file_offset = sub_start - entry.offset;
				const size_t length = static_cast<size_t>(sub_end - sub_start);

				if (file_offset > static_cast<uint64_t>(std::numeric_limits<std::streamoff>::max()) ||
				        length > static_cast<size_t>(std::numeric_limits<std::streamsize>::max()))
				{
					throw std::runtime_error("#f1a2b5: file offset or length exceeds stream limits");
				}

				const std::span<const std::byte> sub_data = data.subspan(static_cast<size_t>(sub_start - piece_start), length);

				std::fstream stream(entry.path, std::ios::in | std::ios::out | std::ios::binary);

				if (!stream)
				{
					throw std::runtime_error("#3eb13b: failed to open file for writing");
				}

				stream.seekp(static_cast<std::streamoff>(file_offset));

				if (!stream)
				{
					throw std::runtime_error("#f1a2b6: failed to seek in file for writing");
				}

				stream.write(reinterpret_cast<const char*>(sub_data.data()), static_cast<std::streamsize>(length));

				if (!stream.good())
				{
					throw std::runtime_error("#392456: failed to write piece data");
				}

				stream.flush();

				if (!stream.good())
				{
					throw std::runtime_error("#2aaf27: failed to flush piece data");
				}
			}

			// The output changed under the scan cache: the next
			// scan_existing() must re-verify rather than trust the
			// previous result.
			m_scan_cache_valid = false;
		}

		// Reads the global byte range of one piece into buffer. Returns false
		// if any overlapping file is missing, short, or unreadable.
		bool read_piece(size_t index, std::span<std::byte> buffer) const
		{
			const uint64_t piece_start = static_cast<uint64_t>(index) * m_info.piece_length;
			const uint64_t piece_end = piece_start + static_cast<uint64_t>(buffer.size());

			for (const Entry& entry : m_entries)
			{
				if (entry.length == 0)
				{
					continue;
				}

				const uint64_t file_end = entry.offset + entry.length;

				if (file_end <= piece_start || entry.offset >= piece_end)
				{
					continue;
				}

				const uint64_t sub_start = std::max(piece_start, entry.offset);
				const uint64_t sub_end = std::min(piece_end, file_end);
				const uint64_t file_offset = sub_start - entry.offset;
				const size_t length = static_cast<size_t>(sub_end - sub_start);

				if (file_offset > static_cast<uint64_t>(std::numeric_limits<std::streamoff>::max()) ||
				        length > static_cast<size_t>(std::numeric_limits<std::streamsize>::max()))
				{
					return false;
				}

				std::ifstream stream(entry.path, std::ios::in | std::ios::binary);

				if (!stream)
				{
					return false;
				}

				stream.seekg(static_cast<std::streamoff>(file_offset));

				if (!stream)
				{
					return false;
				}

				stream.read(reinterpret_cast<char*>(buffer.data() + static_cast<size_t>(sub_start - piece_start)), static_cast<std::streamsize>(length));

				if (!stream)
				{
					return false;
				}
			}

			return true;
		}

		// Reads one block of a piece into block. Returns false on any bounds
		// or I/O failure (out-of-range index, begin beyond the piece end, or
		// a block extending past the piece end).
		bool read_block(size_t index, uint32_t begin, std::span<std::byte> block) const
		{
			if (index >= m_info.piece_count())
			{
				return false;
			}

			const uint64_t piece_size = m_info.piece_size(static_cast<uint64_t>(index));

			if (static_cast<uint64_t>(begin) + static_cast<uint64_t>(block.size()) > piece_size)
			{
				return false;
			}

			std::vector<std::byte> scratch(static_cast<size_t>(piece_size));

			if (!read_piece(index, scratch))
			{
				return false;
			}

			std::copy_n(scratch.begin() + static_cast<std::ptrdiff_t>(begin), block.size(), block.begin());
			return true;
		}

		// Returns a BitField of pieces whose bytes on disk hash to the
		// expected SHA-1. Missing, short, or unreadable files mark pieces
		// absent; never throws for missing/corrupt files. When
		// stop_requested is non-null and set, the scan aborts early and
		// throws #88e5aa / #41fc43: hashing a large preallocated output
		// file is CPU-bound and must not ignore a stop request (e.g. `q` /
		// SIGINT) for the whole scan.
		//
		// Repeated scans are cheap: the result of a full scan is cached
		// together with a (mtime, size) snapshot of every output file.
		// A later scan whose snapshot still matches returns the cached
		// result without reading or hashing anything, so a rescan while
		// parked is O(stat) per file instead of a full SHA-1 pass over
		// the whole output file. Any write to an output file -- by this
		// process (write_piece invalidates the cache) or by anything
		// else (mtime/size change) -- forces a full re-verification, so
		// on-disk corruption between runs is still detected. The
		// assumption is the standard one: a rewrite that preserves both
		// mtime and size is indistinguishable from no write.
		BitField scan_existing(const std::atomic<bool>* stop_requested = nullptr)
		{
			if (stop_requested != nullptr && stop_requested->load())
			{
				throw std::runtime_error("#88e5aa: resume scan stopped by request");
			}

			if (m_scan_cache_valid && m_scan_cache_result.has_value() && scan_snapshot_matches())
			{
				return *m_scan_cache_result;
			}

			BitField result(m_info.piece_count());

			for (size_t index = 0; index < m_info.piece_count(); ++index)
			{
				if (stop_requested != nullptr && stop_requested->load())
				{
					throw std::runtime_error("#41fc43: resume scan stopped by request");
				}

				const uint64_t piece_size = m_info.piece_size(static_cast<uint64_t>(index));

				if (piece_size == 0)
				{
					continue;
				}

				std::vector<std::byte> buffer(static_cast<size_t>(piece_size));

				if (!read_piece(index, buffer))
				{
					continue;
				}

				if (compute_info_hash(buffer) == m_info.piece_hash(index))
				{
					result.set_bit(index);
				}
			}

			// Snapshot after the scan: the files' state at this point
			// is what `result` describes. A write during the scan
			// leaves the snapshot stale, so the next scan re-hashes.
			m_scan_cache_stats = take_scan_snapshot();
			m_scan_cache_result = result;
			m_scan_cache_valid = true;
			return result;
		}

	private:
		struct Entry
		{
			std::filesystem::path path;
			uint64_t offset = 0;
			uint64_t length = 0;
		};

		// (mtime, size) of one output file, captured after a full
		// scan. A later scan whose snapshot still matches may trust
		// the cached result; any difference forces a re-verification.
		struct EntryStat
		{
			std::filesystem::file_time_type mtime;
			uintmax_t size = 0;
			bool stat_ok = false;
		};

		// Captures the current (mtime, size) of every output file.
		// A file that cannot be stat'ed records stat_ok = false, so
		// the snapshot never matches a previous one that had it.
		std::vector<EntryStat> take_scan_snapshot() const
		{
			std::vector<EntryStat> snapshot;
			snapshot.reserve(m_entries.size());

			for (const Entry& entry : m_entries)
			{
				EntryStat stat;
				std::error_code ec;
				const std::filesystem::file_time_type mtime = std::filesystem::last_write_time(entry.path, ec);

				if (ec)
				{
					snapshot.push_back(stat);
					continue;
				}

				ec.clear();
				const uintmax_t size = std::filesystem::file_size(entry.path, ec);

				if (ec)
				{
					snapshot.push_back(stat);
					continue;
				}

				stat.mtime = mtime;
				stat.size = size;
				stat.stat_ok = true;
				snapshot.push_back(stat);
			}

			return snapshot;
		}

		bool scan_snapshot_matches() const
		{
			const std::vector<EntryStat> current = take_scan_snapshot();

			if (current.size() != m_scan_cache_stats.size())
			{
				return false;
			}

			return std::equal(current.begin(), current.end(), m_scan_cache_stats.begin(),
			                  [](const EntryStat & a, const EntryStat & b)
			{
				return a.stat_ok == b.stat_ok && (!a.stat_ok || (a.mtime == b.mtime && a.size == b.size));
			});
		}

		static void validate_component(const std::string& component)
		{
			if (component.empty() || component == "." || component == ".." || component.find('/') != std::string::npos || component.find('\\') != std::string::npos || component.find('\0') != std::string::npos)
			{
				throw std::invalid_argument("#23b8c1: invalid path component");
			}
		}

		static void create_and_preallocate(const Entry& entry)
		{
			std::error_code ec;
			const std::filesystem::path parent = entry.path.parent_path();

			if (!parent.empty())
			{
				std::filesystem::create_directories(parent, ec);

				if (ec)
				{
					throw std::runtime_error("#09de88: failed to create output directory");
				}
			}

			ec.clear();
			const bool exists = std::filesystem::exists(entry.path, ec);

			if (ec)
			{
				throw std::runtime_error("#f1a2b7: failed to check output file existence");
			}

			if (!exists)
			{
				// Append mode creates the file if missing without truncating
				// an existing one (resume data must survive).
				std::ofstream create(entry.path, std::ios::binary | std::ios::app);

				if (!create)
				{
					throw std::runtime_error("#a4120e: failed to create output file");
				}
			}

			ec.clear();
			std::filesystem::resize_file(entry.path, entry.length, ec);

			if (ec)
			{
				throw std::runtime_error("#34f7ad: failed to preallocate output file");
			}
		}

		TorrentInfo m_info;
		std::filesystem::path m_output_root;
		std::vector<Entry> m_entries;
		// Cache of the last full scan_existing() result, keyed by a
		// (mtime, size) snapshot of the output files. Invalidated by
		// write_piece(); see scan_existing().
		bool m_scan_cache_valid = false;
		std::vector<EntryStat> m_scan_cache_stats;
		std::optional<BitField> m_scan_cache_result;
};

#endif // FILE_WRITER_HPP
