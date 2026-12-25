#include "storage/appledouble.h"
#include "storage/atomic_file.h"
#include "util/macroman.h"

#include <fstream>
#include <string>
#include <vector>

namespace appledouble
{

namespace
{

std::string ReadFileContents(const std::filesystem::path &path)
{
	std::ifstream f(path, std::ios::binary);
	return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

} // anonymous namespace

std::vector<uint8_t> MacRomanFromUTF8File(const std::filesystem::path &hostPath)
{
	auto mr = ::MacRomanFromUTF8(ReadFileContents(hostPath));
	return {reinterpret_cast<const uint8_t *>(mr.data()),
			reinterpret_cast<const uint8_t *>(mr.data()) + mr.size()};
}

uint32_t MacRomanSizeFromUTF8File(const std::filesystem::path &hostPath)
{
	return static_cast<uint32_t>(::MacRomanFromUTF8(ReadFileContents(hostPath)).size());
}

std::string LineEndingOf(const std::filesystem::path &hostPath)
{
	std::ifstream f(hostPath, std::ios::binary);
	bool hasCR = false;
	char previous = 0;
	for (std::istreambuf_iterator<char> it(f), end; it != end; ++it)
	{
		if (*it == '\n') return previous == '\r' ? "\r\n" : "\n";
		hasCR |= *it == '\r';
		previous = *it;
	}
	return hasCR ? "\r" : "\n";
}

std::error_code WriteTextFile(const std::filesystem::path &hostPath, uint32_t offset,
							  std::span<const uint8_t> macRoman, std::string_view lineEnding,
							  uint32_t &outSize)
{
	std::string old;
	std::error_code ec;
	if (std::filesystem::exists(hostPath, ec)) // or the host deleted it: write it again
	{
		std::ifstream f(hostPath, std::ios::binary);
		old.assign(std::istreambuf_iterator<char>(f), {});
		if (!f.is_open() || f.bad()) return std::make_error_code(std::errc::io_error);
	}

	size_t before = offset;
	std::string_view rest = old;
	std::string out(rest.substr(0, ::UTF8SizeOfMacRomanPrefix(rest, before)));
	rest.remove_prefix(out.size());
	out.append(offset - before, '\0');
	size_t replaced = macRoman.size();
	rest.remove_prefix(::UTF8SizeOfMacRomanPrefix(rest, replaced));

	/* A lone CR followed by a LF would become a single line ending, and the
	   file one character shorter than the guest thinks */
	auto append = [&out](std::string_view s)
	{
		if (s.starts_with('\n') && out.ends_with('\r')) out.back() = '\n';
		out += s;
	};
	size_t start = 0;
	for (size_t i = 0; i <= macRoman.size(); ++i)
	{
		const bool newline = i < macRoman.size() && (macRoman[i] == '\r' || macRoman[i] == '\n');
		if (i < macRoman.size() && !newline) continue;
		append(::UTF8FromMacRoman(macRoman.subspan(start, i - start)));
		if (newline) append(lineEnding);
		start = i + 1;
	}
	append(rest);

	size_t after = rest.size();
	(void)::UTF8SizeOfMacRomanPrefix(rest, after);
	outSize = static_cast<uint32_t>(offset + macRoman.size() + after);
	return storage::ReplaceFile(hostPath, out);
}

std::error_code ConvertFileToText(const std::filesystem::path &hostPath)
{
	auto raw = ReadFileContents(hostPath);
	return storage::ReplaceFile(
		hostPath, ::UTF8FromMacRoman({reinterpret_cast<const uint8_t *>(raw.data()), raw.size()}));
}

std::error_code ConvertFileFromText(const std::filesystem::path &hostPath)
{
	return storage::ReplaceFile(hostPath, ::MacRomanFromUTF8(ReadFileContents(hostPath)));
}

bool SetTextFileSize(const std::filesystem::path &hostPath, uint32_t macRomanSize)
{
	size_t count = macRomanSize;
	auto utf8 = ReadFileContents(hostPath);
	size_t keep = ::UTF8SizeOfMacRomanPrefix(utf8, count);

	/* Cut or extend in place: nothing before the new end is re-encoded, so
	   characters MacRoman can't express survive.  A zero is one byte in
	   both encodings. */
	size_t newSize = keep + (macRomanSize - count);
	if (newSize == utf8.size()) return true;
	std::error_code ec;
	std::filesystem::resize_file(hostPath, newSize, ec);
	return !ec;
}

} // namespace appledouble
