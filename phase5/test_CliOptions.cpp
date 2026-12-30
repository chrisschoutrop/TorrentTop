#include "CliOptions.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

#define BOOST_TEST_MODULE test_CliOptions
#include <boost/test/unit_test.hpp>

namespace
{
// Builds an argv array from string literals and runs parse_cli on it.
bool parse_args(const std::vector<std::string>& args, CliOptions& options)
{
	std::vector<char*> argv(args.size());
	std::transform(args.begin(), args.end(), argv.begin(),
	               [](const std::string & arg)
	{
		return const_cast<char*>(arg.c_str());
	});

	return parse_cli(static_cast<int>(argv.size()), argv.data(), options);
}
}

BOOST_AUTO_TEST_CASE(test_missing_positionals)
{
	CliOptions options;
	BOOST_CHECK(!parse_args({"torrenttop"}, options));
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent"}, options));
}

BOOST_AUTO_TEST_CASE(test_positionals_only)
{
	CliOptions options;
	BOOST_CHECK(parse_args({"torrenttop", "file.torrent", "out"}, options));
	BOOST_CHECK_EQUAL(options.torrent_path, "file.torrent");
	BOOST_CHECK_EQUAL(options.output_dir, "out");
	BOOST_CHECK(options.strategy == PiecePicker::Strategy::RarestFirst);
	BOOST_CHECK_EQUAL(options.seed, static_cast<uint64_t>(0));
	BOOST_CHECK_EQUAL(options.listen_port, static_cast<uint16_t>(6881));
	BOOST_CHECK_EQUAL(options.max_peers, static_cast<size_t>(4));
	BOOST_CHECK(options.seeding);
}

BOOST_AUTO_TEST_CASE(test_unknown_option)
{
	CliOptions options;
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--bogus"}, options));
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--strategy=random"}, options));
}

BOOST_AUTO_TEST_CASE(test_duplicate_strategy)
{
	CliOptions options;
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--strategy", "random", "--strategy", "rarest"}, options));
}

BOOST_AUTO_TEST_CASE(test_duplicate_seed)
{
	CliOptions options;
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--seed", "1", "--seed", "2"}, options));
}

BOOST_AUTO_TEST_CASE(test_duplicate_listen_port)
{
	CliOptions options;
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--listen-port", "6881", "--listen-port", "6882"}, options));
}

BOOST_AUTO_TEST_CASE(test_duplicate_max_peers)
{
	CliOptions options;
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--max-peers", "2", "--max-peers", "3"}, options));
}

BOOST_AUTO_TEST_CASE(test_duplicate_no_seed)
{
	CliOptions options;
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--no-seed", "--no-seed"}, options));
}

BOOST_AUTO_TEST_CASE(test_missing_option_value)
{
	CliOptions options;
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--strategy"}, options));
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--seed"}, options));
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--listen-port"}, options));
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--max-peers"}, options));
}

BOOST_AUTO_TEST_CASE(test_invalid_strategy)
{
	CliOptions options;
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--strategy", "bogus"}, options));
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--strategy", "Rarest"}, options));
}

BOOST_AUTO_TEST_CASE(test_seed_negative)
{
	CliOptions options;
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--seed", "-1"}, options));
}

BOOST_AUTO_TEST_CASE(test_seed_trailing_junk)
{
	CliOptions options;
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--seed", "12x"}, options));
}

BOOST_AUTO_TEST_CASE(test_seed_overflow)
{
	CliOptions options;
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--seed", "99999999999999999999999"}, options));
}

BOOST_AUTO_TEST_CASE(test_seed_value)
{
	CliOptions options;
	BOOST_CHECK(parse_args({"torrenttop", "file.torrent", "out", "--seed", "42"}, options));
	BOOST_CHECK_EQUAL(options.seed, static_cast<uint64_t>(42));
}

BOOST_AUTO_TEST_CASE(test_options_either_order)
{
	CliOptions first;
	BOOST_CHECK(parse_args({"torrenttop", "file.torrent", "out", "--strategy", "sequential", "--seed", "7"}, first));
	BOOST_CHECK(first.strategy == PiecePicker::Strategy::Sequential);
	BOOST_CHECK_EQUAL(first.seed, static_cast<uint64_t>(7));

	CliOptions second;
	BOOST_CHECK(parse_args({"torrenttop", "file.torrent", "out", "--seed", "7", "--strategy", "sequential"}, second));
	BOOST_CHECK(second.strategy == PiecePicker::Strategy::Sequential);
	BOOST_CHECK_EQUAL(second.seed, static_cast<uint64_t>(7));
}

BOOST_AUTO_TEST_CASE(test_third_positional)
{
	CliOptions options;
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "extra"}, options));
}

BOOST_AUTO_TEST_CASE(test_strategy_mappings)
{
	CliOptions rarest;
	BOOST_CHECK(parse_args({"torrenttop", "file.torrent", "out", "--strategy", "rarest"}, rarest));
	BOOST_CHECK(rarest.strategy == PiecePicker::Strategy::RarestFirst);

	CliOptions sequential;
	BOOST_CHECK(parse_args({"torrenttop", "file.torrent", "out", "--strategy", "sequential"}, sequential));
	BOOST_CHECK(sequential.strategy == PiecePicker::Strategy::Sequential);

	CliOptions random;
	BOOST_CHECK(parse_args({"torrenttop", "file.torrent", "out", "--strategy", "random"}, random));
	BOOST_CHECK(random.strategy == PiecePicker::Strategy::Random);
}

BOOST_AUTO_TEST_CASE(test_listen_port_value)
{
	CliOptions options;
	BOOST_CHECK(parse_args({"torrenttop", "file.torrent", "out", "--listen-port", "6881"}, options));
	BOOST_CHECK_EQUAL(options.listen_port, static_cast<uint16_t>(6881));

	CliOptions boundary;
	BOOST_CHECK(parse_args({"torrenttop", "file.torrent", "out", "--listen-port", "65535"}, boundary));
	BOOST_CHECK_EQUAL(boundary.listen_port, static_cast<uint16_t>(65535));
}

BOOST_AUTO_TEST_CASE(test_listen_port_rejected)
{
	CliOptions options;
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--listen-port", "0"}, options));
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--listen-port", "65536"}, options));
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--listen-port", "-1"}, options));
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--listen-port", "abc"}, options));
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--listen-port", "6881x"}, options));
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--listen-port", "99999999999999999999999"}, options));
}

BOOST_AUTO_TEST_CASE(test_max_peers_value)
{
	CliOptions options;
	BOOST_CHECK(parse_args({"torrenttop", "file.torrent", "out", "--max-peers", "2"}, options));
	BOOST_CHECK_EQUAL(options.max_peers, static_cast<size_t>(2));

	CliOptions boundary;
	BOOST_CHECK(parse_args({"torrenttop", "file.torrent", "out", "--max-peers", "16"}, boundary));
	BOOST_CHECK_EQUAL(boundary.max_peers, static_cast<size_t>(16));
}

BOOST_AUTO_TEST_CASE(test_max_peers_rejected)
{
	CliOptions options;
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--max-peers", "0"}, options));
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--max-peers", "17"}, options));
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--max-peers", "-1"}, options));
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--max-peers", "abc"}, options));
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--max-peers", "4x"}, options));
}

BOOST_AUTO_TEST_CASE(test_no_seed)
{
	CliOptions options;
	BOOST_CHECK(parse_args({"torrenttop", "file.torrent", "out", "--no-seed"}, options));
	BOOST_CHECK(!options.seeding);
}

BOOST_AUTO_TEST_CASE(test_no_dht)
{
	CliOptions options;
	BOOST_CHECK(parse_args({"torrenttop", "file.torrent", "out", "--no-dht"}, options));
	BOOST_CHECK(!options.dht);
}

BOOST_AUTO_TEST_CASE(test_dht_default_on)
{
	CliOptions options;
	BOOST_CHECK(parse_args({"torrenttop", "file.torrent", "out"}, options));
	BOOST_CHECK(options.dht);
}

BOOST_AUTO_TEST_CASE(test_duplicate_no_dht)
{
	CliOptions options;
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--no-dht", "--no-dht"}, options));
}

BOOST_AUTO_TEST_CASE(test_encryption_values)
{
	CliOptions options;
	BOOST_CHECK(parse_args({"torrenttop", "file.torrent", "out", "--encryption", "disabled"}, options));
	BOOST_CHECK(options.encryption == EncryptionMode::Disabled);

	BOOST_CHECK(parse_args({"torrenttop", "file.torrent", "out", "--encryption", "preferred"}, options));
	BOOST_CHECK(options.encryption == EncryptionMode::Preferred);

	BOOST_CHECK(parse_args({"torrenttop", "file.torrent", "out", "--encryption", "required"}, options));
	BOOST_CHECK(options.encryption == EncryptionMode::Required);
}

BOOST_AUTO_TEST_CASE(test_encryption_default_preferred)
{
	CliOptions options;
	BOOST_CHECK(parse_args({"torrenttop", "file.torrent", "out"}, options));
	BOOST_CHECK(options.encryption == EncryptionMode::Preferred);
}

BOOST_AUTO_TEST_CASE(test_encryption_invalid_and_duplicate)
{
	CliOptions options;
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--encryption", "aes"}, options));
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--encryption"}, options));
	BOOST_CHECK(!parse_args({"torrenttop", "file.torrent", "out", "--encryption", "required", "--encryption", "disabled"}, options));
}

BOOST_AUTO_TEST_CASE(test_new_options_either_order)
{
	CliOptions options;
	BOOST_CHECK(parse_args({"torrenttop", "file.torrent", "out", "--max-peers", "8", "--listen-port", "9000", "--no-seed"}, options));
	BOOST_CHECK_EQUAL(options.max_peers, static_cast<size_t>(8));
	BOOST_CHECK_EQUAL(options.listen_port, static_cast<uint16_t>(9000));
	BOOST_CHECK(!options.seeding);
}

BOOST_AUTO_TEST_CASE(test_read_file_bytes_round_trip)
{
	const std::filesystem::path path = std::filesystem::temp_directory_path() / "torrenttop_clioptions_small.torrent";
	{
		std::ofstream output(path, std::ios::out | std::ios::binary);
		BOOST_REQUIRE(output.good());
		output.write("d8:announce3:foo4:infoe", 23);
		BOOST_REQUIRE(output.good());
	}

	const std::vector<std::byte> bytes = read_file_bytes(path.string());
	BOOST_REQUIRE_EQUAL(bytes.size(), static_cast<size_t>(23));
	BOOST_CHECK_EQUAL(static_cast<char>(bytes[0]), 'd');
	BOOST_CHECK_EQUAL(static_cast<char>(bytes[22]), 'e');

	std::error_code ec;
	std::filesystem::remove(path, ec);
}

BOOST_AUTO_TEST_CASE(test_read_file_bytes_rejects_oversized)
{
	const std::filesystem::path path = std::filesystem::temp_directory_path() / "torrenttop_clioptions_large.torrent";
	{
		std::ofstream output(path, std::ios::out | std::ios::binary);
		BOOST_REQUIRE(output.good());
		const std::string chunk(1024 * 1024, 'x');

		for (int i = 0; i < 17; ++i)
		{
			output.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
		}

		BOOST_REQUIRE(output.good());
	}

	BOOST_CHECK_THROW(read_file_bytes(path.string()), std::runtime_error);

	std::error_code ec;
	std::filesystem::remove(path, ec);
}
