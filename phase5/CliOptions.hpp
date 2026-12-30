#ifndef CLI_OPTIONS_HPP
#define CLI_OPTIONS_HPP

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#include "../phase3/PeerConnection.hpp"
#include "../phase4/PiecePicker.hpp"

// Command-line parsing for torrenttop. Header-only and FTXUI-free so the
// parsing rules can be unit-tested without main() (test_CliOptions.cpp).

struct CliOptions
{
	std::string torrent_path;
	std::string output_dir;
	PiecePicker::Strategy strategy = PiecePicker::Strategy::RarestFirst;
	uint64_t seed = 0;
	uint16_t listen_port = 6881;
	size_t max_peers = 4;
	// Named `seeding` (not `seed`) to avoid colliding with the
	// picker-seed field above; --no-seed clears it.
	bool seeding = true;
	// --no-dht clears it; private torrents ignore DHT regardless.
	bool dht = true;
	// --encryption disabled|preferred|required; preferred (MSE/PE with
	// plaintext fallback) is the default.
	EncryptionMode encryption = EncryptionMode::Preferred;
};

inline void print_usage(const char* argv0)
{
	std::cerr << "Usage: " << argv0 << " <file.torrent> <output_dir> "
	             "[--strategy rarest|sequential|random] [--seed N] "
	             "[--listen-port N] [--max-peers N] [--no-seed] [--no-dht] "
	             "[--encryption disabled|preferred|required]\n";
}

// Strict unsigned decimal parse: rejects signs, whitespace, trailing
// junk, and overflow. stoull alone would wrap "-1" to UINT64_MAX.
inline bool parse_uint_value(const char* text, uint64_t& value)
{
	if (text[0] < '0' || text[0] > '9')
	{
		return false;
	}

	try
	{
		size_t consumed = 0;
		value = std::stoull(text, &consumed);
		return consumed == std::string(text).size();
	}
	catch (const std::exception&)
	{
		return false;
	}
}

inline bool parse_strategy(const std::string& value, PiecePicker::Strategy& strategy)
{
	if (value == "rarest")
	{
		strategy = PiecePicker::Strategy::RarestFirst;
		return true;
	}

	if (value == "sequential")
	{
		strategy = PiecePicker::Strategy::Sequential;
		return true;
	}

	if (value == "random")
	{
		strategy = PiecePicker::Strategy::Random;
		return true;
	}

	return false;
}

inline bool parse_encryption(const std::string& value, EncryptionMode& mode)
{
	if (value == "disabled")
	{
		mode = EncryptionMode::Disabled;
		return true;
	}

	if (value == "preferred")
	{
		mode = EncryptionMode::Preferred;
		return true;
	}

	if (value == "required")
	{
		mode = EncryptionMode::Required;
		return true;
	}

	return false;
}

// Positional arguments must come first; options may appear in any order
// after them. Returns false on any usage error (caller prints usage and
// exits with code 2).
inline bool parse_cli(int argc, char* argv[], CliOptions& options)
{
	if (argc < 3)
	{
		return false;
	}

	options.torrent_path = argv[1];
	options.output_dir = argv[2];

	bool seen_strategy = false;
	bool seen_seed = false;
	bool seen_listen_port = false;
	bool seen_max_peers = false;
	bool seen_no_seed = false;
	bool seen_no_dht = false;
	bool seen_encryption = false;

	for (int i = 3; i < argc; ++i)
	{
		const std::string arg = argv[i];

		if (arg == "--strategy")
		{
			if (seen_strategy || i + 1 >= argc)
			{
				return false;
			}

			seen_strategy = true;
			++i;

			if (!parse_strategy(argv[i], options.strategy))
			{
				return false;
			}
		}
		else if (arg == "--seed")
		{
			if (seen_seed || i + 1 >= argc)
			{
				return false;
			}

			seen_seed = true;
			++i;

			if (!parse_uint_value(argv[i], options.seed))
			{
				return false;
			}
		}
		else if (arg == "--listen-port")
		{
			if (seen_listen_port || i + 1 >= argc)
			{
				return false;
			}

			seen_listen_port = true;
			++i;

			uint64_t value = 0;

			if (!parse_uint_value(argv[i], value) || value < 1 || value > 65535)
			{
				return false;
			}

			options.listen_port = static_cast<uint16_t>(value);
		}
		else if (arg == "--max-peers")
		{
			if (seen_max_peers || i + 1 >= argc)
			{
				return false;
			}

			seen_max_peers = true;
			++i;

			uint64_t value = 0;

			if (!parse_uint_value(argv[i], value) || value < 1 || value > 16)
			{
				return false;
			}

			options.max_peers = static_cast<size_t>(value);
		}
		else if (arg == "--no-seed")
		{
			if (seen_no_seed)
			{
				return false;
			}

			seen_no_seed = true;
			options.seeding = false;
		}
		else if (arg == "--no-dht")
		{
			if (seen_no_dht)
			{
				return false;
			}

			seen_no_dht = true;
			options.dht = false;
		}
		else if (arg == "--encryption")
		{
			if (seen_encryption || i + 1 >= argc)
			{
				return false;
			}

			seen_encryption = true;
			++i;

			if (!parse_encryption(argv[i], options.encryption))
			{
				return false;
			}
		}
		else
		{
			// Unknown option or a third positional argument.
			return false;
		}
	}

	return true;
}

// Reads a whole torrent file into memory. Real torrents are < 1 MB, so
// refuse anything over 16 MiB before allocating: a malicious or
// accidental multi-GB file must not be fully loaded before parsing.
inline std::vector<std::byte> read_file_bytes(const std::string& path)
{
	std::error_code ec;
	const uintmax_t size = std::filesystem::file_size(path, ec);

	if (ec || size > static_cast<uintmax_t>(16 * 1024 * 1024))
	{
		throw std::runtime_error("#e7f1a2: torrent file too large or unreadable: " + path);
	}

	std::ifstream input(path, std::ios::in | std::ios::binary);

	if (!input)
	{
		throw std::runtime_error("#c1d2e3: cannot open torrent file: " + path);
	}

	std::vector<char> chars{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};

	if (input.bad())
	{
		throw std::runtime_error("#d2e3f4: failed reading torrent file: " + path);
	}

	std::vector<std::byte> bytes(chars.size());

	for (size_t i = 0; i < chars.size(); ++i)
	{
		bytes[i] = static_cast<std::byte>(chars[i]);
	}

	return bytes;
}

#endif
