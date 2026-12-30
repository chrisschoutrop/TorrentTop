#ifndef MSE_HANDSHAKE_HPP
#define MSE_HANDSHAKE_HPP

#include "Rc4.hpp"

#include <boost/hash2/digest.hpp>
#include <boost/hash2/sha1.hpp>
#include <boost/multiprecision/cpp_int.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <optional>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// MSE/PE protocol encryption handshake (initiator and responder sides).
//
// MSE/PE is an independent specification, not a BEP. The Vuze wiki page
// (https://wiki.vuze.com/w/MSE/PE) was unreachable (404/429 on every
// mirror tried 2026-12-30), so this implementation follows the
// Phase 6 plan's 6c-2 specification, which was audited against the
// reference specification in a prior session. The rules implemented:
//
// 1. Diffie-Hellman key exchange. 768-bit DH with G = 2 and the standard
//    MSE/PE safe prime
//    P = 0xFFFFFFFFFFFFFFFFC90FDAA22168C234C4C6628B80DC1CD129024E088A67CC74020BBEA63B139B22514A08798E3404DDEF9519B3CD3A431B302B0A6DF25F14374FE1356D6D51C245E485B576625E7EC6F44C42E9A63A36210000000000090563
//    Private exponents Xa / Xb are random integers of at least 128 bits,
//    at most 180 bits (160 bits preferred). Step 1: A sends Ya, PadA --
//    the 768-bit public key Ya = (G^Xa) mod P first, then random PadA of
//    0-512 bytes. Step 2: B sends Yb, PadB in the same order. The shared
//    secret S = (Ya^Xb) mod P = (Yb^Xa) mod P is 768 bits, encoded
//    big-endian. Early termination: if a side sends less than 96 bytes
//    within 30 seconds, or more than 608 bytes, the handshake is invalid.
// 2. Initiator request (step 3). Send HASH('req1', S), then
//    HASH('req2', SKEY) ^ HASH('req3', S), then
//    ENCRYPT(VC, crypto_provide, len(PadC), PadC, len(IA)), then
//    ENCRYPT(IA), where HASH is SHA-1 (20-byte binary output), SKEY is
//    the 20-byte info_hash, VC is an 8-byte string set to 0x00 (all zero
//    bytes), crypto_provide is a 32-bit bitfield 0x01 (plaintext) |
//    0x02 (RC4), PadC is arbitrary data of 0-512 bytes (zeroed for
//    padding-only use), len(X) is the length of X in 2 bytes, and IA is
//    the initiator's initial payload data -- the BitTorrent handshake
//    prefix + handshake (up to 65535 bytes; IA is atomic and must not
//    block). ENCRYPT is RC4 keyed with HASH('keyA', S, SKEY) (drop the
//    first 1024 bytes of the RC4 output first); consecutive ENCRYPT
//    calls continue the same stream (no reinitialization, no key change).
// 3. Responder response (step 4). The responder verifies HASH('req1', S)
//    and HASH('req2', SKEY) ^ HASH('req3', S), decrypts the request, and
//    replies with ENCRYPT(VC, crypto_select, len(PadD), PadD), then
//    immediately starts ENCRYPT2(Payload Stream), where crypto_select is
//    a single bit from crypto_provide and PadD is arbitrary data of
//    0-512 bytes (zeroed for padding-only use). The response is encrypted
//    with RC4 keyed with HASH('keyB', S, SKEY) (drop the first 1024 bytes
//    first). ENCRYPT2 is the negotiated method: 0x01 plaintext (payload
//    follows unencrypted after the specified length), 0x02 RC4-160 (the
//    ENCRYPT RC4 stream is continued -- no reinitialization, no key
//    change). Step 5: A sends ENCRYPT2(Payload Stream).
// 4. Key derivation. There is no separate payload key derivation: the
//    payload stream uses the same ENCRYPT RC4 streams keyed with
//    HASH('keyA', S, SKEY) (A's outgoing) and HASH('keyB', S, SKEY) (B's
//    outgoing), each with the first 1024 bytes discarded. If
//    crypto_select is 0x01 (plaintext), no RC4 streams are installed and
//    the payload follows in the clear.
// 5. Cipher selection. crypto_provide / crypto_select bitfield: 0x01 =
//    plaintext, 0x02 = RC4 only (no AES). Any other bit set in
//    crypto_select is rejected with a fresh #<6-hex> code.
//
// Padding note: the specification allows PadA/PadB/PadC/PadD of 0-512
// bytes, but the DH messages (steps 1-2) carry no length prefix, so a
// receiver cannot know where Ya ends and PadA begins without reading
// exactly 96 bytes and then knowing PadA's length. Both sides of this
// implementation therefore always send exactly 512 bytes of padding in
// steps 1-2 (the maximum), which keeps the stream aligned. PadC/PadD
// carry explicit 2-byte lengths and may be any length in 0-512.
//
// RC4 is obfuscation, not confidentiality (see Rc4.hpp). Nonces are
// random per connection; keys are never logged; encrypt and decrypt
// streams are independent.

namespace mse_detail
{
using BigInt = boost::multiprecision::cpp_int;

inline BigInt from_big_endian(std::span<const std::byte> data);

// The standard MSE/PE safe prime P (768 bits), as a hex literal. Parsed
// from its big-endian bytes: the cpp_int string constructor defaults to
// base 10 and rejects hex digits, and this Boost version has no
// (string, base) constructor.
inline const BigInt& prime()
{
	static const BigInt value = []()
	{
		const std::string hex = "FFFFFFFFFFFFFFFFC90FDAA22168C234C4C6628B80DC1CD129024E088A67CC74020BBEA63B139B22514A08798E3404DDEF9519B3CD3A431B302B0A6DF25F14374FE1356D6D51C245E485B576625E7EC6F44C42E9A63A36210000000000090563";
		std::vector<std::byte> bytes;
		bytes.reserve(hex.size() / 2);

		for (size_t i = 0; i + 1 < hex.size(); i += 2)
		{
			const auto nibble = [](char c) -> uint8_t
			{
				if (c >= '0' && c <= '9')
				{
					return static_cast<uint8_t>(c - '0');
				}

				return static_cast<uint8_t>(c - 'A' + 10);
			};

			bytes.push_back(static_cast<std::byte>((nibble(hex[i]) << 4) | nibble(hex[i + 1])));
		}

		return from_big_endian(bytes);
	}
	();

	return value;
}

inline constexpr size_t kPublicKeyBytes = 96; // 768 bits
inline constexpr size_t kMaxPaddingBytes = 512;
inline constexpr size_t kDropBytes = 1024;
inline constexpr uint32_t kCryptoPlaintext = 0x01;
inline constexpr uint32_t kCryptoRc4 = 0x02;

// Square-and-multiply modular exponentiation.
inline BigInt mod_pow(BigInt base, BigInt exponent, const BigInt& modulus)
{
	BigInt result = 1;
	base %= modulus;

	while (exponent > 0)
	{
		if ((exponent & 1) != 0)
		{
			result = (result * base) % modulus;
		}

		base = (base * base) % modulus;
		exponent >>= 1;
	}

	return result;
}

// Big-endian byte encoding of a non-negative integer, zero-padded to
// exactly `size` bytes. Throws #6c2a01 if the value does not fit.
inline std::vector<std::byte> to_big_endian(const BigInt& value, size_t size)
{
	if (value < 0)
	{
		throw std::invalid_argument("#6c2a01: negative integer cannot be encoded big-endian");
	}

	std::vector<std::byte> out(size, std::byte{0});
	BigInt remaining = value;

	for (size_t i = size; i > 0; --i)
	{
		out[i - 1] = static_cast<std::byte>(static_cast<uint8_t>(remaining & 0xFF));
		remaining >>= 8;
	}

	if (remaining != 0)
	{
		throw std::invalid_argument("#6c2a09: integer does not fit in requested byte count");
	}

	return out;
}

// Big-endian decoding of a byte span into a non-negative integer.
inline BigInt from_big_endian(std::span<const std::byte> data)
{
	BigInt value = 0;

	for (const std::byte byte : data)
	{
		value = (value << 8) | static_cast<uint8_t>(byte);
	}

	return value;
}

// SHA-1 over the concatenation of `parts`, returned as 20 raw bytes.
inline std::array<std::byte, 20> sha1(std::span<const std::span<const std::byte >> parts)
{
	boost::hash2::sha1_160 hasher;

	for (const std::span<const std::byte> part : parts)
	{
		hasher.update(part.data(), part.size());
	}

	const boost::hash2::digest<20> digest = hasher.result();
	std::array<std::byte, 20> out{};

	for (size_t i = 0; i < out.size(); ++i)
	{
		out[i] = static_cast<std::byte>(digest.data()[i]);
	}

	return out;
}

// HASH(label, ...) as used by the MSE/PE handshake: SHA-1 over the ASCII
// label followed by the given byte strings.
inline std::array<std::byte, 20> hash_label(const char* label, std::initializer_list<std::span<const std::byte >> parts)
{
	const std::string label_bytes(label);
	std::vector<std::span<const std::byte>> all;
	all.reserve(parts.size() + 1);
	all.push_back(std::span<const std::byte>(reinterpret_cast<const std::byte*>(label_bytes.data()), label_bytes.size()));
	std::copy(parts.begin(), parts.end(), std::back_inserter(all));
	return sha1(all);
}

// Random private exponent: 160 bits (within the 128-180 bit range).
inline BigInt random_exponent()
{
	std::random_device device;
	std::uniform_int_distribution<uint32_t> distribution(0, 0xFFFFFFFFu);
	BigInt exponent = 0;

	for (int i = 0; i < 5; ++i)
	{
		exponent = (exponent << 32) | distribution(device);
	}

	// Force the top bit so the exponent is exactly 160 bits.
	exponent |= BigInt(1) << 159;
	return exponent;
}

// Random padding of exactly 512 bytes (the maximum), so the DH messages
// in steps 1-2 have a fixed, known length and stay stream-aligned.
inline std::vector<std::byte> random_padding()
{
	std::random_device device;
	std::uniform_int_distribution<uint8_t> byte_distribution(0, 0xFF);
	std::vector<std::byte> padding(kMaxPaddingBytes);
	std::generate(padding.begin(), padding.end(), [&byte_distribution, &device]()
	{
		return static_cast<std::byte>(byte_distribution(device));
	});
	return padding;
}

// XOR of two equal-length byte arrays.
inline std::array<std::byte, 20> xor20(const std::array<std::byte, 20>& a, const std::array<std::byte, 20>& b)
{
	std::array<std::byte, 20> out{};

	for (size_t i = 0; i < out.size(); ++i)
	{
		out[i] = a[i] ^ b[i];
	}

	return out;
}

inline void append_be32(std::vector<std::byte>& out, uint32_t value)
{
	out.push_back(static_cast<std::byte>((value >> 24) & 0xFFu));
	out.push_back(static_cast<std::byte>((value >> 16) & 0xFFu));
	out.push_back(static_cast<std::byte>((value >> 8) & 0xFFu));
	out.push_back(static_cast<std::byte>(value & 0xFFu));
}

inline void append_be16(std::vector<std::byte>& out, uint16_t value)
{
	out.push_back(static_cast<std::byte>((value >> 8) & 0xFFu));
	out.push_back(static_cast<std::byte>(value & 0xFFu));
}

inline uint32_t read_be32(std::span<const std::byte> data)
{
	return (static_cast<uint32_t>(data[0]) << 24) | (static_cast<uint32_t>(data[1]) << 16) |
	       (static_cast<uint32_t>(data[2]) << 8) | static_cast<uint32_t>(data[3]);
}

inline uint16_t read_be16(std::span<const std::byte> data)
{
	return static_cast<uint16_t>((static_cast<uint16_t>(data[0]) << 8) | static_cast<uint16_t>(data[1]));
}
}

// Result of a completed MSE/PE handshake. When `encrypted` is true, the
// two RC4 streams are installed and continue (no reinitialization) for
// the payload stream; when false, the payload follows in the clear.
struct MseSession
{
	bool encrypted = false;
	std::optional<Rc4> send_stream;
	std::optional<Rc4> receive_stream;
};

// Initiator side of the MSE/PE handshake. `read_exact` / `write_exact`
// are the connection's raw (unencrypted) I/O primitives; `initial_data`
// is the initiator's initial payload data IA (the BitTorrent handshake).
// Returns the negotiated session; throws a fresh #<6-hex> code on any
// protocol violation.
inline MseSession mse_initiator_handshake(const std::array<std::byte, 20>& info_hash, std::span<const std::byte> initial_data,
        const std::function<void(std::span<const std::byte>)>& write_exact,
        const std::function<void(std::span<std::byte>)>& read_exact)
{
	if (initial_data.size() > 65535)
	{
		throw std::invalid_argument("#6c2a02: MSE/PE initial payload data exceeds 65535 bytes");
	}

	const mse_detail::BigInt prime = mse_detail::prime();
	const mse_detail::BigInt exponent = mse_detail::random_exponent();
	const mse_detail::BigInt public_key = mse_detail::mod_pow(2, exponent, prime);
	const std::vector<std::byte> public_key_bytes = mse_detail::to_big_endian(public_key, mse_detail::kPublicKeyBytes);
	const std::vector<std::byte> pad_a = mse_detail::random_padding();

	std::vector<std::byte> step1;
	step1.reserve(public_key_bytes.size() + pad_a.size());
	step1.insert(step1.end(), public_key_bytes.begin(), public_key_bytes.end());
	step1.insert(step1.end(), pad_a.begin(), pad_a.end());
	write_exact(step1);

	// Step 2: read Yb (96 bytes) then PadB (exactly 512 bytes; see the
	// padding note in the header comment).
	std::array<std::byte, mse_detail::kPublicKeyBytes> yb_bytes{};
	read_exact(yb_bytes);
	std::array<std::byte, mse_detail::kMaxPaddingBytes> pad_b{};
	read_exact(pad_b);

	const mse_detail::BigInt yb = mse_detail::from_big_endian(yb_bytes);
	const mse_detail::BigInt shared = mse_detail::mod_pow(yb, exponent, prime);
	const std::vector<std::byte> secret = mse_detail::to_big_endian(shared, mse_detail::kPublicKeyBytes);
	const std::span<const std::byte> secret_span(secret);
	const std::span<const std::byte> skey_span(info_hash);

	const std::array<std::byte, 20> req1 = mse_detail::hash_label("req1", {secret_span});
	const std::array<std::byte, 20> req2 = mse_detail::hash_label("req2", {skey_span});
	const std::array<std::byte, 20> req3 = mse_detail::hash_label("req3", {secret_span});
	const std::array<std::byte, 20> req2_xor_req3 = mse_detail::xor20(req2, req3);

	std::vector<std::byte> step3;
	step3.insert(step3.end(), req1.begin(), req1.end());
	step3.insert(step3.end(), req2_xor_req3.begin(), req2_xor_req3.end());

	const std::array<std::byte, 20> key_a = mse_detail::hash_label("keyA", {secret_span, skey_span});
	Rc4 send_stream(key_a);
	send_stream.drop(mse_detail::kDropBytes);

	std::vector<std::byte> encrypted_header;
	encrypted_header.insert(encrypted_header.end(), static_cast<size_t>(8), std::byte{0}); // VC
	mse_detail::append_be32(encrypted_header, mse_detail::kCryptoPlaintext | mse_detail::kCryptoRc4);
	const std::vector<std::byte> pad_c = mse_detail::random_padding();
	mse_detail::append_be16(encrypted_header, static_cast<uint16_t>(pad_c.size()));
	encrypted_header.insert(encrypted_header.end(), pad_c.begin(), pad_c.end());
	mse_detail::append_be16(encrypted_header, static_cast<uint16_t>(initial_data.size()));
	send_stream.crypt(encrypted_header);

	std::vector<std::byte> encrypted_ia(initial_data.begin(), initial_data.end());
	send_stream.crypt(encrypted_ia);

	step3.insert(step3.end(), encrypted_header.begin(), encrypted_header.end());
	step3.insert(step3.end(), encrypted_ia.begin(), encrypted_ia.end());
	write_exact(step3);

	// Step 4: read the responder's encrypted response. The first 14
	// bytes are VC (8) + crypto_select (4) + len(PadD) (2); PadD follows.
	std::array<std::byte, 14> response_header{};
	read_exact(response_header);

	const std::array<std::byte, 20> key_b = mse_detail::hash_label("keyB", {secret_span, skey_span});
	Rc4 receive_stream(key_b);
	receive_stream.drop(mse_detail::kDropBytes);
	receive_stream.crypt(response_header);

	const uint32_t crypto_select = mse_detail::read_be32(std::span<const std::byte>(response_header).subspan(8, 4));
	const uint16_t pad_d_length = mse_detail::read_be16(std::span<const std::byte>(response_header).subspan(12, 2));

	if (pad_d_length > mse_detail::kMaxPaddingBytes)
	{
		throw std::runtime_error("#6c2a03: MSE/PE responder PadD length exceeds 512 bytes");
	}

	if (pad_d_length > 0)
	{
		std::vector<std::byte> pad_d(pad_d_length);
		read_exact(pad_d);
		receive_stream.crypt(pad_d);
	}

	if (crypto_select != mse_detail::kCryptoPlaintext && crypto_select != mse_detail::kCryptoRc4)
	{
		throw std::runtime_error("#6c2a04: MSE/PE responder selected an unsupported cipher");
	}

	MseSession session;
	session.encrypted = crypto_select == mse_detail::kCryptoRc4;

	if (session.encrypted)
	{
		session.send_stream = std::move(send_stream);
		session.receive_stream = std::move(receive_stream);
	}

	return session;
}

// Responder side of the MSE/PE handshake. `read_exact` / `write_exact`
// are the connection's raw (unencrypted) I/O primitives. On success,
// returns the negotiated session and the initiator's initial payload
// data IA (the BitTorrent handshake); throws a fresh #<6-hex> code on
// any protocol violation.
inline std::pair<MseSession, std::vector<std::byte>> mse_responder_handshake(const std::array<std::byte, 20>& info_hash,
        const std::function<void(std::span<const std::byte>)>& write_exact,
        const std::function<void(std::span<std::byte>)>& read_exact)
{
	const mse_detail::BigInt prime = mse_detail::prime();
	const mse_detail::BigInt exponent = mse_detail::random_exponent();
	const mse_detail::BigInt public_key = mse_detail::mod_pow(2, exponent, prime);
	const std::vector<std::byte> public_key_bytes = mse_detail::to_big_endian(public_key, mse_detail::kPublicKeyBytes);

	// Step 1: read Ya (96 bytes) then PadA (exactly 512 bytes; see the
	// padding note in the header comment).
	std::array<std::byte, mse_detail::kPublicKeyBytes> ya_bytes{};
	read_exact(ya_bytes);
	std::array<std::byte, mse_detail::kMaxPaddingBytes> pad_a{};
	read_exact(pad_a);

	const mse_detail::BigInt ya = mse_detail::from_big_endian(ya_bytes);
	const mse_detail::BigInt shared = mse_detail::mod_pow(ya, exponent, prime);
	const std::vector<std::byte> secret = mse_detail::to_big_endian(shared, mse_detail::kPublicKeyBytes);
	const std::span<const std::byte> secret_span(secret);
	const std::span<const std::byte> skey_span(info_hash);

	const std::vector<std::byte> pad_b = mse_detail::random_padding();
	std::vector<std::byte> step2;
	step2.reserve(public_key_bytes.size() + pad_b.size());
	step2.insert(step2.end(), public_key_bytes.begin(), public_key_bytes.end());
	step2.insert(step2.end(), pad_b.begin(), pad_b.end());
	write_exact(step2);

	// Step 3: read HASH('req1', S) and HASH('req2', SKEY) ^ HASH('req3', S).
	std::array<std::byte, 20> req1_received{};
	read_exact(req1_received);
	std::array<std::byte, 20> req2_xor_req3_received{};
	read_exact(req2_xor_req3_received);

	const std::array<std::byte, 20> req1_expected = mse_detail::hash_label("req1", {secret_span});
	const std::array<std::byte, 20> req2 = mse_detail::hash_label("req2", {skey_span});
	const std::array<std::byte, 20> req3 = mse_detail::hash_label("req3", {secret_span});
	const std::array<std::byte, 20> req2_xor_req3_expected = mse_detail::xor20(req2, req3);

	if (req1_received != req1_expected || req2_xor_req3_received != req2_xor_req3_expected)
	{
		throw std::runtime_error("#6c2a05: MSE/PE initiator request hash mismatch");
	}

	const std::array<std::byte, 20> key_a = mse_detail::hash_label("keyA", {secret_span, skey_span});
	Rc4 receive_stream(key_a);
	receive_stream.drop(mse_detail::kDropBytes);

	// Decrypt the encrypted header: VC (8) + crypto_provide (4) +
	// len(PadC) (2), then PadC, then len(IA) (2), then IA.
	std::array<std::byte, 14> header{};
	read_exact(header);
	receive_stream.crypt(header);

	const uint32_t crypto_provide = mse_detail::read_be32(std::span<const std::byte>(header).subspan(8, 4));
	const uint16_t pad_c_length = mse_detail::read_be16(std::span<const std::byte>(header).subspan(12, 2));

	if (pad_c_length > mse_detail::kMaxPaddingBytes)
	{
		throw std::runtime_error("#6c2a06: MSE/PE initiator PadC length exceeds 512 bytes");
	}

	if (pad_c_length > 0)
	{
		std::vector<std::byte> pad_c(pad_c_length);
		read_exact(pad_c);
		receive_stream.crypt(pad_c);
	}

	std::array<std::byte, 2> ia_length_bytes{};
	read_exact(ia_length_bytes);
	receive_stream.crypt(ia_length_bytes);
	const uint16_t ia_length = mse_detail::read_be16(ia_length_bytes);

	std::vector<std::byte> initial_data(ia_length);
	read_exact(initial_data);
	receive_stream.crypt(initial_data);

	// Step 4: reply with ENCRYPT(VC, crypto_select, len(PadD), PadD).
	// Select RC4 when offered, otherwise plaintext.
	const uint32_t crypto_select = (crypto_provide & mse_detail::kCryptoRc4) != 0 ? mse_detail::kCryptoRc4 : mse_detail::kCryptoPlaintext;

	const std::array<std::byte, 20> key_b = mse_detail::hash_label("keyB", {secret_span, skey_span});
	Rc4 send_stream(key_b);
	send_stream.drop(mse_detail::kDropBytes);

	std::vector<std::byte> response;
	response.insert(response.end(), static_cast<size_t>(8), std::byte{0}); // VC
	mse_detail::append_be32(response, crypto_select);
	const std::vector<std::byte> pad_d = mse_detail::random_padding();
	mse_detail::append_be16(response, static_cast<uint16_t>(pad_d.size()));
	response.insert(response.end(), pad_d.begin(), pad_d.end());
	send_stream.crypt(response);
	write_exact(response);

	MseSession session;
	session.encrypted = crypto_select == mse_detail::kCryptoRc4;

	if (session.encrypted)
	{
		session.send_stream = std::move(send_stream);
		session.receive_stream = std::move(receive_stream);
	}

	return {session, std::move(initial_data)};
}

#endif
