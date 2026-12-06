#ifndef LOGGING_HPP
#define LOGGING_HPP

/*
Logging - shared log-injection sanitizer for remote-derived text.

M3: escape control characters in tracker/torrent-derived text before it is embedded in exceptions or stored
for log/UI display, so a malicious "failure reason" or announce_url cannot forge log lines or inject terminal
escapes. \r -> "\\r", \n -> "\\n", any other byte < 0x20 or == 0x7F -> "\xNN"; printable bytes are unchanged.

Header-only: all definitions are inline. Shared by HttpTransport and TrackerClient (previously duplicated verbatim).
*/

#include <string>

inline std::string sanitize_for_logging(const std::string& s)
{
	std::string out;
	out.reserve(s.size());

	for (const char ch : s)
	{
		const unsigned char c = static_cast<unsigned char>(ch);

		if (c == '\r')
		{
			out += "\\r";
		}
		else if (c == '\n')
		{
			out += "\\n";
		}
		else if (c < 0x20 || c == 0x7F)
		{
			static constexpr char kHex[] = "0123456789ABCDEF";
			out += "\\x";
			out += kHex[c >> 4];
			out += kHex[c & 0xF];
		}
		else
		{
			out += ch;
		}
	}

	return out;
}

#endif // LOGGING_HPP
