/*
	Mac Time — Time conversion utilities

	Converts between Unix time (seconds since 1970, UTC) and Macintosh time
	(seconds since 1904, local time: a classic Mac knows no time zones).
*/
#pragma once

#include <chrono>
#include <cstdint>
#include <ctime>

namespace classic
{

inline constexpr uint32_t kMacEpochOffset = 2082844800u; // 1904->1970

/* Seconds to add to UTC to get the date and time in TM, which shows UNIXTIME. */
inline int32_t UtcOffsetOf(const std::tm &tm, int64_t unixTime)
{
	using namespace std::chrono;
	const sys_days day = year{tm.tm_year + 1900} / (tm.tm_mon + 1) / tm.tm_mday;
	const auto local =
		day.time_since_epoch() + hours{tm.tm_hour} + minutes{tm.tm_min} + seconds{tm.tm_sec};
	return static_cast<int32_t>(duration_cast<seconds>(local).count() - unixTime);
}

/*
	The host's time zone, as an offset from UTC.  Read once, so that the guest
	clock and file dates agree with each other for as long as the guest runs,
	even across a daylight saving change.
*/
inline int32_t HostUtcOffset()
{
	static const int32_t offset = []() -> int32_t
	{
		const std::time_t now = std::time(nullptr);
		const std::tm *tm = std::localtime(&now);
		return tm ? UtcOffsetOf(*tm, now) : 0;
	}();
	return offset;
}

inline uint32_t MacFromUnixTime(int64_t unixTime)
{
	return static_cast<uint32_t>(unixTime + HostUtcOffset() + kMacEpochOffset);
}

inline int64_t UnixFromMacTime(uint32_t macTime)
{
	return static_cast<int64_t>(macTime) - kMacEpochOffset - HostUtcOffset();
}

} // namespace classic
