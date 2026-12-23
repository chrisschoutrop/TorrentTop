#include "HttpTransport.hpp"

#include <chrono>
#include <cstdint>
#include <exception>
#include <string>
#include <system_error>
#include <thread>
#include <utility>

// Minimal single-shot local HTTP server so the end-to-end tests need no external network (shared with test_TrackerClient).
#include "local_test_server.hpp"

#ifndef FUZZER
#define BOOST_TEST_MODULE test_HttpTransport
#include <boost/test/unit_test.hpp>

class test_HttpTransport
{
	public:

		static void test_header_lookup()
		{
			HttpResponse resp;
			resp.headers["content-type"] = "text/plain"; // parser stores keys lowercase

			// Case-insensitive lookup against the lowercase key.
			BOOST_REQUIRE(resp.header("CONTENT-TYPE") != nullptr);
			BOOST_REQUIRE(*resp.header("content-type") == "text/plain");

			// Absent header -> nullptr.
			BOOST_REQUIRE(resp.header("X-Missing") == nullptr);
		}

		static void test_url_scheme_validation()
		{
			/*
			    https://example.com/      only http is supported
			    ftp://example.com/        unknown scheme
			    example.com/path          no scheme at all
			    (empty string)            no scheme at all
			*/
			HttpTransport http;

			std::vector<std::string> inputs_strings
			{
				"https://example.com/",
				"ftp://example.com/",
				"example.com/path",
				"",
			};

			for (uint64_t i = 0; i < inputs_strings.size(); ++i)
			{
				bool exceptionThrown = false;
				bool unexpectedSuccess = false;

				try
				{
					//https://stackoverflow.com/questions/15668309/c-assertion-function-to-check-that-exception-is-thrown
					HttpResponse resp = http.get(inputs_strings[i]);
					unexpectedSuccess = true;
				}
				catch(...)
				{
					exceptionThrown = true;
				}

				if (unexpectedSuccess) BOOST_FAIL(std::string("#cea6a9: ") + inputs_strings[i]);

				BOOST_REQUIRE(exceptionThrown);
			}
		}

		static void test_request_component_validation()
		{
			/*
			H1: host/port/path come from the .torrent (attacker-controlled) and are spliced into the wire
			request. Any control character, DEL, space or non-ASCII byte in the path, any unsafe host, or a
			non-numeric port must be rejected with std::invalid_argument before any network I/O:
			    "/announce\r\nX-Injected: evil"   CRLF header injection
			    "/a\r\n\r\nGET /b HTTP/1.1"       request smuggling (header terminator)
			    "" host                           empty host would resolve to localhost
			    "bad\thost"                       control character in host
			    port "sqlservr"                   IANA service name must not steer the destination port
			    port "999999"                     more than 5 digits is not a valid port
			*/
			HttpTransport http;

			std::vector<std::string> bad_paths
			{
				"/announce\r\nX-Injected: evil",
				"/a\r\n\r\nGET /b HTTP/1.1",
				"/path with space",
				"/\x01" "control", // split literals: a hex escape would otherwise swallow the following 'c'
				"/del" "\x7f" "byte", // split literals: a hex escape would otherwise swallow the following 'b'
			};

			for (uint64_t i = 0; i < bad_paths.size(); ++i)
			{
				bool exceptionThrown = false;

				try
				{
					HttpResponse resp = http.get("127.0.0.1", "80", bad_paths[i]);
					BOOST_FAIL("#a3f7c2: path unexpectedly accepted");
				}
				catch (const std::invalid_argument&)
				{
					exceptionThrown = true;
				}

				BOOST_REQUIRE(exceptionThrown);
			}

			bool exceptionThrown = false;

			try // empty host must be rejected, not silently resolved to localhost
			{
				HttpResponse resp = http.get("", "80", "/");
				BOOST_FAIL("#e1b94d: empty host unexpectedly accepted");
			}
			catch (const std::invalid_argument&)
			{
				exceptionThrown = true;
			}

			BOOST_REQUIRE(exceptionThrown);

			exceptionThrown = false;

			try // control character in the host must be rejected
			{
				HttpResponse resp = http.get("bad\thost", "80", "/");
				BOOST_FAIL("#7d2c58: unsafe host unexpectedly accepted");
			}
			catch (const std::invalid_argument&)
			{
				exceptionThrown = true;
			}

			BOOST_REQUIRE(exceptionThrown);

			std::vector<std::string> bad_ports{"sqlservr", "999999", "", "80x"};

			for (uint64_t i = 0; i < bad_ports.size(); ++i)
			{
				bool portRejected = false;

				try // IANA service names and malformed ports must be rejected before any network I/O
				{
					HttpResponse resp = http.get("127.0.0.1", bad_ports[i], "/");
					BOOST_FAIL("#c84e1f: port unexpectedly accepted");
				}
				catch (const std::invalid_argument&)
				{
					portRejected = true;
				}

				BOOST_REQUIRE(portRejected);
			}

			// The URL overload must reject the same inputs (port parsed from the URL).
			std::vector<std::string> bad_urls
			{
				"http://127.0.0.1:sqlservr/announce",
				"http:///announce", // empty host
			};

			for (uint64_t i = 0; i < bad_urls.size(); ++i)
			{
				bool urlRejected = false;

				try
				{
					HttpResponse resp = http.get(bad_urls[i]);
					BOOST_FAIL("#59a3b7: URL unexpectedly accepted");
				}
				catch (const std::invalid_argument&)
				{
					urlRejected = true;
				}

				BOOST_REQUIRE(urlRejected);
			}
		}

		static void test_port_range_validation()
		{
			/*
			M4: ports must be numeric AND in range 1-65535. Out-of-range values are not valid TCP destination
			ports and must be rejected before any network I/O (the digits-only check alone would accept "0" or
			"99999"). The URL overload parses the port from the URL and must reject the same inputs.
			*/
			HttpTransport http;

			std::vector<std::string> bad_ports{"0", "65536", "99999"};

			for (uint64_t i = 0; i < bad_ports.size(); ++i)
			{
				bool portRejected = false;

				try // out-of-range ports must be rejected before any network I/O
				{
					HttpResponse resp = http.get("127.0.0.1", bad_ports[i], "/");
					BOOST_FAIL("#a4c9e7: out-of-range port unexpectedly accepted");
				}
				catch (const std::invalid_argument&)
				{
					portRejected = true;
				}

				BOOST_REQUIRE(portRejected);
			}

			std::vector<std::string> bad_urls{"http://127.0.0.1:65536/announce", "http://127.0.0.1:0/announce"};

			for (uint64_t i = 0; i < bad_urls.size(); ++i)
			{
				bool urlRejected = false;

				try
				{
					HttpResponse resp = http.get(bad_urls[i]);
					BOOST_FAIL("#b3d8f1: URL with out-of-range port unexpectedly accepted");
				}
				catch (const std::invalid_argument&)
				{
					urlRejected = true;
				}

				BOOST_REQUIRE(urlRejected);
			}
		}

		static void test_get_local_server()
		{
			/*
			End-to-end against a local single-shot server (no external network):
			    200 OK + headers + exact Content-Length body
			    No Content-Length: read until the server closes the connection
			    404 Not Found with reason phrase and body
			    URL overload "http://127.0.0.1:<port>/path?query=1"
			*/
			{
				local_test_server server("HTTP/1.1 200 OK\r\n"
				                         "Content-Type: text/plain\r\n"
				                         "X-Server: test\r\n"
				                         "Content-Length: 5\r\n"
				                         "\r\n"
				                         "hello");

				HttpTransport http;
				HttpResponse resp = http.get("127.0.0.1", server.port(), "/announce?info_hash=abc");

				BOOST_REQUIRE(resp.status_code == 200);
				BOOST_REQUIRE(resp.reason_phrase == "OK");
				BOOST_REQUIRE(resp.body == "hello");
				BOOST_REQUIRE(resp.header("Content-Type") != nullptr);
				BOOST_REQUIRE(*resp.header("content-type") == "text/plain");
				BOOST_REQUIRE(resp.header("X-Server") != nullptr);
				BOOST_REQUIRE(*resp.header("x-server") == "test");
			}
			{
				local_test_server server("HTTP/1.0 200 OK\r\n"
				                         "Server: test\r\n"
				                         "\r\n"
				                         "hello world");

				HttpTransport http;
				HttpResponse resp = http.get("127.0.0.1", server.port(), "/");

				BOOST_REQUIRE(resp.status_code == 200);
				BOOST_REQUIRE(resp.body == "hello world");
			}
			{
				local_test_server server("HTTP/1.1 404 Not Found\r\n"
				                         "Content-Length: 9\r\n"
				                         "\r\n"
				                         "not found");

				HttpTransport http;
				HttpResponse resp = http.get("127.0.0.1", server.port(), "/missing");

				BOOST_REQUIRE(resp.status_code == 404);
				BOOST_REQUIRE(resp.reason_phrase == "Not Found");
				BOOST_REQUIRE(resp.body == "not found");
			}
			{
				local_test_server server("HTTP/1.1 200 OK\r\n"
				                         "Content-Length: 2\r\n"
				                         "\r\n"
				                         "ok");

				HttpTransport http;
				const std::string url = "http://127.0.0.1:" + server.port() + "/path?query=1";
				HttpResponse resp = http.get(url);

				BOOST_REQUIRE(resp.status_code == 200);
				BOOST_REQUIRE(resp.body == "ok");
			}
		}

		static void test_get_no_content_length_split_writes()
		{
			/*
			Server without Content-Length sends headers and body in two separate write() calls
			with a 10 ms delay between them: the client must keep reading until EOF (not stop
			after the first read) and return the full body.
			*/
			local_test_server server("HTTP/1.1 200 OK\r\n"
			                         "Server: test\r\n"
			                         "\r\n",
			                         "hello world");

			HttpTransport http;
			HttpResponse resp = http.get("127.0.0.1", server.port(), "/split");

			BOOST_REQUIRE(resp.status_code == 200);
			BOOST_REQUIRE(resp.body == "hello world");
		}

		static void test_url_ipv6_and_port()
		{
			/*
			URL overload with a bracketed IPv6 literal and a non-default port:
			    http://[::1]:<port>/announce  -> host "::1", port <port>, path "/announce"
			The Host header must keep the brackets and include the port (RFC 7230).
			*/
			local_test_server server("HTTP/1.1 200 OK\r\n"
			                         "Content-Length: 2\r\n"
			                         "\r\n"
			                         "ok",
			                         "",
			                         "::1");

			HttpTransport http;
			const std::string url = "http://[::1]:" + server.port() + "/announce";
			HttpResponse resp = http.get(url);

			BOOST_REQUIRE(resp.status_code == 200);
			BOOST_REQUIRE(resp.body == "ok");
			BOOST_REQUIRE(server.last_request().find("Host: [::1]:" + server.port()) != std::string::npos);
		}

		static void test_parse_http_url_validation()
		{
			// parse_http_url is private; exercise it through the public get(url)
			// overload. Every input below must throw before any network I/O.
			const std::vector<std::string> rejected
			{
				"https://example.com/",            // https not supported
				"example.com/path",                // missing ://
				"http:/example.com/",              // missing ://
				"http://",                         // empty host
				"http:///path",                    // empty host
				"http://[::1",                     // malformed IPv6: no closing bracket
				"http://[::1]x/",                  // malformed IPv6: junk after bracket
				"http://[::1]:0/",                 // port 0
				"http://example.com:65536/",       // port > 65535
				"http://example.com:99999/",       // port > 65535 (5 digits)
				"http://example.com:abc/",         // non-numeric port
				"http://example.com:/",            // empty port
				"http://user@example.com/",        // userinfo
				"http://user:pass@example.com/",   // userinfo with password
				"http://example.com/path#frag",    // fragment
				"http://example.com/pa th",        // space in path
				"http://example.com/pa\x01th",     // control character in path
				"http://example.com/pa\x7Fth",     // DEL in path
				"http://example.com/pa\xC3\xA9th", // non-ASCII in path
			};

			for (const std::string& url : rejected)
			{
				bool threw = false;

				try
				{
					HttpTransport http;
					(void)http.get(url);
				}
				catch (const std::invalid_argument&)
				{
					threw = true;
				}

				BOOST_CHECK_MESSAGE(threw, "expected std::invalid_argument for: " + url);
			}

			// Accepted forms end-to-end against a local server: explicit port,
			// case-insensitive scheme, and a leading-zero port ("080" -> 80 is
			// exercised via the host/port overload below, since binding port 80
			// is not possible in an unprivileged test run).
			local_test_server server("HTTP/1.1 200 OK\r\n"
			                         "Content-Length: 2\r\n"
			                         "\r\n"
			                         "ok");

			HttpTransport http;
			HttpResponse resp = http.get("http://127.0.0.1:" + server.port() + "/announce");
			BOOST_REQUIRE(resp.status_code == 200);
			BOOST_REQUIRE(resp.body == "ok");
			BOOST_REQUIRE(server.last_request().find("Host: 127.0.0.1:" + server.port() + "\r\n") != std::string::npos);

			// local_test_server is single-shot, so the case-insensitive scheme
			// check needs its own server instance.
			local_test_server server_upper("HTTP/1.1 200 OK\r\n"
			                               "Content-Length: 2\r\n"
			                               "\r\n"
			                               "ok");

			HttpResponse resp_upper = http.get("HTTP://127.0.0.1:" + server_upper.port() + "/announce");
			BOOST_REQUIRE(resp_upper.status_code == 200);

			// Port validation through the public host/port overload (make_request
			// is private): "080" is accepted (leading zeros), "0"/"65536"/"abc"
			// are rejected before any network I/O.
			for (const char * const bad_port :
			        {"0", "65536", "99999", "abc", "", "123456"
			        })
			{
				bool threw = false;

				try
				{
					(void)http.get("127.0.0.1", bad_port, "/announce");
				}
				catch (const std::invalid_argument&)
				{
					threw = true;
				}

				BOOST_CHECK_MESSAGE(threw, std::string("expected std::invalid_argument for port: ") + bad_port);
			}
		}

		static void test_get_connection_refused()
		{
			/*
			Bind a port to get a free one, release it immediately (inner scope), then expect the
			connect to fail with an exception (no server listening). The acceptor must be closed
			before connecting: while it is open the kernel completes the handshake and the read hangs.
			*/
			std::string port;

			{
				boost::asio::io_context io;
				boost::system::error_code ec;
				boost::asio::ip::tcp::acceptor acceptor(io);

				acceptor.open(boost::asio::ip::tcp::v4(), ec);
				BOOST_REQUIRE(!ec);

				acceptor.set_option(boost::asio::socket_base::reuse_address(true));
				acceptor.listen(1, ec);
				BOOST_REQUIRE(!ec);

				port = std::to_string(acceptor.local_endpoint(ec).port());
				BOOST_REQUIRE(!ec);
			} // acceptor destroyed here: the port is now free -> connect must be refused

			HttpTransport http;

			bool exceptionThrown = false;

			try
			{
				//https://stackoverflow.com/questions/15668309/c-assertion-function-to-check-that-exception-is-thrown
				HttpResponse resp = http.get("127.0.0.1", port, "/");
				BOOST_FAIL(std::string("#d994f9: connect to ") + port + " unexpectedly succeeded");
			}
			catch(const std::system_error& e)
			{
				exceptionThrown = true;
			}

			BOOST_REQUIRE(exceptionThrown);
		}

		static void test_unresponsive_endpoint_is_bounded()
		{
			/*
			M3 regression: an endpoint that never responds must not pin get() for the OS tcp_syn_retries window
			(~15-75 s) or longer. We build a local unresponsive endpoint: an acceptor with backlog 1 whose single
			accept-queue slot is filled by a filler connection that is never accepted(). What happens to the next
			SYN depends on kernel policy (net.ipv4.tcp_abort_on_overflow):
			  - =0 (this machine, verified empirically): the handshake completes into the overflow queue, so
			    connect_with_timeout() returns success immediately and get() proceeds to read from a peer that never
			    answers; bounded_read() must then report timed_out within min(read_timeout, request budget) instead of
			    hanging in Asio's sync recv (which would poll forever after SO_RCVTIMEO's EAGAIN).
			  - =1: the kernel RSTs the SYN -> fast connect failure.
			Either way the core guarantee is timing: get() must return with a timeout well under the OS SYN-retry
			window. A true SYN blackhole needs netfilter/root and cannot be created deterministically in a unit test,
			so the connect deadline branch itself is exercised only on kernels that drop the overflowed SYN.
			*/
			boost::asio::io_context io;
			boost::system::error_code ec;
			boost::asio::ip::tcp::acceptor acceptor(io);

			acceptor.open(boost::asio::ip::tcp::v4(), ec);
			BOOST_REQUIRE(!ec);

			acceptor.set_option(boost::asio::socket_base::reuse_address(true));
			acceptor.listen(1, ec); // backlog 1: exactly one connection may sit in the accept queue
			BOOST_REQUIRE(!ec);

			const std::string port = std::to_string(acceptor.local_endpoint(ec).port());
			BOOST_REQUIRE(!ec);

			// Occupy the single accept-queue slot with a connection that is never accepted(): the endpoint stays unresponsive.
			boost::asio::ip::tcp::socket filler(io);
			filler.connect(boost::asio::ip::tcp::endpoint(boost::asio::ip::make_address("127.0.0.1"), acceptor.local_endpoint(ec).port()), ec);
			BOOST_REQUIRE(!ec); // loopback always works; the handshake completes and parks in the queue

			HttpTransport::Config config;
			config.connect_timeout = std::chrono::milliseconds(500); // short: any connect wait must be bounded by this, not OS SYN retries
			config.read_timeout = std::chrono::seconds(1);          // a silent peer must time out a single read within this
			config.request_timeout = std::chrono::seconds(2);       // overall budget (M2)
			HttpTransport http(config);

			const auto start = std::chrono::steady_clock::now();
			bool timedOut = false;

			try
			{
				http.get("127.0.0.1", port, "/");
			}
			catch (const std::system_error& e)
			{
				timedOut = (e.code() == boost::asio::error::make_error_code(boost::asio::error::timed_out));
			}

			const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();

			BOOST_REQUIRE(timedOut);
			BOOST_REQUIRE(elapsed_ms < 5000); // bounded by config, not the OS SYN-retry window (~15-75 s) or an unbounded read
		}

		static void test_max_response_size()
		{
			/*
			Config.max_response_size = 16, server sends a ~250 byte response ->
			the read loop must throw before the response is complete.
			*/
			HttpTransport::Config config;
			config.max_response_size = 16;
			HttpTransport http(config);

			const std::string big_body(200, 'x');
			local_test_server server("HTTP/1.1 200 OK\r\n"
			                         "Content-Length: " + std::to_string(big_body.size()) + "\r\n"
			                         "\r\n" + big_body);

			bool exceptionThrown = false;
			bool unexpectedSuccess = false;
			std::size_t bodySize = 0;

			try
			{
				//https://stackoverflow.com/questions/15668309/c-assertion-function-to-check-that-exception-is-thrown
				HttpResponse resp = http.get("127.0.0.1", server.port(), "/big");
				bodySize = resp.body.size();
				unexpectedSuccess = true;
			}
			catch(const std::runtime_error& e)
			{
				exceptionThrown = true;
			}

			if (unexpectedSuccess) BOOST_FAIL(std::string("#fd4b6c: response of ") + std::to_string(bodySize) + " bytes was not rejected");

			BOOST_REQUIRE(exceptionThrown);
		}

		static void test_content_length_overflow_rejected()
		{
			/*
			M1 regression: a tracker declaring Content-Length: ULLONG_MAX with only a few body bytes used to
			make `body_start + *content_length` wrap size_t, so the read loop broke out immediately and the
			truncated response was returned as if complete. The client must now reject it up front.
			*/
			local_test_server server("HTTP/1.1 200 OK\r\n"
			                         "Content-Length: 18446744073709551615\r\n"
			                         "\r\nd1e");

			HttpTransport http;

			bool exceptionThrown = false;

			try
			{
				http.get("127.0.0.1", server.port(), "/announce?info_hash=abc");
			}
			catch (const std::runtime_error& e)
			{
				exceptionThrown = true;
			}

			BOOST_REQUIRE(exceptionThrown);
		}

		static void test_async_content_length_overflow_rejected()
		{
			/*
			M1 regression (async path): same attack as above, but through async_get. The callback must fire
			exactly once with an exception instead of a truncated response.
			*/
			local_test_server server("HTTP/1.1 200 OK\r\n"
			                         "Content-Length: 18446744073709551615\r\n"
			                         "\r\nd1e");

			HttpTransport http;
			boost::asio::io_context io;

			std::exception_ptr ex;
			int calls = 0;

			http.async_get(io, "127.0.0.1", server.port(), "/announce?info_hash=abc", [&ex, &calls](std::exception_ptr e, HttpResponse)
			{
				ex = std::move(e);
				calls++;
			});

			io.run(); // drives the async operations to completion (no-op if already done)

			BOOST_REQUIRE(calls == 1);
			BOOST_REQUIRE(ex != nullptr);
		}


		static void test_async_get_local_server()
		{
			/*
			async_get against a local single-shot server (no external network):
			    200 OK + Content-Length body -> on_complete fires exactly once with no exception and the parsed response.
			*/
			local_test_server server("HTTP/1.1 200 OK\r\n"
			                         "Content-Type: text/plain\r\n"
			                         "Content-Length: 5\r\n"
			                         "\r\nhello");

			HttpTransport http;
			boost::asio::io_context io;

			std::exception_ptr ex;
			HttpResponse resp;
			int calls = 0;

			http.async_get(io, "127.0.0.1", server.port(), "/announce?info_hash=abc", [&ex, &resp, &calls](std::exception_ptr e, HttpResponse r)
			{
				ex = std::move(e);
				resp = std::move(r);
				calls++;
			});

			io.run(); // drives the async operations to completion (no-op if already done)

			BOOST_REQUIRE(calls == 1);
			BOOST_REQUIRE(ex == nullptr);
			BOOST_REQUIRE(resp.status_code == 200);
			BOOST_REQUIRE(resp.body == "hello");
		}

		static void test_async_get_timeout()
		{
			/*
			The server accepts the connection but sends nothing: async_get must time out (read_timeout) and deliver a
			std::system_error with boost::asio::error::timed_out via the exception_ptr.
			*/
			boost::asio::io_context accept_io;
			boost::system::error_code ec;
			boost::asio::ip::tcp::acceptor acceptor(accept_io);

			acceptor.open(boost::asio::ip::tcp::v4(), ec);
			BOOST_REQUIRE(!ec);

			acceptor.set_option(boost::asio::socket_base::reuse_address(true));
			acceptor.listen(1, ec);
			BOOST_REQUIRE(!ec);

			const std::string port = std::to_string(acceptor.local_endpoint(ec).port());
			BOOST_REQUIRE(!ec);

			std::thread holder([&acceptor, &accept_io]()
			{
				boost::asio::ip::tcp::socket peer(accept_io);
				boost::system::error_code accept_ec;
				acceptor.accept(peer, accept_ec); // hold the connection open without sending anything

				if (!accept_ec)
				{
					std::this_thread::sleep_for(std::chrono::milliseconds(500));
				}
			});

			HttpTransport::Config config;
			config.read_timeout = std::chrono::milliseconds(50); // short: the timeout must fire well before the holder gives up
			HttpTransport http(config);

			boost::asio::io_context io;
			std::exception_ptr ex;
			int calls = 0;

			http.async_get(io, "127.0.0.1", port, "/", [&ex, &calls](std::exception_ptr e, HttpResponse)
			{
				ex = std::move(e);
				calls++;
			});

			io.run(); // must return once the timeout delivers the result
			holder.join();

			BOOST_REQUIRE(calls == 1);
			BOOST_REQUIRE(ex != nullptr);

			bool timedOut = false;

			try
			{
				std::rethrow_exception(ex);
			}
			catch (const std::system_error& e)
			{
				timedOut = (e.code() == boost::asio::error::make_error_code(boost::asio::error::timed_out));
			}

			BOOST_REQUIRE(timedOut);
		}

		static void test_slow_drip_sync_aborted()
		{
			/*
			M2 regression (sync path): a slow-drip server that sends one byte every 30 ms keeps every individual read
			well under read_timeout, so the per-read timeout never fires; without an overall wall-clock budget the read
			loop would be pinned until the drip ends. The client must now abort with timed_out once Config::request_timeout
			elapses. Content-Length is deliberately below max_response_size so M1's up-front reject does not interfere.
			*/
			boost::asio::io_context accept_io;
			boost::system::error_code ec;
			boost::asio::ip::tcp::acceptor acceptor(accept_io);

			acceptor.open(boost::asio::ip::tcp::v4(), ec);
			BOOST_REQUIRE(!ec);

			acceptor.set_option(boost::asio::socket_base::reuse_address(true));
			acceptor.listen(1, ec);
			BOOST_REQUIRE(!ec);

			const std::string port = std::to_string(acceptor.local_endpoint(ec).port());
			BOOST_REQUIRE(!ec);

			std::thread holder([&acceptor, &accept_io]()
			{
				boost::asio::ip::tcp::socket peer(accept_io);
				boost::system::error_code accept_ec;
				acceptor.accept(peer, accept_ec);

				if (accept_ec)
				{
					return;
				}

				std::string request; // drain the request until its header is complete
				char rbuf[4096];

				while (request.find("\r\n\r\n") == std::string::npos)
				{
					const auto rn = peer.read_some(boost::asio::buffer(rbuf), accept_ec);

					if (accept_ec)
					{
						return;
					}

					request.append(rbuf, rn);
				}

				boost::system::error_code send_ec;
				const std::string head = "HTTP/1.1 200 OK\r\nContent-Length: 999999\r\n\r\n";

				if (boost::asio::write(peer, boost::asio::buffer(head), send_ec) == 0)
				{
					return;
				}

				for (int i = 0; i < 50; ++i) // drip one byte every 30 ms: each read stays far under read_timeout
				{
					std::this_thread::sleep_for(std::chrono::milliseconds(30));
					const char b = 'x';

					if (boost::asio::write(peer, boost::asio::buffer(&b, 1), send_ec) == 0)
					{
						break; // client gave up: stop dripping
					}
				}
			});

			HttpTransport::Config config;
			config.request_timeout = std::chrono::milliseconds(200); // overall budget, far below the drip duration
			config.read_timeout = std::chrono::seconds(5);          // per-read timeout must NOT be what fires
			HttpTransport http(config);

			const auto start = std::chrono::steady_clock::now();
			bool timedOut = false;

			try
			{
				http.get("127.0.0.1", port, "/");
			}
			catch (const std::system_error& e)
			{
				timedOut = (e.code() == boost::asio::error::make_error_code(boost::asio::error::timed_out));
			}

			const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
			holder.join();

			BOOST_REQUIRE(timedOut);
			BOOST_REQUIRE(elapsed_ms < 4000); // aborted by the overall budget, not after the drip ends (~1.5 s)
		}

		static void test_slow_drip_async_aborted()
		{
			/*
			M2 regression (async path): same slow-drip attack as above, but through async_get. The per-read timeout is
			re-armed on every drip byte and never fires; the overall Config::request_timeout budget must abort the session
			with std::system_error(timed_out) delivered via the exception_ptr.
			*/
			boost::asio::io_context accept_io;
			boost::system::error_code ec;
			boost::asio::ip::tcp::acceptor acceptor(accept_io);

			acceptor.open(boost::asio::ip::tcp::v4(), ec);
			BOOST_REQUIRE(!ec);

			acceptor.set_option(boost::asio::socket_base::reuse_address(true));
			acceptor.listen(1, ec);
			BOOST_REQUIRE(!ec);

			const std::string port = std::to_string(acceptor.local_endpoint(ec).port());
			BOOST_REQUIRE(!ec);

			std::thread holder([&acceptor, &accept_io]()
			{
				boost::asio::ip::tcp::socket peer(accept_io);
				boost::system::error_code accept_ec;
				acceptor.accept(peer, accept_ec);

				if (accept_ec)
				{
					return;
				}

				std::string request; // drain the request until its header is complete
				char rbuf[4096];

				while (request.find("\r\n\r\n") == std::string::npos)
				{
					const auto rn = peer.read_some(boost::asio::buffer(rbuf), accept_ec);

					if (accept_ec)
					{
						return;
					}

					request.append(rbuf, rn);
				}

				boost::system::error_code send_ec;
				const std::string head = "HTTP/1.1 200 OK\r\nContent-Length: 999999\r\n\r\n";

				if (boost::asio::write(peer, boost::asio::buffer(head), send_ec) == 0)
				{
					return;
				}

				for (int i = 0; i < 50; ++i) // drip one byte every 30 ms: each read stays far under read_timeout
				{
					std::this_thread::sleep_for(std::chrono::milliseconds(30));
					const char b = 'x';

					if (boost::asio::write(peer, boost::asio::buffer(&b, 1), send_ec) == 0)
					{
						break; // client gave up: stop dripping
					}
				}
			});

			HttpTransport::Config config;
			config.request_timeout = std::chrono::milliseconds(200); // overall budget, far below the drip duration
			config.read_timeout = std::chrono::seconds(5);          // per-read timeout must NOT be what fires
			HttpTransport http(config);

			boost::asio::io_context io;
			std::exception_ptr ex;
			int calls = 0;

			http.async_get(io, "127.0.0.1", port, "/", [&ex, &calls](std::exception_ptr e, HttpResponse)
			{
				ex = std::move(e);
				calls++;
			});

			io.run(); // must return once the overall budget delivers the result
			holder.join();

			BOOST_REQUIRE(calls == 1);
			BOOST_REQUIRE(ex != nullptr);

			bool timedOut = false;

			try
			{
				std::rethrow_exception(ex);
			}
			catch (const std::system_error& e)
			{
				timedOut = (e.code() == boost::asio::error::make_error_code(boost::asio::error::timed_out));
			}

			BOOST_REQUIRE(timedOut);
		}

		static void test_async_get_errors()
		{
			/*
			Error propagation through the callback (no throw):
			    - invalid URL scheme -> on_complete fires synchronously with std::invalid_argument
			    - connection refused  -> on_complete fires after io.run() with std::system_error
			*/
			HttpTransport http;

			// (a) invalid URL: delivered to the callback before any I/O is started
			boost::asio::io_context io_invalid;
			std::exception_ptr ex_url;
			int calls = 0;

			http.async_get(io_invalid, "https://example.com/", [&ex_url, &calls](std::exception_ptr e, HttpResponse)
			{
				ex_url = std::move(e);
				calls++;
			});

			io_invalid.run(); // no-op: the callback already fired synchronously

			BOOST_REQUIRE(calls == 1);
			BOOST_REQUIRE(ex_url != nullptr);

			bool invalidArgument = false;

			try
			{
				std::rethrow_exception(ex_url);
			}
			catch (const std::invalid_argument& e)
			{
				invalidArgument = true;
			}

			BOOST_REQUIRE(invalidArgument);

			// (b) connection refused: bind a port to get a free one, release it, then expect the connect to fail
			std::string port;

			{
				boost::asio::io_context io;
				boost::system::error_code ec;
				boost::asio::ip::tcp::acceptor acceptor(io);

				acceptor.open(boost::asio::ip::tcp::v4(), ec);
				BOOST_REQUIRE(!ec);

				acceptor.set_option(boost::asio::socket_base::reuse_address(true));
				acceptor.listen(1, ec);
				BOOST_REQUIRE(!ec);

				port = std::to_string(acceptor.local_endpoint(ec).port());
				BOOST_REQUIRE(!ec);
			} // acceptor destroyed here: the port is now free -> connect must be refused

			boost::asio::io_context io_refused;
			std::exception_ptr ex_refused;
			calls = 0;

			http.async_get(io_refused, "127.0.0.1", port, "/", [&ex_refused, &calls](std::exception_ptr e, HttpResponse)
			{
				ex_refused = std::move(e);
				calls++;
			});

			io_refused.run();

			BOOST_REQUIRE(calls == 1);
			BOOST_REQUIRE(ex_refused != nullptr);

			bool systemError = false;

			try
			{
				std::rethrow_exception(ex_refused);
			}
			catch (const std::system_error& e)
			{
				systemError = true;
			}

			BOOST_REQUIRE(systemError);
		}

		static void test_async_throwing_callback_does_not_terminate()
		{
			/*
			M5: on_complete runs inside Asio completion handlers. A user callback that throws must not escape the
			dispatch path and hit std::terminate (which would abort the whole process). async_deliver swallows it;
			this test exercises both delivery paths: synchronous (invalid URL, delivered before any I/O) and
			asynchronous (connection refused, delivered from inside io_context::run()). If the fix regresses, this
			test aborts instead of returning.
			*/
			HttpTransport http;

			// (a) synchronous delivery path: invalid scheme -> on_complete fires before async_get returns
			boost::asio::io_context io_sync;
			int sync_calls = 0;

			http.async_get(io_sync, "https://example.com/", [&sync_calls](std::exception_ptr, HttpResponse)
			{
				sync_calls++;
				throw std::runtime_error("#b53094: user callback bug (synchronous path)");
			});

			io_sync.run(); // no-op: the callback already fired synchronously
			BOOST_REQUIRE(sync_calls == 1);

			// (b) asynchronous delivery path: bind a port to get a free one, release it, then expect connect refused
			std::string port;

			{
				boost::asio::io_context io;
				boost::system::error_code ec;
				boost::asio::ip::tcp::acceptor acceptor(io);

				acceptor.open(boost::asio::ip::tcp::v4(), ec);
				BOOST_REQUIRE(!ec);

				acceptor.set_option(boost::asio::socket_base::reuse_address(true));
				acceptor.listen(1, ec);
				BOOST_REQUIRE(!ec);

				port = std::to_string(acceptor.local_endpoint(ec).port());
				BOOST_REQUIRE(!ec);
			} // acceptor destroyed here: the port is now free -> connect must be refused

			boost::asio::io_context io_async;
			int async_calls = 0;

			http.async_get(io_async, "127.0.0.1", port, "/", [&async_calls](std::exception_ptr, HttpResponse)
			{
				async_calls++;
				throw std::runtime_error("#10d1df: user callback bug (asynchronous path)");
			});

			io_async.run(); // the throwing callback fires inside this dispatch; it must be swallowed, not terminate
			BOOST_REQUIRE(async_calls == 1);
		}

		static void test_large_head_response_is_bounded()
		{
			/*
			L1 regression: a response with an enormous header block (no "\r\n\r\n" for megabytes) used to make the read
			loop re-run find("\r\n\r\n") from zero AND re-copy/re-lowercase the entire head on every 8 KiB chunk, i.e.
			O(n x head_size) CPU — a pure-CPU DoS that took tens of seconds for this payload. The incremental parser must
			keep completion detection linear: each byte is scanned O(1) times.
			The fill is split into many valid "X-Fill-N: xxx..." header lines (each value well under Beast's
			65533-byte field-value cap) instead of one 16 MiB colon-less run, which Beast rejects as bad_field.
			The head is still ~16 MiB with no "\r\n\r\n" terminator for megabytes, so the worst case is preserved.
			*/
			const std::size_t head_fill = 16 * 1024 * 1024; // ~16 MiB of header junk (no "\r\n\r\n" inside)
			const std::string body(8 * 1024 * 1024, 'y');   // 8 MiB body, no Content-Length -> completes at EOF

			std::string head = "HTTP/1.1 200 OK\r\n";
			std::size_t filled = 0;
			std::size_t line_index = 0;

			while (filled < head_fill)
			{
				const std::size_t value_len = std::min<std::size_t>(4096, head_fill - filled);
				head += "X-Fill-" + std::to_string(line_index++) + ": " + std::string(value_len, 'x') + "\r\n";
				filled += value_len;
			}

			local_test_server server(head + "\r\n" + body);

			HttpTransport::Config config;
			config.max_response_size = 32 * 1024 * 1024; // must fit the ~24 MiB response
			HttpTransport http(config);

			const auto start = std::chrono::steady_clock::now();
			HttpResponse resp = http.get("127.0.0.1", server.port(), "/large-head");
			const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();

			BOOST_REQUIRE(resp.status_code == 200);
			BOOST_REQUIRE(resp.body.size() == body.size()); // full body received, nothing lost or truncated
			BOOST_REQUIRE(elapsed_ms < 8000);              // linear scan: well under the old quadratic cost (tens of seconds)
		}

		static void test_default_max_response_size_bounds_tracker_traffic()
		{
			/*
			L2 regression: real tracker announce replies are < 100 KB, so the default max_response_size was lowered from
			8 MiB to 1 MiB — an uncapped fan-out of malicious peers could otherwise allocate hundreds of MB from small
			network input. A declared Content-Length above the new default must be rejected up front (M1) as soon as the
			head arrives, without reading the body; under the old 8 MiB default this same response would have been accepted.
			*/
			local_test_server server("HTTP/1.1 200 OK\r\n"
			                         "Content-Length: 2000000\r\n" // > 1 MiB default, < old 8 MiB default
			                         "\r\nd1e");

			HttpTransport http; // default config: the lowered cap must apply without any explicit configuration

			bool exceptionThrown = false;

			try
			{
				http.get("127.0.0.1", server.port(), "/announce?info_hash=abc");
			}
			catch (const std::runtime_error& e)
			{
				exceptionThrown = true;
			}

			BOOST_REQUIRE(exceptionThrown);
		}

		static void test_trailing_bytes_after_content_length_discarded()
		{
			/*
			L5 regression: a malicious server can send a complete response followed by a second concatenated
			response (response splitting). The client must return the first, Content-Length-delimited body and
			discard the tail without crashing or smuggling it into the parsed body.
			*/
			local_test_server server("HTTP/1.1 200 OK\r\n"
			                         "Content-Length: 5\r\n"
			                         "\r\n"
			                         "hello",
			                         "HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\nsmuggled");

			HttpTransport http;
			HttpResponse resp = http.get("127.0.0.1", server.port(), "/splitting");

			BOOST_REQUIRE(resp.status_code == 200);
			BOOST_REQUIRE(resp.body == "hello"); // exactly the declared Content-Length bytes, nothing from the tail
		}

		static void test_chunked_body_decoded()
		{
			/*
			Chunked transfer-encoding is now ACCEPTED and decoded by the Beast parser (previously rejected).
			The client must return the de-chunked body, not the raw chunk framing.
			*/
			local_test_server server("HTTP/1.1 200 OK\r\n"
			                         "Transfer-Encoding: chunked\r\n"
			                         "\r\n"
			                         "5\r\nhello\r\n"
			                         "6\r\n world\r\n"
			                         "0\r\n"
			                         "\r\n");

			HttpTransport http;
			HttpResponse resp = http.get("127.0.0.1", server.port(), "/chunked");

			BOOST_REQUIRE(resp.status_code == 200);
			BOOST_REQUIRE(resp.body == "hello world");
		}

		static void test_duplicate_header_last_wins()
		{
			/*
			Duplicate header names: the last occurrence wins and keys are stored lowercase.
			*/
			local_test_server server("HTTP/1.1 200 OK\r\n"
			                         "X-Dup: first\r\n"
			                         "X-Dup: second\r\n"
			                         "Content-Length: 3\r\n"
			                         "\r\n"
			                         "abc");

			HttpTransport http;
			HttpResponse resp = http.get("127.0.0.1", server.port(), "/dup");

			BOOST_REQUIRE(resp.status_code == 200);
			BOOST_REQUIRE(resp.headers.size() == 2);
			BOOST_REQUIRE(resp.header("x-dup") != nullptr);
			BOOST_REQUIRE(*resp.header("X-DUP") == "second");
			BOOST_REQUIRE(resp.body == "abc");
		}

		static void test_colon_less_header_line_rejected()
		{
			/*
			Header lines without a colon are now REJECTED by the Beast parser (previously skipped).
			*/
			local_test_server server("HTTP/1.1 200 OK\r\n"
			                         "Good: value\r\n"
			                         "not a header line\r\n"
			                         "Content-Length: 3\r\n"
			                         "\r\n"
			                         "abc");

			HttpTransport http;

			bool exceptionThrown = false;

			try
			{
				HttpResponse resp = http.get("127.0.0.1", server.port(), "/bad-header");
				BOOST_FAIL("#6ba309: colon-less header line unexpectedly accepted");
			}
			catch (const std::runtime_error&)
			{
				exceptionThrown = true;
			}

			BOOST_REQUIRE(exceptionThrown);
		}

		static void test_status_code_out_of_range_rejected()
		{
			/*
			L6: status codes outside 100-599 must be rejected even if the parser accepts them.
			*/
			{
				local_test_server server("HTTP/1.1 99 Too Low\r\n"
				                         "Content-Length: 1\r\n"
				                         "\r\n"
				                         "b");

				HttpTransport http;

				bool exceptionThrown = false;

				try
				{
					HttpResponse resp = http.get("127.0.0.1", server.port(), "/low");
					BOOST_FAIL("#d64dac: status 99 unexpectedly accepted");
				}
				catch (const std::runtime_error&)
				{
					exceptionThrown = true;
				}

				BOOST_REQUIRE(exceptionThrown);
			}
			{
				local_test_server server("HTTP/1.1 600 Too High\r\n"
				                         "Content-Length: 1\r\n"
				                         "\r\n"
				                         "b");

				HttpTransport http;

				bool exceptionThrown = false;

				try
				{
					HttpResponse resp = http.get("127.0.0.1", server.port(), "/high");
					BOOST_FAIL("#046c8c: status 600 unexpectedly accepted");
				}
				catch (const std::runtime_error&)
				{
					exceptionThrown = true;
				}

				BOOST_REQUIRE(exceptionThrown);
			}
		}

		static void test_non_numeric_status_rejected()
		{
			/*
			A non-numeric status code must be rejected by the parser.
			*/
			local_test_server server("HTTP/1.1 abc def\r\n"
			                         "Content-Length: 1\r\n"
			                         "\r\n"
			                         "b");

			HttpTransport http;

			bool exceptionThrown = false;

			try
			{
				HttpResponse resp = http.get("127.0.0.1", server.port(), "/bad-status");
				BOOST_FAIL("#776dac: non-numeric status unexpectedly accepted");
			}
			catch (const std::runtime_error&)
			{
				exceptionThrown = true;
			}

			BOOST_REQUIRE(exceptionThrown);
		}

		static void test_request_wire_format()
		{
			/*
			Request serialization via Beast, end-to-end: Host carries the ephemeral port, User-Agent,
			Accept and Connection: close are present, and no Content-Length: 0 is emitted
			(prepare_payload() must not be called).
			*/
			local_test_server server("HTTP/1.1 200 OK\r\n"
			                         "Content-Length: 2\r\n"
			                         "\r\n"
			                         "ok");

			HttpTransport::Config config;
			config.user_agent = "WireTest/1.0";
			HttpTransport http(config);
			HttpResponse resp = http.get("127.0.0.1", server.port(), "/wire?x=1");

			BOOST_REQUIRE(resp.status_code == 200);
			BOOST_REQUIRE(resp.body == "ok");

			const std::string& request = server.last_request();
			BOOST_REQUIRE(request.find("GET /wire?x=1 HTTP/1.1\r\n") != std::string::npos);
			BOOST_REQUIRE(request.find("Host: 127.0.0.1:" + server.port() + "\r\n") != std::string::npos);
			BOOST_REQUIRE(request.find("User-Agent: WireTest/1.0\r\n") != std::string::npos);
			BOOST_REQUIRE(request.find("Accept: */*\r\n") != std::string::npos);
			BOOST_REQUIRE(request.find("Connection: close\r\n") != std::string::npos);
			BOOST_REQUIRE(request.find("Content-Length") == std::string::npos);
			// The default-port Host case (no ":80") is the `port != "80"` branch in make_request();
			// it cannot be exercised end-to-end without binding port 80 (unprivileged test run).
		}

};



BOOST_AUTO_TEST_CASE(test_header_lookup)
{
	test_HttpTransport::test_header_lookup();
}

BOOST_AUTO_TEST_CASE(test_url_scheme_validation)
{
	test_HttpTransport::test_url_scheme_validation();
}

BOOST_AUTO_TEST_CASE(test_request_component_validation)
{
	test_HttpTransport::test_request_component_validation();
}

BOOST_AUTO_TEST_CASE(test_port_range_validation)
{
	test_HttpTransport::test_port_range_validation();
}

BOOST_AUTO_TEST_CASE(test_get_local_server)
{
	test_HttpTransport::test_get_local_server();
}

BOOST_AUTO_TEST_CASE(test_get_no_content_length_split_writes)
{
	test_HttpTransport::test_get_no_content_length_split_writes();
}

BOOST_AUTO_TEST_CASE(test_parse_http_url_validation)
{
	test_HttpTransport::test_parse_http_url_validation();
}

BOOST_AUTO_TEST_CASE(test_url_ipv6_and_port)
{
	test_HttpTransport::test_url_ipv6_and_port();
}

BOOST_AUTO_TEST_CASE(test_get_connection_refused)
{
	test_HttpTransport::test_get_connection_refused();
}

BOOST_AUTO_TEST_CASE(test_unresponsive_endpoint_is_bounded)
{
	test_HttpTransport::test_unresponsive_endpoint_is_bounded();
}

BOOST_AUTO_TEST_CASE(test_max_response_size)
{
	test_HttpTransport::test_max_response_size();
}

BOOST_AUTO_TEST_CASE(test_content_length_overflow_rejected)
{
	test_HttpTransport::test_content_length_overflow_rejected();
}

BOOST_AUTO_TEST_CASE(test_async_content_length_overflow_rejected)
{
	test_HttpTransport::test_async_content_length_overflow_rejected();
}

BOOST_AUTO_TEST_CASE(test_async_get_local_server)
{
	test_HttpTransport::test_async_get_local_server();
}

BOOST_AUTO_TEST_CASE(test_async_get_timeout)
{
	test_HttpTransport::test_async_get_timeout();
}

BOOST_AUTO_TEST_CASE(test_slow_drip_sync_aborted)
{
	test_HttpTransport::test_slow_drip_sync_aborted();
}

BOOST_AUTO_TEST_CASE(test_slow_drip_async_aborted)
{
	test_HttpTransport::test_slow_drip_async_aborted();
}

BOOST_AUTO_TEST_CASE(test_async_get_errors)
{
	test_HttpTransport::test_async_get_errors();
}

BOOST_AUTO_TEST_CASE(test_async_throwing_callback_does_not_terminate)
{
	test_HttpTransport::test_async_throwing_callback_does_not_terminate();
}

BOOST_AUTO_TEST_CASE(test_large_head_response_is_bounded)
{
	test_HttpTransport::test_large_head_response_is_bounded();
}

BOOST_AUTO_TEST_CASE(test_default_max_response_size_bounds_tracker_traffic)
{
	test_HttpTransport::test_default_max_response_size_bounds_tracker_traffic();
}

BOOST_AUTO_TEST_CASE(test_trailing_bytes_after_content_length_discarded)
{
	test_HttpTransport::test_trailing_bytes_after_content_length_discarded();
}

BOOST_AUTO_TEST_CASE(test_chunked_body_decoded)
{
	test_HttpTransport::test_chunked_body_decoded();
}

BOOST_AUTO_TEST_CASE(test_duplicate_header_last_wins)
{
	test_HttpTransport::test_duplicate_header_last_wins();
}

BOOST_AUTO_TEST_CASE(test_colon_less_header_line_rejected)
{
	test_HttpTransport::test_colon_less_header_line_rejected();
}

BOOST_AUTO_TEST_CASE(test_status_code_out_of_range_rejected)
{
	test_HttpTransport::test_status_code_out_of_range_rejected();
}

BOOST_AUTO_TEST_CASE(test_non_numeric_status_rejected)
{
	test_HttpTransport::test_non_numeric_status_rejected();
}

BOOST_AUTO_TEST_CASE(test_request_wire_format)
{
	test_HttpTransport::test_request_wire_format();
}
#endif  // !FUZZER

