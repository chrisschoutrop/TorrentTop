#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "boost/hash2/digest.hpp"
#include "boost/hash2/sha1.hpp"

#include "PeerConnection.hpp"
#include "PieceAssembler.hpp"
#include "TorrentInfo.hpp"
#include "mock_peer.hpp"

// Phase 3, step 5: hermetic end-to-end single-peer download demo.
// Builds a synthetic torrent in memory, serves it from a loopback mock peer,
// downloads every piece through PeerConnection, and verifies each piece with
// PieceAssembler. No live network: the only socket is 127.0.0.1.

namespace
{

constexpr uint64_t kTotalSize = 90000;
constexpr uint64_t kPieceLength = 32768; // 3 pieces, last one short (24464 bytes)
constexpr uint32_t kBlockSize = 16384;

std::vector<std::byte> make_content(size_t size)
{
	std::vector<std::byte> content(size);

	for (size_t i = 0; i < size; ++i)
	{
		content[i] = static_cast<std::byte>((i * static_cast<size_t>(7) + static_cast<size_t>(3)) % static_cast<size_t>(256));
	}

	return content;
}

std::array<std::byte, 20> sha1_of(std::span<const std::byte> data)
{
	boost::hash2::sha1_160 hasher;
	hasher.update(data.data(), data.size());
	const boost::hash2::digest<20> digest = hasher.result();

	std::array<std::byte, 20> hash{};

	for (size_t i = 0; i < hash.size(); ++i)
	{
		hash[i] = static_cast<std::byte>(digest[i]);
	}

	return hash;
}

std::string bencode_int(int64_t value)
{
	return "i" + std::to_string(value) + "e";
}

std::string bencode_string(const std::string& value)
{
	return std::to_string(value.size()) + ":" + value;
}

std::string bencode_bytes(std::span<const std::byte> value)
{
	const std::string prefix = std::to_string(value.size()) + ":";
	std::string out = prefix;
	out.resize(prefix.size() + value.size());

	std::transform(value.begin(), value.end(), out.begin() + static_cast<std::ptrdiff_t>(prefix.size()),
	               [](std::byte b)
	{
		return static_cast<char>(b);
	});

	return out;
}

std::vector<std::byte> string_to_bytes(const std::string& text)
{
	std::vector<std::byte> bytes;
	bytes.resize(text.size());

	for (size_t i = 0; i < text.size(); ++i)
	{
		bytes[i] = static_cast<std::byte>(text[i]);
	}

	return bytes;
}

std::string hex_of(const std::array<std::byte, 20>& hash)
{
	static constexpr char kHex[] = "0123456789abcdef";
	std::string out;
	out.reserve(40);

	for (const std::byte b : hash)
	{
		const unsigned int v = static_cast<unsigned int>(b);
		out.push_back(kHex[(v >> 4) & 0xF]);
		out.push_back(kHex[v & 0xF]);
	}

	return out;
}

} // namespace

// Build a single-file torrent for the synthetic content and parse it back
// through TorrentInfo, so the demo exercises the real parse path.
TorrentInfo build_synthetic_torrent(const std::vector<std::byte>& content)
{
	std::vector<std::byte> hashes;

	for (size_t offset = 0; offset < content.size(); offset += static_cast<size_t>(kPieceLength))
	{
		const size_t len = std::min(static_cast<size_t>(kPieceLength), content.size() - offset);
		const std::array<std::byte, 20> hash = sha1_of(std::span<const std::byte>(content).subspan(offset, len));
		hashes.insert(hashes.end(), hash.begin(), hash.end());
	}

	std::string info = "d";
	info += bencode_string("length") + bencode_int(static_cast<int64_t>(content.size()));
	info += bencode_string("name") + bencode_string("exp_peer.bin");
	info += bencode_string("piece length") + bencode_int(static_cast<int64_t>(kPieceLength));
	info += bencode_string("pieces") + bencode_bytes(hashes);
	info += "e";

	std::string torrent = "d";
	torrent += bencode_string("announce") + bencode_string("http://127.0.0.1:6969/announce");
	torrent += bencode_string("info") + info;
	torrent += "e";

	return parse_torrent(string_to_bytes(torrent));
}

struct ReceivedPiece
{
	uint32_t index = 0;
	uint32_t begin = 0;
	std::vector<std::byte> block;
};

// Drain messages until the next Piece arrives, skipping keep-alives
// (nullopt) and any other message. The block is copied out while the
// WireMessage is still alive: PieceArgs::block is a span into the
// message payload and dangles once the message is destroyed.
bool wait_for_piece(PeerConnection& conn, ReceivedPiece& out)
{
	while (true)
	{
		const std::optional<WireMessage> msg = conn.receive_message();

		if (!msg.has_value())
		{
			continue; // keep-alive
		}

		if (msg->id == MsgId::Piece)
		{
			PieceArgs args;

			if (!parse_piece_payload(msg->payload, args))
			{
				return false;
			}

			out.index = args.index;
			out.begin = args.begin;
			out.block.assign(args.block.begin(), args.block.end());
			return true;
		}
	}
}

int main()
{
	try
	{
		const std::vector<std::byte> content = make_content(static_cast<size_t>(kTotalSize));
		const TorrentInfo info = build_synthetic_torrent(content);

		std::cout << "torrent: " << info.name << " size=" << info.total_size
		          << " piece_length=" << info.piece_length
		          << " pieces=" << info.piece_count()
		          << " info_hash=" << hex_of(info.info_hash) << '\n';

		// Split the synthetic content into the pieces the mock peer serves.
		std::vector<std::vector<std::byte>> pieces;

		for (size_t offset = 0; offset < content.size(); offset += static_cast<size_t>(kPieceLength))
		{
			const size_t len = std::min(static_cast<size_t>(kPieceLength), content.size() - offset);
			pieces.emplace_back(content.begin() + static_cast<std::ptrdiff_t>(offset),
			                    content.begin() + static_cast<std::ptrdiff_t>(offset + len));
		}

		MockPeerConfig mock_cfg;
		mock_cfg.pieces = pieces;
		mock_cfg.inject_keepalive_before_piece = true;
		mock_peer peer(mock_cfg);

		PeerConfig cfg;
		cfg.allow_private_peers = true; // loopback mock only
		PeerConnection conn(cfg);
		conn.connect("127.0.0.1", peer.port());
		conn.handshake(info.info_hash);
		std::cout << "handshake ok, remote peer id: " << conn.remote_peer_id() << '\n';

		// Consume the initial Bitfield + Unchoke.
		for (int i = 0; i < 2; ++i)
		{
			const std::optional<WireMessage> msg = conn.receive_message();

			if (!msg.has_value())
			{
				continue;
			}

			std::cout << "initial message id=" << static_cast<int>(msg->id) << '\n';
		}

		// We hold no pieces yet: advertise a zero bitfield, then express interest.
		conn.send_bitfield(BitField(info.piece_count()));
		conn.send_interested(true);

		PieceAssembler assembler(info);
		size_t blocks_accepted = 0;

		for (size_t piece_index = 0; piece_index < info.piece_count(); ++piece_index)
		{
			const uint64_t piece_size = info.piece_size(piece_index);

			for (uint64_t offset = 0; offset < piece_size; offset += kBlockSize)
			{
				const uint32_t len = static_cast<uint32_t>(std::min<uint64_t>(kBlockSize, piece_size - offset));
				conn.send_request(static_cast<uint32_t>(piece_index), static_cast<uint32_t>(offset), len);

				ReceivedPiece piece;

				if (!wait_for_piece(conn, piece))
				{
					throw std::runtime_error("#f1a2b3: malformed Piece payload");
				}

				if (piece.index != piece_index || piece.begin != offset)
				{
					throw std::runtime_error("#c4d5e6: Piece index/begin does not match request");
				}

				if (assembler.add_block(piece.index, piece.begin, piece.block) != PieceAssembler::BlockStatus::Accepted)
				{
					throw std::runtime_error("#f3a4b5: block rejected by PieceAssembler");
				}

				++blocks_accepted;
			}

			if (!assembler.is_verified(piece_index))
			{
				throw std::runtime_error("#d7e8f9: piece failed SHA-1 verification");
			}

			std::cout << "piece " << piece_index << " verified (" << piece_size << " bytes)\n";
			assembler.release_piece(piece_index);
		}

		if (assembler.pieces_verified() != info.piece_count())
		{
			throw std::runtime_error("#e2f3a4: not all pieces verified");
		}

		std::cout << "download complete: " << blocks_accepted << " blocks, "
		          << assembler.pieces_verified() << "/" << info.piece_count() << " pieces verified, "
		          << "memory_usage_bytes=" << assembler.memory_usage_bytes() << '\n';
		return 0;
	}
	catch (const std::exception& e)
	{
		std::cerr << "exp_peer failed: " << e.what() << '\n';
		return 1;
	}
}
