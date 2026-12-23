/*
	imgui_launcher.cpp — Pre-boot Launcher UI

	Shows .mac file entries as a card grid. One click boots.
*/

#include "platform/imgui_launcher.h"
#include "platform/platform_config.h"
#include "platform/gl_texture.h"
#include "platform/imgui_machine_picture.h"
#include "launcher/learned_systems.h"
#include "launcher/snapshots.h"
#include "core/model_defs.h"
#include <algorithm>
#include <imgui.h>
#include <cstdio>

#define GL_SILENCE_DEPRECATION
#ifdef __APPLE__
#include <OpenGL/gl.h>
#else
#include <GL/gl.h>
#endif

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include "stb_image.h"
#pragma GCC diagnostic pop

namespace
{

constexpr std::string_view kDefaultLauncherPage = "main";
constexpr float kIconSize = 96.0f;

// A snapshot is used only if it matches the screen the .mac file sets up.
bool usableSnapshot(const MacFileEntry &e)
{
	const std::string path = SnapshotPathFor(e.filePath);
	int w = 0, h = 0, channels = 0;
	if (path.empty() || !stbi_info(path.c_str(), &w, &h, &channels)) return false;
	const ModelDef *def = ModelDefFor(e.model);
	const bool custom = e.screenW && e.screenH;
	const int screenW = custom ? e.screenW : def->screen.width;
	const int screenH = custom ? e.screenH : def->screen.height;
	return w == screenW && h == screenH;
}

// Shrinks by a whole factor, averaging each block, so a 1-bit desktop
// reads as grey instead of flickering into noise.
std::vector<uint8_t> shrinkRgba(const uint8_t *src, int w, int h, int k, int &ow, int &oh)
{
	ow = w / k;
	oh = h / k;
	std::vector<uint8_t> out(static_cast<size_t>(ow) * oh * 4);
	for (int y = 0; y < oh; y++)
		for (int x = 0; x < ow; x++)
			for (int c = 0; c < 4; c++)
			{
				int sum = 0;
				for (int dy = 0; dy < k; dy++)
					for (int dx = 0; dx < k; dx++)
						sum += src[((y * k + dy) * w + (x * k + dx)) * 4 + c];
				out[(static_cast<size_t>(y) * ow + x) * 4 + c] = static_cast<uint8_t>(sum / (k * k));
			}
	return out;
}

// Loads a snapshot at about `targetW` pixels wide, smoothly filtered.
uint32_t loadSnapshotTexture(const std::string &path, float targetW)
{
	int w = 0, h = 0, channels = 0;
	uint8_t *pixels = stbi_load(path.c_str(), &w, &h, &channels, 4);
	if (!pixels) return 0;
	const int k = std::max(1, static_cast<int>(w / std::max(targetW, 1.0f)));
	int ow = 0, oh = 0;
	const std::vector<uint8_t> small = shrinkRgba(pixels, w, h, k, ow, oh);
	stbi_image_free(pixels);

	GLuint tex = 0;
	glGenTextures(1, &tex);
	glBindTexture(GL_TEXTURE_2D, tex);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, ow, oh, 0, GL_RGBA, GL_UNSIGNED_BYTE, small.data());
	return tex;
}

// Width of the snapshot area in the picture (unit square), or 0.
float snapshotWidth(const MachinePicture &pic)
{
	for (const Prim &p : pic.prims)
		if (p.role == Role::Snapshot) return p.w;
	return 0;
}

MachinePicture pictureFor(const MacFileEntry &e, const LearnedSystems &systems)
{
	PictureInput in;
	in.model = e.model;
	in.caseId = e.caseId;
	in.screenW = e.screenW;
	in.screenH = e.screenH;
	in.screenDepthLog2 = e.screenDepth;
	in.bootDiskMissing = !e.allDisksAvailable;
	in.systemVersion = LearnedSystemVersion(systems, e.filePath);
	in.hasSnapshot = usableSnapshot(e);
	return ComposeMachinePicture(in);
}

Look nextLook(Look look)
{
	switch (look)
	{
		case Look::Outline: return Look::Shaded;
		case Look::Shaded: return Look::ShadedOutline;
		case Look::ShadedOutline: return Look::Outline;
	}
	return Look::ShadedOutline;
}

std::string normalizedPageName(const MacFileEntry &entry)
{
	if (entry.page.empty()) return std::string(kDefaultLauncherPage);
	return entry.page;
}

}

/* Draw text horizontally centered within the given width. */
static void drawCenteredText(const char *text, float width)
{
	float textW = ImGui::CalcTextSize(text).x;
	float startX = ImGui::GetCursorPosX();
	ImGui::SetCursorPosX(startX + (width - textW) * 0.5f);
	ImGui::Text("%s", text);
}

Launcher::~Launcher()
{
	for (auto tex : textures_)
		if (tex) glDeleteTextures(1, &tex);
	for (auto tex : snapshotTex_)
		if (tex) glDeleteTextures(1, &tex);
	ReleaseMachinePictureTextures();
}

/* Store parsed .mac entries for display. */
void Launcher::init(std::vector<MacFileEntry> entries)
{
	entries_ = std::move(entries);
	pictures_.clear();
	const LearnedSystems systems = LoadLearnedSystems(LearnedSystemsPath());
	for (const auto &e : entries_)
		pictures_.push_back(pictureFor(e, systems));
	rebuildVisiblePages();
}

/* Load the icon PNGs (`icon =`) and the icon snapshots.
   Must be called after the GL context is ready. */
void Launcher::loadTextures()
{
	textures_.resize(entries_.size(), 0);
	snapshotTex_.resize(entries_.size(), 0);
	for (size_t i = 0; i < entries_.size(); ++i)
	{
		const auto &path = entries_[i].iconPath;
		if (!path.empty()) textures_[i] = loadPngTexture(path.c_str());
		const float w = snapshotWidth(pictures_[i]);
		if (w > 0) // drawn at 2x for Retina displays
			snapshotTex_[i] = loadSnapshotTexture(SnapshotPathFor(entries_[i].filePath), w * kIconSize * 2);
	}
}

/* Main draw entry point. Renders the full-screen launcher window
   with title, card grid, version badge, and info popup. */
void Launcher::draw()
{
	selectedMac_ = nullptr;
	if (ImGui::IsKeyPressed(ImGuiKey_L, false)) look_ = nextLook(look_);

	/* Draw the info popup first so its dismiss check runs before
	   drawInfoButton() can set displayedMac_ on the same frame. */
	drawInfoPopup();

	ImVec2 displaySize = ImGui::GetIO().DisplaySize;
	ImGui::SetNextWindowPos(ImVec2(0, 0));
	ImGui::SetNextWindowSize(displaySize);
	ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
							 ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
							 ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;

	ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.78f, 0.78f, 0.78f, 1.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(40, 30));

	if (ImGui::Begin("##Launcher", nullptr, flags))
	{
		drawTitle();

		if (visibleEntryIndices().empty())
			drawEmptyState();
		else
			drawCards();

		drawVersion();
	}
	ImGui::End();
	ImGui::PopStyleVar();
	ImGui::PopStyleColor();
}

/* Draw the centered "maxivmac" title and separator. */
void Launcher::drawTitle()
{
	float titleLineY = ImGui::GetCursorPosY();
	float contentWidth = ImGui::GetContentRegionAvail().x;

	ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0, 0, 0, 1));
	drawCenteredText("maxivmac", contentWidth);
	ImGui::PopStyleColor();

	float titleBottomY = ImGui::GetCursorPosY();
	drawPageSwitcher(titleLineY, contentWidth);
	ImGui::SetCursorPosY(titleBottomY);

	ImGui::Spacing();
	ImGui::PushStyleColor(ImGuiCol_Separator, ImVec4(0.3f, 0.3f, 0.3f, 1));
	ImGui::Separator();
	ImGui::PopStyleColor();
	ImGui::Spacing();
	ImGui::Spacing();
}

void Launcher::drawPageSwitcher(float titleLineY, float contentWidth)
{
	if (visiblePages_.size() <= 1) return;

	constexpr float kGap = 6.0f;
	float sepWidth = ImGui::CalcTextSize("|").x;
	float totalWidth = 0.0f;
	for (int i = 0; i < (int)visiblePages_.size(); ++i)
	{
		totalWidth += ImGui::CalcTextSize(visiblePages_[i].c_str()).x;
		if (i > 0) totalWidth += (kGap * 2.0f + sepWidth);
	}

	float startX = ImGui::GetCursorPosX() + contentWidth - totalWidth;
	ImGui::SetCursorPos(ImVec2(startX, titleLineY));

	for (int i = 0; i < (int)visiblePages_.size(); ++i)
	{
		if (i > 0)
		{
			ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.35f, 0.35f, 0.35f, 1.0f));
			ImGui::TextUnformatted("|");
			ImGui::PopStyleColor();
			ImGui::SameLine(0, kGap);
		}

		ImGui::PushStyleColor(ImGuiCol_Text,
							 i == selectedPageIndex_ ? ImVec4(0, 0, 0, 1.0f)
													: ImVec4(0.35f, 0.35f, 0.35f, 1.0f));
		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0, 0, 0, 0));
		ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0, 0, 0, 0));
		ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));

		if (ImGui::SmallButton(visiblePages_[i].c_str())) selectedPageIndex_ = i;

		ImGui::PopStyleVar();
		ImGui::PopStyleColor(4);

		if (i + 1 < (int)visiblePages_.size()) ImGui::SameLine(0, kGap);
	}
}

/* Draw the version string in the bottom-right corner. */
void Launcher::drawVersion()
{
	static std::string verStr = std::string(kMaxivmacVersion) + MAXIVMAC_SLIRP_SUFFIX;
	const char *ver = verStr.c_str();
	ImVec2 textSize = ImGui::CalcTextSize(ver);
	ImVec2 winSize = ImGui::GetWindowSize();
	ImVec2 pad = ImGui::GetStyle().WindowPadding;
	ImGui::SetCursorPos(ImVec2(winSize.x - pad.x - textSize.x, winSize.y - pad.y - textSize.y));
	ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.5f, 0.5f, 0.5f, 1.0f));
	ImGui::TextUnformatted(ver);
	ImGui::PopStyleColor();
}

/* Show a message when no .mac files are found. */
void Launcher::drawEmptyState()
{
	ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.3f, 0.3f, 0.3f, 1));
	if (entries_.empty())
		ImGui::Text("No .mac files found in data/macs/");
	else
		ImGui::Text("No active .mac files available");
	ImGui::PopStyleColor();
}

/* Lay out the responsive card grid and draw each entry. */
void Launcher::drawCards()
{
	auto visible = visibleEntryIndices();

	float avail = ImGui::GetContentRegionAvail().x;
	int cols = 4;
	float gap = 16.0f;
	float cardW = (avail - (cols - 1) * gap) / cols;
	if (cardW < 120.0f)
	{
		cols = 3;
		cardW = (avail - (cols - 1) * gap) / cols;
	}
	float cardH = kIconSize + 71.0f; /* icon + name and three text lines */

	float totalW = cols * cardW + (cols - 1) * gap;
	float offsetX = (avail - totalW) * 0.5f;
	if (offsetX > 0) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + offsetX);

	int col = 0;
	for (int i = 0; i < (int)visible.size(); ++i)
	{
		int entryIndex = visible[i];

		if (col > 0) ImGui::SameLine(0, gap);

		ImGui::PushID(entryIndex);
		drawCard(entryIndex, cardW, cardH);
		ImGui::PopID();

		col = (col + 1) % cols;
		if (col == 0)
		{
			ImGui::Spacing();
			if (offsetX > 0) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + offsetX);
		}
	}
}

void Launcher::rebuildVisiblePages()
{
	visiblePages_.clear();
	for (const auto &entry : entries_)
	{
		if (!entry.active) continue;

		std::string page = normalizedPageName(entry);
		if (std::find(visiblePages_.begin(), visiblePages_.end(), page) == visiblePages_.end())
			visiblePages_.push_back(std::move(page));
	}

	std::sort(visiblePages_.begin(), visiblePages_.end(),
			  [](const std::string &a, const std::string &b)
			  {
				  bool aIsDefault = a == kDefaultLauncherPage;
				  bool bIsDefault = b == kDefaultLauncherPage;
				  if (aIsDefault != bIsDefault) return aIsDefault;
				  return a < b;
			  });

	if (visiblePages_.empty()) visiblePages_.push_back(std::string(kDefaultLauncherPage));
	if (selectedPageIndex_ < 0 || selectedPageIndex_ >= (int)visiblePages_.size()) selectedPageIndex_ = 0;
}

bool Launcher::shouldShowEntryOnSelectedPage(const MacFileEntry &entry) const
{
	if (!entry.active) return false;
	if (selectedPageIndex_ < 0 || selectedPageIndex_ >= (int)visiblePages_.size()) return false;
	return normalizedPageName(entry) == visiblePages_[selectedPageIndex_];
}

std::vector<int> Launcher::visibleEntryIndices() const
{
	std::vector<int> out;
	for (int i = 0; i < (int)entries_.size(); ++i)
		if (shouldShowEntryOnSelectedPage(entries_[i])) out.push_back(i);
	return out;
}

/* Draw a single card: icon, text, hover effects, info button.
   Sets selectedMac_ if the card is clicked to boot. */
void Launcher::drawCard(int index, float cardW, float cardH)
{
	const auto &e = entries_[index];
	bool valid = e.romAvailable && e.allDisksAvailable;

	if (!valid) ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.35f);

	ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
	ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 8.0f);
	ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.0f);
	ImGui::BeginChild("card", ImVec2(cardW, cardH), ImGuiChildFlags_None,
					  ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
	{
		drawCardIcon(index, cardW, valid);
		ImGui::Spacing();
		drawCardText(e, cardW, valid);
	}

	bool hovered = ImGui::IsWindowHovered();
	ImGui::EndChild();

	bool infoClicked = hovered && drawInfoButton(index, cardW);

	if (hovered) drawCardHover(e, valid);

	ImGui::PopStyleVar(2);	/* ChildRounding, ChildBorderSize */
	ImGui::PopStyleColor(); /* ChildBg */

	if (!valid) ImGui::PopStyleVar(); /* Alpha */

	if (hovered && valid && !infoClicked && ImGui::IsMouseClicked(0))
		selectedMac_ = &entries_[index];
}

/* Draw hover effects: highlight for valid cards, error tooltip for invalid ones. */
void Launcher::drawCardHover(const MacFileEntry &e, bool valid)
{
	if (valid)
	{
		ImVec2 rMin = ImGui::GetItemRectMin();
		ImVec2 rMax = ImGui::GetItemRectMax();
		ImGui::GetWindowDrawList()->AddRectFilled(rMin, rMax, IM_COL32(255, 255, 255, 50), 8.0f);
	}
	else if (!e.validationError.empty())
	{
		ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 1.0f);
		ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.15f, 0.15f, 0.15f, 1.0f));
		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.85f, 0.85f, 1.0f));
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8, 6));
		ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f);
		ImGui::SetItemTooltip("%s", e.validationError.c_str());
		ImGui::PopStyleVar(3);
		ImGui::PopStyleColor(2);
	}
}

/* Draw the card icon: the .mac file's PNG if it has one, else the
   generated machine picture. */
void Launcher::drawCardIcon(int index, float cardW, bool /*valid*/)
{
	ImGui::SetCursorPosX((cardW - kIconSize) * 0.5f);

	if (index < (int)textures_.size() && textures_[index])
	{
		ImGui::Image((ImTextureID)(uintptr_t)textures_[index], ImVec2(kIconSize, kIconSize));
		return;
	}
	const uint32_t snapshot = index < (int)snapshotTex_.size() ? snapshotTex_[index] : 0;
	DrawMachinePicture(ImGui::GetWindowDrawList(), pictures_[index], look_,
					   ImGui::GetCursorScreenPos(), kIconSize, (ImTextureID)(uintptr_t)snapshot);
	ImGui::Dummy(ImVec2(kIconSize, kIconSize));
}

/* Draw the card text lines: name (bold), CPU · RAM, resolution, boot disk
   or "unavailable" status. */
void Launcher::drawCardText(const MacFileEntry &e, float cardW, bool valid)
{
	ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0, 0, 0, 1));

	/* Name (centered, faux-bold via double draw) */
	float nameW = ImGui::CalcTextSize(e.name.c_str()).x;
	ImGui::SetCursorPosX((cardW - nameW) * 0.5f);
	ImVec2 namePos = ImGui::GetCursorScreenPos();
	ImGui::Text("%s", e.name.c_str());
	ImGui::GetWindowDrawList()->AddText(ImVec2(namePos.x + 1.0f, namePos.y), IM_COL32(0, 0, 0, 255),
										e.name.c_str());

	/* CPU · RAM and screen: the .mac file's overrides, else the model's defaults */
	const ModelDef *def = ModelDefFor(e.model);
	if (def)
	{
		const uint32_t ramKB = e.ramOverrideMB ? e.ramOverrideMB * 1024
											   : (def->ramASize + def->ramBSize) / 1024;
		char cpuLine[32];
		if (ramKB >= 1024)
			snprintf(cpuLine, sizeof(cpuLine), "%s · %u MB", def->use68020 ? "68020" : "68000",
					 ramKB / 1024);
		else
			snprintf(cpuLine, sizeof(cpuLine), "%s · %u KB", def->use68020 ? "68020" : "68000", ramKB);
		drawCenteredText(cpuLine, cardW);

		const bool custom = e.screenW && e.screenH;
		const unsigned w = custom ? e.screenW : def->screen.width;
		const unsigned h = custom ? e.screenH : def->screen.height;
		const unsigned depthLog2 = custom ? e.screenDepth : def->screen.depth;
		char resLine[24];
		snprintf(resLine, sizeof(resLine), "%ux%ux%u", w, h, 1u << depthLog2);
		drawCenteredText(resLine, cardW);
	}

	/* Boot disk filename or validation error */
	if (valid && !e.disks.empty())
	{
		drawCenteredText(e.disks[0].c_str(), cardW);
	}
	else if (!valid)
	{
		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.8f, 0.2f, 0.2f, 1));
		drawCenteredText("unavailable", cardW);
		ImGui::PopStyleColor();
	}

	ImGui::PopStyleColor(); /* black text */
}

/* Draw a small '?' icon in the top-right of the last card rect.
   Returns true if clicked, opening the info popup for that entry. */
bool Launcher::drawInfoButton(int cardIndex, float cardW)
{
	ImVec2 cardMin = ImGui::GetItemRectMin();
	float btnSize = 14.0f;
	float margin = 4.0f;
	ImVec2 btnPos(cardMin.x + cardW - btnSize - margin, cardMin.y + margin);
	ImVec2 btnEnd(btnPos.x + btnSize, btnPos.y + btnSize);

	ImVec2 mouse = ImGui::GetMousePos();
	bool btnHovered =
		mouse.x >= btnPos.x && mouse.x <= btnEnd.x && mouse.y >= btnPos.y && mouse.y <= btnEnd.y;

	ImU32 btnBg = btnHovered ? IM_COL32(0, 0, 0, 40) : IM_COL32(0, 0, 0, 0);
	ImU32 btnFg = btnHovered ? IM_COL32(0, 0, 0, 220) : IM_COL32(0, 0, 0, 160);

	auto *dl = ImGui::GetWindowDrawList();
	dl->AddRectFilled(btnPos, btnEnd, btnBg, 4.0f);
	const char *label = "?";
	ImVec2 labelSize = ImGui::CalcTextSize(label);
	dl->AddText(ImVec2(btnPos.x + (btnSize - labelSize.x) * 0.5f,
					   btnPos.y + (btnSize - labelSize.y) * 0.5f),
				btnFg, label);

	if (btnHovered && ImGui::IsMouseClicked(0))
	{
		displayedMac_ = &entries_[cardIndex];
		return true;
	}
	return false;
}

/* Show a centered panel with the raw .mac file contents.
   Opened by clicking '?', dismissed by clicking X or outside. */
void Launcher::drawInfoPopup()
{
	if (!displayedMac_) return;

	const auto &e = *displayedMac_;

	ImVec2 center = ImGui::GetMainViewport()->GetCenter();
	ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
	ImGui::SetNextWindowSize(ImVec2(400, 0));
	ImGui::SetNextWindowFocus();

	ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.95f, 0.95f, 0.95f, 1.0f));
	ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.6f, 0.6f, 0.6f, 1.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16, 12));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);

	ImGuiWindowFlags flags = ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
							 ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
							 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoNav |
							 ImGuiWindowFlags_NoScrollbar;

	bool closeRequested = false;
	ImGui::Begin("##MacInfo", nullptr, flags);

	/* Title */
	ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0, 0, 0, 1));
	ImGui::TextUnformatted(e.name.c_str());
	ImGui::PopStyleColor();

	/* Close button */
	{
		ImVec2 winSize = ImGui::GetWindowSize();
		ImVec2 pad = ImGui::GetStyle().WindowPadding;
		ImGui::SameLine(winSize.x - pad.x - ImGui::CalcTextSize("X").x);
		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.4f, 0.4f, 0.4f, 1));
		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0, 0, 0, 0.1f));
		if (ImGui::SmallButton("X")) closeRequested = true;
		ImGui::PopStyleColor(3);
	}

	ImGui::PushStyleColor(ImGuiCol_Separator, ImVec4(0.6f, 0.6f, 0.6f, 1));
	ImGui::Separator();
	ImGui::PopStyleColor();
	ImGui::Spacing();

	/* .mac file contents */
	ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.1f, 0.1f, 0.1f, 1));
	ImGui::TextUnformatted(e.rawContent.c_str());
	ImGui::PopStyleColor();

	ImGui::Spacing();
	ImGui::PushStyleColor(ImGuiCol_Separator, ImVec4(0.6f, 0.6f, 0.6f, 1));
	ImGui::Separator();
	ImGui::PopStyleColor();
	ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.45f, 0.45f, 0.45f, 1));
	ImGui::TextUnformatted(e.filePath.c_str());
	ImGui::PopStyleColor();

	bool windowHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows);
	ImGui::End();
	ImGui::PopStyleVar(3);
	ImGui::PopStyleColor(2);

	/* Dismiss on click outside or X button */
	if (closeRequested || (!windowHovered && ImGui::IsMouseClicked(0))) displayedMac_ = nullptr;
}
