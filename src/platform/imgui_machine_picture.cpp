/*
	imgui_machine_picture.cpp — Draw a machine picture with ImGui
*/

#include "platform/imgui_machine_picture.h"
#include <cfloat>
#include <cmath>
#include <cstdint>

#define GL_SILENCE_DEPRECATION
#ifdef __APPLE__
#include <OpenGL/gl.h>
#else
#include <GL/gl.h>
#endif

namespace
{

GLuint g_ditherTex = 0;
GLuint g_stripesTex = 0;

// A 2x2 RGBA texture that repeats, drawn one texel per point.
GLuint makePattern(const uint8_t (&rgba)[16])
{
	GLuint tex = 0;
	glGenTextures(1, &tex);
	glBindTexture(GL_TEXTURE_2D, tex);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
	return tex;
}

void ensurePatterns()
{
	if (g_ditherTex) return;
	constexpr uint8_t B[4] = {0, 0, 0, 255}, W[4] = {255, 255, 255, 255};
	const uint8_t dither[16] = {B[0], B[1], B[2], B[3], W[0], W[1], W[2], W[3],
								W[0], W[1], W[2], W[3], B[0], B[1], B[2], B[3]};
	const uint8_t stripes[16] = {B[0], B[1], B[2], B[3], B[0], B[1], B[2], B[3],
								 W[0], W[1], W[2], W[3], W[0], W[1], W[2], W[3]};
	g_ditherTex = makePattern(dither);
	g_stripesTex = makePattern(stripes);
}

ImU32 color(Rgba c, float alpha)
{
	return IM_COL32(c.r, c.g, c.b, static_cast<int>(std::lround(c.a * alpha)));
}

// Whole points, so 1-point strokes stay crisp (ImGui offsets them by 0.5).
ImVec2 snap(ImVec2 v)
{
	return {std::floor(v.x + 0.5f), std::floor(v.y + 0.5f)};
}

struct Frame
{
	ImDrawList *dl;
	ImVec2 origin;
	float size;
	float alpha;
	ImTextureID snapshot;
};

void drawRect(const Frame &f, const Prim &p, const Paint &paint)
{
	const ImVec2 a = snap({f.origin.x + p.x * f.size, f.origin.y + p.y * f.size});
	const ImVec2 b = snap({f.origin.x + (p.x + p.w) * f.size, f.origin.y + (p.y + p.h) * f.size});
	const float r = p.r * f.size;
	if (p.role == Role::Snapshot && f.snapshot)
		f.dl->AddImage(f.snapshot, a, b, ImVec2(0, 0), ImVec2(1, 1), color({255, 255, 255, 255}, f.alpha));
	else if (paint.dither || paint.stripes)
	{
		const GLuint tex = paint.dither ? g_ditherTex : g_stripesTex;
		const ImVec2 uv1{(b.x - a.x) / 2, (b.y - a.y) / 2};
		f.dl->AddImage((ImTextureID)(uintptr_t)tex, a, b, ImVec2(0, 0), uv1,
					   color({255, 255, 255, 255}, f.alpha));
	}
	else
		f.dl->AddRectFilled(a, b, color(paint.fill, f.alpha), r);
	if (paint.strokePx > 0) f.dl->AddRect(a, b, color(paint.stroke, f.alpha), r, 0, paint.strokePx);
}

void drawCircle(const Frame &f, const Prim &p, const Paint &paint)
{
	const ImVec2 c{f.origin.x + p.x * f.size, f.origin.y + p.y * f.size};
	const float r = p.r * f.size;
	f.dl->AddCircleFilled(c, r, color(paint.fill, f.alpha));
	if (paint.strokePx > 0) f.dl->AddCircle(c, r, color(paint.stroke, f.alpha), 0, paint.strokePx);
}

void drawLine(const Frame &f, const Prim &p, const Paint &paint)
{
	const ImVec2 a = snap({f.origin.x + p.x * f.size, f.origin.y + p.y * f.size});
	const ImVec2 b = snap({f.origin.x + (p.x + p.w) * f.size, f.origin.y + (p.y + p.h) * f.size});
	f.dl->AddLine(a, b, color(paint.stroke, f.alpha), paint.strokePx);
}

void drawGlyph(const Frame &f, const Prim &p)
{
	const char text[2] = {p.glyph, 0};
	const float px = p.h * f.size;
	ImFont *font = ImGui::GetFont();
	const ImVec2 ts = font->CalcTextSizeA(px, FLT_MAX, 0, text);
	const ImVec2 pos{f.origin.x + (p.x + p.w / 2) * f.size - ts.x / 2,
					 f.origin.y + (p.y + p.h / 2) * f.size - ts.y / 2};
	f.dl->AddText(font, px, pos, color({0, 0, 0, 255}, f.alpha), text);
}

} // namespace

void DrawMachinePicture(ImDrawList *dl, const MachinePicture &pic, Look look, ImVec2 pos, float size,
						ImTextureID snapshot)
{
	ensurePatterns();
	const Frame f{dl, pos, size, ImGui::GetStyle().Alpha, snapshot};
	const int sizePx = static_cast<int>(size);
	for (const Prim &p : pic.prims)
	{
		const Paint paint = PaintFor(look, p, sizePx);
		switch (p.shape)
		{
			case Shape::Rect: drawRect(f, p, paint); break;
			case Shape::Circle: drawCircle(f, p, paint); break;
			case Shape::HLine:
			case Shape::VLine: drawLine(f, p, paint); break;
			case Shape::Glyph: drawGlyph(f, p); break;
		}
	}
}

void ReleaseMachinePictureTextures()
{
	if (g_ditherTex) glDeleteTextures(1, &g_ditherTex);
	if (g_stripesTex) glDeleteTextures(1, &g_stripesTex);
	g_ditherTex = g_stripesTex = 0;
}
