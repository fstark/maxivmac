/*
	system_clipboard.cpp — The real clipboard of the host, through SDL and AppKit.
*/

#include "platform/system_clipboard.h"

#include <SDL3/SDL.h>

#include <cstring>

#if defined(__APPLE__)
extern "C" void platformPasteboardWrite(const char *utf8, const void *png, size_t pngLen);
#endif

namespace
{

#if !defined(__APPLE__)
/* What we last published; SDL asks for it when another program pastes */
struct Published
{
	std::string text;
	std::vector<uint8_t> png;
};

const void *ProvideData(void *userdata, const char *mime, size_t *size)
{
	auto *p = static_cast<Published *>(userdata);
	*size = 0;
	if (!mime) return nullptr;
	if (std::strcmp(mime, "image/png") == 0)
	{
		*size = p->png.size();
		return p->png.data();
	}
	*size = p->text.size();
	return p->text.data();
}

void DropData(void *userdata)
{
	delete static_cast<Published *>(userdata);
}
#endif

class SDLClipboard : public SystemClipboard
{
public:
	void read(std::string &utf8, std::vector<uint8_t> &png) override
	{
		if (char *text = SDL_GetClipboardText())
		{
			utf8 = text;
			SDL_free(text);
		}
		size_t len = 0;
		if (void *data = SDL_GetClipboardData("image/png", &len))
		{
			auto *bytes = static_cast<uint8_t *>(data);
			png.assign(bytes, bytes + len);
			SDL_free(data);
		}
	}

	void write(const std::string &utf8, const std::vector<uint8_t> &png) override
	{
#if defined(__APPLE__)
		/*
			Not through SDL: with more than one type it offers the text as
			public.plain-text, which most applications don't look for, and only
			for as long as we are running.
		*/
		platformPasteboardWrite(utf8.empty() ? nullptr : utf8.c_str(), png.data(), png.size());
#else
		if (png.empty())
		{
			SDL_SetClipboardText(utf8.c_str());
			return;
		}
		static const char *kTypes[] = {"image/png", "text/plain;charset=utf-8", "text/plain",
									   "UTF8_STRING"};
		SDL_SetClipboardData(ProvideData, DropData, new Published{utf8, png}, kTypes,
							 utf8.empty() ? 1 : SDL_arraysize(kTypes));
#endif
	}
};

} // namespace

std::unique_ptr<SystemClipboard> MakeSystemClipboard()
{
	return std::make_unique<SDLClipboard>();
}
