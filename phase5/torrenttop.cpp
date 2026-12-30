#include "CliOptions.hpp"
#include "DownloadController.hpp"
#include "TuiApp.hpp"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>

#include "../phase2/HttpTransport.hpp"
#include "../phase3/PeerConnection.hpp"
#include "../phase3/TorrentInfo.hpp"
#include "../phase4/PiecePicker.hpp"
#include "../phase6/DhtClient.hpp"

namespace fs = std::filesystem;

namespace
{
// Set by the signal thread (see below). The UI thread observes it on the
// next refresh tick and exits the loop.
std::atomic<bool> g_stop_requested{false};

// Write end of the self-pipe. The signal thread writes one byte so the
// signal-drain thread in TuiApp::run() can wake the FTXUI loop immediately;
// the flag alone would only be noticed on the next 250 ms refresh tick.
int g_signal_pipe_write = -1;

// SIGINT/SIGTERM are blocked in every thread and collected by a dedicated
// sigwait() thread (see main). FTXUI's Install() installs its own handlers
// for these signals via signal(), but they never fire while the signals
// stay blocked, so sigwait() is the only reliable delivery path.
void signal_wait_thread(int pipe_write)
{
	sigset_t set;
	sigemptyset(&set);
	sigaddset(&set, SIGINT);
	sigaddset(&set, SIGTERM);

	while (!g_stop_requested.load())
	{
		int signum = 0;

		if (::sigwait(&set, &signum) != 0)
		{
			break;
		}

		g_stop_requested.store(true);

		if (pipe_write >= 0)
		{
			const char byte = 1;
			// SIGPIPE is ignored process-wide (see main), so a write to a
			// closed read end returns EPIPE instead of killing the process.
			(void)::write(pipe_write, &byte, 1);
		}

		break;
	}
}

} // namespace

int main(int argc, char* argv[])
{
	// Ignore SIGPIPE process-wide before any thread is spawned: the
	// sigwait thread writes to the self-pipe, and a write to a closed
	// read end must return EPIPE, not kill the process.
	(void)::signal(SIGPIPE, SIG_IGN);

	CliOptions options;

	if (!parse_cli(argc, argv, options))
	{
		print_usage(argv[0]);
		return 2;
	}

	TorrentInfo info;

	try
	{
		info = parse_torrent(read_file_bytes(options.torrent_path));
	}
	catch (const std::exception& e)
	{
		std::cerr << "torrenttop: " << e.what() << '\n';
		return 1;
	}

	std::atomic<bool> reannounce_requested{false};

	// Self-pipe for signal delivery. Both ends are non-blocking: the
	// sigwait thread must never block on a full pipe, and the drain
	// thread in TuiApp::run() polls so it can exit when the stop flag
	// is set.
	int signal_pipe[2] = {-1, -1};

	if (::pipe(signal_pipe) != 0)
	{
		std::cerr << "torrenttop: #e5f6a7: cannot create signal pipe: " << std::strerror(errno) << '\n';
		return 1;
	}

	(void)::fcntl(signal_pipe[0], F_SETFL, O_NONBLOCK);
	(void)::fcntl(signal_pipe[1], F_SETFL, O_NONBLOCK);
	g_signal_pipe_write = signal_pipe[1];

	// Block SIGINT/SIGTERM in this thread (inherited by every thread
	// spawned afterwards) and collect them with sigwait(). FTXUI's
	// Install() installs its own handlers for these signals, but they
	// never fire while the signals stay blocked.
	sigset_t blocked;
	sigemptyset(&blocked);
	sigaddset(&blocked, SIGINT);
	sigaddset(&blocked, SIGTERM);

	if (::pthread_sigmask(SIG_BLOCK, &blocked, nullptr) != 0)
	{
		std::cerr << "torrenttop: #7e3d9f: cannot block signals: " << std::strerror(errno) << '\n';
		::close(signal_pipe[0]);
		::close(signal_pipe[1]);
		return 1;
	}

	std::thread signal_waiter(signal_wait_thread, signal_pipe[1]);

	UiStateStore store;

	DownloadConfig config;
	config.strategy = options.strategy;
	config.picker_seed = options.seed;
	config.max_peers = options.max_peers;
	config.seed = options.seeding;
	config.dht = options.dht;
	config.peer_config.encryption = options.encryption;
	config.peer_config.timeout = std::chrono::milliseconds(2000);
	// Idle wait between messages (e.g. while choked): real peers
	// send keep-alives every ~120 s, so a 2 s per-operation timeout
	// would drop healthy choked peers with #a13e7b. The overall
	// deadline below still bounds a peer that never sends anything.
	config.peer_config.idle_timeout = std::chrono::seconds(120);
	config.peer_config.overall_timeout = std::chrono::seconds(30);
	// Advertise the listen port and refuse self-connects to our own
	// addresses on it (PeerConnection::is_self_connect).
	config.peer_config.listen_port = options.listen_port;
	config.peer_config.local_ips = collect_local_ips();

	HttpTransport::Config http_config;
	http_config.connect_timeout = std::chrono::milliseconds(2000);
	http_config.read_timeout = std::chrono::milliseconds(5000);
	http_config.request_timeout = std::chrono::seconds(10);

	// DHT bootstrap: the torrent's own "nodes" first, then the
	// hardcoded public bootstrap nodes. Private torrents (BEP 27)
	// and --no-dht get no client at all.
	std::unique_ptr<DhtClient> dht;

	if (options.dht && !info.is_private)
	{
		DhtConfig dht_config;
		dht_config.transport = DhtTransport::Config(std::chrono::milliseconds(2000), 65536);
		dht_config.bootstrap_nodes = info.dht_nodes;
		dht_config.bootstrap_nodes.emplace_back("router.bittorrent.com", 6881);
		dht_config.bootstrap_nodes.emplace_back("dht.transmissionbt.com", 6881);
		dht_config.bootstrap_nodes.emplace_back("dht.aelitis.com", 6881);
		dht_config.bootstrap_nodes.emplace_back("dht.libtorrent.org", 6881);
		dht = std::make_unique<DhtClient>(std::move(dht_config));
	}

	DownloadController controller(info, fs::path(options.output_dir), config,
	                              TrackerClient(HttpTransport(http_config)), store, g_stop_requested, std::move(dht));

	// Worker loop: run_once() until stopped; between runs, wait for a
	// re-announce request or the tracker's min_interval to elapse
	// (polling so g_stop_requested is observed promptly). After any
	// run_once() return -- "complete", "error", or "stopped" -- the
	// worker parks here until `r` is pressed, stop is requested, or
	// last_min_interval() seconds elapse (if > 0); min_interval == 0
	// means "no scheduling; `r` only". On timeout the flag is cleared
	// and the loop re-announces.
	std::thread worker([&controller, &reannounce_requested]()
	{
		while (!g_stop_requested.load())
		{
			controller.run_once();

			if (g_stop_requested.load())
			{
				break;
			}

			// min_interval <= 0 means the tracker gave no scheduling
			// hint (or there is no tracker): park for a default
			// interval instead of re-announcing in a tight loop.
			const int64_t interval = controller.last_min_interval() > 0 ? controller.last_min_interval() : 1800;
			const auto deadline = std::chrono::steady_clock::now() +
			                      std::chrono::seconds(interval);

			while (!reannounce_requested.load() && !g_stop_requested.load() &&
			        std::chrono::steady_clock::now() < deadline)
			{
				std::this_thread::sleep_for(std::chrono::milliseconds(100));
			}

			reannounce_requested.store(false);
		}
	});

	// UI thread (this thread): run() returns when `q` is pressed or the
	// stop flag is observed on a refresh tick. `app` is declared before
	// `worker` is joined below, so its destructor (which closes the
	// signal pipe) runs only after the sigwait thread has been woken
	// and joined.
	TuiApp app(store, g_stop_requested, reannounce_requested);
	app.set_signal_pipe(signal_pipe);

	// FTXUI's input thread spins at 100% CPU when stdin is not a TTY
	// (e.g. redirected from /dev/null or a pipe at EOF): select()
	// reports the fd readable and read() returns 0 forever. Refuse
	// to start the UI without a terminal instead.
	if (!::isatty(STDIN_FILENO))
	{
		std::cerr << "torrenttop: #e5f6a8: stdin is not a terminal; the TUI requires an interactive terminal\n";
		g_stop_requested.store(true);

		if (worker.joinable())
		{
			worker.join();
		}

		(void)::pthread_kill(signal_waiter.native_handle(), SIGTERM);

		if (signal_waiter.joinable())
		{
			signal_waiter.join();
		}

		return 1;
	}

	try
	{
		app.run();
	}
	catch (const std::exception& e)
	{
		// A FTXUI construction failure must not leave a detached worker
		// writing to the store: set the stop flag, join the worker, and
		// report the error. The sigwait thread is woken and joined below
		// as usual; `app`'s destructor closes the pipe on scope exit.
		std::cerr << "torrenttop: " << e.what() << '\n';
		g_stop_requested.store(true);

		if (worker.joinable())
		{
			worker.join();
		}

		(void)::pthread_kill(signal_waiter.native_handle(), SIGTERM);

		if (signal_waiter.joinable())
		{
			signal_waiter.join();
		}

		return 1;
	}

	// The join is bounded by the timeouts above (10s tracker request,
	// 2s peer operation, 30s peer overall). announce_all() fans out
	// concurrently (up to 4 workers), so the announce phase is bounded
	// by one request_timeout, not the sum over trackers. SIGINT/SIGTERM
	// stay blocked and are still collected by the sigwait thread, so a
	// signal during the join still sets the flag.
	if (worker.joinable())
	{
		worker.join();
	}

	// Wake the sigwait thread with pthread_kill: sigwait() only returns
	// on a signal, so without this it would block forever after a `q`
	// exit (the flag check in signal_wait_thread runs only after
	// sigwait returns). The signals stay blocked in this thread, so the
	// SIGTERM is delivered only to the sigwait thread.
	(void)::pthread_kill(signal_waiter.native_handle(), SIGTERM);

	if (signal_waiter.joinable())
	{
		signal_waiter.join();
	}

	// The signal pipe is owned by `app` (see TuiApp::~TuiApp); it is
	// closed when `app` goes out of scope.
	return 0;
}
