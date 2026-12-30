// Experiment: MSE/PE encrypted download from a local SeedServer.
// The seed server and the DownloadSession both require MSE/PE
// (EncryptionMode::Required), so the whole exchange — handshake and
// message stream — runs over RC4-encrypted payloads. RC4 here is
// obfuscation, not confidentiality (see phase6/MseHandshake.hpp).

#include "../phase1/BencodeParser.hpp"
#include "../phase4/DownloadSession.hpp"
#include "../phase4/FileWriter.hpp"
#include "SeedServer.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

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

	return parse_torrent(bencode_detail::string_to_bytes(torrent));
}

std::vector<std::byte> read_file(const fs::path& path)
{
	std::ifstream stream(path, std::ios::in | std::ios::binary);

	if (!stream.good())
	{
		throw std::runtime_error("#6c6a01: cannot open output file for verification");
	}

	stream.seekg(0, std::ios::end);
	const std::streamoff size = stream.tellg();
	stream.seekg(0, std::ios::beg);
	std::vector<std::byte> data(static_cast<size_t>(size));
	stream.read(reinterpret_cast<char*>(data.data()), size);

	if (!stream.good())
	{
		throw std::runtime_error("#6c6a02: cannot read output file for verification");
	}

	return data;
}

// Unique temp subdir, removed via RAII.
struct TempDir
{
	fs::path path;

	explicit TempDir(const std::string& tag)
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

// Writes every piece of content to disk through FileWriter, so the
// resume scan in SeedServer's constructor sees a complete torrent.
void seed_dir(const fs::path& dir, const TorrentInfo& info, const std::vector<std::byte>& content)
{
	FileWriter writer(info, dir);

	for (size_t offset = 0; offset < content.size(); offset += static_cast<size_t>(info.piece_length))
	{
		const size_t length = std::min(static_cast<size_t>(info.piece_length), content.size() - offset);
		writer.write_piece(offset / static_cast<size_t>(info.piece_length), std::span<const std::byte>(content).subspan(offset, length));
	}
}
}

int main()
{
	try
	{
		const std::vector<std::byte> content = make_content(static_cast<size_t>(kTotalSize));
		const TorrentInfo info = build_synthetic_torrent(content);

		TempDir seed_dir_path("torrenttop_exp_encrypted_seed");
		TempDir download_dir("torrenttop_exp_encrypted_download");
		seed_dir(seed_dir_path.path, info, content);

		SeedConfig seed_config;
		seed_config.bind_address = "127.0.0.1";
		seed_config.listen_port = 0; // ephemeral
		seed_config.peer_config.timeout = std::chrono::milliseconds(2000);
		seed_config.peer_config.encryption = EncryptionMode::Required;

		SeedServer server(info, seed_dir_path.path, seed_config);
		std::thread thread([&server]()
		{
			server.run();
		});

		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);

		while (server.port() == 0 && std::chrono::steady_clock::now() < deadline)
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}

		if (server.port() == 0)
		{
			throw std::runtime_error("#6c6a03: seed server did not bind a port");
		}

		DownloadConfig config;
		config.peer_config.allow_private_peers = true; // local seed server on loopback
		config.peer_config.encryption = EncryptionMode::Required;

		{
			DownloadSession session(info, download_dir.path, config);
			session.download_from_peer("127.0.0.1", server.port());

			if (!session.is_complete())
			{
				throw std::runtime_error("#6c6a04: encrypted download from seed server did not complete");
			}

			const std::vector<std::byte> on_disk = read_file(download_dir.path / "download.bin");

			if (on_disk.size() != content.size() || !std::equal(on_disk.begin(), on_disk.end(), content.begin()))
			{
				throw std::runtime_error("#6c6a05: output file bytes do not match source content");
			}

			if (server.uploaded_bytes() == 0)
			{
				throw std::runtime_error("#6c6a06: seed server reported no uploaded bytes");
			}

			std::cout << "exp_encrypted OK: " << session.pieces_verified() << "/" << info.piece_count()
			          << " pieces verified, " << server.uploaded_bytes() << " bytes uploaded\n";
		}

		server.stop();
		thread.join();
		return 0;
	}
	catch (const std::exception& e)
	{
		std::cerr << "exp_encrypted failed: " << e.what() << '\n';
		return 1;
	}
}
