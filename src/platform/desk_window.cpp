/*
	desk_window.cpp
*/

#include "platform/desk_window.h"
#include "platform/desk_ui.h"
#include "platform/window_icon.h"
#include "stb_image_write.h"

#include <backends/imgui_impl_opengl3.h>
#include <backends/imgui_impl_sdl3.h>
#include <imgui.h>

#include <utility>
#include <vector>

#define GL_SILENCE_DEPRECATION
#ifdef __APPLE__
#include <OpenGL/gl.h>
#else
#include <GL/gl.h>
#include <GL/glext.h>
#endif

void DeskWindow::enter()
{
	otherWindow_ = SDL_GL_GetCurrentWindow();
	otherGl_ = SDL_GL_GetCurrentContext();
	otherImgui_ = ImGui::GetCurrentContext();
	SDL_GL_MakeCurrent(window_, gl_);
	ImGui::SetCurrentContext(imgui_);
}

void DeskWindow::leave()
{
	if (otherGl_) SDL_GL_MakeCurrent(otherWindow_, otherGl_);
	ImGui::SetCurrentContext(otherImgui_);
}

std::string DeskWindow::open(const char *title, int width, int height, bool isHidden)
{
	otherWindow_ = SDL_GL_GetCurrentWindow();
	otherGl_ = SDL_GL_GetCurrentContext();
	otherImgui_ = ImGui::GetCurrentContext();

	window_ = SDL_CreateWindow(title, width, height,
							   SDL_WINDOW_OPENGL | SDL_WINDOW_HIGH_PIXEL_DENSITY |
								   (isHidden ? SDL_WINDOW_HIDDEN : 0));
	gl_ = window_ ? SDL_GL_CreateContext(window_) : nullptr;
	if (!gl_)
	{
		const std::string problem = SDL_GetError();
		close();
		return problem;
	}
#ifdef __APPLE__
	const bool hasOwnIcon = otherGl_ == nullptr; // else the Dock shows the picture of the Mac
#else
	const bool hasOwnIcon = true;
#endif
	if (hasOwnIcon) SetMaxivmacIcon(window_);
	SDL_GL_MakeCurrent(window_, gl_);
	/* Beside a Mac, waiting for the display would slow the Mac down */
	SDL_GL_SetSwapInterval(otherGl_ || isHidden ? 0 : 1);

	IMGUI_CHECKVERSION();
	imgui_ = ImGui::CreateContext();
	ImGui::SetCurrentContext(imgui_);
	ImGuiIO &io = ImGui::GetIO();
	io.IniFilename = nullptr;
	io.ConfigMacOSXBehaviors = false; // as in the overlay: Ctrl+click is a click
	ImGui_ImplSDL3_InitForOpenGL(window_, gl_);
	ImGui_ImplOpenGL3_Init("#version 150");
	leave();
	return {};
}

void DeskWindow::close()
{
	if (imgui_)
	{
		enter();
		ImGui_ImplOpenGL3_Shutdown();
		ImGui_ImplSDL3_Shutdown();
		ImGui::DestroyContext(imgui_);
		imgui_ = nullptr;
		leave();
	}
	if (gl_) SDL_GL_DestroyContext(gl_);
	if (window_) SDL_DestroyWindow(window_);
	gl_ = nullptr;
	window_ = nullptr;
	fontScale_ = 0;
}

float DeskWindow::scale() const
{
	const float scale = window_ ? SDL_GetWindowPixelDensity(window_) : 1;
	return scale > 0 ? scale : 1;
}

void DeskWindow::handleEvent(const SDL_Event &event)
{
	ImGuiContext *other = ImGui::GetCurrentContext();
	ImGui::SetCurrentContext(imgui_);
	ImGui_ImplSDL3_ProcessEvent(&event);
	ImGui::SetCurrentContext(other);
}

void DeskWindow::beginFrame()
{
	enter();
	/* The cursor belongs to the window under it: a Mac hides it in its own */
	ImGuiIO &io = ImGui::GetIO();
	const bool isHere = SDL_GetMouseFocus() == window_;
	io.ConfigFlags = isHere ? io.ConfigFlags & ~ImGuiConfigFlags_NoMouseCursorChange
							: io.ConfigFlags | ImGuiConfigFlags_NoMouseCursorChange;
	ImGui_ImplOpenGL3_NewFrame();
	ImGui_ImplSDL3_NewFrame();
}

void DeskWindow::newFrame()
{
	ImGui::NewFrame();
}

void DeskWindow::with(const std::function<void()> &action)
{
	enter();
	action();
	leave();
}

void DeskWindow::prepare(desk::Ui &ui)
{
	if (fontScale_ == scale()) return;
	fontScale_ = scale();
	with(
		[&]
		{
			ImGui_ImplOpenGL3_DestroyFontsTexture(); // the next frame makes it again
			ui.loadFonts(fontScale_);
		});
}

void DeskWindow::endFrame()
{
	ImGui::Render();
	int width = 0, height = 0;
	SDL_GetWindowSizeInPixels(window_, &width, &height);
	glViewport(0, 0, width, height);
	glClearColor(0, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT);
	ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
	if (!capturePath_.empty()) SaveFrame(std::exchange(capturePath_, {}), width, height);
	SDL_GL_SwapWindow(window_);
	leave();
}

void SaveFrame(const std::string &path, int width, int height)
{
	const size_t row = static_cast<size_t>(width) * 4;
	std::vector<uint8_t> pixels(row * height);
	glPixelStorei(GL_PACK_ALIGNMENT, 1);
	glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
	for (size_t i = 3; i < pixels.size(); i += 4)
		pixels[i] = 255;
	/* GL starts from the bottom */
	const uint8_t *last = pixels.data() + row * (height - 1);
	if (!stbi_write_png(path.c_str(), width, height, 4, last, -static_cast<int>(row)))
		fprintf(stderr, "can't write %s\n", path.c_str());
}

/* The same as ImGuiBackend::getDisplayBounds(): the Mac will ask there */
MonitorSize HostScreenSize()
{
	const SDL_DisplayMode *mode = SDL_GetCurrentDisplayMode(SDL_GetPrimaryDisplay());
	if (!mode) return {};
	return {static_cast<uint16_t>(mode->w), static_cast<uint16_t>(mode->h)};
}
