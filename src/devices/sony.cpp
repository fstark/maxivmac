/*
	SONY floppy disk EMulated DeVice

	The Sony hardware is not actually emulated. Instead the
	g_rom is patched to replace the Sony disk driver with
	code that calls Mini vMac extensions implemented in
	the file.

	Disk Copy 4.2 images are in storage/disk_copy.h.
*/

#include "core/common.h"
#include "cpu/cpu.h"
#include "cpu/m68k.h"

#include "devices/sony.h"
#include "core/rig.h"
#include "core/abnormal_ids.h"
#include "core/ict_scheduler.h"
#include "platform/common/disk_io.h"
#include "platform/common/mac_disk_box.h"
#include "storage/disk_copy.h"
#include "debugger/bp_power.h"
#include "debugger/cmd_script.h"

#include <cstdint>
#include <span>
#include <system_error>


/*
	REPORT_ABNORMAL_ID unused 0x090B - 0x09FF
*/


static uint32_t s_sonyMountedMask = 0;

#define vSonyIsLocked(driveNo) ((g_sonyWritableMask & ((uint32_t)1 << (driveNo))) == 0)
#define vSonyIsMounted(driveNo) ((s_sonyMountedMask & ((uint32_t)1 << (driveNo))) != 0)

static bool vSonyNextPendingInsert0(DriveIndex *driveNo)
{
	/* find next drive to Mount */
	uint32_t MountPending = g_sonyInsertedMask & (~s_sonyMountedMask);
	if (MountPending == 0) return false;

	/* only one disk at a time */
	DriveIndex first = kMostDrives;
	for (DriveIndex i = 0; i < g_driveCount; ++i)
	{
		const bool isPending = (MountPending & ((uint32_t)1 << i)) != 0;
		if (isPending && (first == kMostDrives || InsertOrder(i) < InsertOrder(first))) first = i;
	}
	if (first == kMostDrives) return false;
	*driveNo = first;
	return true;
}

static tMacErr CheckReadableDrive(DriveIndex driveNo)
{
	tMacErr result;

	if (driveNo >= g_driveCount)
	{
		result = tMacErr::nsDrvErr;
	}
	else if (!vSonyIsMounted(driveNo))
	{
		result = tMacErr::offLinErr;
	}
	else
	{
		result = tMacErr::noErr;
	}

	return result;
}

static tMacErr vSonyTransferVM(bool isWrite, uint32_t buffera, DriveIndex driveNo,
							   uint32_t sonyStart, uint32_t sonyCount, uint32_t *sonyActCount)
{
	/*
		Transfer data between emulated disk and emulated memory. Taking
		into account that the emulated memory may not be contiguous in
		real memory. (Though it generally is for macintosh emulation.)
	*/
	tMacErr result = tMacErr::noErr;
	uint32_t contig;
	uint32_t actual;
	uint8_t *buffer;
	uint32_t offset = sonyStart;
	uint32_t n = sonyCount;

	while (n != 0)
	{
		buffer = get_real_address0(n, !isWrite, buffera, &contig);
		if (0 == contig)
		{
			result = tMacErr::miscErr;
			break;
		}
		result = vSonyTransfer(isWrite, buffer, driveNo, offset, contig, &actual);
		offset += actual;
		buffera += actual;
		n -= actual;
		if (tMacErr::noErr != result)
		{
			break;
		}
	}

	if (nullptr != sonyActCount)
	{
		*sonyActCount = sonyCount - n;
	}
	return result;
}

static void MoveBytesVM(uint32_t srcPtr, uint32_t dstPtr, int32_t byteCount)
{
	uint8_t *src;
	uint8_t *dst;
	uint32_t contigSrc;
	uint32_t contigDst;
	uint32_t contig;

	while (byteCount != 0)
	{
		src = get_real_address0(byteCount, false, srcPtr, &contigSrc);
		dst = get_real_address0(byteCount, true, dstPtr, &contigDst);
		if ((0 == contigSrc) || (0 == contigDst))
		{
			REPORT_ABNORMAL_ID(AbnormalID::kSONY_MyMoveBytesVM_fails, "MoveBytesVM fails");
			break;
		}
		contig = (contigSrc < contigDst) ? contigSrc : contigDst;
		MoveBytes(src, dst, contig);
		srcPtr += contig;
		dstPtr += contig;
		byteCount -= contig;
	}
}

static uint32_t s_imageDataOffset[kMostDrives];
/* size of any header in disk image file */
static uint32_t s_imageDataSize[kMostDrives];
/* size of disk image file contents */

static uint32_t s_imageTagOffset[kMostDrives];
/* offset to disk image file tags */

#define checkheaderblocks 64

#define checkheaderoffset 0
#define checkheadersize (checkheaderblocks * 512)

static void NoteWrongChecksums(DriveIndex driveNo, const storage::DiskCopyImage &image)
{
	const auto read = [driveNo](uint64_t offset, std::span<uint8_t> buffer)
	{
		const tMacErr err = vSonyTransfer(false, buffer.data(), driveNo,
										  static_cast<uint32_t>(offset),
										  static_cast<uint32_t>(buffer.size()), nullptr);
		return err == tMacErr::noErr ? std::error_code{}
									 : std::make_error_code(std::errc::io_error);
	};
	const auto checksums = storage::ComputeChecksums(image, read);
	if (!checksums) return;
	if (checksums->data != image.checksums.data)
		dbglog_WriteNote("DC42 data checksum mismatch on disk image");
	if (checksums->tags != image.checksums.tags)
		dbglog_WriteNote("DC42 tag checksum mismatch on disk image");
}

/*
	Find the next pending disk, read its header, detect
	format (raw, DC42, or with tags), and configure the
	drive's data/tag offsets and image size.
*/
static tMacErr vSonyNextPendingInsert(DriveIndex *driveNo)
{
	DriveIndex i;
	tMacErr result;
	uint32_t L;

	if (!vSonyNextPendingInsert0(&i))
	{
		result = tMacErr::nsDrvErr;
	}
	else
	{
		result = vSonyGetSize(i, &L);
		if (tMacErr::noErr == result)
		{
			/* first, set up for default format */
			uint32_t dataOffset = 0;
			uint32_t dataSize = L;
			uint32_t tagOffset = 0;

			if (!g_sonyRawMode)
			{
				uint8_t Temp[checkheadersize];
				uint32_t sonyCount = checkheadersize;
				bool gotFormat = false;

				if (L < checkheadersize)
				{
					dbglog_WriteNote("Disk image too small for format detection, mounting raw");
				}
				else if (tMacErr::noErr ==
						 (result =
							  vSonyTransfer(false, Temp, i, checkheaderoffset, sonyCount, nullptr)))
				{
					if (const auto image = storage::FindDiskCopyImage(Temp, L))
					{
						NoteWrongChecksums(i, *image);
						gotFormat = true;
						dataOffset = storage::DiskCopyImage::kDataOffset;
						dataSize = image->dataSize;
						tagOffset = image->tagSize == 0 ? 0 : image->tagOffset();
					}
					if (!gotFormat)
					{
						uint16_t drSigWord = do_get_mem_word(&Temp[0x400]);

						if ((0x4244 == drSigWord)	 /* HFS */
							|| (0xD2D7 == drSigWord) /* MFS */
						)
							if ((0x4244 != drSigWord) ||
								(3 == do_get_mem_word(&Temp[0x40E])))			   /* drVBMSt */
								if (0 == (0x01FF & do_get_mem_long(&Temp[0x414]))) /* drAlBlkSiz */
									if (0 ==
										(0x01FF & do_get_mem_long(&Temp[0x418]))) /* clump size */
										if ((Temp[0x424] < 28)
											/* length Volume name */
										)
										{
											gotFormat = true;
										}
					}

					// Handle file with HFS partitions. Based on the Basilisk II find_hfs_partition
					// implementation.
					if (!gotFormat)
					{
						int i;
						for (i = 0; i < checkheaderblocks; i++)
						{
							uint16_t drSigWord = do_get_mem_word(&Temp[512 * i]);
							if (drSigWord == 0x504D)
							{ // HFS partition map magic number.
								uint8_t *map = &Temp[512 * i];
								if (strcmp(reinterpret_cast<const char *>(map + 48), "Apple_HFS") ==
									0)
								{
									dataOffset =
										((map[8] << 24) | (map[9] << 16) | (map[10] << 8) | map[11])
										<< 9;
									dataSize = 512 * ((map[12] << 24) | (map[13] << 16) |
													  (map[14] << 8) | map[15]);
									gotFormat = true;
									break;
								}
							}
						}
					}

					if (!gotFormat)
					{
						dbglog_WriteNote("Unrecognized disk image format, mounting raw");
					}
				}
			}
			if (tMacErr::noErr == result)
			{
				s_sonyMountedMask |= ((uint32_t)1 << i);

				s_imageDataOffset[i] = dataOffset;
				s_imageDataSize[i] = dataSize;
				s_imageTagOffset[i] = tagOffset;

				*driveNo = i;
			}
		}

		if (tMacErr::noErr != result)
		{
			(void)vSonyEject(i);
		}
	}

	return result;
}

/*
	Events that come too fast get lost, and so do those that come before the Mac has started
	from the first disk.  So the next one waits until the Mac reads the last disk, and then
	until it stops reading, or gets its status: it does that once the disk is on the desktop.
*/
static constexpr uint16_t kTicksUntilRead = 30 * 60; // the ROM of an LC takes 4 s
static constexpr uint16_t kTicksAfterRead = 240;
static constexpr uint16_t kTicksAfterStatus = 4;
static uint16_t s_delayUntilNextInsert;

static uint32_t s_mountCallBack = 0;

/* This checks to see if a disk (image) has been inserted */
bool SonyDevice::hasNewDisk() const
{
	return (g_sonyInsertedMask & ~s_sonyMountedMask) != 0;
}

/*
	What tells the Mac about a disk runs at once, even with the interrupts off.  The ROM of a
	PowerBook turns them off to talk to its power manager, and has only 40 microseconds to see each
	answer.  It missed one, and waited for ever as it started.
*/
static bool IsMacBusy()
{
	constexpr uint16_t kInterruptMask = 0x0700;
	return g_rig->config().emPMU && (m68k_getSR_public() & kInterruptMask) != 0;
}

void SonyDevice::update()
{
	TickDiskBox();
	if (s_delayUntilNextInsert != 0)
	{
		--s_delayUntilNextInsert;
	}
	else
	{
		if (s_mountCallBack != 0 && !IsMacBusy())
		{
			DriveIndex i;

			if (tMacErr::noErr == vSonyNextPendingInsert(&i))
			{
				uint32_t data = i;

				if (vSonyIsLocked(i))
				{
					data |= ((uint32_t)0x00FF) << 16;
				}

				g_cpu.diskInsertedPseudoException(s_mountCallBack, data);

				if (!g_sonyRawMode)
				{
					s_delayUntilNextInsert = kTicksUntilRead;
					/*
						but usually will reach kDriveStatus first,
						where shorten delay.
					*/
				}
			}
		}
	}
}

static void KeepNextInsertWaiting()
{
	if (s_delayUntilNextInsert > kTicksAfterStatus) s_delayUntilNextInsert = kTicksAfterRead;
}

static tMacErr Drive_Transfer(bool isWrite, uint32_t buffera, DriveIndex driveNo,
							  uint32_t sonyStart, uint32_t sonyCount, uint32_t *sonyActCount)
{
	tMacErr result;

	QUIET_ENDS();
	KeepNextInsertWaiting();

	if (nullptr != sonyActCount)
	{
		*sonyActCount = 0;
	}

	result = CheckReadableDrive(driveNo);
	if (tMacErr::noErr == result)
	{
		if (isWrite && vSonyIsLocked(driveNo))
		{
			result = tMacErr::vLckdErr;
		}
		else
		{
			uint32_t dataSize = s_imageDataSize[driveNo];
			if (sonyStart > dataSize)
			{
				result = tMacErr::eofErr;
			}
			else
			{
				bool hit_eof = false;
				uint32_t L = dataSize - sonyStart;
				if (L >= sonyCount)
				{
					L = sonyCount;
				}
				else
				{
					hit_eof = true;
				}
				result = vSonyTransferVM(isWrite, buffera, driveNo,
										 s_imageDataOffset[driveNo] + sonyStart, L, sonyActCount);
				if ((tMacErr::noErr == result) && hit_eof)
				{
					result = tMacErr::eofErr;
				}
			}
		}
	}

	return result;
}

static bool s_quitOnEject = false;

void SonyDevice::setQuitOnEject()
{
	s_quitOnEject = true;
}

static tMacErr Drive_Eject(DriveIndex driveNo)
{
	tMacErr result;

	result = CheckReadableDrive(driveNo);
	if (tMacErr::noErr == result)
	{
		s_sonyMountedMask &= ~((uint32_t)1 << driveNo);
		NoteGuestEject(driveNo);
		result = vSonyEject(driveNo);
		if (s_quitOnEject != 0)
		{
			if (!AnyDiskInserted())
			{
				CheckPowerOffBreakpoints();
				g_forceMacOff = true;
			}
		}
	}

	return result;
}

static tMacErr Drive_EjectDelete(DriveIndex driveNo)
{
	tMacErr result;

	result = CheckReadableDrive(driveNo);
	if (tMacErr::noErr == result)
	{
		if (vSonyIsLocked(driveNo))
		{
			result = tMacErr::vLckdErr;
		}
		else
		{
			s_sonyMountedMask &= ~((uint32_t)1 << driveNo);
			result = vSonyEjectDelete(driveNo);
		}
	}

	return result;
}

/* The disks stay in their drives: the guest mounts them again as it boots, when the driver is told
   about each of them. */
static void ForgetMountedDisks()
{
	s_sonyMountedMask = 0;
	s_delayUntilNextInsert = 0;
	s_mountCallBack = 0;
}

void SonyDevice::reset()
{
	ForgetMountedDisks();
	s_quitOnEject = false;
	diskWait_.reset();
	PutBackEjectedDisks();
	RestartDiskBox();
}

/*
	Mini vMac extension for low level access to disk operations.
*/

static constexpr int kCmndDiskNDrives = 1;
static constexpr int kCmndDiskRead = 2;
static constexpr int kCmndDiskWrite = 3;
static constexpr int kCmndDiskEject = 4;
static constexpr int kCmndDiskGetSize = 5;
static constexpr int kCmndDiskGetCallBack = 6;
static constexpr int kCmndDiskSetCallBack = 7;
static constexpr int kCmndDiskQuitOnEject = 8;
static constexpr int kCmndDiskFeatures = 9;
static constexpr int kCmndDiskNextPendingInsert = 10;
static constexpr int kCmndDiskGetRawMode = 11;
static constexpr int kCmndDiskSetRawMode = 12;
static constexpr int kCmndDiskNew = 13;
static constexpr int kCmndDiskGetNewWanted = 14;
static constexpr int kCmndDiskEjectDelete = 15;
static constexpr int kCmndDiskGetName = 16;

static constexpr int kFeatureCmndDisk_RawMode = 0;
static constexpr int kFeatureCmndDisk_New = 1;
static constexpr int kFeatureCmndDisk_NewName = 2;
static constexpr int kFeatureCmndDisk_GetName = 3;

static constexpr int kParamDiskNumDrives = 8;
static constexpr int kParamDiskStart = 8;
static constexpr int kParamDiskCount = 12;
static constexpr int kParamDiskBuffer = 16;
static constexpr int kParamDiskDrive_No = 20;

/*
	Extension trap: handle low-level disk commands
	(NDrives, Insert, Eject, GetSize, GetName, etc.)
	from the guest via the parameter block at p.
*/
void SonyDevice::extnDiskAccess(uint32_t p)
{
	tMacErr result = tMacErr::controlErr;

	switch (get_vm_word(p + EXTN_DAT_COMMND))
	{
		case kCmndVersion:
			put_vm_word(p + EXTN_DAT_VERSION, 2);
			result = tMacErr::noErr;
			break;
		case kCmndDiskNDrives: /* count drives */
			put_vm_word(p + kParamDiskNumDrives, static_cast<uint16_t>(g_driveCount));
			result = tMacErr::noErr;
			break;
		case kCmndDiskRead:
		{
			uint32_t sonyActCount;
			uint32_t buffera = get_vm_long(p + kParamDiskBuffer);
			DriveIndex driveNo = get_vm_word(p + kParamDiskDrive_No);
			uint32_t sonyStart = get_vm_long(p + kParamDiskStart);
			uint32_t sonyCount = get_vm_long(p + kParamDiskCount);

			result = Drive_Transfer(false, buffera, driveNo, sonyStart, sonyCount, &sonyActCount);

			put_vm_long(p + kParamDiskCount, sonyActCount);
		}
		break;
		case kCmndDiskWrite:
		{
			uint32_t sonyActCount;
			uint32_t buffera = get_vm_long(p + kParamDiskBuffer);
			DriveIndex driveNo = get_vm_word(p + kParamDiskDrive_No);
			uint32_t sonyStart = get_vm_long(p + kParamDiskStart);
			uint32_t sonyCount = get_vm_long(p + kParamDiskCount);

			result = Drive_Transfer(true, buffera, driveNo, sonyStart, sonyCount, &sonyActCount);

			put_vm_long(p + kParamDiskCount, sonyActCount);
		}
		break;
		case kCmndDiskEject:
		{
			DriveIndex driveNo = get_vm_word(p + kParamDiskDrive_No);
			result = Drive_Eject(driveNo);
		}
		break;
		case kCmndDiskGetSize:
		{
			DriveIndex driveNo = get_vm_word(p + kParamDiskDrive_No);

			result = CheckReadableDrive(driveNo);
			if (tMacErr::noErr == result)
			{
				put_vm_long(p + kParamDiskCount, s_imageDataSize[driveNo]);
				result = tMacErr::noErr;
			}
		}
		break;
		case kCmndDiskGetCallBack:
			put_vm_long(p + kParamDiskBuffer, s_mountCallBack);
			result = tMacErr::noErr;
			break;
		case kCmndDiskSetCallBack:
			s_mountCallBack = get_vm_long(p + kParamDiskBuffer);
			result = tMacErr::noErr;
			break;
		case kCmndDiskQuitOnEject:
			s_quitOnEject = true;
			result = tMacErr::noErr;
			break;
		case kCmndDiskFeatures:
		{
			uint32_t v =
				(0 | ((uint32_t)1 << kFeatureCmndDisk_RawMode) |
				 ((uint32_t)1 << kFeatureCmndDisk_New) | ((uint32_t)1 << kFeatureCmndDisk_NewName) |
				 ((uint32_t)1 << kFeatureCmndDisk_GetName));

			put_vm_long(p + EXTN_DAT_PARAMS + 0, v);
			result = tMacErr::noErr;
		}
		break;
		case kCmndDiskNextPendingInsert:
		{
			DriveIndex i;

			result = vSonyNextPendingInsert(&i);
			if (tMacErr::noErr == result)
			{
				put_vm_word(p + kParamDiskDrive_No, i);
			}
		}
		break;
		case kCmndDiskGetRawMode:
			put_vm_word(p + kParamDiskBuffer, g_sonyRawMode);
			result = tMacErr::noErr;
			break;
		case kCmndDiskSetRawMode:
			g_sonyRawMode = get_vm_word(p + kParamDiskBuffer);
			result = tMacErr::noErr;
			break;
		case kCmndDiskNew:
		{
			uint32_t count = get_vm_long(p + EXTN_DAT_PARAMS + 0);
			PbufIndex pbufNo = get_vm_word(p + EXTN_DAT_PARAMS + 4);
			/* reserved word at offset 6, should be zero */

			result = tMacErr::noErr;

			if (pbufNo != NOT_A_PBUF)
			{
				result = CheckPbuf(pbufNo);
				if (tMacErr::noErr == result)
				{
					g_sonyNewDiskWanted = true;
					g_sonyNewDiskSize = count;
					if (g_sonyNewDiskName != NOT_A_PBUF)
					{
						PbufDispose(g_sonyNewDiskName);
					}
					g_sonyNewDiskName = pbufNo;
				}
			}
			else
			{
				g_sonyNewDiskWanted = true;
				g_sonyNewDiskSize = count;
			}
		}
		break;
		case kCmndDiskGetNewWanted:
			put_vm_word(p + kParamDiskBuffer, g_sonyNewDiskWanted);
			result = tMacErr::noErr;
			break;
		case kCmndDiskEjectDelete:
		{
			DriveIndex driveNo = get_vm_word(p + kParamDiskDrive_No);
			result = Drive_EjectDelete(driveNo);
		}
		break;
		case kCmndDiskGetName:
		{
			DriveIndex driveNo = get_vm_word(p + EXTN_DAT_PARAMS + 0);
			/* reserved word at offset 2, should be zero */
			result = CheckReadableDrive(driveNo);
			if (tMacErr::noErr == result)
			{
				PbufIndex pbufNo;
				result = vSonyGetName(driveNo, &pbufNo);
				put_vm_word(p + EXTN_DAT_PARAMS + 4, pbufNo);
			}
		}
		break;
	}

	put_vm_word(p + EXTN_DAT_RESULT, static_cast<uint16_t>(result));
}


/*
	Mini vMac extension that implements most of the logic
	of the replacement disk driver patched into the emulated g_rom.
	(sony_driver in ROMEMDEV.c)

	This logic used to be completely contained in the 68k code
	of the replacement driver, using only the low level
	disk access extension.
*/

/* Sony Variable Drive Setting Offsets */

#define kTrack 0					 /* Current Track */
static constexpr int kWriteProt = 2; /* FF if Write Protected, 00 if readable */
static constexpr int kDiskInPlace = 3;
/*
	00 = No Disk, 01 = Disk In,
	2 = MacOS Read, FC-FF = Just Ejected
*/
static constexpr int kInstalled = 4;
/* 00 = Unknown, 01 = Installed, FF = Not Installed */
static constexpr int kSides = 5;
/* 00 if Single Sided Drive, FF if Doubled Sided Drive */
static constexpr int kQLink = 6;	 /* Link to Next Drive */
static constexpr int kQType = 10;	 /* Drive Type (0 = Size Saved, 1 = Very Large) */
static constexpr int kQDriveNo = 12; /* Drive Number (1 = Internal, 2 = External) */
static constexpr int kQRefNum = 14;
/* Driver Reference Number (-5 for .Sony, FFFB) */
static constexpr int kQDrvSz = 18;	/* size, low-order word */
static constexpr int kQDrvSz2 = 20; /* size, hi-order word */

static constexpr int kTwoSideFmt = 18;
/* FF if double-sided format, 00 if single-sided format */
static constexpr int kNewIntf = 19;
/* FF if new 800K interface or 00 if old 400K interface */
static constexpr int kDriveErrs = 20; /* Drive Soft Errors */

/* Sony Driver Control Call csCodes */

static constexpr int kKillIO = 1;
static constexpr int kVerifyDisk = 5;
static constexpr int kFormatDisk = 6;
static constexpr int kEjectDisk = 7;
static constexpr int kSetTagBuffer = 8;
static constexpr int kTrackCacheControl = 9;
#define kGetIconID 20
static constexpr int kDriveIcon = 21;
#define kMediaIcon 22
static constexpr int kDriveInfo = 23;
#define kFormatCopy 21315

/* Sony Driver Status Call csCodes */

#define kReturnFormatList 6
static constexpr int kDriveStatus = 8;
#define kMFMStatus 10
#define kDuplicatorVersionSupport 17494

/* Parameter Block Offsets */

#define kqLink 0
#define kqType 4
#define kioTrap 6
#define kioCmdAddr 8
#define kioCompletion 12
#define kioResult 16
#define kioNamePtr 18
#define kioVRefNum 22
#define kioRefNum 24
#define kcsCode 26
#define kcsParam 28
#define kioBuffer 32	/* buffer to store data into */
#define kioReqCount 36	/* Requested Number of Bytes */
#define kioActCount 40	/* Actual Number of Bytes obtained */
#define kioPosMode 44	/* Positioning Mode */
#define kioPosOffset 46 /* Position Offset */

/* Positioning Modes */

#define kfsAtMark 0	   /* At Mark (Ignore PosOffset) */
#define kfsFromStart 1 /* At Start (PosOffset is absolute) */
#define kfsFromLEOF 2  /* From Logical End of File - PosOffset */
#define kfsFromMark 3  /* At Mark + PosOffset */

/* Device Control Entry Offsets */

#define kdCtlPosition 16


#define SONY_VARS_PTR 0x0134
#define FIRST_DRIVE_VARS_OFFSET 0x004A
#define EACH_DRIVE_VARS_SIZE 0x0042

static uint32_t sony_MinSonVarsSize()
{
	auto m = g_rig->config().model;
	if (m <= MacModel::Mac512K) return 0x000000FA;
	return 0x00000310;
}
#define MIN_SON_VARS_SIZE sony_MinSonVarsSize()

#define kcom_checkval 0x841339E2

#define SONY_DO_LOG 0

static uint32_t s_tagBuffer;

static uint32_t DriveVarsLocation(DriveIndex driveNo)
{
	uint32_t SonyVars = get_vm_long(SONY_VARS_PTR);

	if (driveNo < g_driveCount)
	{
		return SonyVars + FIRST_DRIVE_VARS_OFFSET + EACH_DRIVE_VARS_SIZE * driveNo;
	}
	else
	{
		return 0;
	}
}

static tMacErr Sony_Mount(uint32_t p)
{
	uint32_t data = get_vm_long(p + EXTN_DAT_PARAMS + 0);
	tMacErr result = tMacErr::miscErr;
	DriveIndex i = data & 0x0000FFFF;
	uint32_t dvl = DriveVarsLocation(i);

	if (0 == dvl)
	{
#if SONY_DO_LOG
		dbglog_WriteNote("Sony : Mount : no dvl");
#endif

		result = tMacErr::nsDrvErr;
	}
	else if (get_vm_byte(dvl + kDiskInPlace) == 0x00)
	{
		uint32_t L = s_imageDataSize[i] >> 9; /* block count */

#if SONY_DO_LOG
		dbglog_StartLine();
		dbglog_writeCStr("Sony : Mount : Drive=");
		dbglog_writeHex(i);
		dbglog_writeCStr(", L=");
		dbglog_writeHex(L);
		dbglog_writeReturn();
#endif

		auto mdl = g_rig->config().model;
		if ((L == 800) || (mdl > MacModel::Mac512K && L == 1600))
		{
			if (mdl <= MacModel::Mac512K)
			{
				put_vm_byte(dvl + kTwoSideFmt, 0x00);
				/* Drive i Single Format */
				put_vm_byte(dvl + kNewIntf, 0x00);
				/* Drive i doesn't use new interface */
			}
			else
			{
				if (L == 800)
				{
					put_vm_byte(dvl + kTwoSideFmt, 0x00);
					/* Drive i Single Format */
				}
				else
				{
					put_vm_byte(dvl + kTwoSideFmt, 0xFF);
					/* Drive Double Format */
				}
				put_vm_byte(dvl + kNewIntf, 0xFF);
				/* Drive i uses new interface */
			}
			put_vm_word(dvl + kQType, 0x00); /* Drive Type */
			put_vm_word(dvl + kDriveErrs, 0x0000);
			/* Drive i has no errors */
		}
		else
		{
			put_vm_word(dvl + kQRefNum, 0xFFFE); /* Driver */
			put_vm_word(dvl + kQType, 0x01);	 /* Drive Type */
			put_vm_word(dvl + kQDrvSz, L);
			put_vm_word(dvl + kQDrvSz2, L >> 16);
		}

		put_vm_byte(dvl + kWriteProt, data >> 16);
		put_vm_byte(dvl + kDiskInPlace, 0x01); /* Drive Disk Inserted */

		put_vm_long(p + EXTN_DAT_PARAMS + 4, i + 1);
		/* PostEvent Disk Inserted eventMsg */
		result = tMacErr::noErr;
	}
	else
	{
		/* disk already in place, a mistake has been made */
#if SONY_DO_LOG
		dbglog_WriteNote("Sony : Mount : already in place");
#endif
	}

	return result;
}

static tMacErr Sony_PrimeTags(DriveIndex driveNo, uint32_t sonyStart, uint32_t sonyCount,
							  bool isWrite)
{
	tMacErr result = tMacErr::noErr;
	uint32_t tagOffset = s_imageTagOffset[driveNo];

	if ((0 != tagOffset) && (sonyCount > 0))
	{
		uint32_t block = sonyStart >> 9;
		uint32_t n = sonyCount >> 9; /* is >= 1 if get here */

		tagOffset += block * 12;

		if (0 != s_tagBuffer)
		{
			uint32_t count = 12 * n;
			result = vSonyTransferVM(isWrite, s_tagBuffer, driveNo, tagOffset, count, nullptr);
			if (tMacErr::noErr == result)
			{
				MoveBytesVM(s_tagBuffer + count - 12, 0x02FC, 12);
			}
		}
		else
		{
			if (!isWrite)
			{
				/* only need to read the last block tags */
				uint32_t count = 12;
				tagOffset += 12 * (n - 1);
				result = vSonyTransferVM(false, 0x02FC, driveNo, tagOffset, count, nullptr);
			}
			else
			{
				uint32_t count = 12;
				uint16_t BufTgFBkNum = get_vm_word(0x0302);
				do
				{
					put_vm_word(0x0302, BufTgFBkNum);
					result = vSonyTransferVM(true, 0x02FC, driveNo, tagOffset, count, nullptr);
					if (tMacErr::noErr != result)
					{
						return result;
					}
					BufTgFBkNum += 1;
					tagOffset += 12;
				} while (--n != 0);
			}
		}
	}

	return result;
}

/* Handles I/O to disks */
static tMacErr Sony_Prime(uint32_t p)
{
	tMacErr result;
	uint32_t sonyCount;
	uint32_t sonyStart;
	uint32_t sonyActCount = 0;
	uint32_t ParamBlk = get_vm_long(p + EXTN_DAT_PARAMS + 0);
	uint32_t DeviceCtl = get_vm_long(p + EXTN_DAT_PARAMS + 4);
	DriveIndex driveNo = get_vm_word(ParamBlk + kioVRefNum) - 1;
	uint16_t IOTrap = get_vm_word(ParamBlk + kioTrap);
	uint32_t dvl = DriveVarsLocation(driveNo);

	if (0 == dvl)
	{
#if SONY_DO_LOG
		dbglog_WriteNote("Sony : Prime : no dvl");
#endif

		result = tMacErr::nsDrvErr;
	}
	else if (0xA002 != (IOTrap & 0xF0FE))
	{
#if SONY_DO_LOG
		dbglog_WriteNote("Sony : Prime : "
						 "not read (0xA002) or write (0xA003)");
#endif

		result = tMacErr::controlErr;
	}
	else
	{
		bool isWrite = (0 != (IOTrap & 0x0001));
		uint8_t DiskInPlaceV = get_vm_byte(dvl + kDiskInPlace);

		if (DiskInPlaceV != 0x02)
		{
			if (DiskInPlaceV == 0x01)
			{
				put_vm_byte(dvl + kDiskInPlace, 0x02); /* Clamp Drive */
			}
			else
			{
				result = tMacErr::offLinErr;
				/*
					if don't check for this, will go right
					ahead and boot off a disk that hasn't
					been mounted yet by Sony_Update.
					(disks other than the boot disk aren't
					seen unless mounted by Sony_Update)
				*/
				goto done;
			}
		}

		sonyStart = get_vm_long(DeviceCtl + kdCtlPosition);

		sonyCount = get_vm_long(ParamBlk + kioReqCount);

#if SONY_DO_LOG
		dbglog_StartLine();
		dbglog_writeCStr("Sony : Prime : Drive=");
		dbglog_writeHex(driveNo);
		dbglog_writeCStr(", isWrite=");
		dbglog_writeHex(isWrite);
		dbglog_writeCStr(", Start=");
		dbglog_writeHex(sonyStart);
		dbglog_writeCStr(", Count=");
		dbglog_writeHex(sonyCount);
		dbglog_writeReturn();
#endif

		if ((0 != (sonyStart & 0x1FF)) || (0 != (sonyCount & 0x1FF)))
		{
			/* only whole blocks allowed */
			result = tMacErr::paramErr;
		}
		else if (isWrite && (get_vm_byte(dvl + kWriteProt) != 0))
		{
			result = tMacErr::wPrErr;
		}
		else
		{
			uint32_t buffera = get_vm_long(ParamBlk + kioBuffer);
			result = Drive_Transfer(isWrite, buffera, driveNo, sonyStart, sonyCount, &sonyActCount);
			if (tMacErr::noErr == result)
			{
				result = Sony_PrimeTags(driveNo, sonyStart, sonyCount, isWrite);
			}
			put_vm_long(DeviceCtl + kdCtlPosition, sonyStart + sonyActCount);
		}
	}

done:
	put_vm_word(ParamBlk + kioResult, static_cast<uint16_t>(result));
	put_vm_long(ParamBlk + kioActCount, sonyActCount);

	if (tMacErr::noErr != result)
	{
		put_vm_word(0x0142 /* DskErr */, static_cast<uint16_t>(result));
	}
	return result;
}

/* Implements control csCodes for the Sony driver */
static tMacErr Sony_Control(uint32_t p)
{
	tMacErr result;
	uint32_t ParamBlk = get_vm_long(p + EXTN_DAT_PARAMS + 0);
	/* uint32_t DeviceCtl = get_vm_long(p + EXTN_DAT_PARAMS + 4); */
	uint16_t OpCode = get_vm_word(ParamBlk + kcsCode);

	if (kKillIO == OpCode)
	{
#if SONY_DO_LOG
		dbglog_WriteNote("Sony : Control : kKillIO");
#endif

		result = tMacErr::miscErr;
	}
	else if (kSetTagBuffer == OpCode)
	{
#if SONY_DO_LOG
		dbglog_WriteNote("Sony : Control : kSetTagBuffer");
#endif

		s_tagBuffer = get_vm_long(ParamBlk + kcsParam);
		result = tMacErr::noErr;
	}
	else if (kTrackCacheControl == OpCode)
	{
#if SONY_DO_LOG
		dbglog_WriteNote("Sony : Control : kTrackCacheControl");
#endif

		if (g_rig->config().model <= MacModel::Mac512K)
		{
			result = tMacErr::controlErr;
		}
		else
		{
			result = tMacErr::noErr;
			/* not implemented, but pretend we did it */
		}
	}
	else
	{
		DriveIndex driveNo = get_vm_word(ParamBlk + kioVRefNum) - 1;
		uint32_t dvl = DriveVarsLocation(driveNo);

		if (0 == dvl)
		{
#if SONY_DO_LOG
			dbglog_WriteNote("Sony : Control : no dvl");
#endif

			result = tMacErr::nsDrvErr;
		}
		else if (get_vm_byte(dvl + kDiskInPlace) == 0)
		{
#if SONY_DO_LOG
			dbglog_WriteNote("Sony : Control : not DiskInPlace");
#endif

			result = tMacErr::offLinErr;
		}
		else
		{
			switch (OpCode)
			{
				case kVerifyDisk:
#if SONY_DO_LOG
					dbglog_WriteNote("Sony : Control : kVerifyDisk");
#endif

					result = tMacErr::noErr;
					break;
				case kEjectDisk:
#if SONY_DO_LOG
					dbglog_StartLine();
					dbglog_writeCStr("Sony : Control : kEjectDisk : ");
					dbglog_writeHex(driveNo);
					dbglog_writeReturn();
#endif

					put_vm_byte(dvl + kWriteProt, 0x00);
					/* Drive Writeable */
					put_vm_byte(dvl + kDiskInPlace, 0x00);
					/* Drive No Disk */
					put_vm_word(dvl + kQRefNum, 0xFFFB);
					/* Drive i uses .Sony */

					result = Drive_Eject(driveNo);
					break;
				case kFormatDisk:
#if SONY_DO_LOG
					dbglog_StartLine();
					dbglog_writeCStr("Sony : Control : kFormatDisk : ");
					dbglog_writeHex(driveNo);
					dbglog_writeReturn();
#endif

					result = tMacErr::noErr;
					break;
				case kDriveIcon:
#if SONY_DO_LOG
					dbglog_StartLine();
					dbglog_writeCStr("Sony : Control : kDriveIcon : ");
					dbglog_writeHex(driveNo);
					dbglog_writeReturn();
#endif

					if (get_vm_word(dvl + kQType) != 0)
					{
						/* Our romBase won't do: it's the address in 24-bit mode */
						static constexpr uint32_t kROMBase = 0x02AE;
						put_vm_long(ParamBlk + kcsParam, get_vm_long(kROMBase) + g_diskIconOffset);
						result = tMacErr::noErr;
					}
					else
					{
						result = tMacErr::controlErr;
						/*
							Driver can't respond to
							this Control call (-17)
						*/
					}
					break;
				case kDriveInfo:
					if (g_rig->config().isSEOrLater())
					{
						uint32_t v;

#if SONY_DO_LOG
						dbglog_StartLine();
						dbglog_writeCStr("Sony : Control : kDriveInfo : ");
						dbglog_writeHex(kDriveIcon);
						dbglog_writeReturn();
#endif

						if (get_vm_word(dvl + kQType) != 0)
						{
							v = 0x00000001; /* unspecified drive */
						}
						else
						{
							v = 0x00000003; /* 800K Drive */
						}
						if (driveNo != 0)
						{
							v += 0x00000900;
							/* Secondary External Drive */
						}
						put_vm_long(ParamBlk + kcsParam, v);
						result = tMacErr::noErr; /* No error (0) */
					}
					else
					{
						result = tMacErr::controlErr;
						/*
							Pre-SE models don't support
							kDriveInfo — matches reference
							where case is #if'd out and
							default returns controlErr
						*/
					}
					break;
				default:
#if SONY_DO_LOG
					dbglog_StartLine();
					dbglog_writeCStr("Sony : Control : OpCode : ");
					dbglog_writeHex(OpCode);
					dbglog_writeReturn();
#endif
					result = tMacErr::controlErr;
					/*
						Driver can't respond to
						this Control call (-17)
					*/
					break;
			}
		}
	}

	if (tMacErr::noErr != result)
	{
		put_vm_word(0x0142 /* DskErr */, static_cast<uint16_t>(result));
	}
	return result;
}

/* Handles the DriveStatus call */
static tMacErr Sony_Status(uint32_t p)
{
	tMacErr result;
	uint32_t ParamBlk = get_vm_long(p + EXTN_DAT_PARAMS + 0);
	/* uint32_t DeviceCtl = get_vm_long(p + EXTN_DAT_PARAMS + 4); */
	uint16_t OpCode = get_vm_word(ParamBlk + kcsCode);

#if SONY_DO_LOG
	dbglog_StartLine();
	dbglog_writeCStr("Sony : Sony_Status OpCode = ");
	dbglog_writeHex(OpCode);
	dbglog_writeReturn();
#endif

	if (kDriveStatus == OpCode)
	{
		DriveIndex driveNo = get_vm_word(ParamBlk + kioVRefNum) - 1;
		uint32_t src = DriveVarsLocation(driveNo);
		if (src == 0)
		{
			result = tMacErr::nsDrvErr;
		}
		else
		{
			if (s_delayUntilNextInsert > kTicksAfterStatus)
			{
				s_delayUntilNextInsert = kTicksAfterStatus;
			}
			MoveBytesVM(src, ParamBlk + kcsParam, 22);
			result = tMacErr::noErr;
		}
	}
	else
	{
		result = tMacErr::statusErr;
	}

	if (tMacErr::noErr != result)
	{
		put_vm_word(0x0142 /* DskErr */, static_cast<uint16_t>(result));
	}
	return result;
}

static tMacErr Sony_Close(uint32_t p)
{
	UNUSED(p);
	return tMacErr::closErr; /* Can't Close Driver */
}

/* Are they in the Mac's list?  Not after MODE32, which goes through the startup of the ROM twice
   without a reset. */
static bool HasDrives()
{
	static constexpr uint32_t kDrvQHead = 0x0308 + 2;
	static constexpr int kMaxDrives = 100; /* if the list is damaged */
	if (s_mountCallBack == 0) return false;
	const uint32_t ours = DriveVarsLocation(0) + kQLink;
	uint32_t drive = get_vm_long(kDrvQHead);
	for (int i = 0; drive != 0 && i < kMaxDrives; i++)
	{
		if (drive == ours) return true;
		drive = get_vm_long(drive);
	}
	return false;
}

static tMacErr Sony_OpenA(uint32_t p)
{
#if SONY_DO_LOG
	dbglog_WriteNote("Sony : OpenA");
#endif

	if (HasDrives())
	{
		return tMacErr::opWrErr; /* driver already open */
	}
	else
	{
		ForgetMountedDisks();

		uint32_t L = FIRST_DRIVE_VARS_OFFSET + EACH_DRIVE_VARS_SIZE * g_driveCount;

		if (L < MIN_SON_VARS_SIZE)
		{
			L = MIN_SON_VARS_SIZE;
		}

		put_vm_long(p + EXTN_DAT_PARAMS + 0, L);

		return tMacErr::noErr;
	}
}

static tMacErr Sony_OpenB(uint32_t p)
{
	int16_t i;
	uint32_t dvl;

#if SONY_DO_LOG
	dbglog_WriteNote("Sony : OpenB");
#endif

	uint32_t SonyVars = get_vm_long(p + EXTN_DAT_PARAMS + 4);
	/* uint32_t ParamBlk = get_vm_long(p + EXTN_DAT_PARAMS + 24); (unused) */
	uint32_t DeviceCtl = 0;
	if (g_rig->config().model > MacModel::Mac512K)
	{
		DeviceCtl = get_vm_long(p + EXTN_DAT_PARAMS + 28);
	}

	put_vm_long(SonyVars + 16 /* checkval */, kcom_checkval);
	put_vm_long(SonyVars + 20 /* pokeaddr */, g_rig->config().extnBlockBase);
	put_vm_word(SonyVars + 24 /* g_driveCount */, static_cast<uint16_t>(g_driveCount));
	put_vm_word(SonyVars + 26 /* DiskExtn */, kExtnDisk);

	put_vm_long(SONY_VARS_PTR, SonyVars);

	for (i = 0; (dvl = DriveVarsLocation(i)) != 0; ++i)
	{
		put_vm_byte(dvl + kDiskInPlace, 0x00); /* Drive i No Disk */
		put_vm_byte(dvl + kInstalled, 0x01);   /* Drive i Installed */
		if (g_rig->config().model <= MacModel::Mac512K)
		{
			put_vm_byte(dvl + kSides, 0x00);
			/* Drive i Single Sided */
		}
		else
		{
			put_vm_byte(dvl + kSides, 0xFF);
			/* Drive i Double Sided */
		}
		put_vm_word(dvl + kQDriveNo, i + 1); /* Drive i is Drive 1 */
		put_vm_word(dvl + kQRefNum, 0xFFFB); /* Drive i uses .Sony */
	}

	{
		uint32_t UTableBase = get_vm_long(0x011C);

		put_vm_long(UTableBase + 4 * 1, get_vm_long(UTableBase + 4 * 4));
		/* use same drive for hard disk as used for sony floppies */
	}

	if (g_rig->config().model > MacModel::Mac512K)
	{
		/* driver version in driver i/o queue header */
		put_vm_byte(DeviceCtl + 7, 1);
	}

	if (g_rig->config().model <= MacModel::Mac512K)
	{
		/* init Drive Queue */
		put_vm_word(0x308, 0);
		put_vm_long(0x308 + 2, 0);
		put_vm_long(0x308 + 6, 0);
	}

	put_vm_long(p + EXTN_DAT_PARAMS + 8, SonyVars + FIRST_DRIVE_VARS_OFFSET + kQLink);
	put_vm_word(p + EXTN_DAT_PARAMS + 12, EACH_DRIVE_VARS_SIZE);
	put_vm_word(p + EXTN_DAT_PARAMS + 14, static_cast<uint16_t>(g_driveCount));
	put_vm_word(p + EXTN_DAT_PARAMS + 16, 1);
	put_vm_word(p + EXTN_DAT_PARAMS + 18, 0xFFFB);
	if (g_rig->config().model <= MacModel::Mac512K)
	{
		put_vm_long(p + EXTN_DAT_PARAMS + 20, 0);
	}
	else
	{
		put_vm_long(p + EXTN_DAT_PARAMS + 20, SonyVars + 28 /* NullTask */);
	}

	s_tagBuffer = 0;

	return tMacErr::noErr;
}

static tMacErr Sony_OpenC(uint32_t p)
{
#if SONY_DO_LOG
	dbglog_WriteNote("Sony : OpenC");
#endif

	s_mountCallBack = get_vm_long(p + EXTN_DAT_PARAMS + 0);
	if (g_rig->config().isIIFamily())
	{
		s_mountCallBack |= 0x40000000;
	}
	return tMacErr::noErr;
}

static constexpr int kCmndSonyPrime = 1;
static constexpr int kCmndSonyControl = 2;
static constexpr int kCmndSonyStatus = 3;
static constexpr int kCmndSonyClose = 4;
static constexpr int kCmndSonyOpenA = 5;
static constexpr int kCmndSonyOpenB = 6;
static constexpr int kCmndSonyOpenC = 7;
static constexpr int kCmndSonyMount = 8;

uint16_t SonyDevice::primeWait(uint32_t p)
{
	const uint32_t request = get_vm_long(p + EXTN_DAT_PARAMS);
	const DiskClock clock{
		.now = g_ict.getCurrent(),
		.perSecond = ScriptCyclesPerSecond(),
		.perCpuCycle = static_cast<uint32_t>(kCycleScale * g_rig->config().clockMult),
	};
	const uint32_t step = diskWait_.poll(request, get_vm_long(request + kioReqCount), clock);
	if (step == 0) return 0;
	g_cpu.setCyclesRemaining(g_cpu.getCyclesRemaining() - static_cast<int32_t>(step));
	return 1;
}

/*
	Extension trap: dispatch the Sony replacement driver.
	Handles Open (three phases), Prime, Control, Status,
	and Close through the parameter block at p.
*/
void SonyDevice::extnSonyAccess(uint32_t p)
{
	tMacErr result;

	switch (get_vm_word(p + EXTN_DAT_COMMND))
	{
		case kCmndVersion:
			put_vm_word(p + EXTN_DAT_VERSION, 0);
			result = tMacErr::noErr;
			break;
		case kCmndSonyPrime:
			result = Sony_Prime(p);
			break;
		case kCmndPrimeWait:
			put_vm_word(p + EXTN_DAT_RESULT, primeWait(p));
			return; /* not a tMacErr */
		case kCmndSonyControl:
			result = Sony_Control(p);
			break;
		case kCmndSonyStatus:
			result = Sony_Status(p);
			break;
		case kCmndSonyClose:
			result = Sony_Close(p);
			break;
		case kCmndSonyOpenA:
			result = Sony_OpenA(p);
			break;
		case kCmndSonyOpenB:
			result = Sony_OpenB(p);
			break;
		case kCmndSonyOpenC:
			result = Sony_OpenC(p);
			break;
		case kCmndSonyMount:
			result = Sony_Mount(p);
			break;
		default:
			result = tMacErr::controlErr;
			break;
	}

	put_vm_word(p + EXTN_DAT_RESULT, static_cast<uint16_t>(result));
}