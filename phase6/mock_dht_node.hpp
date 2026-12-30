#ifndef MOCK_DHT_NODE_HPP
#define MOCK_DHT_NODE_HPP

#include "DhtWire.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include <boost/asio.hpp>
#include <boost/asio/ip/udp.hpp>

// Test double for a BEP 5 DHT node: a UDP server on 127.0.0.1 with an
// ephemeral port. It echoes the request transaction id, answers ping /
// find_node / get_peers / announce_peer from canned configuration, and
// records every parsed request for assertions. drop_responses simulates
// an unresponsive node; corrupt_transaction_id simulates a node whose
// replies must be ignored by the client.

struct MockDhtNodeConfig
{
	NodeId node_id{};
	std::vector<DhtNode> canned_nodes;
	std::vector<Peer> canned_peers;
	std::string token = "tok1";
	bool drop_responses = false;
	bool corrupt_transaction_id = false;
	bool error_responses = false;
};

class mock_dht_node
{
	public:
		explicit mock_dht_node(MockDhtNodeConfig config) : m_config(std::move(config)), m_io(), m_socket(m_io)
		{
			const boost::asio::ip::udp::endpoint endpoint(boost::asio::ip::udp::v4(), 0);
			m_socket.open(endpoint.protocol());
			m_socket.bind(endpoint);
			m_socket.non_blocking(true);
			m_thread = std::thread([this]()
			{
				serve_loop();
			});
		}

		~mock_dht_node()
		{
			m_stop.store(true);

			if (m_thread.joinable())
			{
				m_thread.join();
			}

			m_socket.close();
		}

		mock_dht_node(const mock_dht_node&) = delete;
		mock_dht_node& operator=(const mock_dht_node&) = delete;

		uint16_t port() const
		{
			return m_socket.local_endpoint().port();
		}

		size_t request_count() const
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			return m_requests.size();
		}

		std::vector<DhtRequest> received_requests() const
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			return m_requests;
		}

	private:
		MockDhtNodeConfig m_config;
		boost::asio::io_context m_io;
		boost::asio::ip::udp::socket m_socket;
		std::thread m_thread;
		std::atomic<bool> m_stop{false};
		mutable std::mutex m_mutex;
		std::vector<DhtRequest> m_requests;

		void serve_loop()
		{
			std::vector<std::byte> buffer(65536);
			boost::asio::ip::udp::endpoint remote;

			while (!m_stop.load())
			{
				boost::system::error_code ec;
				const size_t received = m_socket.receive_from(boost::asio::buffer(buffer), remote, 0, ec);

				if (ec == boost::asio::error::would_block || ec == boost::asio::error::try_again)
				{
					std::this_thread::sleep_for(std::chrono::milliseconds(5));
					continue;
				}

				if (ec)
				{
					break;
				}

				const std::vector<std::byte> response = handle_request(std::span<const std::byte>(buffer).first(received));

				if (!response.empty())
				{
					boost::system::error_code send_ec;
					m_socket.send_to(boost::asio::buffer(response), remote, 0, send_ec);
				}
			}
		}

		std::vector<std::byte> handle_request(std::span<const std::byte> datagram)
		{
			DhtRequest request;

			try
			{
				Parser parser(datagram);
				const BencodeValue root = parser.parse();

				if (!root.is_dict())
				{
					return {};
				}

				const Dict& dict = root.get_dict();
				const auto find = [&dict](const char* key) -> const BencodeValue *
				{
					const auto it = dict.find(bencode_detail::make_key(key));
					return it == dict.end() ? nullptr : &it->second;
				};
				const BencodeValue* t = find("t");
				const BencodeValue* q = find("q");
				const BencodeValue* a = find("a");

				if (t == nullptr || !t->is_bytes() || q == nullptr || !q->is_bytes())
				{
					return {};
				}

				request.transaction_id = bencode_detail::bytes_to_string(t->get_bytes());
				request.query = bencode_detail::bytes_to_string(q->get_bytes());

				if (a != nullptr && a->is_dict())
				{
					request.arguments = a->get_dict();
				}
			}
			catch (const std::exception&)
			{
				return {};
			}

			{
				std::lock_guard<std::mutex> lock(m_mutex);
				m_requests.push_back(request);
			}

			if (m_config.drop_responses)
			{
				return {};
			}

			if (m_config.error_responses)
			{
				Dict error;
				error[bencode_detail::make_key("msg")] = BencodeValue(bencode_detail::string_to_bytes("unknown info_hash"));
				error[bencode_detail::make_key("code")] = BencodeValue(static_cast<int64_t>(203));
				Dict message;
				message[bencode_detail::make_key("t")] = BencodeValue(bencode_detail::string_to_bytes(request.transaction_id));
				message[bencode_detail::make_key("y")] = BencodeValue(bencode_detail::string_to_bytes("e"));
				message[bencode_detail::make_key("e")] = BencodeValue(error);
				return encode_dict(message);
			}

			std::string transaction_id = request.transaction_id;

			if (m_config.corrupt_transaction_id && !transaction_id.empty())
			{
				transaction_id[0] = static_cast<char>(transaction_id[0] ^ 0xFF);
			}

			Dict response_values;
			response_values[bencode_detail::make_key("id")] =
			    BencodeValue(Bytes(m_config.node_id.begin(), m_config.node_id.end()));

			if (request.query == "ping")
			{
				// id only
			}
			else if (request.query == "find_node")
			{
				response_values[bencode_detail::make_key("nodes")] = BencodeValue(encode_compact_nodes(m_config.canned_nodes));
			}
			else if (request.query == "get_peers")
			{
				List values;

				for (const Peer& peer : m_config.canned_peers)
				{
					const std::vector<std::byte> encoded = encode_compact_peers({peer});
					values.push_back(BencodeValue(Bytes(encoded.begin(), encoded.end())));
				}

				response_values[bencode_detail::make_key("values")] = BencodeValue(values);
				response_values[bencode_detail::make_key("token")] = BencodeValue(bencode_detail::string_to_bytes(m_config.token));
			}
			else if (request.query == "announce_peer")
			{
				// id only
			}
			else
			{
				Dict error;
				error[bencode_detail::make_key("msg")] = BencodeValue(bencode_detail::string_to_bytes("unknown query"));
				error[bencode_detail::make_key("code")] = BencodeValue(static_cast<int64_t>(204));
				Dict message;
				message[bencode_detail::make_key("t")] = BencodeValue(bencode_detail::string_to_bytes(transaction_id));
				message[bencode_detail::make_key("y")] = BencodeValue(bencode_detail::string_to_bytes("e"));
				message[bencode_detail::make_key("e")] = BencodeValue(error);
				return encode_dict(message);
			}

			Dict message;
			message[bencode_detail::make_key("t")] = BencodeValue(bencode_detail::string_to_bytes(transaction_id));
			message[bencode_detail::make_key("y")] = BencodeValue(bencode_detail::string_to_bytes("r"));
			message[bencode_detail::make_key("r")] = BencodeValue(response_values);
			return encode_dict(message);
		}
};

#endif
