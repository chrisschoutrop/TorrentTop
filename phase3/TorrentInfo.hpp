#ifndef TORRENT_INFO_HPP
#define TORRENT_INFO_HPP

#include <algorithm>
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
	// Tracker URLs from top-level "announce" then "announce-list" (tiers flattened
	// in order, duplicates removed keeping first occurrence). Empty when neither
	// key is present. Only http:// URLs are accepted (HttpTransport supports no
	// other scheme); see parse_torrent().
	std::vector<std::string> announce_urls;
	// BEP 27: true when info.private is the integer 1. A top-level
	// "private" key is ignored.
	bool is_private = false;
	// Top-level "nodes" (BEP 5 bootstrap list): [host, port] pairs.
	// Empty when the key is absent.
	std::vector<std::pair<std::string, uint16_t>> dht_nodes;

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
// Tracker URLs are untrusted: reject empty URLs, control bytes (< 0x20 or 0x7f),
// and any whitespace (space included). Only http:// is accepted, since
// HttpTransport supports no other scheme. Each violation gets its own code.
inline void validate_announce_url(const std::string& url)
{
	if (url.empty())
	{
		throw std::invalid_argument("#5e1a2b: announce URL is empty");
	}

	for (const char c : url)
	{
		const auto byte_value = static_cast<unsigned char>(c);

		if (byte_value < 0x20 || byte_value == 0x7f)
		{
			throw std::invalid_argument("#6f2b3c: announce URL contains a control byte");
		}

		if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f')
		{
			throw std::invalid_argument("#7a3c4d: announce URL contains whitespace");
		}
	}

	if (url.rfind("http://", 0) != 0)
	{
		throw std::invalid_argument("#8b4d5e: announce URL must start with \"http://\"");
	}
}

// Append a validated URL to `urls`, skipping duplicates (first occurrence wins).
inline void add_announce_url(std::vector<std::string>& urls, const std::string& url)
{
	validate_announce_url(url);

	if (std::find(urls.begin(), urls.end(), url) == urls.end())
	{
		urls.push_back(url);
	}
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

	auto info_it = top.find(bencode_detail::make_key("info"));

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

	// Top-level tracker URLs: "announce" first, then "announce-list" tiers
	// flattened in order. Absent keys are valid (announce_urls stays empty).
	// Extracted before the info dict is validated so a malformed tracker
	// entry is reported even if the info dict is also broken.
	auto announce_it = top.find(bencode_detail::make_key("announce"));

	if (announce_it != top.end())
	{
		const Bytes* announce_bytes = announce_it->second.as_bytes();

		if (announce_bytes == nullptr)
		{
			throw std::invalid_argument("#9c5e6f: \"announce\" is not a byte string");
		}

		torrent_info_detail::add_announce_url(result.announce_urls,
		                                      bencode_detail::bytes_to_string(*announce_bytes));
	}

	auto announce_list_it = top.find(bencode_detail::make_key("announce-list"));

	if (announce_list_it != top.end())
	{
		const List* announce_list = announce_list_it->second.as_list();

		if (announce_list == nullptr)
		{
			throw std::invalid_argument("#ad6f7a: \"announce-list\" is not a list");
		}

		if (announce_list->empty())
		{
			throw std::invalid_argument("#be7a8b: \"announce-list\" must not be empty");
		}

		for (const BencodeValue& tier_value : *announce_list)
		{
			const List* tier = tier_value.as_list();

			if (tier == nullptr)
			{
				throw std::invalid_argument("#cf8b9c: \"announce-list\" tier is not a list");
			}

			if (tier->empty())
			{
				throw std::invalid_argument("#d09c0d: \"announce-list\" tier must not be empty");
			}

			for (const BencodeValue& url_value : *tier)
			{
				const Bytes* url_bytes = url_value.as_bytes();

				if (url_bytes == nullptr)
				{
					throw std::invalid_argument("#e1ad1e: \"announce-list\" URL is not a byte string");
				}

				torrent_info_detail::add_announce_url(result.announce_urls,
				                                      bencode_detail::bytes_to_string(*url_bytes));
			}
		}
	}

	// Top-level "nodes": a list of [host, port] pairs. Absent is valid.
	auto nodes_it = top.find(bencode_detail::make_key("nodes"));

	if (nodes_it != top.end())
	{
		const List* nodes_list = nodes_it->second.as_list();

		if (nodes_list == nullptr)
		{
			throw std::invalid_argument("#6b6a01: \"nodes\" is not a list");
		}

		for (const BencodeValue& entry_value : *nodes_list)
		{
			const List* entry = entry_value.as_list();

			if (entry == nullptr || entry->size() != 2)
			{
				throw std::invalid_argument("#6b6a02: \"nodes\" entry must be a list of exactly two elements");
			}

			const Bytes* host_bytes = entry->at(0).as_bytes();

			if (host_bytes == nullptr)
			{
				throw std::invalid_argument("#6b6a03: \"nodes\" entry host is not a byte string");
			}

			const std::string host = bencode_detail::bytes_to_string(*host_bytes);

			if (host.empty())
			{
				throw std::invalid_argument("#6b6a04: \"nodes\" entry host is empty");
			}

			for (const char c : host)
			{
				const auto byte_value = static_cast<unsigned char>(c);

				if (byte_value < 0x20 || byte_value == 0x7f)
				{
					throw std::invalid_argument("#6b6a05: \"nodes\" entry host contains a control byte");
				}
			}

			const Integer* port_value = entry->at(1).as_int();

			if (port_value == nullptr)
			{
				throw std::invalid_argument("#6b6a06: \"nodes\" entry port is not an integer");
			}

			if (*port_value < 1 || *port_value > 65535)
			{
				throw std::invalid_argument("#6b6a07: \"nodes\" entry port out of range 1-65535");
			}

			result.dht_nodes.emplace_back(host, static_cast<uint16_t>(*port_value));
		}
	}

	// The raw span of the info dict IS the exact byte range to hash (valid while torrent_bytes lives).
	result.info_hash = compute_info_hash(info_value.raw);

	const Dict& info = info_value.get_dict();

	// BEP 27: "private" lives inside the info dict. Only the integer 1
	// is valid; a top-level "private" key is ignored.
	auto private_it = info.find(bencode_detail::make_key("private"));

	if (private_it != info.end())
	{
		const Integer* private_value = private_it->second.as_int();

		if (private_value == nullptr)
		{
			throw std::invalid_argument("#6b6a08: \"private\" is not an integer");
		}

		if (*private_value != 1)
		{
			throw std::invalid_argument("#6b6a09: \"private\" must be the integer 1");
		}

		result.is_private = true;
	}

	auto pl_it = info.find(bencode_detail::make_key("piece length"));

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

	auto pieces_it = info.find(bencode_detail::make_key("pieces"));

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

	auto name_it = info.find(bencode_detail::make_key("name"));

	if (name_it != info.end())
	{
		const Bytes* name_bytes = name_it->second.as_bytes();

		if (name_bytes == nullptr)
		{
			throw std::invalid_argument("#c7e8f9: \"name\" is not a byte string");
		}

		result.name = bencode_detail::bytes_to_string(*name_bytes);
		torrent_info_detail::validate_path_component(result.name, "#1ddf74");
	}

	uint64_t total_size = 0;

	auto length_it = info.find(bencode_detail::make_key("length"));
	auto files_it = info.find(bencode_detail::make_key("files"));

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

			auto fl_it = file_dict->find(bencode_detail::make_key("length"));
			const Integer* entry_length = (fl_it == file_dict->end()) ? nullptr : fl_it->second.as_int();

			if (entry_length == nullptr || *entry_length < 0)
			{
				throw std::invalid_argument("#ce3f4a: \"files\" entry has missing or negative \"length\"");
			}

			auto fp_it = file_dict->find(bencode_detail::make_key("path"));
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

				std::string component = bencode_detail::bytes_to_string(*component_bytes);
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
