#ifndef HTTP_TRANSPORT_HPP
#define HTTP_TRANSPORT_HPP

/*
HttpTransport - generic, reusable synchronous HTTP client (phase 2, plan step 1 in phase2.cpp).

Responsibilities (no knowledge of BitTorrent at all):
    - DNS resolve -> connect (try each endpoint) -> send request -> read full response
    - parses the HTTP status line + headers with Boost.Beast (incremental parser)
    - returns body bytes
    - connect/read/write are each bounded by Asio timer deadlines (Config::connect_timeout /
      Config::read_timeout); the whole request is additionally bounded by Config::request_timeout as an overall
      wall-clock budget (M2), plus a max-response-size guard. The synchronous get() overload is implemented on top
      of the portable async_get() path (L3), so the same bounds hold on every platform.

Header-only: all definitions are inline. Built on Boost.Asio (already used in exp_boost_asio.cpp).

Usage:
    HttpTransport http;
    auto resp = http.get("tracker.opentrackr.org", "80", "/announce?info_hash=...");
    // or with a full URL:
    auto resp2 = http.get("http://example.com/path?query=1");
*/

#include "Logging.hpp"

#include <boost/algorithm/string.hpp>
#include <boost/asio.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/http/empty_body.hpp>
#include <boost/beast/http/parser.hpp>
#include <boost/beast/http/serializer.hpp>
#include <boost/beast/http/string_body.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstring>
#include <exception>
#include <iostream> // M5: report a swallowed user-callback exception on stderr
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace
{
std::string to_lower(std::string s)
{
	// ASCII-only use (scheme and header names); boost::algorithm::to_lower
	// lowercases in place and leaves non-ASCII bytes untouched.
	boost::algorithm::to_lower(s);
	return s;
}

// H1: request components come from the .torrent (attacker-controlled) and are spliced verbatim into the
// wire request. Reject anything that could inject headers or split the request: control characters, DEL,
// space and non-ASCII bytes are all forbidden in a path/query by RFC 3986 §2.2 (they must be percent-encoded).
bool is_safe_request_component(const std::string& s)
{
	return std::none_of(s.begin(), s.end(), [](char ch)
	{
		const unsigned char c = static_cast<unsigned char>(ch);
		return c < 0x21 || c > 0x7E; // no control chars, no DEL, no space, ASCII only
	});
}

// H1: host must be a non-empty hostname or IPv6 literal with no whitespace/control bytes (RFC 3986 reg-name /
// IPv6address). Rejecting empty hosts also prevents getaddrinfo from silently resolving to localhost.
bool is_safe_host(const std::string& host)
{
	if (host.empty())
	{
		return false;
	}

	return std::none_of(host.begin(), host.end(), [](char ch)
	{
		const unsigned char c = static_cast<unsigned char>(ch);
		return c < 0x21 || c > 0x7E; // no control chars, no DEL, no space, ASCII only
	});
}

// H1/M4: port must be numeric and in range 1-65535. Digits-only rejects IANA service names so an attacker cannot
// steer the destination port via e.g. ":sqlservr"; the range check additionally rejects "0", "99999" etc., which
// are not valid TCP destination ports (M4).
bool is_safe_port(const std::string& port)
{
	if (port.empty() || port.size() > 5)
	{
		return false;
	}

	// std::from_chars: digits only (no sign, no whitespace), leading zeros
	// accepted ("080" -> 80); the full-consumption check rejects any
	// non-digit suffix. At most 99999, so no overflow is possible.
	int value = 0;
	const char* const first = port.data();
	const char* const last = first + port.size();
	const std::from_chars_result result = std::from_chars(first, last, value);

	return result.ec == std::errc() && result.ptr == last && value >= 1 && value <= 65535;
}
}

namespace
{
// Splits the authority of a URL into host/port, preserving the pre-Boost.URL
// bracket semantics: a leading '[' requires a closing ']' followed by end or
// ':port' (#3e78d5 / #3c2f78), and brackets are stripped for the resolver.
// Returns false when the authority is not a bracketed literal (caller then
// splits on the last ':'). The port is returned verbatim; is_safe_port()
// validates it downstream.
bool split_bracketed_authority(const std::string& authority, const std::string& url, std::string& host, std::string& port)
{
	if (authority.empty() || authority.front() != '[')
	{
		return false;
	}

	const auto close_bracket = authority.find(']');

	if (close_bracket == std::string::npos)
	{
		throw std::invalid_argument("#3e78d5: malformed IPv6 literal in URL: " + sanitize_for_logging(url));
	}

	host = authority.substr(1, close_bracket - 1); // strip brackets for resolver.resolve

	if (authority.size() > close_bracket + 1)
	{
		if (authority[close_bracket + 1] != ':')
		{
			throw std::invalid_argument("#3c2f78: malformed IPv6 literal in URL: " + sanitize_for_logging(url));
		}

		port = authority.substr(close_bracket + 2);
	}

	return true;
}
}

// Parsed HTTP response: status line, headers (keys lowercased) and the raw body bytes.
struct HttpResponse
{
	int status_code = 0;
	std::string reason_phrase;
	std::map<std::string, std::string> headers; // keys are stored lowercase
	std::string body;

	// Case-insensitive header lookup; returns nullptr if absent.
	const std::string* header(const std::string& name) const
	{
		const auto it = headers.find(to_lower(name));
		return it == headers.end() ? nullptr : &it->second;
	}
};

class HttpTransport
{
	public:
		struct Config
		{
			std::chrono::milliseconds connect_timeout{5000}; // bounds each connect attempt (timer deadline), never the OS SYN-retry window
			std::chrono::milliseconds read_timeout{10000};   // bounds a single read/write operation, not the whole request
			std::chrono::milliseconds request_timeout{30000}; // M2: overall wall-clock budget for the whole request (resolve+connect+write+read)
			// L2: real tracker announce replies are < 100 KB, so the old 8 MiB default let a single malicious peer — or an
			// uncapped fan-out of them — allocate hundreds of MB from small network input. The tracker-sized default below
			// bounds per-response memory; raise it
			// explicitly when larger responses are expected, and cap the number of concurrent in-flight requests at the
			// caller level (this class is stateless across requests and cannot count them itself).
			std::size_t max_response_size = 1 * 1024 * 1024; // hard cap on total response bytes per request
			std::string user_agent{"TorrentTop/0.1"};
		};

		HttpTransport() : m_config() {}
		explicit HttpTransport(const Config& config) : m_config(config) {}

		// M4/SSRF trade-off (documented decision): host/port come from the .torrent (attacker-controlled). This class
		// deliberately does NOT filter resolved addresses to public ranges: BEP-3 tracker URLs are part of the torrent
		// format, and a user who adds a torrent has implicitly accepted its tracker endpoints. What IS enforced here:
		//   - empty hosts are rejected (an empty nodename would make getaddrinfo resolve to localhost);
		//   - ports must be numeric 1-65535 (IANA service names like ":sqlservr" cannot steer the destination port).
		// Callers that need a private/loopback/metadata-range deny-list should filter the resolved endpoints themselves.
		// GET path_and_query (e.g. "/announce?info_hash=..") against host:port and read the full response.
		HttpResponse get(const std::string& host, const std::string& port, const std::string& path_and_query) const;

		// Convenience overload for "http://host[:port]/path[?query]" (no https in this basic version).
		HttpResponse get(const std::string& url) const;

		// Asynchronous GET on a caller-owned io_context (Boost.Asio, callback-based; no threads added here):
		// resolve -> connect (try each endpoint) -> write request -> read full response. The resolve/connect phase is
		// bounded by Config::connect_timeout and the write/read phase by Config::read_timeout (re-armed on every read
		// progress); expiry delivers std::system_error(boost::asio::error::timed_out). In addition, M2: the whole request
		// is bounded by Config::request_timeout as an overall wall-clock budget, so a slow-drip server that keeps each
		// individual read under read_timeout cannot pin the session indefinitely. on_complete is invoked at most once, with
		// a non-null exception_ptr on failure (URL/parse errors included) and the parsed HttpResponse on success.
		//
		// L7 thread-safety contract: an in-flight AsyncSession holds unsynchronized state (parser, staging buffer,
		// phase, completed flag, timer generation). It is safe ONLY if all of its operations are dispatched from a single
		// thread — i.e. the caller must run this io_context on exactly one thread while any request issued through it is
		// in flight (one io.run() per thread, or a dedicated worker thread; never call io_context::run() concurrently
		// from multiple threads for the same context). The synchronous get() overload satisfies this by construction: it
		// creates its own private io_context and runs it on the calling thread. Issuing async_get on an io_context that
		// is run by several threads at once is a data race in the caller, not in this class; if you need multi-threaded
		// dispatch, serialize access to the io_context (e.g. one request per dedicated context) or add your own locking.
		void async_get(boost::asio::io_context& io, const std::string& host, const std::string& port, const std::string& path_and_query, std::function<void(std::exception_ptr, HttpResponse)> on_complete) const;

		// Convenience overload for "http://host[:port]/path[?query]"; delegates to the (io, host, port, ...) form.
		void async_get(boost::asio::io_context& io, const std::string& url, std::function<void(std::exception_ptr, HttpResponse)> on_complete) const;

	private:
		Config m_config;

		// Per-request state shared by all in-flight callbacks so none of them can dangle.
		struct AsyncSession
		{
			explicit AsyncSession(boost::asio::io_context& io) : resolver(io), socket(io), timer(io) {}

			boost::asio::ip::tcp::resolver resolver;
			boost::asio::ip::tcp::socket socket;
			boost::asio::steady_timer timer;

			std::string host; // for error messages only
			std::string port; // for error messages only
			std::string request;
			// Incremental Beast parser: each read chunk is fed straight into it (no accumulated response string).
			// The flat_buffer stages bytes the parser has not yet consumed (e.g. a partial line split across reads).
			boost::beast::http::response_parser<boost::beast::http::string_body> parser;
			boost::beast::flat_buffer staging;
			std::size_t total_received = 0; // manual head+body cap, checked on every chunk
			char buf[8192] {};
			std::vector<boost::asio::ip::tcp::endpoint> endpoints;
			std::size_t endpoint_index = 0;
			boost::system::error_code last_error{boost::asio::error::not_connected};

			enum class Phase { Resolving, Writing, Reading };
			Phase phase = Phase::Resolving;

			bool completed = false; // at-most-once guard for on_complete
			std::size_t timer_generation = 0; // invalidates stale async_wait handlers after a re-arm

			std::chrono::milliseconds connect_timeout{5000};
			std::chrono::milliseconds read_timeout{10000};
			std::chrono::steady_clock::time_point deadline{}; // M2: overall wall-clock budget for the whole request
			std::size_t max_response_size = 0;

			std::function<void(std::exception_ptr, HttpResponse)> on_complete;
		};

		// Parsed "http://host[:port]/path[?query]" components (no https in this basic version).
		struct UrlParts
		{
			std::string host; // bare hostname or IPv6 literal without brackets
			std::string port; // decimal string, "80" when omitted
			std::string path; // always starts with '/'
		};

		static std::string make_request(const std::string& host, const std::string& port, const std::string& path_and_query, const std::string& user_agent);
		static UrlParts parse_http_url(const std::string& url);
		static void async_deliver(const std::shared_ptr<AsyncSession>& session, std::exception_ptr ex, HttpResponse resp = {});
		static void async_arm_timer(const std::shared_ptr<AsyncSession>& session, std::chrono::milliseconds timeout);
		static void async_start_resolve(const std::shared_ptr<AsyncSession>& session);
		static void async_start_connect(const std::shared_ptr<AsyncSession>& session);
		static void async_start_write(const std::shared_ptr<AsyncSession>& session);
		static void async_start_read(const std::shared_ptr<AsyncSession>& session);
		static void async_finish(const std::shared_ptr<AsyncSession>& session);
		static void async_feed_parser(const std::shared_ptr<AsyncSession>& session);
		static void async_deliver_parser_error(const std::shared_ptr<AsyncSession>& session, const boost::beast::error_code& ec);
		static HttpResponse async_response_from_parser(const std::shared_ptr<AsyncSession>& session);
};

inline HttpResponse HttpTransport::get(const std::string& host, const std::string& port, const std::string& path_and_query) const
{
	// L3: use the portable async_get implementation to ensure timeouts are enforced on all platforms.
	boost::asio::io_context io;
	std::exception_ptr ex;
	std::optional<HttpResponse> resp;

	async_get(io, host, port, path_and_query, [&](std::exception_ptr e, HttpResponse r)
	{
		ex = e;
		resp = std::move(r);
	});

	io.run();

	if (ex)
	{
		std::rethrow_exception(ex);
	}

	if (!resp.has_value())
	{
		throw std::runtime_error("#eaf879: HttpTransport::get() completed without a response");
	}

	return std::move(*resp);
}




inline HttpResponse HttpTransport::get(const std::string& url) const
{
	const auto parts = parse_http_url(url);
	return get(parts.host, parts.port, parts.path);
}


// Splits "http://host[:port]/path[?query]" into host/port/path. Throws std::invalid_argument for a non-http
// scheme or a malformed IPv6 literal; the port defaults to "80" and the path always starts with '/'.
// Boost.URL parsing was probed but is compiled-library-only here (no libboost_url, no
// CMake config), so the raw-text splitting is kept; the port is validated with std::from_chars via
// is_safe_port(). Every security validation is re-applied here and in make_request(): scheme,
// userinfo/fragment rejection, host safety, port digits/range, and path safety. The path is
// preserved verbatim (never decoded or re-encoded).
inline HttpTransport::UrlParts HttpTransport::parse_http_url(const std::string& url)
{
	const auto scheme_end = url.find("://");

	if (scheme_end == std::string::npos || to_lower(url.substr(0, scheme_end)) != "http")
	{
		throw std::invalid_argument("#89b33e: only http:// URLs are supported: " + sanitize_for_logging(url));
	}

	// Authority runs to the next '/', '?' or '#'. The scheme check above
	// guarantees "://" is present.
	const std::string rest = url.substr(scheme_end + 3);
	const auto authority_end = rest.find_first_of("/?#");
	const std::string authority = (authority_end == std::string::npos) ? rest : rest.substr(0, authority_end);

	// Userinfo ('@' in the authority) and fragments ('#') are never used by
	// this client; reject them explicitly rather than letting them leak
	// into the host or path.
	if (authority.find('@') != std::string::npos || url.find('#', scheme_end + 3) != std::string::npos)
	{
		throw std::invalid_argument("#1a2b3c: userinfo and fragments are not supported in HTTP URLs: " + sanitize_for_logging(url));
	}

	std::string host;
	std::string port = "80"; // default HTTP port

	if (!split_bracketed_authority(authority, url, host, port))
	{
		host = authority;

		if (const auto colon = host.rfind(':'); colon != std::string::npos)
		{
			port = host.substr(colon + 1);
			host.resize(colon);
		}
	}

	// Path/query: verbatim from the raw text, defaulting to "/" when absent.
	std::string path = "/";

	if (authority_end != std::string::npos && rest[authority_end] == '/')
	{
		path = rest.substr(authority_end);
	}

	if (!is_safe_host(host))
	{
		throw std::invalid_argument("#4f8e2d: unsafe host in HTTP request");
	}

	if (!is_safe_port(port))
	{
		throw std::invalid_argument("#7c3a91: unsafe port in HTTP request (numeric 1-5 digits only)");
	}

	if (!is_safe_request_component(path))
	{
		throw std::invalid_argument("#b56d0e: unsafe characters in HTTP request path");
	}

	return UrlParts{host, port, path};
}

inline std::string HttpTransport::make_request(const std::string& host, const std::string& port, const std::string& path_and_query, const std::string& user_agent)
{
	// H1: host/port/path come from the .torrent (attacker-controlled). Reject anything that could inject
	// headers or split the request before it is spliced into the wire format. The offending value is kept out
	// of the message on purpose: remote text must not be embedded in exceptions verbatim.
	if (!is_safe_host(host))
	{
		throw std::invalid_argument("#c66c86: unsafe host in HTTP request");
	}

	if (!is_safe_port(port))
	{
		throw std::invalid_argument("#a17815: unsafe port in HTTP request (numeric 1-5 digits only)");
	}

	const std::string path = (path_and_query.empty() || path_and_query.front() != '/') ? "/" + path_and_query : path_and_query;

	if (!is_safe_request_component(path))
	{
		throw std::invalid_argument("#900f1c: unsafe characters in HTTP request path");
	}

	// Host header per RFC 7230: bracket IPv6 literals and include the port unless it is the default.
	std::string host_header = host;

	if (host.find(':') != std::string::npos) // IPv6 literal such as "::1" or "2001:db8::1"
	{
		host_header = "[" + host + "]";
	}

	if (port != "80")
	{
		host_header += ":" + port;
	}

	// Serialize with Beast instead of string concatenation. No prepare_payload(): it would add
	// Content-Length: 0, changing the wire format. Exactly the five headers above, nothing more.
	boost::beast::http::request<boost::beast::http::empty_body> req;
	req.method(boost::beast::http::verb::get);
	req.target(path);
	req.version(11);
	req.set(boost::beast::http::field::host, host_header);
	req.set(boost::beast::http::field::user_agent, user_agent);
	req.set(boost::beast::http::field::accept, "*/*");
	req.set(boost::beast::http::field::connection, "close");

	boost::beast::http::serializer<true, boost::beast::http::empty_body> ser(req);
	std::string out;
	boost::system::error_code ec;

	while (!ser.is_done())
	{
		std::size_t visited = 0;

		ser.next(ec, [&](const boost::system::error_code & visit_ec, const auto & buffers)
		{
			if (visit_ec)
			{
				ec = visit_ec;
				return;
			}

			visited = boost::beast::buffer_bytes(buffers);

			for (const auto& buffer : buffers)
			{
				const auto* data = static_cast<const char*>(buffer.data());
				out.append(data, static_cast<std::size_t>(buffer.size()));
			}
		});

		if (ec)
		{
			throw std::runtime_error("#21ad84: failed to serialize HTTP request: " + sanitize_for_logging(ec.message()));
		}

		if (visited > 0)
		{
			ser.consume(visited);
		}
	}

	return out;
}

inline void HttpTransport::async_deliver(const std::shared_ptr<AsyncSession>& session, std::exception_ptr ex, HttpResponse resp)
{
	if (session->completed)
	{
		return; // on_complete is invoked at most once
	}

	session->completed = true;

	session->resolver.cancel(); // unblock a pending async_resolve so io_context::run() can exit promptly
	session->timer.cancel(); // invalidate any outstanding async_wait (returns the number cancelled)
	boost::system::error_code ignored;
	session->socket.close(ignored); // best-effort, ignore errors

	// M5: on_complete runs inside Asio completion handlers (resolve/connect/write/read/timer). If the user callback
	// throws (bad_alloc, a bug in downstream handling of a malicious response), letting it escape would reach
	// std::terminate and crash the whole process. Swallow it here; the session is kept alive by the handler's own
	// shared_ptr copy until that handler returns.
	try
	{
		session->on_complete(std::move(ex), std::move(resp));
	}
	catch (...)
	{
		std::cerr << "#c7e2f4: HttpTransport async callback threw; exception swallowed" << std::endl;
	}
}

inline void HttpTransport::async_arm_timer(const std::shared_ptr<AsyncSession>& session, std::chrono::milliseconds timeout)
{
	// Cancel any outstanding wait first: steady_timer may accumulate multiple async_wait handlers.
	session->timer.cancel(); // returns the number of cancelled waits; ignore it

	session->timer.expires_after(timeout);
	const std::size_t generation = ++session->timer_generation; // invalidate any stale handler from a previous arm

	session->timer.async_wait([session, generation](const boost::system::error_code & ec)
	{
		if (ec == boost::asio::error::operation_aborted || session->completed || generation != session->timer_generation)
		{
			return; // the timer was re-armed, or the request already completed
		}

		const std::string what = (session->phase == AsyncSession::Phase::Resolving)
		                         ? "async_get timed out during resolve/connect"
		                         : "async_get timed out while writing the request or reading the response";

		async_deliver(session, std::make_exception_ptr(std::system_error(boost::asio::error::make_error_code(boost::asio::error::timed_out), what)));
	});
}

inline void HttpTransport::async_start_resolve(const std::shared_ptr<AsyncSession>& session)
{
	session->phase = AsyncSession::Phase::Resolving;
	async_arm_timer(session, session->connect_timeout); // bounds resolve + connect

	session->resolver.async_resolve(session->host, session->port, [session](const boost::system::error_code & ec, boost::asio::ip::tcp::resolver::results_type results)
	{
		if (ec)
		{
			async_deliver(session, std::make_exception_ptr(std::system_error(ec, "DNS resolve failed for " + sanitize_for_logging(session->host) + ":" + sanitize_for_logging(session->port))));
			return;
		}

		session->endpoints.assign(results.begin(), results.end());
		session->endpoint_index = 0;
		async_start_connect(session);
	});
}

inline void HttpTransport::async_start_connect(const std::shared_ptr<AsyncSession>& session)
{
	if (session->endpoint_index >= session->endpoints.size())
	{
		async_deliver(session, std::make_exception_ptr(std::system_error(session->last_error, "connect to " + sanitize_for_logging(session->host) + ":" + sanitize_for_logging(session->port) + " failed")));
		return;
	}

	const auto endpoint = session->endpoints[session->endpoint_index++];

	boost::system::error_code ec;
	session->socket.close(ec); // drop any socket left over from a previous attempt (ignore errors)
	session->socket.open(endpoint.protocol(), ec);

	if (ec)
	{
		session->last_error = ec;
		async_start_connect(session); // try the next endpoint
		return;
	}

	session->socket.async_connect(endpoint, [session](const boost::system::error_code & connect_ec)
	{
		if (connect_ec)
		{
			session->last_error = connect_ec;
			boost::system::error_code ignored;
			session->socket.close(ignored); // best-effort, ignore errors
			async_start_connect(session); // try the next endpoint
			return;
		}

		session->phase = AsyncSession::Phase::Writing;
		async_start_write(session);
	});
}

inline void HttpTransport::async_start_write(const std::shared_ptr<AsyncSession>& session)
{
	session->phase = AsyncSession::Phase::Writing;
	async_arm_timer(session, session->read_timeout); // bounds write + read (re-armed on every read progress)

	boost::asio::async_write(session->socket, boost::asio::buffer(session->request), [session](const boost::system::error_code & ec, std::size_t bytes_transferred)
	{
		(void)bytes_transferred;

		if (ec)
		{
			async_deliver(session, std::make_exception_ptr(std::system_error(ec, "send failed")));
			return;
		}

		session->phase = AsyncSession::Phase::Reading;
		async_start_read(session);
	});
}

inline void HttpTransport::async_deliver_parser_error(const std::shared_ptr<AsyncSession>& session, const boost::beast::error_code& ec)
{
	// Any Beast parse failure (bad status line, bad header, bad/duplicate/conflicting Content-Length,
	// body_limit_exceeded, overflow, ...) becomes a generic runtime_error: raw remote text is never embedded.
	// body_limit / header_limit keep their own codes so the M1/L2 regressions stay distinguishable.
	if (ec == boost::beast::http::error::body_limit)
	{
		async_deliver(session, std::make_exception_ptr(std::runtime_error("#6fff34: Content-Length exceeds max_response_size")));
		return;
	}

	if (ec == boost::beast::http::error::header_limit)
	{
		async_deliver(session, std::make_exception_ptr(std::runtime_error("#6672b6: HTTP response header exceeds max_response_size")));
		return;
	}

	async_deliver(session, std::make_exception_ptr(std::runtime_error("#a8e3b7: malformed HTTP response: " + sanitize_for_logging(ec.message()))));
}

inline HttpResponse HttpTransport::async_response_from_parser(const std::shared_ptr<AsyncSession>& session)
{
	const auto& msg = session->parser.get();

	// L6: a real HTTP status code is three digits in the range 100-599. The parser accepts any 3-digit
	// value (and result() would map unknown codes to status::unknown), so validate the raw code here.
	const auto code = msg.result_int();

	if (code < 100 || code > 599)
	{
		throw std::runtime_error("#a2f4c8: HTTP status code out of range");
	}

	HttpResponse resp;
	resp.status_code = static_cast<int>(code); // safe: validated to fit in int above
	resp.reason_phrase = std::string(msg.reason());
	resp.body = msg.body(); // string_body::value()

	// Iterate in wire order, overwriting on duplicates (last wins), keys lowercased.
	for (const auto& field : msg.base())
	{
		resp.headers[to_lower(std::string(field.name_string()))] = std::string(field.value());
	}

	return resp;
}

inline void HttpTransport::async_feed_parser(const std::shared_ptr<AsyncSession>& session)
{
	// Feed the staged bytes to the parser. put() returns the number of octets consumed; any remainder
	// (e.g. a partial line split across reads) stays staged for the next chunk.
	boost::system::error_code ec;
	const auto consumed = session->parser.put(session->staging.data(), ec);

	if (ec && ec != boost::beast::http::error::need_more)
	{
		async_deliver_parser_error(session, ec);
		return;
	}

	session->staging.consume(consumed);

	// put() reports need_more even when it consumed everything and completed the message
	// (e.g. a Content-Length body that ends exactly at the buffer end), so is_done() must
	// be checked before treating need_more as "read more".
	if (session->parser.is_done())
	{
		// L5: bytes beyond a complete (Content-Length-delimited) response are discarded, but the drop
		// must not vanish silently: log how many bytes were dropped so stricter reusers can detect it.
		const auto trailing = boost::beast::buffer_bytes(session->staging.data());

		if (trailing > 0)
		{
			std::cerr << "#e5a1c7: response contained " << trailing
			          << " trailing bytes beyond the declared Content-Length; they were discarded" << std::endl;
		}

		async_finish(session);
		return;
	}

	// Incomplete message (need_more, or a non-eager stop at a structured element):
	// keep the unconsumed tail staged and read more.
	// M2: a slow-drip server that keeps every individual read under read_timeout can still pin this loop
	// indefinitely; abort once the overall request budget is exceeded (complete responses finish above).
	if (std::chrono::steady_clock::now() > session->deadline)
	{
		async_deliver(session, std::make_exception_ptr(std::system_error(boost::asio::error::make_error_code(boost::asio::error::timed_out), "request exceeded the total time budget")));
		return;
	}

	async_start_read(session); // read the next chunk (re-arms the timeout)
}

inline void HttpTransport::async_start_read(const std::shared_ptr<AsyncSession>& session)
{
	session->phase = AsyncSession::Phase::Reading;
	async_arm_timer(session, session->read_timeout); // reset on every read progress

	session->socket.async_read_some(boost::asio::buffer(session->buf), [session](const boost::system::error_code & ec, std::size_t n)
	{
		if (session->completed)
		{
			return; // a timeout already delivered the result
		}

		if (ec == boost::asio::error::eof)
		{
			// Peer closed the connection. A Content-Length/chunked response must already be complete;
			// a close-delimited body (no Content-Length, no chunked) only becomes complete on EOF.
			if (session->parser.is_done())
			{
				async_finish(session);
				return;
			}

			boost::system::error_code eof_ec;
			session->parser.put_eof(eof_ec);

			if (eof_ec)
			{
				async_deliver(session, std::make_exception_ptr(std::runtime_error("#d40adc: truncated HTTP response: connection closed before the response was complete")));
				return;
			}

			if (session->parser.is_done())
			{
				async_finish(session);
				return;
			}

			async_deliver(session, std::make_exception_ptr(std::runtime_error("#b556e9: truncated HTTP response: connection closed before the response was complete")));
			return;
		}

		if (ec)
		{
			async_deliver(session, std::make_exception_ptr(std::system_error(ec, "read failed")));
			return;
		}

		// Manual head+body cap: bounds head and body together, preserving the L1/L2 behaviour.
		session->total_received += n;

		if (session->total_received > session->max_response_size)
		{
			async_deliver(session, std::make_exception_ptr(std::runtime_error("#d4211d: response exceeds max_response_size (" + std::to_string(session->max_response_size) + " bytes)")));
			return;
		}

		// Stage the chunk and feed the parser. put() may leave a partial line unconsumed, so the
		// staging buffer (not a fresh put() on the raw chunk) is the parser's input.
		// prepare() returns the writable tail (after any unconsumed staged bytes); writing
		// through data() instead would clobber the staged tail.
		auto writable = session->staging.prepare(n);
		std::memcpy(static_cast<char*>(writable.data()), session->buf, n);
		session->staging.commit(n);

		async_feed_parser(session);
	});
}

inline void HttpTransport::async_finish(const std::shared_ptr<AsyncSession>& session)
{
	boost::system::error_code ignored;
	session->socket.close(ignored); // best-effort, ignore errors

	try
	{
		async_deliver(session, nullptr, async_response_from_parser(session));
	}
	catch (...)
	{
		async_deliver(session, std::current_exception());
	}
}

inline void HttpTransport::async_get(boost::asio::io_context& io, const std::string& host, const std::string& port, const std::string& path_and_query, std::function<void(std::exception_ptr, HttpResponse)> on_complete) const
{
	auto session = std::make_shared<AsyncSession>(io);

	session->on_complete = std::move(on_complete);
	session->host = host;
	session->port = port;
	session->connect_timeout = m_config.connect_timeout;
	session->read_timeout = m_config.read_timeout;
	session->deadline = std::chrono::steady_clock::now() + m_config.request_timeout; // M2: overall wall-clock budget
	session->max_response_size = m_config.max_response_size;

	try
	{
		session->request = make_request(host, port, path_and_query, m_config.user_agent);
	}
	catch (...)
	{
		async_deliver(session, std::current_exception());
		return;
	}

	// Bound the parser before any bytes are read: body_limit rejects an oversized declared
	// Content-Length as soon as the head is parsed (M1); header_limit bounds the head itself.
	// The manual total_received cap in async_start_read bounds head+body together.
	// eager(true): keep parsing across structured elements within one put() so a complete
	// message is detected (and trailing bytes left unconsumed) in a single feed.
	session->parser.body_limit(static_cast<std::uint64_t>(m_config.max_response_size));
	session->parser.header_limit(static_cast<std::uint32_t>(m_config.max_response_size));
	session->parser.eager(true);

	async_start_resolve(session);
}

inline void HttpTransport::async_get(boost::asio::io_context& io, const std::string& url, std::function<void(std::exception_ptr, HttpResponse)> on_complete) const
{
	auto session = std::make_shared<AsyncSession>(io);

	session->on_complete = std::move(on_complete);
	session->connect_timeout = m_config.connect_timeout;
	session->read_timeout = m_config.read_timeout;
	session->deadline = std::chrono::steady_clock::now() + m_config.request_timeout; // M2: overall wall-clock budget
	session->max_response_size = m_config.max_response_size;

	try
	{
		const auto parts = parse_http_url(url);
		session->host = parts.host;
		session->port = parts.port;
		session->request = make_request(parts.host, parts.port, parts.path, m_config.user_agent);
	}
	catch (...)
	{
		async_deliver(session, std::current_exception());
		return;
	}

	// Bound the parser before any bytes are read: body_limit rejects an oversized declared
	// Content-Length as soon as the head is parsed (M1); header_limit bounds the head itself.
	// The manual total_received cap in async_start_read bounds head+body together.
	// eager(true): keep parsing across structured elements within one put() so a complete
	// message is detected (and trailing bytes left unconsumed) in a single feed.
	session->parser.body_limit(static_cast<std::uint64_t>(m_config.max_response_size));
	session->parser.header_limit(static_cast<std::uint32_t>(m_config.max_response_size));
	session->parser.eager(true);

	async_start_resolve(session);
}

#endif // HTTP_TRANSPORT_HPP
