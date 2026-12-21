#ifndef TORRENT_INFO_HPP
#define TORRENT_INFO_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// Boost.Hash2 headers (same usage as phase1/exp_read_torrent.cpp)
#include "boost/hash2/digest.hpp"
#include "boost/hash2/sha1.hpp"

#include "../phase1/BencodeParser.hpp"

struct TorrentFile
{
	std::vector<std::string> path;
	uint64_t length = 0;
};

struct TorrentInfo
{
	std::array<std::byte, 20> info_hash{};
	uint64_t piece_length = 0;
	std::vector<std::byte> pieces;
	uint64_t total_size = 0;
	std::string name;
	std::vector<TorrentFile> files;
	bool is_multi_file = false;

	size_t piece_count() const
	{
		return pieces.size() / static_cast<size_t>(20);
	}

	// Size of one piece in bytes. The last piece may be shorter than piece_length.
	// Returns 0 for index >= piece_count().
	uint64_t piece_size(uint64_t index) const
	{
		if (index >= static_cast<uint64_t>(piece_count()))
		{
			return 0;
		}

		// Guard the multiply: a hand-built TorrentInfo (not via parse_torrent)
		// could pair a huge piece_length with a large index.
		if (piece_length != 0 && index > std::numeric_limits<uint64_t>::max() / piece_length)
		{
			return 0;
		}

		const uint64_t offset = index * piece_length;

		if (offset >= total_size)
		{
			return 0;
		}

		const uint64_t remaining = total_size - offset;

		if (remaining < piece_length)
		{
			return remaining;
		}

		return piece_length;
	}

	std::array<std::byte, 20> piece_hash(size_t index) const
	{
		const size_t hash_bytes = static_cast<size_t>(20);

		if (index >= pieces.size() / hash_bytes)
		{
			throw std::out_of_range("#c9d8e7: piece_hash index out of range");
		}

		std::array<std::byte, 20> hash{};
		const size_t start = index * hash_bytes;

		for (size_t i = 0; i < hash.size(); ++i)
		{
			hash[i] = pieces[start + i];
		}

		return hash;
	}
};

// SHA-1 over the raw bencoded bytes of an info dict (BitTorrent v1 info hash).
inline std::array<std::byte, 20> compute_info_hash(std::span<const std::byte> info_dict_bytes)
{
	boost::hash2::sha1_160 hasher;
	hasher.update(info_dict_bytes.data(), info_dict_bytes.size());
	const boost::hash2::digest<20> sha1_digest = hasher.result();

	std::array<std::byte, 20> hash{};

	for (size_t i = 0; i < hash.size(); ++i)
	{
		hash[i] = static_cast<std::byte>(sha1_digest[static_cast<size_t>(i)]);
	}

	return hash;
}

namespace torrent_info_detail
{
inline Bytes make_key(const char* text)
{
	Bytes key;

	while (*text != '\0')
	{
		key.push_back(static_cast<std::byte>(*text));
		++text;
	}

	return key;
}

inline std::string bytes_to_string(const Bytes& bytes)
{
	std::string str;
	str.resize(bytes.size());

	for (size_t i = 0; i < bytes.size(); ++i)
	{
		str[i] = static_cast<char>(bytes[i]);
	}

	return str;
}

// Torrent-supplied names/paths are untrusted: reject empty components, "." and
// "..", and any component containing '/', '\\', or a NUL byte. The caller
// supplies the error code so each call site keeps a unique #<6-hex>.
inline void validate_path_component(const std::string& component, const char* code)
{
	if (component.empty() || component == "." || component == ".." ||
	        component.find('/') != std::string::npos || component.find('\\') != std::string::npos ||
	        component.find('\0') != std::string::npos)
	{
		throw std::invalid_argument(std::string(code) + ": invalid path component");
	}
}
}

// Parse a .torrent file into a TorrentInfo. Throws std::invalid_argument on any
// structural or consistency problem (malformed bencode is rejected by the Parser).
inline TorrentInfo parse_torrent(const std::vector<std::byte>& torrent_bytes)
{
	Parser parser(torrent_bytes);
	const BencodeValue root = parser.parse();

	if (!root.is_dict())
	{
		throw std::invalid_argument("#a7f3c1: torrent root is not a dict");
	}

	const Dict& top = root.get_dict();

	auto info_it = top.find(torrent_info_detail::make_key("info"));

	if (info_it == top.end())
	{
		throw std::invalid_argument("#b2e9d4: missing \"info\" key in torrent");
	}

	const BencodeValue& info_value = info_it->second;

	if (!info_value.is_dict())
	{
		throw std::invalid_argument("#c5d6e7: \"info\" value is not a dict");
	}

	TorrentInfo result;

	// The raw span of the info dict IS the exact byte range to hash (valid while torrent_bytes lives).
	result.info_hash = compute_info_hash(info_value.raw);

	const Dict& info = info_value.get_dict();

	auto pl_it = info.find(torrent_info_detail::make_key("piece length"));

	if (pl_it == info.end())
	{
		throw std::invalid_argument("#d8e1f2: missing \"piece length\" in info dict");
	}

	const Integer* piece_length_value = pl_it->second.as_int();

	if (piece_length_value == nullptr || *piece_length_value <= 0)
	{
		throw std::invalid_argument("#e3a4b5: \"piece length\" must be a positive integer");
	}

	result.piece_length = static_cast<uint64_t>(*piece_length_value);

	auto pieces_it = info.find(torrent_info_detail::make_key("pieces"));

	if (pieces_it == info.end())
	{
		throw std::invalid_argument("#f6a7b8: missing \"pieces\" in info dict");
	}

	const Bytes* pieces_bytes = pieces_it->second.as_bytes();

	if (pieces_bytes == nullptr)
	{
		throw std::invalid_argument("#a9c0d1: \"pieces\" is not a byte string");
	}

	const size_t pieces_size = static_cast<size_t>(pieces_bytes->size());

	if (pieces_size == 0 || pieces_size % static_cast<size_t>(20) != 0)
	{
		throw std::invalid_argument("#b4d5e6: \"pieces\" length must be a non-zero multiple of 20");
	}

	result.pieces = *pieces_bytes;

	auto name_it = info.find(torrent_info_detail::make_key("name"));

	if (name_it != info.end())
	{
		const Bytes* name_bytes = name_it->second.as_bytes();

		if (name_bytes == nullptr)
		{
			throw std::invalid_argument("#c7e8f9: \"name\" is not a byte string");
		}

		result.name = torrent_info_detail::bytes_to_string(*name_bytes);
		torrent_info_detail::validate_path_component(result.name, "#1ddf74");
	}

	uint64_t total_size = 0;

	auto length_it = info.find(torrent_info_detail::make_key("length"));
	auto files_it = info.find(torrent_info_detail::make_key("files"));

	if (length_it != info.end() && files_it != info.end())
	{
		throw std::invalid_argument("#6ed9b1: both \"length\" and \"files\" present in info dict");
	}

	if (length_it != info.end())
	{
		const Integer* single_length = length_it->second.as_int();

		if (single_length == nullptr || *single_length <= 0)
		{
			throw std::invalid_argument("#e5b6c7: \"length\" must be a positive integer");
		}

		if (name_it == info.end())
		{
			throw std::invalid_argument("#0c0041: single-file torrent is missing \"name\"");
		}

		total_size = static_cast<uint64_t>(*single_length);
		result.files = {TorrentFile{{result.name}, total_size}};
		result.is_multi_file = false;
	}
	else
	{
		if (files_it == info.end())
		{
			throw std::invalid_argument("#d2f3a4: neither \"length\" nor \"files\" present in info dict");
		}

		const List* files_list = files_it->second.as_list();

		if (files_list == nullptr)
		{
			throw std::invalid_argument("#f8a9b0: \"files\" is not a list");
		}

		if (files_list->empty())
		{
			throw std::invalid_argument("#ad8a8a: \"files\" must not be empty");
		}

		result.is_multi_file = true;

		for (const BencodeValue& file_entry : *files_list)
		{
			const Dict* file_dict = file_entry.as_dict();

			if (file_dict == nullptr)
			{
				throw std::invalid_argument("#ab1c2d: \"files\" entry is not a dict");
			}

			auto fl_it = file_dict->find(torrent_info_detail::make_key("length"));
			const Integer* entry_length = (fl_it == file_dict->end()) ? nullptr : fl_it->second.as_int();

			if (entry_length == nullptr || *entry_length < 0)
			{
				throw std::invalid_argument("#ce3f4a: \"files\" entry has missing or negative \"length\"");
			}

			auto fp_it = file_dict->find(torrent_info_detail::make_key("path"));
			const List* path_list = (fp_it == file_dict->end()) ? nullptr : fp_it->second.as_list();

			if (path_list == nullptr)
			{
				throw std::invalid_argument("#f774e5: \"files\" entry is missing a \"path\" list");
			}

			if (path_list->empty())
			{
				throw std::invalid_argument("#596943: \"files\" entry \"path\" is an empty list");
			}

			TorrentFile entry;
			entry.length = static_cast<uint64_t>(*entry_length);

			for (const BencodeValue& component_value : *path_list)
			{
				const Bytes* component_bytes = component_value.as_bytes();

				if (component_bytes == nullptr)
				{
					throw std::invalid_argument("#48bf95: \"files\" entry \"path\" component is not a byte string");
				}

				std::string component = torrent_info_detail::bytes_to_string(*component_bytes);
				torrent_info_detail::validate_path_component(component, "#b9b5ad");
				entry.path.push_back(std::move(component));
			}

			const uint64_t entry_len = entry.length;

			if (entry_len > std::numeric_limits<uint64_t>::max() - total_size)
			{
				throw std::invalid_argument("#e4f5a6: multi-file total size overflows uint64_t");
			}

			total_size += entry_len;
			result.files.push_back(std::move(entry));
		}
	}

	result.total_size = total_size;

	// Consistency: the number of stored hashes must be exactly ceil(total_size / piece_length).
	const uint64_t expected_pieces = (total_size == 0) ? 0 : 1 + (total_size - 1) / result.piece_length;

	if (static_cast<uint64_t>(result.piece_count()) != expected_pieces)
	{
		throw std::invalid_argument("#d1e2f5: piece count does not match total size and piece length");
	}

	return result;
}

#endif
