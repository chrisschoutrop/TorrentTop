#include "BencodeEncoder.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#define BOOST_TEST_MODULE test_BencodeEncoder
#include <boost/test/unit_test.hpp>

namespace
{
std::string to_string(std::span<const std::byte> bytes)
{
	std::string text;
	text.resize(bytes.size());

	for (size_t i = 0; i < bytes.size(); ++i)
	{
		text[i] = static_cast<char>(bytes[i]);
	}

	return text;
}

BencodeValue parse_encoded(const std::vector<std::byte>& encoded)
{
	Parser parser(encoded);
	return parser.parse();
}

void check_round_trip(const BencodeValue& value)
{
	const std::vector<std::byte> encoded = encode_value(value);
	const BencodeValue parsed = parse_encoded(encoded);
	BOOST_CHECK(parsed.is_int() == value.is_int());
	BOOST_CHECK(parsed.is_bytes() == value.is_bytes());
	BOOST_CHECK(parsed.is_list() == value.is_list());
	BOOST_CHECK(parsed.is_dict() == value.is_dict());

	if (value.is_int())
	{
		BOOST_CHECK_EQUAL(parsed.get_int(), value.get_int());
	}
	else if (value.is_bytes())
	{
		BOOST_CHECK(parsed.get_bytes() == value.get_bytes());
	}
	else if (value.is_list())
	{
		BOOST_CHECK_EQUAL(parsed.get_list().size(), value.get_list().size());
	}
	else if (value.is_dict())
	{
		BOOST_CHECK_EQUAL(parsed.get_dict().size(), value.get_dict().size());
	}
}
}

BOOST_AUTO_TEST_CASE(test_encode_int)
{
	BOOST_CHECK_EQUAL(to_string(encode_int(0)), "i0e");
	BOOST_CHECK_EQUAL(to_string(encode_int(42)), "i42e");
	BOOST_CHECK_EQUAL(to_string(encode_int(-1)), "i-1e");
	BOOST_CHECK_EQUAL(to_string(encode_int(-123456789)), "i-123456789e");
	BOOST_CHECK_EQUAL(to_string(encode_int(INT64_MAX)), "i9223372036854775807e");
	BOOST_CHECK_EQUAL(to_string(encode_int(INT64_MIN)), "i-9223372036854775808e");
}

BOOST_AUTO_TEST_CASE(test_encode_int_round_trip)
{
	check_round_trip(BencodeValue(Integer(0)));
	check_round_trip(BencodeValue(Integer(-42)));
	check_round_trip(BencodeValue(Integer(INT64_MAX)));
	check_round_trip(BencodeValue(Integer(INT64_MIN)));
}

BOOST_AUTO_TEST_CASE(test_encode_bytes)
{
	BOOST_CHECK_EQUAL(to_string(encode_bytes(bencode_detail::string_to_bytes(""))), "0:");
	BOOST_CHECK_EQUAL(to_string(encode_bytes(bencode_detail::string_to_bytes("hello"))), "5:hello");
}

BOOST_AUTO_TEST_CASE(test_encode_bytes_with_embedded_nul_round_trip)
{
	Bytes payload = {std::byte('a'), std::byte(0), std::byte('b'), std::byte(0), std::byte(0), std::byte('z')};
	const std::vector<std::byte> encoded = encode_bytes(payload);
	BOOST_CHECK_EQUAL(to_string(std::span<const std::byte>(encoded).first(2)), "6:");
	const BencodeValue parsed = parse_encoded(encoded);
	BOOST_REQUIRE(parsed.is_bytes());
	BOOST_CHECK(parsed.get_bytes() == payload);
}

BOOST_AUTO_TEST_CASE(test_encode_list_round_trip)
{
	List list;
	list.emplace_back(Integer(1));
	list.emplace_back(bencode_detail::string_to_bytes("two"));
	list.emplace_back(Integer(-3));
	const std::vector<std::byte> encoded = encode_list(list);
	BOOST_CHECK_EQUAL(to_string(encoded), "li1e3:twoi-3ee");
	const BencodeValue parsed = parse_encoded(encoded);
	BOOST_REQUIRE(parsed.is_list());
	BOOST_CHECK_EQUAL(parsed.get_list().size(), static_cast<size_t>(3));
	BOOST_CHECK_EQUAL(parsed.get_list()[0].get_int(), 1);
	BOOST_CHECK(parsed.get_list()[1].get_bytes() == bencode_detail::string_to_bytes("two"));
	BOOST_CHECK_EQUAL(parsed.get_list()[2].get_int(), -3);
}

BOOST_AUTO_TEST_CASE(test_encode_dict_sorted_keys)
{
	Dict dict;
	dict[bencode_detail::string_to_bytes("z")] = BencodeValue(Integer(26));
	dict[bencode_detail::string_to_bytes("a")] = BencodeValue(Integer(1));
	dict[bencode_detail::string_to_bytes("m")] = BencodeValue(Integer(13));
	const std::vector<std::byte> encoded = encode_dict(dict);
	BOOST_CHECK_EQUAL(to_string(encoded), "d1:ai1e1:mi13e1:zi26ee");
	const BencodeValue parsed = parse_encoded(encoded);
	BOOST_REQUIRE(parsed.is_dict());
	BOOST_CHECK_EQUAL(parsed.get_dict().size(), static_cast<size_t>(3));
}

BOOST_AUTO_TEST_CASE(test_encode_nested_dict_round_trip)
{
	Dict inner;
	inner[bencode_detail::string_to_bytes("token")] = BencodeValue(bencode_detail::string_to_bytes("abc"));
	inner[bencode_detail::string_to_bytes("count")] = BencodeValue(Integer(7));

	Dict outer;
	outer[bencode_detail::string_to_bytes("r")] = BencodeValue(inner);
	outer[bencode_detail::string_to_bytes("t")] = BencodeValue(bencode_detail::string_to_bytes("xy"));

	const std::vector<std::byte> encoded = encode_dict(outer);
	const BencodeValue parsed = parse_encoded(encoded);
	BOOST_REQUIRE(parsed.is_dict());
	const Dict& parsed_outer = parsed.get_dict();
	BOOST_REQUIRE(parsed_outer.contains(bencode_detail::string_to_bytes("r")));
	const Dict& parsed_inner = parsed_outer.at(bencode_detail::string_to_bytes("r")).get_dict();
	BOOST_CHECK(parsed_inner.at(bencode_detail::string_to_bytes("token")).get_bytes() == bencode_detail::string_to_bytes("abc"));
	BOOST_CHECK_EQUAL(parsed_inner.at(bencode_detail::string_to_bytes("count")).get_int(), 7);
}

BOOST_AUTO_TEST_CASE(test_encode_empty_containers)
{
	BOOST_CHECK_EQUAL(to_string(encode_list(List{})), "le");
	BOOST_CHECK_EQUAL(to_string(encode_dict(Dict{})), "de");
	check_round_trip(BencodeValue(List{}));
	check_round_trip(BencodeValue(Dict{}));
}

BOOST_AUTO_TEST_CASE(test_encode_empty_value_throws)
{
	BOOST_CHECK_THROW(encode_value(BencodeValue()), std::invalid_argument);
}
