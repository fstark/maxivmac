/*
	disk_notices.cpp
*/

#include "platform/common/disk_notices.h"

#include <utility>

static std::string WordsFor(const DiskNews &news, bool isDrawerOpen)
{
	switch (news.reason)
	{
		case DiskBox::Reason::User:
			return {};
		case DiskBox::Reason::Chosen: // it was seen in the drawer
			return isDrawerOpen ? std::string{} : "Inserted " + news.label + ", as you chose";
		case DiskBox::Reason::Asked:
			return "Inserted " + news.label + ", as the Mac asked";
		case DiskBox::Reason::Next:
			return "Inserted " + news.label + ", the next one";
		case DiskBox::Reason::Start:
			return news.label + " is back in its drive";
	}
	return {};
}

DiskNotices::Notice DiskNotices::add(const DiskNews &news, Drawer drawer, uint64_t now)
{
	const bool isOpen = drawer != Drawer::Closed;
	switch (news.kind)
	{
		case DiskNews::Kind::Inserted:
		{
			empty_ = {};
			const bool isWanted = news.reason == DiskBox::Reason::User || news.reason == DiskBox::Reason::Chosen;
			/* Someone who opened it to look isn't done */
			return {.closesDrawer = isOpen && (isWanted || drawer == Drawer::OpenedByItself),
					.words = WordsFor(news, isOpen)};
		}
		case DiskNews::Kind::CameOut:
			/* The Mac can have asked for another one just before */
			if (!isOff_) empty_ = Empty{news.label, empty_ && empty_->isNeeded, now};
			return {};
		case DiskNews::Kind::NothingToStart:
		case DiskNews::Kind::CannotGive:
			empty_ = Empty{news.label, true, now};
			return {};
		case DiskNews::Kind::MustChoose:
			return {.opensDrawer = !isOpen};
		case DiskNews::Kind::SwitchedOff:
		case DiskNews::Kind::Restarts:
			empty_ = {};
			isOff_ = news.kind == DiskNews::Kind::SwitchedOff;
			return {};
	}
	return {};
}

DiskNotices::Notice DiskNotices::wait(Drawer drawer, bool hasHardDisk, uint64_t now)
{
	/* With one drive, a disk comes out each time that the Mac needs the other one */
	static constexpr uint64_t kPatienceMs = 1000;
	if (!empty_ || now - empty_->since < kPatienceMs) return {};
	const Empty empty = *std::exchange(empty_, {});
	if (drawer != Drawer::Closed) return {};
	if (hasHardDisk && !empty.isNeeded) return {.words = empty.label + " came out"};
	return {.opensDrawer = true};
}
