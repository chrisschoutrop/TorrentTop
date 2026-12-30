#ifndef RC4_HPP
#define RC4_HPP

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <utility>

// RC4 stream cipher (KSA + PRGA), used by the MSE/PE protocol encryption
// handshake in phase6/MseHandshake.hpp.
//
// RC4 is obfuscation, not confidentiality: it is a broken stream cipher
// with known biases and no authentication. MSE/PE uses it only to make
// traffic harder to fingerprint, not to protect data. Nonces are random
// per connection, keys are never logged, and the encrypt and decrypt
// streams are independent (separate Rc4 instances, one per direction).

class Rc4
{
	public:
		explicit Rc4(std::span<const std::byte> key)
		{
			if (key.empty())
			{
				throw std::invalid_argument("#6c1a01: RC4 key must not be empty");
			}

			if (key.size() > 256)
			{
				throw std::invalid_argument("#6c1a02: RC4 key must not exceed 256 bytes");
			}

			for (size_t i = 0; i < m_state.size(); ++i)
			{
				m_state[i] = static_cast<uint8_t>(i);
			}

			size_t j = 0;

			for (size_t i = 0; i < m_state.size(); ++i)
			{
				j = (j + m_state[i] + static_cast<uint8_t>(key[i % key.size()])) & 0xFF;
				std::swap(m_state[i], m_state[j]);
			}
		}

		// Discard the next `count` keystream bytes. MSE/PE drops the first
		// 1024 bytes of each stream before use.
		void drop(size_t count)
		{
			for (size_t i = 0; i < count; ++i)
			{
				(void)next_byte();
			}
		}

		// XOR `data` with the keystream in place. crypt is its own inverse:
		// applying it twice with the same stream state restores the input.
		void crypt(std::span<std::byte> data)
		{
			std::transform(data.begin(), data.end(), data.begin(), [this](std::byte byte)
			{
				return byte ^ static_cast<std::byte>(next_byte());
			});
		}

	private:
		uint8_t next_byte()
		{
			m_i = (m_i + 1) & 0xFF;
			m_j = (m_j + m_state[m_i]) & 0xFF;
			std::swap(m_state[m_i], m_state[m_j]);
			return m_state[(m_state[m_i] + m_state[m_j]) & 0xFF];
		}

		std::array<uint8_t, 256> m_state{};
		size_t m_i = 0;
		size_t m_j = 0;
};

#endif
