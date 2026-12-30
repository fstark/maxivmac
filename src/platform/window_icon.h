/*
	window_icon.h — the icon of a window, and on macOS, of the program in the Dock
*/

#pragma once

struct Pixels;
struct SDL_Window;

void SetWindowIcon(SDL_Window *window, Pixels &picture);

// That of maxivmac: a development build isn't an app with its own
void SetMaxivmacIcon(SDL_Window *window);
