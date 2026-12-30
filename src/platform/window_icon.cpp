/*
	window_icon.cpp
*/

#include "platform/window_icon.h"
#include "config/mac_file.h"
#include "launcher/picture_raster.h"

#include <SDL3/SDL.h>

void SetWindowIcon(SDL_Window *window, Pixels &picture)
{
	if (picture.isEmpty()) return;
	SDL_Surface *icon = SDL_CreateSurfaceFrom(picture.width, picture.height, SDL_PIXELFORMAT_RGBA32,
											  picture.rgba.data(), picture.width * 4);
	if (!icon) return;
	SDL_SetWindowIcon(window, icon);
	SDL_DestroySurface(icon);
}

void SetMaxivmacIcon(SDL_Window *window)
{
	constexpr int kTimes = 8; // the drawing has 32 x 32 pixels
	Pixels icon = Enlarged(LoadPng(DataDir() + "/defaults/maxivmac-color.png"), kTimes);
	SetWindowIcon(window, icon);
}
