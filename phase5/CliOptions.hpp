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

#include "../phase4/PiecePicker.hpp"

// Command-line parsing for torrenttop. Header-only and FTXUI-free so the
// parsing rules can be unit-tested without main() (test_CliOptions.cpp).

struct CliOptions
{
	std::string torrent_path;
	std::string output_dir;
	PiecePicker::Strategy strategy = PiecePicker::Strategy::RarestFirst;
	uint64_t seed = 0;
};

inline void print_usage(const char* argv0)
{
	std::cerr << "Usage: " << argv0 << " <file.torrent> <output_dir> "
	             "[--strategy rarest|sequential|random] [--seed N]\n";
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

			// Reject signs/whitespace: stoull would wrap "-1" to UINT64_MAX.
			if (argv[i][0] < '0' || argv[i][0] > '9')
			{
				return false;
			}

			try
			{
				size_t consumed = 0;
				const uint64_t value = std::stoull(argv[i], &consumed);

				if (consumed != std::string(argv[i]).size())
				{
					return false;
				}

				options.seed = value;
			}
			catch (const std::exception&)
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
