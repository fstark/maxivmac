#include "util/macroman.h"

std::string UTF8FromMacRoman(std::span<const uint8_t> macRoman)
{
	std::string result;
	result.reserve(macRoman.size() * 2);
	for (uint8_t b : macRoman)
	{
		if (b == '\r')
			result += '\n';
		else if (b < 0x80)
			result += static_cast<char>(b);
		else
			AppendUTF8(result, kMacRomanToUnicode[b - 0x80]);
	}
	return result;
}

/* Decode the next MacRoman character and advance pos past its UTF-8 bytes. */
static char NextMacRoman(std::string_view utf8, size_t &pos)
{
	uint32_t cp = DecodeUTF8(utf8, pos);
	if (cp == '\r')
	{
		if (pos < utf8.size() && utf8[pos] == '\n') ++pos; // CRLF → single CR
		return '\r';
	}
	if (cp == '\n') return '\r';
	auto mr = MacRomanFromCodePoint(cp);
	return static_cast<char>(mr.valid ? mr.byte : '?');
}

std::string MacRomanFromUTF8(std::string_view utf8)
{
	std::string result;
	result.reserve(utf8.size());
	size_t pos = 0;
	while (pos < utf8.size())
		result += NextMacRoman(utf8, pos);
	return result;
}

size_t UTF8SizeOfMacRomanPrefix(std::string_view utf8, size_t &count)
{
	size_t pos = 0, n = 0;
	for (; n < count && pos < utf8.size(); ++n)
		NextMacRoman(utf8, pos);
	count = n;
	return pos;
}
