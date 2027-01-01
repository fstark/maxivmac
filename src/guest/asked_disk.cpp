#include "guest/asked_disk.h"
#include "guest/guest_mem.h"

#include <utility>

namespace guest
{

namespace
{

constexpr uint16_t kPleaseInsert = 30;

/* Low memory */
constexpr GuestAddr kRequestedVolume = 0x3EE; // ReqstVol
constexpr GuestAddr kFirstVolume = 0x356 + 2;  // VCBQHdr

/* A volume control block: "Inside Macintosh: Files" */
constexpr uint32_t kSignature = 8, kName = 44, kDrive = 72;
constexpr uint16_t kSignatureHFS = 0x4244, kSignatureMFS = 0xD2D7;
constexpr size_t kMostVolumes = 100;

GuestAddr s_asked = 0;

} // namespace

void NoteSystemError(uint16_t code)
{
	if (code == kPleaseInsert) s_asked = peek32(kRequestedVolume);
}

GuestAddr TakeAskedVolume()
{
	return std::exchange(s_asked, 0);
}

std::optional<std::vector<Volume>> KnownVolumes()
{
	std::vector<Volume> volumes;
	size_t count = 0;
	for (GuestAddr vcb = peek32(kFirstVolume); vcb != 0; vcb = peek32(vcb))
	{
		uint8_t byte = 0;
		const bool isThere = m68k_peekByte(vcb, byte) && m68k_peekByte(vcb + kDrive + 1, byte);
		if ((vcb & 1) != 0 || !isThere || ++count > kMostVolumes) return {};
		/* A shared folder can have another one, and no disk */
		const uint16_t signature = peek16(vcb + kSignature);
		if (signature != kSignatureHFS && signature != kSignatureMFS) continue;
		volumes.push_back({vcb, peek16(vcb + kDrive), peekPString(vcb + kName)});
	}
	return volumes;
}

} // namespace guest
