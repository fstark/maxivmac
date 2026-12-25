/*
	guest_dialog.cpp — Dialog Manager introspection.

	Reads the front window's dialog item list from guest memory
	using the standard DialogRecord / DITL layout (IM I-400..I-421).
*/
#include "guest/guest_dialog.h"
#include "guest/guest_mem.h"
#include <algorithm>
#include <cctype>

namespace guest
{

/* ── Low-memory globals ───────────────────────────────── */

static constexpr GuestAddr kWindowList = 0x09D6; // Ptr to front window

/* ── WindowRecord offsets ─────────────────────────────── */

static constexpr int kPortRect = 16;	   // Rect (8 bytes) within GrafPort
static constexpr int kPortBounds = 8;	   // BitMap.bounds
static constexpr int kPortVersion = 6;	   // high bits set: a CGrafPort...
static constexpr int kPortPixMap = 2;	   // ...with this handle instead of a BitMap
static constexpr int kWindowKind = 108;

/* ── DialogRecord offsets (relative to start of WindowRecord) ─── */

static constexpr int kDlgItems = 156;	 // Handle to item list
static constexpr int kDlgADefItem = 168; // INTEGER — default button item number

/* ── Constants ────────────────────────────────────────── */

static constexpr int16_t kDialogKind = 2;

/* ── Item contents ────────────────────────────────────── */

/* Replace ^0 to ^3 by the strings given to ParamText */
static std::string withParamText(const std::string &text)
{
	static constexpr GuestAddr kDAStrings = 0x0AA0; // four handles
	std::string out;
	for (size_t i = 0; i < text.size(); ++i)
	{
		if (text[i] == '^' && i + 1 < text.size() && text[i + 1] >= '0' && text[i + 1] <= '3')
		{
			const auto n = static_cast<GuestAddr>(text[++i] - '0');
			out += peekPString(deref(peek32(kDAStrings + 4 * n)));
		}
		else
			out += text[i];
	}
	return out;
}

/* What the item shows now: the program may have changed it since the template */
static void readLiveItem(GuestAddr handle, DialogItem &item)
{
	static constexpr int kCtlHilite = 17, kCtlValue = 18, kCtlTitle = 40;
	const GuestAddr p = deref(handle);
	if (p == 0) return;
	switch (item.type)
	{
		case DialogItemType::Button:
		case DialogItemType::CheckBox:
		case DialogItemType::RadioButton:
		case DialogItemType::ResControl:
			item.text = peekPString(p + kCtlTitle);
			item.value = peekS16(p + kCtlValue);
			if (peek8(p + kCtlHilite) >= 254) item.enabled = false;
			break;
		case DialogItemType::StaticText:
		case DialogItemType::EditText:
			item.text = peekText(p, handleSize(handle));
			break;
		default:
			break;
	}
}

/* ── DITL walk ────────────────────────────────────────── */

/*
	DITL in-memory format (from IM I-421):
	  word: itemCount - 1 (number of items minus one)
	  For each item:
		long:  reserved (handle placeholder, used at runtime)
		Rect:  bounds (8 bytes)
		byte:  type (high bit = disabled flag, low 7 = item type)
		byte:  dataLen
		byte[dataLen]: item data (Pascal string for buttons/text, etc.)
		[pad to even boundary]
*/

static std::vector<DialogItem> walkDITL(GuestAddr itemsPtr)
{
	std::vector<DialogItem> items;

	int16_t count = peekS16(itemsPtr) + 1;
	GuestAddr p = itemsPtr + 2;

	for (int i = 0; i < count; i++)
	{
		DialogItem item;
		item.index = i + 1;

		const GuestAddr handle = peek32(p);
		p += 4;
		item.bounds = peekRect(p);
		p += 8;

		uint8_t typeByte = peek8(p);
		p += 1;

		item.enabled = (typeByte & 0x80) == 0;
		uint8_t rawType = typeByte & 0x7F;

		// Map raw type code to our enum
		switch (rawType)
		{
			case 4:
				item.type = DialogItemType::Button;
				break;
			case 5:
				item.type = DialogItemType::CheckBox;
				break;
			case 6:
				item.type = DialogItemType::RadioButton;
				break;
			case 7:
				item.type = DialogItemType::ResControl;
				break;
			case 8:
				item.type = DialogItemType::StaticText;
				break;
			case 16:
				item.type = DialogItemType::EditText;
				break;
			case 32:
				item.type = DialogItemType::Icon;
				break;
			case 64:
				item.type = DialogItemType::Picture;
				break;
			default:
				item.type = DialogItemType::UserItem;
				break;
		}

		uint8_t dataLen = peek8(p);
		p += 1;

		// For buttons, static text, and edit text: data is text content
		if (rawType == 4 || rawType == 5 || rawType == 6 || rawType == 8 || rawType == 16)
		{
			item.text = peekText(p, dataLen);
		}
		readLiveItem(handle, item);
		if (item.type == DialogItemType::StaticText) item.text = withParamText(item.text);

		p += dataLen;
		// Pad to even boundary
		if (dataLen % 2 != 0) p += 1;

		items.push_back(std::move(item));
	}

	return items;
}

/* ── Public API ───────────────────────────────────────── */

Point windowOrigin(GuestAddr window)
{
	const bool color = (peek16(window + kPortVersion) & 0xC000) == 0xC000;
	const GuestAddr bounds = color ? deref(peek32(window + kPortPixMap)) + 6 : window + kPortBounds;
	return {static_cast<int16_t>(-peekS16(bounds + 2)), static_cast<int16_t>(-peekS16(bounds))};
}

std::optional<DialogInfo> readDialog(GuestAddr window)
{
	if (window == 0 || peekS16(window + kWindowKind) != kDialogKind) return std::nullopt;

	DialogInfo info;
	info.windowPtr = window;
	info.portRect = peekRect(window + kPortRect);
	info.origin = windowOrigin(window);
	info.defaultItem = peekS16(window + kDlgADefItem);

	const GuestAddr items = deref(peek32(window + kDlgItems));
	if (items == 0) return std::nullopt;
	info.items = walkDITL(items);
	return info;
}

std::optional<DialogInfo> readFrontDialog()
{
	return readDialog(peek32(kWindowList));
}

const DialogItem *findButton(const DialogInfo &dlg, std::string_view title)
{
	// Case-insensitive substring match
	std::string lower_title(title);
	std::transform(lower_title.begin(), lower_title.end(), lower_title.begin(),
				   [](unsigned char c) { return std::tolower(c); });

	for (const auto &item : dlg.items)
	{
		if (item.type != DialogItemType::Button) continue;

		std::string lower_item(item.text);
		std::transform(lower_item.begin(), lower_item.end(), lower_item.begin(),
					   [](unsigned char c) { return std::tolower(c); });

		if (lower_item.find(lower_title) != std::string::npos) return &item;
	}
	return nullptr;
}

Point itemCenter(const DialogInfo &dlg, const DialogItem &item)
{
	Point pt;
	pt.h = dlg.origin.h + item.bounds.centerH();
	pt.v = dlg.origin.v + item.bounds.centerV();
	return pt;
}

} // namespace guest
