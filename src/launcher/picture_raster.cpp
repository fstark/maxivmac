/*
	picture_raster.cpp
*/

#include "launcher/picture_raster.h"
#include "stb_image.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace
{
constexpr int kSamples = 4; // per pixel, each way

struct Color
{
	float r = 0, g = 0, b = 0, a = 0; // premultiplied, 0 to 1
};

Color Premultiplied(Rgba c)
{
	const float a = static_cast<float>(c.a) / 255;
	return {static_cast<float>(c.r) / 255 * a, static_cast<float>(c.g) / 255 * a,
			static_cast<float>(c.b) / 255 * a, a};
}

Color Over(const Color &top, const Color &below)
{
	const float k = 1 - top.a;
	return {top.r + below.r * k, top.g + below.g * k, top.b + below.b * k, top.a + below.a * k};
}

/* The "?" of a missing disk, the only glyph there is */
bool IsInQuestionMark(float u, float v)
{
	static constexpr std::array<uint8_t, 7> kRows = {0b01110, 0b10001, 0b00001, 0b00010,
													 0b00100, 0b00000, 0b00100};
	if (u < 0 || u >= 1 || v < 0 || v >= 1) return false;
	const int column = static_cast<int>(u * 5), row = static_cast<int>(v * 7);
	return (kRows[row] >> (4 - column) & 1) != 0;
}

/* One shape, in pixels */
struct Drawn
{
	Shape shape;
	Role role;
	Paint paint;
	float x, y, w, h, r;
	float stroke;
	float stripe; // height of one line of a title bar

	/* How far inside the shape a point is, in pixels.  Negative outside. */
	float depthAt(float px, float py) const
	{
		if (shape == Shape::Circle) return r - std::hypot(px - x, py - y);
		const float half = std::min(w, h) / 2;
		const float corner = std::min(r, half);
		const float dx = std::abs(px - (x + w / 2)) - (w / 2 - corner);
		const float dy = std::abs(py - (y + h / 2)) - (h / 2 - corner);
		const float outside = std::hypot(std::max(dx, 0.0f), std::max(dy, 0.0f));
		return corner - outside - std::min(std::max(dx, dy), 0.0f);
	}
};

Drawn Prepare(const Prim &p, float size, float scale)
{
	Drawn d{p.shape, p.role, PaintFor(p, static_cast<int>(size / scale)),
			p.x * size, p.y * size, p.w * size, p.h * size, p.r * size, 0, 0};
	d.stroke = d.paint.strokePx * scale;
	d.stripe = std::max(1.0f, size / 96);
	if (p.shape == Shape::HLine || p.shape == Shape::VLine)
	{
		/* A thin rectangle of the color of the line */
		(p.shape == Shape::HLine ? d.y : d.x) -= d.stroke / 2;
		(p.shape == Shape::HLine ? d.h : d.w) = d.stroke;
		d.paint.fill = d.paint.stroke;
		d.stroke = 0;
	}
	return d;
}

Color SnapshotAt(const Pixels &snapshot, float u, float v)
{
	const int x = std::clamp(static_cast<int>(u * static_cast<float>(snapshot.width)), 0, snapshot.width - 1);
	const int y = std::clamp(static_cast<int>(v * static_cast<float>(snapshot.height)), 0, snapshot.height - 1);
	const uint8_t *p = &snapshot.rgba[(static_cast<size_t>(y) * snapshot.width + x) * 4];
	return Premultiplied({p[0], p[1], p[2], p[3]});
}

Color ColorAt(const Drawn &d, float px, float py, const Pixels &snapshot)
{
	if (d.shape == Shape::Glyph)
	{
		const float height = d.h * 0.75f, width = height * 5 / 7;
		const bool isInk = IsInQuestionMark((px - d.x - (d.w - width) / 2) / width,
											(py - d.y - (d.h - height) / 2) / height);
		return isInk ? Color{0, 0, 0, 1} : Color{};
	}
	const float depth = d.depthAt(px, py);
	if (std::abs(depth) < d.stroke / 2) return Premultiplied(d.paint.stroke);
	if (depth < 0) return {};
	if (d.role == Role::Snapshot && !snapshot.isEmpty())
		return SnapshotAt(snapshot, (px - d.x) / d.w, (py - d.y) / d.h);
	if (d.paint.stripes && static_cast<int>((py - d.y) / d.stripe) % 2 == 1)
		return {0, 0, 0, 1};
	return Premultiplied(d.paint.fill);
}

void Draw(std::vector<Color> &canvas, int size, const Drawn &d, const Pixels &snapshot)
{
	const bool isCircle = d.shape == Shape::Circle;
	const float margin = d.stroke / 2 + 1;
	const auto clip = [size](float v) { return std::clamp(static_cast<int>(v), 0, size); };
	const int left = clip((isCircle ? d.x - d.r : d.x) - margin);
	const int top = clip((isCircle ? d.y - d.r : d.y) - margin);
	const int right = clip((isCircle ? d.x + d.r : d.x + d.w) + margin + 1);
	const int bottom = clip((isCircle ? d.y + d.r : d.y + d.h) + margin + 1);
	/* More where a screen is much larger than its place: a 1-bit desktop reads as gray */
	const bool isSnapshot = d.role == Role::Snapshot && !snapshot.isEmpty();
	const int samples =
		isSnapshot ? std::clamp(static_cast<int>(static_cast<float>(snapshot.width) / d.w * 2), kSamples, 24)
				   : kSamples;
	for (int y = top; y < bottom; y++)
		for (int x = left; x < right; x++)
		{
			Color sum;
			for (int i = 0; i < samples * samples; i++)
			{
				const float px = static_cast<float>(x) + (static_cast<float>(i % samples) + 0.5f) / static_cast<float>(samples);
				const float py = static_cast<float>(y) + (static_cast<float>(i / samples) + 0.5f) / static_cast<float>(samples);
				const Color c = ColorAt(d, px, py, snapshot);
				sum = {sum.r + c.r, sum.g + c.g, sum.b + c.b, sum.a + c.a};
			}
			const float n = 1.0f / static_cast<float>(samples * samples);
			Color &pixel = canvas[static_cast<size_t>(y) * size + x];
			pixel = Over({sum.r * n, sum.g * n, sum.b * n, sum.a * n}, pixel);
		}
}
} // namespace

Pixels RasterizeMachinePicture(const MachinePicture &picture, int size, float scale,
							   const Pixels &snapshot)
{
	std::vector<Color> canvas(static_cast<size_t>(size) * size);
	for (const Prim &p : picture.prims)
		Draw(canvas, size, Prepare(p, static_cast<float>(size), scale), snapshot);

	Pixels out{size, size, {}};
	out.rgba.reserve(canvas.size() * 4);
	for (const Color &c : canvas)
	{
		const float k = c.a > 0 ? 255 / c.a : 0;
		for (const float v : {c.r * k, c.g * k, c.b * k, c.a * 255})
			out.rgba.push_back(static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 255.0f))));
	}
	return out;
}

Pixels LoadPng(const std::string &path)
{
	int width = 0, height = 0, channels = 0;
	uint8_t *data = path.empty() ? nullptr : stbi_load(path.c_str(), &width, &height, &channels, 4);
	if (!data) return {};
	Pixels pixels{width, height, {data, data + static_cast<size_t>(width) * height * 4}};
	stbi_image_free(data);
	return pixels;
}

Pixels Enlarged(const Pixels &pixels, int times)
{
	Pixels large{pixels.width * times, pixels.height * times, {}};
	large.rgba.reserve(pixels.rgba.size() * times * times);
	const size_t rowBytes = static_cast<size_t>(pixels.width) * 4;
	for (int y = 0; y < large.height; y++)
	{
		const uint8_t *row = pixels.rgba.data() + (y / times) * rowBytes;
		for (int x = 0; x < large.width; x++)
			large.rgba.insert(large.rgba.end(), row + (x / times) * 4, row + (x / times) * 4 + 4);
	}
	return large;
}
