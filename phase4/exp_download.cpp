#include "DownloadSession.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "../phase3/mock_peer.hpp"

namespace fs = std::filesystem;

namespace
{
constexpr uint64_t kTotalSize = 90000;
constexpr uint64_t kPieceLength = 32768; // 3 pieces, short last piece

std::vector<std::byte> make_content(size_t size)
{
	std::vector<std::byte> content(size);

	for (size_t i = 0; i < size; ++i)
	{
		content[i] = static_cast<std::byte>((i * static_cast<size_t>(7) + static_cast<size_t>(3)) % static_cast<size_t>(256));
	}

	return content;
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

std::vector<std::byte> piece_hashes(const std::vector<std::byte>& content, uint64_t piece_length)
{
	std::vector<std::byte> hashes;

	for (size_t offset = 0; offset < content.size(); offset += static_cast<size_t>(piece_length))
	{
		const size_t len = std::min(static_cast<size_t>(piece_length), content.size() - offset);
		const std::array<std::byte, 20> hash = compute_info_hash(std::span<const std::byte>(content).subspan(offset, len));
		hashes.insert(hashes.end(), hash.begin(), hash.end());
	}

	return hashes;
}

TorrentInfo build_synthetic_torrent(const std::vector<std::byte>& content)
{
	std::string info = "d";
	info += bencode_string("length") + bencode_int(static_cast<int64_t>(content.size()));
	info += bencode_string("name") + bencode_string("download.bin");
	info += bencode_string("piece length") + bencode_int(static_cast<int64_t>(kPieceLength));
	info += bencode_string("pieces") + bencode_bytes(piece_hashes(content, kPieceLength));
	info += "e";

	std::string torrent = "d";
	torrent += bencode_string("announce") + bencode_string("http://127.0.0.1:6969/announce");
	torrent += bencode_string("info") + info;
	torrent += "e";

	return parse_torrent(string_to_bytes(torrent));
}

std::vector<std::vector<std::byte>> split_pieces(const std::vector<std::byte>& content)
{
	std::vector<std::vector<std::byte>> pieces;

	for (size_t offset = 0; offset < content.size(); offset += static_cast<size_t>(kPieceLength))
	{
		const size_t len = std::min(static_cast<size_t>(kPieceLength), content.size() - offset);
		pieces.emplace_back(content.begin() + static_cast<std::ptrdiff_t>(offset),
		                    content.begin() + static_cast<std::ptrdiff_t>(offset + len));
	}

	return pieces;
}

std::vector<std::byte> read_file(const fs::path& path)
{
	std::ifstream stream(path, std::ios::in | std::ios::binary);

	if (!stream.good())
	{
		throw std::runtime_error("#a7c3e1: cannot open output file for verification");
	}

	stream.seekg(0, std::ios::end);
	const std::streamoff size = stream.tellg();
	stream.seekg(0, std::ios::beg);
	std::vector<std::byte> data(static_cast<size_t>(size));
	stream.read(reinterpret_cast<char*>(data.data()), size);

	if (!stream.good())
	{
		throw std::runtime_error("#b8d4f2: cannot read output file for verification");
	}

	return data;
}

// Unique temp subdir, removed via RAII.
struct TempDir
{
	fs::path path;

	explicit TempDir(const std::string & tag)
		: path(fs::temp_directory_path() / tag)
	{
		fs::remove_all(path);
		fs::create_directories(path);
	}

	~TempDir()
	{
		std::error_code ec;
		fs::remove_all(path, ec);
	}
};
}

int main()
{
	try
	{
		const std::vector < std::byte > content = make_content(static_cast < size_t > (kTotalSize));
		const TorrentInfo info = build_synthetic_torrent(content);

		MockPeerConfig mock_cfg;
		mock_cfg.pieces = split_pieces(content);
		mock_peer peer(mock_cfg);

		DownloadConfig config;
		config.peer_config.allow_private_peers = true; // local test peer on loopback

		TempDir dir("torrenttop_exp_download");

		{
			DownloadSession session(info, dir.path, config);
			session.download_from_peer("127.0.0.1", peer.port());

			if (!session.is_complete())
			{
				throw std::runtime_error("#c9e5a3: download did not complete");
			}

			const std::vector < std::byte > on_disk = read_file(dir.path / "download.bin");

			if (on_disk.size() != content.size() || !std::equal(on_disk.begin(), on_disk.end(), content.begin()))
			{
				throw std::runtime_error("#d6f1b4: output file bytes do not match source content");
			}

			std::cout << "exp_download OK: " << session.pieces_verified() << "/" << info.piece_count()
			          << " pieces verified, " << content.size() << " bytes written\n";
		}

		// Resume check: a fresh session on the same output dir must see
		// every piece as already present, without any download.
		{
			DownloadSession resumed(info, dir.path, config);

			if (!resumed.is_complete())
			{
				throw std::runtime_error("#e7a2c5: resume scan did not find all pieces");
			}

			std::cout << "exp_download resume OK: " << resumed.pieces_verified() << "/" << info.piece_count()
			          << " pieces already present\n";
		}

		return 0;
	}
	catch (const std::exception& e)
	{
		std::cerr << "exp_download failed: " << e.what() << '\n';
		return 1;
	}
}
