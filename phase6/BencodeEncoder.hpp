#ifndef BENCODE_ENCODER_HPP
#define BENCODE_ENCODER_HPP

#include "../phase1/BencodeParser.hpp"

#include <algorithm>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

// Bencode encoder: the inverse of Parser in phase1/BencodeParser.hpp.
// Used by the BEP 5 DHT client (phase6/DhtWire.hpp) to build query
// messages. Dict is std::map<Bytes, BencodeValue>, so iteration order
// is sorted by key bytes, as BEP 5 requires for dict keys.

inline std::vector<std::byte> encode_int(int64_t value)
{
	std::vector<std::byte> out;
	out.push_back(static_cast<std::byte>('i'));
	const std::string digits = std::to_string(value);
	out.resize(out.size() + digits.size());
	std::transform(digits.begin(), digits.end(), out.begin() + 1, [](char c)
	{
		return static_cast<std::byte>(c);
	});
	out.push_back(static_cast<std::byte>('e'));
	return out;
}

inline std::vector<std::byte> encode_bytes(std::span<const std::byte> value)
{
	std::vector<std::byte> out;
	const std::string length = std::to_string(value.size());
	out.resize(length.size());
	std::transform(length.begin(), length.end(), out.begin(), [](char c)
	{
		return static_cast<std::byte>(c);
	});
	out.push_back(static_cast<std::byte>(':' ));
	out.insert(out.end(), value.begin(), value.end());
	return out;
}

inline std::vector<std::byte> encode_value(const BencodeValue& value);

inline std::vector<std::byte> encode_list(const std::vector<BencodeValue>& list)
{
	std::vector<std::byte> out;
	out.push_back(static_cast<std::byte>('l'));

	for (const BencodeValue& element : list)
	{
		const std::vector<std::byte> encoded = encode_value(element);
		out.insert(out.end(), encoded.begin(), encoded.end());
	}

	out.push_back(static_cast<std::byte>('e'));
	return out;
}

inline std::vector<std::byte> encode_dict(const Dict& dict)
{
	std::vector<std::byte> out;
	out.push_back(static_cast<std::byte>('d'));

	for (const auto& [key, value] : dict)
	{
		const std::vector<std::byte> encoded_key = encode_bytes(key);
		out.insert(out.end(), encoded_key.begin(), encoded_key.end());
		const std::vector<std::byte> encoded_value = encode_value(value);
		out.insert(out.end(), encoded_value.begin(), encoded_value.end());
	}

	out.push_back(static_cast<std::byte>('e'));
	return out;
}

inline std::vector<std::byte> encode_value(const BencodeValue& value)
{
	if (value.is_int())
	{
		return encode_int(value.get_int());
	}

	if (value.is_bytes())
	{
		return encode_bytes(value.get_bytes());
	}

	if (value.is_list())
	{
		return encode_list(value.get_list());
	}

	if (value.is_dict())
	{
		return encode_dict(value.get_dict());
	}

	throw std::invalid_argument("#6b1a01: cannot encode empty BencodeValue");
}

#endif
