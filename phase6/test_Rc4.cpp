#include "Rc4.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <stdexcept>
#include <vector>

#define BOOST_TEST_MODULE test_Rc4
#include <boost/test/unit_test.hpp>

namespace
{
// Keystream vectors from RFC 6229, section 2. Encrypting zero bytes
// yields the raw keystream, so the expected values below are the
// published keystream bytes at the stated offsets.
std::vector<std::byte> make_bytes(std::initializer_list<uint8_t> values)
{
	std::vector<std::byte> out(values.size());
	std::transform(values.begin(), values.end(), out.begin(), [](uint8_t value)
	{
		return static_cast<std::byte>(value);
	});
	return out;
}

std::vector<uint8_t> as_uint8(std::span<const std::byte> data)
{
	std::vector<uint8_t> out(data.size());
	std::transform(data.begin(), data.end(), out.begin(), [](std::byte byte)
	{
		return static_cast<uint8_t>(byte);
	});
	return out;
}

void check_keystream(const std::vector<std::byte>& actual, std::initializer_list<uint8_t> expected)
{
	const std::vector<uint8_t> actual_values = as_uint8(actual);
	const std::vector<uint8_t> expected_values(expected);
	BOOST_CHECK_EQUAL_COLLECTIONS(actual_values.begin(), actual_values.end(), expected_values.begin(), expected_values.end());
}

std::vector<std::byte> encrypt_zeros(const std::vector<std::byte>& key, size_t count)
{
	Rc4 rc4(key);
	std::vector<std::byte> data(count, std::byte{0});
	rc4.crypt(data);
	return data;
}
}

BOOST_AUTO_TEST_CASE(test_keystream_vector_40bit)
{
	const std::vector<std::byte> key = make_bytes({0x01, 0x02, 0x03, 0x04, 0x05});
	check_keystream(encrypt_zeros(key, 16),
	{0xb2, 0x39, 0x63, 0x05, 0xf0, 0x3d, 0xc0, 0x27, 0xcc, 0xc3, 0x52, 0x4a, 0x0a, 0x11, 0x18, 0xa8});
}

BOOST_AUTO_TEST_CASE(test_keystream_vector_56bit)
{
	const std::vector<std::byte> key = make_bytes({0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07});
	check_keystream(encrypt_zeros(key, 16),
	{0x29, 0x3f, 0x02, 0xd4, 0x7f, 0x37, 0xc9, 0xb6, 0x33, 0xf2, 0xaf, 0x52, 0x85, 0xfe, 0xb4, 0x6b});
}

BOOST_AUTO_TEST_CASE(test_keystream_vector_64bit)
{
	const std::vector<std::byte> key = make_bytes({0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08});
	check_keystream(encrypt_zeros(key, 16),
	{0x97, 0xab, 0x8a, 0x1b, 0xf0, 0xaf, 0xb9, 0x61, 0x32, 0xf2, 0xf6, 0x72, 0x58, 0xda, 0x15, 0xa8});
}

BOOST_AUTO_TEST_CASE(test_drop_1024_matches_offset_vector)
{
	const std::vector<std::byte> key = make_bytes({0x01, 0x02, 0x03, 0x04, 0x05});

	Rc4 rc4(key);
	rc4.drop(1024);
	std::vector<std::byte> data(16, std::byte{0});
	rc4.crypt(data);
	check_keystream(data,
	{0x30, 0xab, 0xbc, 0xc7, 0xc2, 0x0b, 0x01, 0x60, 0x9f, 0x23, 0xee, 0x2d, 0x5f, 0x6b, 0xb7, 0xdf});

	// Dropping changes the keystream: the first byte after drop(1024)
	// differs from the first byte of the undropped stream (0xb2).
	BOOST_CHECK_NE(static_cast<uint8_t>(data.front()), static_cast<uint8_t>(0xb2));
}

BOOST_AUTO_TEST_CASE(test_drop_zero_is_noop)
{
	const std::vector<std::byte> key = make_bytes({0x01, 0x02, 0x03, 0x04, 0x05});
	Rc4 rc4(key);
	rc4.drop(0);
	std::vector<std::byte> data(16, std::byte{0});
	rc4.crypt(data);
	BOOST_CHECK_EQUAL(static_cast<uint8_t>(data.front()), static_cast<uint8_t>(0xb2));
}

BOOST_AUTO_TEST_CASE(test_round_trip)
{
	const std::vector<std::byte> key = make_bytes({0x53, 0x65, 0x63, 0x72, 0x65, 0x74}); // "Secret"
	std::vector<std::byte> plaintext = make_bytes({0x41, 0x74, 0x74, 0x61, 0x63, 0x6b, 0x20, 0x61, 0x74, 0x20, 0x64, 0x61, 0x77, 0x6e}); // "Attack at dawn"

	Rc4 encryptor(key);
	encryptor.crypt(plaintext);
	BOOST_CHECK_NE(static_cast<uint8_t>(plaintext.front()), static_cast<uint8_t>(0x41));

	Rc4 decryptor(key);
	decryptor.crypt(plaintext);
	check_keystream(plaintext,
	{0x41, 0x74, 0x74, 0x61, 0x63, 0x6b, 0x20, 0x61, 0x74, 0x20, 0x64, 0x61, 0x77, 0x6e});
}

BOOST_AUTO_TEST_CASE(test_crypt_is_its_own_inverse)
{
	const std::vector<std::byte> key = make_bytes({0x01, 0x02, 0x03, 0x04, 0x05});
	std::vector<std::byte> data = make_bytes({0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77});

	// crypt is its own inverse only when the same keystream is replayed:
	// a second instance with the same key restores the input. Reusing one
	// instance would XOR with the next keystream segment instead.
	Rc4 encryptor(key);
	encryptor.crypt(data);
	Rc4 decryptor(key);
	decryptor.crypt(data);
	check_keystream(data, {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77});
}

BOOST_AUTO_TEST_CASE(test_same_key_identical_streams)
{
	const std::vector<std::byte> key = make_bytes({0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08});
	std::vector<std::byte> first = make_bytes({0xde, 0xad, 0xbe, 0xef, 0x01, 0x02, 0x03, 0x04});
	std::vector<std::byte> second = first;

	Rc4 rc4_a(key);
	Rc4 rc4_b(key);
	rc4_a.crypt(first);
	rc4_b.crypt(second);
	BOOST_CHECK(as_uint8(first) == as_uint8(second));
}

BOOST_AUTO_TEST_CASE(test_empty_key_throws)
{
	const std::vector<std::byte> key;
	BOOST_CHECK_THROW((Rc4(key)), std::invalid_argument);
}

BOOST_AUTO_TEST_CASE(test_oversized_key_throws)
{
	const std::vector<std::byte> key(257, std::byte{0x01});
	BOOST_CHECK_THROW((Rc4(key)), std::invalid_argument);
}

BOOST_AUTO_TEST_CASE(test_maximum_key_accepted)
{
	const std::vector<std::byte> key(256, std::byte{0x01});
	Rc4 rc4(key);
	std::vector<std::byte> data(4, std::byte{0});
	rc4.crypt(data);
	BOOST_CHECK_NE(static_cast<uint8_t>(data.front()), static_cast<uint8_t>(0));
}
