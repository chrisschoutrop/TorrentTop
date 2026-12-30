#include "TorrentInfo.hpp"

#include <array>
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

#define BOOST_TEST_MODULE test_TorrentInfo
#include <boost/test/unit_test.hpp>

class test_TorrentInfo
{
	public:
		static std::vector<std::byte> convert_string_to_bytes(const std::string& inputs_string)
		{
			std::vector<std::byte> bytes;
			bytes.resize(inputs_string.size());

			for (size_t i_char = 0; i_char < inputs_string.size(); ++i_char)
			{
				bytes[i_char] = static_cast<std::byte>(inputs_string[i_char]);
			}

			return bytes;
		}

		static int hex_nibble(char c)
		{
			if (c >= '0' && c <= '9')
			{
				return c - '0';
			}

			if (c >= 'a' && c <= 'f')
			{
				return c - 'a' + 10;
			}

			if (c >= 'A' && c <= 'F')
			{
				return c - 'A' + 10;
			}

			return -1;
		}

		static std::array<std::byte, 20> hex_to_hash(const char* hex)
		{
			std::array<std::byte, 20> out{};

			for (size_t i = 0; i < 20; ++i)
			{
				const int high = hex_nibble(hex[static_cast<size_t>(2 * i)]);
				const int low = hex_nibble(hex[static_cast<size_t>(2 * i + 1)]);
				out[i] = static_cast<std::byte>((high << 4) | low);
			}

			return out;
		}

		static std::array<std::byte, 20> raw_to_hash(const char* raw)
		{
			std::array<std::byte, 20> out{};

			for (size_t i = 0; i < 20; ++i)
			{
				out[i] = static_cast<std::byte>(raw[i]);
			}

			return out;
		}

		static std::vector<std::byte> readFileData(const std::string& name)
		{
			std::ifstream inputFile(name, std::ios_base::binary);

			if (!inputFile.is_open())
			{
				return {};
			}

			inputFile.seekg(0, std::ios_base::end);
			const auto length = inputFile.tellg();

			if (length < 0)
			{
				return {};
			}

			inputFile.seekg(0, std::ios_base::beg);

			std::vector<std::byte> buffer(static_cast<size_t>(length));
			inputFile.read(reinterpret_cast<char*>(buffer.data()), length);

			return buffer;
		}

		static void expect_error_code(const std::string& what, const char* code_hex)
		{
			const std::string expected = std::string("#") + code_hex;
			BOOST_CHECK_EQUAL(what.rfind(expected, 0), static_cast<size_t>(0));
		}

		static void expect_parse_error(const std::vector<std::byte>& input, const char* code_hex)
		{
			try
			{
				parse_torrent(input);
				BOOST_FAIL("parse_torrent did not throw");
			}
			catch (const std::invalid_argument& e)
			{
				expect_error_code(e.what(), code_hex);
			}
		}

		// Deterministic 20-byte payloads used as piece hashes in the synthetic torrents.
		static constexpr const char* kHash0 = "\x01\x02\x03\x04\x05\x06\x07\x08\x09\x0a\x0b\x0c\x0d\x0e\x0f\x10\x11\x12\x13\x14";
		static constexpr const char* kHash1 = "\x21\x22\x23\x24\x25\x26\x27\x28\x29\x2a\x2b\x2c\x2d\x2e\x2f\x30\x31\x32\x33\x34";

		// Assemble a synthetic torrent: top-level dict with a single "info" key. info_body must
		// contain only keys that sort before "pieces" (the parser enforces sorted keys).
		static std::vector<std::byte> make_torrent(const std::string& info_body, const std::string& pieces_payload)
		{
			const std::string bencoded = "d4:infod" + info_body + "6:pieces" + std::to_string(pieces_payload.size()) + ":" + pieces_payload + "ee";
			return convert_string_to_bytes(bencoded);
		}

		// Assemble a synthetic torrent with top-level keys before "info" (sorted-key order:
		// "announce" < "announce-list" < "info"). top_level must be a sequence of
		// bencoded key/value pairs, e.g. "8:announce17:http://tracker1/".
		static std::vector<std::byte> make_torrent_with_top_level(const std::string& top_level,
		        const std::string& info_body,
		        const std::string& pieces_payload)
		{
			const std::string bencoded = "d" + top_level + "4:infod" + info_body + "6:pieces" +
			                             std::to_string(pieces_payload.size()) + ":" + pieces_payload + "ee";
			return convert_string_to_bytes(bencoded);
		}

		// Assemble a synthetic torrent with top-level keys after "info" (sorted-key order:
		// "info" < "nodes" < "private"). trailing must be a sequence of bencoded
		// key/value pairs, e.g. "5:nodesl11:dht.examplei6881ee".
		static std::vector<std::byte> make_torrent_with_trailing_top_level(const std::string& trailing,
		        const std::string& info_body,
		        const std::string& pieces_payload)
		{
			const std::string bencoded = "d4:infod" + info_body + "6:pieces" +
			                             std::to_string(pieces_payload.size()) + ":" + pieces_payload + "e" + trailing + "e";
			return convert_string_to_bytes(bencoded);
		}

		// Bencode a byte string: "<len>:<payload>".
		static std::string bencode_string(const std::string& payload)
		{
			return std::to_string(payload.size()) + ":" + payload;
		}

		static void test_arch_torrent()
		{
			const std::vector<std::byte> data = readFileData("../phase1/archlinux-2026.10.01-x86_64.iso.torrent");
			BOOST_REQUIRE(!data.empty());

			const TorrentInfo info = parse_torrent(data);

			const std::array<std::byte, 20> expected_hash = hex_to_hash("9b521219bc48550140a666f74a29048ed78e933b");
			BOOST_CHECK(info.info_hash == expected_hash);
			BOOST_CHECK_EQUAL(info.piece_length, 524288u);

			// Ground truth from the file itself: length = 1640497152 (an exact multiple of piece_length).
			BOOST_CHECK_EQUAL(info.total_size, 1640497152u);
			BOOST_CHECK_EQUAL(info.piece_count(), static_cast<size_t>(3129));
			BOOST_CHECK_EQUAL(info.name, "archlinux-2026.10.01-x86_64.iso");
			// The Arch torrent has no "announce"/"announce-list" keys (only
			// "comment", "created by", "creation date", "info", "url-list"),
			// so announce_urls stays empty.
			BOOST_CHECK(info.announce_urls.empty());
			BOOST_CHECK(!info.is_multi_file);
			BOOST_REQUIRE_EQUAL(info.files.size(), static_cast<size_t>(1));
			BOOST_CHECK(info.files[0].path == std::vector<std::string> {"archlinux-2026.10.01-x86_64.iso"});
			BOOST_CHECK_EQUAL(info.files[0].length, info.total_size);

			// total_size is an exact multiple of piece_length: every piece is full size.
			BOOST_CHECK_EQUAL(info.piece_size(0), 524288u);
			BOOST_CHECK_EQUAL(info.piece_size(3128), 524288u);
			BOOST_CHECK_EQUAL(info.piece_size(3129), 0u);

			// piece_hash slices the stored hash table.
			std::array<std::byte, 20> first_piece_hash{};

			for (size_t i = 0; i < 20; ++i)
			{
				first_piece_hash[i] = info.pieces[i];
			}

			BOOST_CHECK(info.piece_hash(0) == first_piece_hash);
		}

		static void test_compute_info_hash_known_vector()
		{
			// SHA-1 of the empty input is a well-known test vector.
			const std::byte dummy = {};
			const std::span<const std::byte> empty_input(&dummy, 0);
			const std::array<std::byte, 20> known_sha1_empty = hex_to_hash("da39a3ee5e6b4b0d3255bfef95601890afd80709");

			BOOST_CHECK(compute_info_hash(empty_input) == known_sha1_empty);
		}

		static void test_synthetic_single_file()
		{
			const std::string info_body = "6:lengthi1000e4:name4:test12:piece lengthi512e";
			const TorrentInfo info = parse_torrent(make_torrent(info_body, std::string(kHash0) + kHash1));

			BOOST_CHECK_EQUAL(info.piece_length, 512u);
			BOOST_CHECK_EQUAL(info.total_size, 1000u);
			BOOST_CHECK_EQUAL(info.name, "test");
			BOOST_CHECK_EQUAL(info.piece_count(), static_cast<size_t>(2));

			// Last piece is shorter: 1000 - 512 = 488.
			BOOST_CHECK_EQUAL(info.piece_size(0), 512u);
			BOOST_CHECK_EQUAL(info.piece_size(1), 488u);
			BOOST_CHECK_EQUAL(info.piece_size(2), 0u);

			BOOST_CHECK(info.piece_hash(0) == raw_to_hash(kHash0));
			BOOST_CHECK(info.piece_hash(1) == raw_to_hash(kHash1));
			BOOST_CHECK(!info.is_multi_file);
			BOOST_REQUIRE_EQUAL(info.files.size(), static_cast<size_t>(1));
			BOOST_CHECK(info.files[0].path == std::vector<std::string> {"test"});
			BOOST_CHECK_EQUAL(info.files[0].length, 1000u);

			try
			{
				info.piece_hash(2);
				BOOST_FAIL("piece_hash did not throw");
			}
			catch (const std::out_of_range& e)
			{
				expect_error_code(e.what(), "c9d8e7");
			}
		}

		static void test_synthetic_multi_file()
		{
			// Two entries: a nested path and a zero-length file (valid BEP-3).
			const std::string info_body =
			    "5:filesld6:lengthi600e4:pathl3:sub5:a.txtee"
			    "d6:lengthi0e4:pathl8:.gitkeepee"
			    "d6:lengthi400e4:pathl5:b.txtee"
			    "e12:piece lengthi512e";
			const TorrentInfo info = parse_torrent(make_torrent(info_body, std::string(kHash0) + kHash1));

			// total_size is the sum of the per-file lengths.
			BOOST_CHECK_EQUAL(info.total_size, 1000u);
			BOOST_CHECK_EQUAL(info.piece_length, 512u);
			BOOST_CHECK_EQUAL(info.name, "");
			BOOST_CHECK_EQUAL(info.piece_count(), static_cast<size_t>(2));
			BOOST_CHECK(info.is_multi_file);
			BOOST_REQUIRE_EQUAL(info.files.size(), static_cast<size_t>(3));
			const std::vector<std::string> expected_first{"sub", "a.txt"};
			const std::vector<std::string> expected_second{".gitkeep"};
			const std::vector<std::string> expected_third{"b.txt"};
			BOOST_CHECK(info.files[0].path == expected_first);
			BOOST_CHECK_EQUAL(info.files[0].length, 600u);
			BOOST_CHECK(info.files[1].path == expected_second);
			BOOST_CHECK_EQUAL(info.files[1].length, 0u);
			BOOST_CHECK(info.files[2].path == expected_third);
			BOOST_CHECK_EQUAL(info.files[2].length, 400u);
		}

		static void test_announce_urls()
		{
			const std::string info_body = "6:lengthi1000e4:name4:test12:piece lengthi512e";
			const std::string both_hashes = std::string(kHash0) + kHash1;

			// Single "announce" only.
			{
				const TorrentInfo info = parse_torrent(make_torrent_with_top_level(
				        "8:announce" + bencode_string("http://tracker1.example/announce"), info_body, both_hashes));
				BOOST_REQUIRE_EQUAL(info.announce_urls.size(), static_cast<size_t>(1));
				BOOST_CHECK_EQUAL(info.announce_urls[0], "http://tracker1.example/announce");
			}

			// "announce-list" with multiple tiers and duplicates: tiers are flattened
			// in order and duplicates are removed keeping the first occurrence.
			{
				const std::string top_level = "13:announce-listl"
				                              "l" + bencode_string("http://a.example/") + bencode_string("http://b.example/") + "e"
				                              "l" + bencode_string("http://b.example/") + bencode_string("http://c.example/") + "e"
				                              "e";
				const TorrentInfo info = parse_torrent(make_torrent_with_top_level(top_level, info_body, both_hashes));
				const std::vector<std::string> expected{"http://a.example/", "http://b.example/", "http://c.example/"};
				BOOST_CHECK(info.announce_urls == expected);
			}

			// Both keys present: "announce" first, then the tiers, deduplicated.
			{
				const std::string top_level = "8:announce" + bencode_string("http://a.example/") +
				                              "13:announce-listl"
				                              "l" + bencode_string("http://a.example/") + bencode_string("http://b.example/") + "e"
				                              "e";
				const TorrentInfo info = parse_torrent(make_torrent_with_top_level(top_level, info_body, both_hashes));
				const std::vector<std::string> expected{"http://a.example/", "http://b.example/"};
				BOOST_CHECK(info.announce_urls == expected);
			}

			// Absent keys: empty vector (also covered by the Arch torrent test).
			{
				const TorrentInfo info = parse_torrent(make_torrent(info_body, both_hashes));
				BOOST_CHECK(info.announce_urls.empty());
			}
		}

		static void test_announce_malformed_inputs()
		{
			const std::string info_body = "6:lengthi1000e4:name4:test12:piece lengthi512e";
			const std::string both_hashes = std::string(kHash0) + kHash1;

			// "announce" present but not a byte string.
			expect_parse_error(make_torrent_with_top_level("8:announcei42e", info_body, both_hashes), "9c5e6f");

			// "announce-list" present but not a list.
			expect_parse_error(make_torrent_with_top_level("13:announce-list" + bencode_string("http://a.example/"),
			                   info_body, both_hashes), "ad6f7a");

			// Empty "announce-list".
			expect_parse_error(make_torrent_with_top_level("13:announce-listle", info_body, both_hashes), "be7a8b");

			// Tier that is a bare byte string, not a list.
			expect_parse_error(make_torrent_with_top_level("13:announce-listl" + bencode_string("http://a.example/") + "e",
			                   info_body, both_hashes), "cf8b9c");

			// Empty tier: outer list, one empty inner list, close outer list.
			expect_parse_error(make_torrent_with_top_level("13:announce-listlle" "e", info_body, both_hashes), "d09c0d");

			// URL present but not a byte string.
			expect_parse_error(make_torrent_with_top_level("13:announce-listlli42eee", info_body, both_hashes), "e1ad1e");

			// Empty URL.
			expect_parse_error(make_torrent_with_top_level("8:announce0:", info_body, both_hashes), "5e1a2b");

			// Control byte (0x01) in URL.
			expect_parse_error(make_torrent_with_top_level("8:announce" + bencode_string("http://a.example/\x01"),
			                   info_body, both_hashes), "6f2b3c");

			// Whitespace (space) in URL.
			expect_parse_error(make_torrent_with_top_level("8:announce" + bencode_string("http://a.example/ x"),
			                   info_body, both_hashes), "7a3c4d");

			// Non-http:// scheme: https:// and udp:// are both rejected.
			expect_parse_error(make_torrent_with_top_level("8:announce" + bencode_string("https://a.example/"),
			                   info_body, both_hashes), "8b4d5e");
			expect_parse_error(make_torrent_with_top_level("8:announce" + bencode_string("udp://a.example:6969/"),
			                   info_body, both_hashes), "8b4d5e");
		}

		static void test_malformed_inputs()
		{
			const std::string both_hashes = std::string(kHash0) + kHash1;

			// Missing "pieces" key entirely (valid piece length present, so this is the failure that fires).
			expect_parse_error(convert_string_to_bytes("d4:infod6:lengthi1000e4:name4:test12:piece lengthi512eee"), "f6a7b8");

			// Pieces payload not a multiple of 20 bytes (39 bytes).
			expect_parse_error(make_torrent("6:lengthi1000e12:piece lengthi512e", std::string(kHash0) + std::string(kHash1).substr(0, 19)), "b4d5e6");

			// Zero piece length.
			expect_parse_error(make_torrent("6:lengthi1000e12:piece lengthi0e", both_hashes), "e3a4b5");

			// Neither "length" nor "files".
			expect_parse_error(make_torrent("12:piece lengthi512e", both_hashes), "d2f3a4");

			// Piece count mismatch: total_size 1000 with piece_length 512 needs 2 hashes, only 1 provided.
			expect_parse_error(make_torrent("6:lengthi1000e4:name4:test12:piece lengthi512e", kHash0), "d1e2f5");

			// Both "length" and "files" present: ambiguous.
			expect_parse_error(make_torrent("5:filesld6:lengthi1000eee6:lengthi1000e12:piece lengthi512e", both_hashes), "6ed9b1");

			// "files" entry missing "path".
			expect_parse_error(make_torrent("5:filesld6:lengthi1000eee12:piece lengthi512e", both_hashes), "f774e5");

			// "path" is an empty list.
			expect_parse_error(make_torrent("5:filesld6:lengthi1000e4:pathleee12:piece lengthi512e", both_hashes), "596943");

			// "path" component "..".
			expect_parse_error(make_torrent("5:filesld6:lengthi1000e4:pathl2:..eee12:piece lengthi512e", both_hashes), "b9b5ad");

			// "path" component containing '/'.
			expect_parse_error(make_torrent("5:filesld6:lengthi1000e4:pathl7:a/b.txteee12:piece lengthi512e", both_hashes), "b9b5ad");

			// Single-file "name" equal to "..".
			expect_parse_error(make_torrent("6:lengthi1000e4:name2:..12:piece lengthi512e", both_hashes), "1ddf74");

			// Single-file torrent with "length" but no "name".
			expect_parse_error(make_torrent("6:lengthi1000e12:piece lengthi512e", both_hashes), "0c0041");

			// Multi-file torrent with an empty "files" list.
			expect_parse_error(make_torrent("5:filesle4:name4:root12:piece lengthi512e", both_hashes), "ad8a8a");
		}

		// "private" sorts after "pieces", so it cannot go in info_body
		// (the builders append "pieces" last); build the torrent by hand.
		static std::vector<std::byte> make_torrent_with_private(const std::string& private_value, const std::string& pieces_payload)
		{
			const std::string bencoded = "d4:infod6:lengthi1000e4:name4:test12:piece lengthi512e6:pieces" +
			                             std::to_string(pieces_payload.size()) + ":" + pieces_payload + "7:private" + private_value + "ee";
			return convert_string_to_bytes(bencoded);
		}

		static void test_private_and_nodes()
		{
			const std::string both_hashes = std::string(kHash0) + kHash1;
			const std::string trailing = "5:nodesll11:dht.examplei6881eel11:dht.examplei6882eee";
			const TorrentInfo info = parse_torrent(make_torrent_with_trailing_top_level(trailing,
			                                       "6:lengthi1000e4:name4:test12:piece lengthi512e",
			                                       both_hashes));
			BOOST_CHECK(!info.is_private);
			BOOST_REQUIRE_EQUAL(info.dht_nodes.size(), static_cast<size_t>(2));
			BOOST_CHECK_EQUAL(info.dht_nodes[0].first, "dht.example");
			BOOST_CHECK_EQUAL(info.dht_nodes[0].second, 6881);
			BOOST_CHECK_EQUAL(info.dht_nodes[1].first, "dht.example");
			BOOST_CHECK_EQUAL(info.dht_nodes[1].second, 6882);

			const TorrentInfo priv = parse_torrent(make_torrent_with_private("i1e", both_hashes));
			BOOST_CHECK(priv.is_private);
			BOOST_CHECK(priv.dht_nodes.empty());

			// Absent keys leave the defaults.
			const TorrentInfo plain = parse_torrent(make_torrent("6:lengthi1000e4:name4:test12:piece lengthi512e", both_hashes));
			BOOST_CHECK(!plain.is_private);
			BOOST_CHECK(plain.dht_nodes.empty());

			// A top-level "private" key is ignored.
			const TorrentInfo top_private = parse_torrent(make_torrent_with_trailing_top_level("7:privatei1e",
			                                "6:lengthi1000e4:name4:test12:piece lengthi512e",
			                                both_hashes));
			BOOST_CHECK(!top_private.is_private);
		}

		static void test_private_and_nodes_malformed()
		{
			const std::string both_hashes = std::string(kHash0) + kHash1;
			const std::string base_info = "6:lengthi1000e4:name4:test12:piece lengthi512e";

			// info.private = 2 is rejected.
			expect_parse_error(make_torrent_with_private("i2e", both_hashes), "6b6a09");

			// info.private as a byte string is rejected.
			expect_parse_error(make_torrent_with_private("1:1", both_hashes), "6b6a08");

			// "nodes" entry with one element is rejected.
			expect_parse_error(make_torrent_with_trailing_top_level("5:nodesll11:dht.exampleee", base_info, both_hashes), "6b6a02");

			// Integer port 0 and 99999 are rejected.
			expect_parse_error(make_torrent_with_trailing_top_level("5:nodesll11:dht.examplei0eee", base_info, both_hashes), "6b6a07");
			expect_parse_error(make_torrent_with_trailing_top_level("5:nodesll11:dht.examplei99999eee", base_info, both_hashes), "6b6a07");

			// Byte-string port is rejected.
			expect_parse_error(make_torrent_with_trailing_top_level("5:nodesll11:dht.example4:6881ee", base_info, both_hashes), "6b6a06");

			// "nodes" that is not a list is rejected.
			expect_parse_error(make_torrent_with_trailing_top_level("5:nodesi1e", base_info, both_hashes), "6b6a01");
		}
};

BOOST_AUTO_TEST_CASE(test_arch_torrent)
{
	test_TorrentInfo::test_arch_torrent();
}

BOOST_AUTO_TEST_CASE(test_compute_info_hash_known_vector)
{
	test_TorrentInfo::test_compute_info_hash_known_vector();
}

BOOST_AUTO_TEST_CASE(test_synthetic_single_file)
{
	test_TorrentInfo::test_synthetic_single_file();
}

BOOST_AUTO_TEST_CASE(test_synthetic_multi_file)
{
	test_TorrentInfo::test_synthetic_multi_file();
}

BOOST_AUTO_TEST_CASE(test_announce_urls)
{
	test_TorrentInfo::test_announce_urls();
}

BOOST_AUTO_TEST_CASE(test_announce_malformed_inputs)
{
	test_TorrentInfo::test_announce_malformed_inputs();
}

BOOST_AUTO_TEST_CASE(test_malformed_inputs)
{
	test_TorrentInfo::test_malformed_inputs();
}

BOOST_AUTO_TEST_CASE(test_private_and_nodes)
{
	test_TorrentInfo::test_private_and_nodes();
}

BOOST_AUTO_TEST_CASE(test_private_and_nodes_malformed)
{
	test_TorrentInfo::test_private_and_nodes_malformed();
}
