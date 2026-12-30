#ifndef DHT_WIRE_HPP
#define DHT_WIRE_HPP

#include "../phase1/BencodeParser.hpp"
#include "../phase2/Logging.hpp"
#include "../phase2/TrackerClient.hpp"
#include "BencodeEncoder.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include <boost/asio.hpp>
#include <boost/asio/ip/address_v4.hpp>
#include <boost/asio/ip/udp.hpp>
#include <boost/asio/steady_timer.hpp>

// BEP 5 DHT wire types, compact encoding, and UDP transport.
// IPv4 compact forms only (BEP 32 IPv6 forms are out of scope for v1).

using NodeId = std::array<std::byte, 20>;

struct DhtNode
{
	NodeId id{};
	std::string ip;
	uint16_t port = 0;
};

struct DhtRequest
{
	std::string transaction_id;
	std::string query;
	Dict arguments;
};

struct DhtResponse
{
	std::string transaction_id;
	std::optional<std::string> error_message;
	Dict values;
};

inline constexpr size_t kMaxCompactPeers = 100;
inline constexpr size_t kMaxCompactNodes = 100;
inline const std::string kDhtClientVersion = "TT01";

namespace dht_wire_detail
{
inline void append_be16(std::vector<std::byte>& out, uint16_t value)
{
	out.push_back(static_cast<std::byte>((value >> 8) & 0xFF));
	out.push_back(static_cast<std::byte>(value & 0xFF));
}

inline uint16_t read_be16(std::span<const std::byte> data, size_t offset)
{
	return static_cast<uint16_t>((static_cast<uint16_t>(std::to_integer<uint8_t>(data[offset])) << 8) |
	                             static_cast<uint16_t>(std::to_integer<uint8_t>(data[offset + 1])));
}

inline boost::asio::ip::address_v4 parse_ipv4(const std::string& ip, const char* error_code)
{
	try
	{
		return boost::asio::ip::make_address_v4(ip);
	}
	catch (const std::exception&)
	{
		throw std::invalid_argument(std::string(error_code) + ": not an IPv4 address: " + ip);
	}
}

inline void append_ipv4(std::vector<std::byte>& out, const boost::asio::ip::address_v4& address)
{
	const std::array<unsigned char, 4> bytes = address.to_bytes();
	const size_t start = out.size();
	out.resize(start + bytes.size());
	std::transform(bytes.begin(), bytes.end(), out.begin() + static_cast<std::ptrdiff_t>(start), [](unsigned char b)
	{
		return static_cast<std::byte>(b);
	});
}

inline boost::asio::ip::address_v4 ipv4_from_bytes(std::span<const std::byte> data, size_t offset)
{
	std::array<unsigned char, 4> bytes{};

	for (size_t i = 0; i < 4; ++i)
	{
		bytes[i] = std::to_integer<unsigned char>(data[offset + i]);
	}

	return boost::asio::ip::address_v4(bytes);
}
}

inline std::vector<std::byte> encode_compact_peers(const std::vector<Peer>& peers)
{
	if (peers.size() > kMaxCompactPeers)
	{
		throw std::invalid_argument("#6b2a02: too many peers for compact encoding");
	}

	std::vector<std::byte> out;
	out.reserve(peers.size() * 6);

	for (const Peer& peer : peers)
	{
		dht_wire_detail::append_ipv4(out, dht_wire_detail::parse_ipv4(peer.ip, "#6b2a01"));
		dht_wire_detail::append_be16(out, peer.port);
	}

	return out;
}

inline std::vector<Peer> decode_compact_peers(std::span<const std::byte> data)
{
	if (data.size() % 6 != 0)
	{
		throw std::invalid_argument("#6b2a03: compact peer blob length is not a multiple of 6");
	}

	if (data.size() / 6 > kMaxCompactPeers)
	{
		throw std::invalid_argument("#6b2a04: too many peers in compact blob");
	}

	std::vector<Peer> peers;

	for (size_t offset = 0; offset < data.size(); offset += 6)
	{
		Peer peer;
		peer.ip = dht_wire_detail::ipv4_from_bytes(data, offset).to_string();
		peer.port = dht_wire_detail::read_be16(data, offset + 4);
		peers.push_back(std::move(peer));
	}

	return peers;
}

inline std::vector<std::byte> encode_compact_nodes(const std::vector<DhtNode>& nodes)
{
	if (nodes.size() > kMaxCompactNodes)
	{
		throw std::invalid_argument("#6b2a06: too many nodes for compact encoding");
	}

	std::vector<std::byte> out;
	out.reserve(nodes.size() * 26);

	for (const DhtNode& node : nodes)
	{
		out.insert(out.end(), node.id.begin(), node.id.end());
		dht_wire_detail::append_ipv4(out, dht_wire_detail::parse_ipv4(node.ip, "#6b2a05"));
		dht_wire_detail::append_be16(out, node.port);
	}

	return out;
}

inline std::vector<DhtNode> decode_compact_nodes(std::span<const std::byte> data)
{
	if (data.size() % 26 != 0)
	{
		throw std::invalid_argument("#6b2a07: compact node blob length is not a multiple of 26");
	}

	if (data.size() / 26 > kMaxCompactNodes)
	{
		throw std::invalid_argument("#6b2a08: too many nodes in compact blob");
	}

	std::vector<DhtNode> nodes;

	for (size_t offset = 0; offset < data.size(); offset += 26)
	{
		DhtNode node;
		std::copy_n(data.begin() + static_cast<std::ptrdiff_t>(offset), 20, node.id.begin());
		node.ip = dht_wire_detail::ipv4_from_bytes(data, offset + 20).to_string();
		node.port = dht_wire_detail::read_be16(data, offset + 24);
		nodes.push_back(std::move(node));
	}

	return nodes;
}

inline std::string make_transaction_id()
{
	std::random_device random;
	const size_t length = 2 + static_cast<size_t>(random() % 3);
	std::string id;
	id.resize(length);

	for (size_t i = 0; i < length; ++i)
	{
		id[i] = static_cast<char>(random() & 0xFF);
	}

	return id;
}

inline std::vector<std::byte> build_request(const std::string& transaction_id, const std::string& query, const Dict& arguments)
{
	Dict message;
	message[bencode_detail::make_key("t")] = BencodeValue(bencode_detail::string_to_bytes(transaction_id));
	message[bencode_detail::make_key("y")] = BencodeValue(bencode_detail::string_to_bytes("q"));
	message[bencode_detail::make_key("q")] = BencodeValue(bencode_detail::string_to_bytes(query));
	message[bencode_detail::make_key("a")] = BencodeValue(arguments);
	message[bencode_detail::make_key("v")] = BencodeValue(bencode_detail::string_to_bytes(kDhtClientVersion));
	return encode_dict(message);
}

inline DhtResponse parse_response(std::span<const std::byte> bytes, const std::string& expected_transaction_id)
{
	Parser parser(bytes);
	const BencodeValue root = parser.parse();

	if (!root.is_dict())
	{
		throw std::invalid_argument("#6b2a09: DHT response is not a dict");
	}

	const Dict& dict = root.get_dict();
	const auto find = [&dict](const char* key) -> const BencodeValue *
	{
		const auto it = dict.find(bencode_detail::make_key(key));
		return it == dict.end() ? nullptr : &it->second;
	};

	const BencodeValue* t = find("t");

	if (t == nullptr || !t->is_bytes())
	{
		throw std::invalid_argument("#6b2a0a: DHT response missing transaction id");
	}

	if (bencode_detail::bytes_to_string(t->get_bytes()) != expected_transaction_id)
	{
		throw std::invalid_argument("#6b2a0b: DHT response transaction id mismatch");
	}

	const BencodeValue* y = find("y");

	if (y == nullptr || !y->is_bytes())
	{
		throw std::invalid_argument("#6b2a0c: DHT response missing message type");
	}

	const std::string type = bencode_detail::bytes_to_string(y->get_bytes());
	DhtResponse response;
	response.transaction_id = expected_transaction_id;

	if (type == "r")
	{
		const BencodeValue* r = find("r");

		if (r == nullptr || !r->is_dict())
		{
			throw std::invalid_argument("#6b2a0e: DHT response missing response dict");
		}

		response.values = r->get_dict();
	}
	else if (type == "e")
	{
		const BencodeValue* e = find("e");

		if (e == nullptr || !e->is_dict())
		{
			throw std::invalid_argument("#6b2a0f: DHT error response missing error dict");
		}

		const auto msg_it = e->get_dict().find(bencode_detail::make_key("msg"));

		if (msg_it == e->get_dict().end() || !msg_it->second.is_bytes())
		{
			throw std::invalid_argument("#6b2a10: DHT error response missing message");
		}

		response.error_message = sanitize_for_logging(bencode_detail::bytes_to_string(msg_it->second.get_bytes()));
	}
	else
	{
		throw std::invalid_argument("#6b2a0d: DHT response has unknown message type");
	}

	return response;
}

class DhtTransport
{
	public:
		struct Config
		{
			explicit Config(std::chrono::milliseconds timeout_value = std::chrono::milliseconds(5000), size_t max_datagram_size_value = 65536)
				: timeout(timeout_value), max_datagram_size(max_datagram_size_value)
			{
			}
			std::chrono::milliseconds timeout;
			size_t max_datagram_size;
		};

		explicit DhtTransport(Config config = Config()) : m_config(config)
		{
		}

		// Synchronous UDP send + receive with a deadline. Returns nullopt on
		// timeout, wrong transaction id, malformed response, oversized
		// datagram, or any network error; never throws for network errors.
		std::optional<DhtResponse> send_and_wait(const std::string& host, uint16_t port, const std::vector<std::byte>& request,
		        const std::string& transaction_id)
		{
			try
			{
				boost::asio::io_context io;
				boost::asio::ip::udp::resolver resolver(io);
				boost::asio::ip::udp::socket socket(io);
				boost::asio::steady_timer timer(io);
				const auto deadline = std::chrono::steady_clock::now() + m_config.timeout;
				std::optional<DhtResponse> result;
				bool finished = false;
				// Receive buffer must outlive the async_send handler that
				// issues async_receive; keep it in send_and_wait's frame.
				std::vector<std::byte> receive_buffer(m_config.max_datagram_size + 1);
				// Every terminal path must stop the io_context, otherwise
				// io.run() blocks forever on the remaining handlers.
				const auto finish = [&]()
				{
					if (!finished)
					{
						finished = true;
						io.stop();
					}
				};

				timer.expires_at(deadline);
				timer.async_wait([&](const boost::system::error_code & ec)
				{
					if (!ec && !finished)
					{
						resolver.cancel();
						socket.close();
						finish();
					}
				});

				resolver.async_resolve(host, std::to_string(port), [&](const boost::system::error_code & ec, boost::asio::ip::udp::resolver::results_type results)
				{
					if (ec || finished || results.empty())
					{
						finish();
						return;
					}

					const boost::asio::ip::udp::endpoint endpoint = results.begin()->endpoint();
					socket.open(endpoint.protocol());
					socket.connect(endpoint);
					socket.async_send(boost::asio::buffer(request.data(), request.size()), [&](const boost::system::error_code & send_ec, std::size_t)
					{
						if (send_ec || finished)
						{
							finish();
							return;
						}

						socket.async_receive(boost::asio::buffer(receive_buffer.data(), receive_buffer.size()),
						                     [&](const boost::system::error_code & recv_ec, std::size_t bytes_received)
						{
							if (recv_ec || finished)
							{
								finish();
								return;
							}

							if (bytes_received > m_config.max_datagram_size)
							{
								finish();
								return;
							}

							try
							{
								result = parse_response(std::span<const std::byte>(receive_buffer.data(), bytes_received), transaction_id);
							}
							catch (const std::exception&)
							{
								result = std::nullopt;
							}

							finish();
						});
					});
				});

				io.run();
				return result;
			}
			catch (const std::exception&)
			{
				return std::nullopt;
			}
		}

	private:
		Config m_config;
};

#endif
