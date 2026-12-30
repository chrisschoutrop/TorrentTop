#ifndef TUI_APP_HPP
#define TUI_APP_HPP

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <unistd.h>

#include <ftxui/component/component.hpp>
#include <ftxui/component/event.hpp>
#include <ftxui/component/screen_interactive.hpp>
#include <ftxui/dom/elements.hpp>
#include <ftxui/screen/color.hpp>

#include "UiState.hpp"

// FTXUI shell for Phase 5. Renders UiState snapshots from a UiStateStore;
// all download work happens on the worker thread owned by torrenttop.cpp.
// The UI thread only reads snapshots and sets the shared atomic flags.
class TuiApp
{
	public:
		TuiApp(UiStateStore& store, std::atomic<bool>& stop_requested, std::atomic<bool>& reannounce_requested)
			: m_store(store),
			  m_stop_requested(stop_requested),
			  m_reannounce_requested(reannounce_requested)
		{
		}

		// TuiApp owns the pipe once set_signal_pipe() is called: the
		// destructor closes both ends. The caller must not close them.
		~TuiApp()
		{
			if (m_signal_pipe[0] >= 0)
			{
				::close(m_signal_pipe[0]);
				m_signal_pipe[0] = -1;
			}

			if (m_signal_pipe[1] >= 0)
			{
				::close(m_signal_pipe[1]);
				m_signal_pipe[1] = -1;
			}
		}

		// Supplies the self-pipe created by torrenttop.cpp. Must be called
		// before run(); the signal thread reads m_signal_pipe[0]. If not
		// called, run() omits the signal-drain thread and relies on the
		// 250 ms refresh poll to observe stop_requested.
		void set_signal_pipe(const int pipe_fds[2])
		{
			m_signal_pipe[0] = pipe_fds[0];
			m_signal_pipe[1] = pipe_fds[1];
			m_signal_pipe_set = true;
		}

		// Gauge fraction: bytes_verified / total_size (0 when total_size
		// is 0), clamped to [0, 1]. Pure; extracted from render_state()
		// so the clamping can be unit-tested without a terminal.
		static double progress_fraction(const UiState& state)
		{
			double fraction = 0.0;

			if (state.total_size > 0)
			{
				fraction = static_cast<double>(state.bytes_verified) / static_cast<double>(state.total_size);

				if (fraction > 1.0)
				{
					fraction = 1.0;
				}
			}

			return fraction;
		}

		// Builds the Element tree for one snapshot. Pure: no store access,
		// no side effects.
		static ftxui::Element render_state(const UiState& state)
		{
			const double fraction = progress_fraction(state);

			const ftxui::Element header = ftxui::hbox({ftxui::text(state.torrent_name) | ftxui::bold,
			                              ftxui::text("  [" + state.state + "]") | ftxui::color(state_color(state.state))});

			const ftxui::Element progress = ftxui::vbox({ftxui::gauge(static_cast<float>(fraction)),
			                                ftxui::text(std::to_string(state.pieces_verified) + " / " + std::to_string(state.piece_count) + " pieces  " +
			                                    format_bytes(state.bytes_verified) + " / " + format_bytes(state.total_size))});

			// FTXUI truncates long lines to the terminal width; no manual
			// wrapping needed for the error text.
			ftxui::Elements status_elements = {ftxui::text("Peers: " + std::to_string(state.peer_count))};

			if (state.uploaded_bytes != 0)
			{
				status_elements.push_back(ftxui::text("Uploaded: " + format_bytes(state.uploaded_bytes)));
			}

			if (!state.last_error.empty())
			{
				status_elements.push_back(ftxui::text("Error: " + state.last_error) | ftxui::color(ftxui::Color::Red));
			}

			const ftxui::Element status = ftxui::vbox(status_elements);

			// Recent peer-discovery / peer-activity events, newest last.
			ftxui::Elements activity_elements;

			if (!state.activity.empty())
			{
				activity_elements.push_back(ftxui::text("Activity:") | ftxui::bold);

				std::vector<ftxui::Element> entries(state.activity.size());
				std::transform(state.activity.begin(), state.activity.end(), entries.begin(),
				               [](const std::string & entry)
				{
					return ftxui::text("  " + entry) | ftxui::dim;
				});
				activity_elements.insert(activity_elements.end(), entries.begin(), entries.end());
			}

			const ftxui::Element activity = ftxui::vbox(activity_elements);

			const ftxui::Element footer = ftxui::text("q: quit   r: re-announce   p: pause rendering") | ftxui::dim;

			return ftxui::vbox({header, ftxui::separator(), progress, ftxui::separator(), status, ftxui::separator(), activity, ftxui::separator(), footer});
		}

		// Runs the fullscreen loop until `q` or stop_requested is observed.
		// A refresh thread posts Event::Custom every 250 ms; the UI thread
		// polls stop_requested on each tick and exits when set. A signal
		// thread drains the self-pipe (written by the async-signal-safe
		// handler in torrenttop.cpp) and posts a tick immediately, so a
		// signal exits promptly instead of waiting for the next refresh.
		// Both threads are joined before this returns.
		void run()
		{
			ftxui::ScreenInteractive screen = ftxui::ScreenInteractive::Fullscreen();

			std::thread refresh_thread([&screen, this]()
			{
				while (!m_stop_requested.load())
				{
					std::this_thread::sleep_for(std::chrono::milliseconds(250));
					screen.PostEvent(ftxui::Event::Custom);
				}
			});

			// Only spawn the signal-drain thread when a pipe was supplied
			// via set_signal_pipe(); otherwise the 250 ms refresh poll
			// still observes stop_requested.
			std::thread signal_thread;

			if (m_signal_pipe_set)
			{
				signal_thread = std::thread([&screen, this]()
				{
					// Non-blocking read end: poll briefly so the thread exits
					// promptly when the stop flag is set (e.g. by `q`, which
					// writes no pipe byte).
					char byte = 0;

					while (!m_stop_requested.load())
					{
						const ssize_t n = ::read(m_signal_pipe[0], &byte, 1);

						if (n > 0)
						{
							screen.PostEvent(ftxui::Event::Custom);
						}
						else if (n < 0 && errno != EAGAIN && errno != EINTR)
						{
							break;
						}
						else
						{
							std::this_thread::sleep_for(std::chrono::milliseconds(10));
						}
					}
				});
			}

			// RAII: join both threads on every exit path.
			struct ThreadGuard
			{
				std::thread& thread;
				~ThreadGuard()
				{
					if (thread.joinable())
					{
						thread.join();
					}
				}
			} refresh_guard{refresh_thread}, signal_guard{signal_thread};

			ftxui::Component component = ftxui::Renderer([this]()
			{
				if (m_paused.load())
				{
					return m_last_rendered;
				}

				m_last_rendered = render_state(m_store.snapshot());
				return m_last_rendered;
			});

			component = ftxui::CatchEvent(component, [this, &screen](const ftxui::Event & event)
			{
				if (event.is_character())
				{
					const std::string character = event.character();

					if (character == "q")
					{
						m_stop_requested.store(true);
						screen.Exit();
						return true;
					}

					if (character == "p")
					{
						m_paused.store(!m_paused.load());
						return true;
					}

					if (character == "r")
					{
						m_reannounce_requested.store(true);
						return true;
					}

					return false;
				}

				// Refresh tick: exit if the signal handler (or `q`) set the
				// stop flag. The handler itself never calls screen.Exit().
				if (m_stop_requested.load())
				{
					screen.Exit();
					return true;
				}

				return false;
			});

			screen.Loop(component);
		}

	public:
		// Header colour for a state string. Pure; public so the mapping
		// can be unit-tested without a terminal.
		static ftxui::Color state_color(const std::string& state)
		{
			if (state == "complete" || state == "seeding")
			{
				return ftxui::Color::Green;
			}

			if (state == "error")
			{
				return ftxui::Color::Red;
			}

			if (state == "downloading" || state == "announcing")
			{
				return ftxui::Color::Yellow;
			}

			return ftxui::Color::White;
		}

	private:
		UiStateStore& m_store;
		std::atomic<bool>& m_stop_requested;
		std::atomic<bool>& m_reannounce_requested;
		std::atomic<bool> m_paused{false};
		ftxui::Element m_last_rendered = ftxui::text("");
		// Self-pipe for signal delivery: the sigwait thread in
		// torrenttop.cpp writes one byte to m_signal_pipe[1]; the signal
		// thread in run() reads it and posts a refresh tick. Supplied via
		// set_signal_pipe() after construction.
		int m_signal_pipe[2] = {-1, -1};
		bool m_signal_pipe_set = false;
};

#endif // TUI_APP_HPP
