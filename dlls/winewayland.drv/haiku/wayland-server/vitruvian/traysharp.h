/* A sharper picture for a tray icon.
 *
 * A program gives its tray icon at the size of the Windows tray, 16 x 16: grainy in a dock that zooms it. Mostly it is
 * the program's own icon, and the server that stands for each program has that one at full size already
 * (programicon.cpp: ~/config/cache/wine-icons/<team>.wicn). When a small picture is one of those, the large one is shown
 * in its place, laid out as the small one was. What the program drew on top (a count of unread messages) is kept, taken
 * from the small picture.
 */
#include <FindDirectory.h>
#include <Path.h>

#include <algorithm>
#include <dirent.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

namespace traysharp {

// (a message of more than 40 KB to another program is never freed by its sender here: 80 x 80 is 25 KB)
static const int kSharpSide = 80;

struct Picture {
	int width = 0, height = 0;
	std::vector<uint32_t> pixels;	// B_RGBA32, not premultiplied
};

struct Box {
	int left, top, width, height;
};

/* The part of a picture that shows something. */
static bool ContentBox(const Picture &picture, Box &box)
{
	int left = picture.width, top = picture.height, right = -1, bottom = -1;
	for (int y = 0; y < picture.height; y++) {
		for (int x = 0; x < picture.width; x++) {
			if ((picture.pixels[y * picture.width + x] >> 24) <= 64)
				continue;
			left = std::min(left, x);
			right = std::max(right, x);
			top = std::min(top, y);
			bottom = std::max(bottom, y);
		}
	}
	if (right < 0)
		return false;
	box = {left, top, right - left + 1, bottom - top + 1};
	return true;
}

/* A part of a picture brought to another size, each pixel the average of what it covers. */
static Picture Scale(const Picture &from, const Box &box, int width, int height)
{
	Picture to;
	to.width = width;
	to.height = height;
	to.pixels.resize((size_t)width * height);
	for (int y = 0; y < height; y++) {
		const int top = y * box.height / height;
		const int bottom = std::max((y + 1) * box.height / height, top + 1);
		for (int x = 0; x < width; x++) {
			const int left = x * box.width / width;
			const int right = std::max((x + 1) * box.width / width, left + 1);
			uint64_t sum[3] = {0, 0, 0}, alpha = 0, count = 0;
			for (int v = top; v < bottom; v++) {
				for (int u = left; u < right; u++) {
					const uint32_t pixel = from.pixels[(box.top + v) * from.width + box.left + u];
					const uint32_t a = pixel >> 24;
					for (int c = 0; c < 3; c++)
						sum[c] += ((pixel >> (c * 8)) & 0xff) * a;
					alpha += a;
					count++;
				}
			}
			uint32_t pixel = (uint32_t)(alpha / count) << 24;
			for (int c = 0; c < 3 && alpha != 0; c++)
				pixel |= (uint32_t)(sum[c] / alpha) << (c * 8);
			to.pixels[y * width + x] = pixel;
		}
	}
	return to;
}

static int OverGray(uint32_t pixel, int channel)
{
	const int a = pixel >> 24;
	return (((pixel >> (channel * 8)) & 0xff) * a + 128 * (255 - a)) / 255;
}

static bool ReadLarge(const char *path, Picture &picture)
{
	FILE *file = fopen(path, "rb");
	if (file == NULL)
		return false;
	char magic[4];
	int32_t size[2];
	bool read = fread(magic, 1, 4, file) == 4 && memcmp(magic, "WICN", 4) == 0 && fread(size, 4, 2, file) == 2
		&& size[0] > 0 && size[1] > 0 && size[0] <= 512 && size[1] <= 512;
	if (read) {
		picture.width = size[0];
		picture.height = size[1];
		picture.pixels.resize((size_t)size[0] * size[1]);
		read = fread(picture.pixels.data(), 4, picture.pixels.size(), file) == picture.pixels.size();
	}
	fclose(file);
	return read;
}

/* Of the pixels that differ, those of solid patches (a badge), not single ones or thin lines: where the small picture's
 * edges fall a little off the large one's, the large one is the better of the two. */
static std::vector<bool> Patches(const std::vector<bool> &differing, int width, int height)
{
	std::vector<bool> solid(differing.size(), false);
	for (int y = 0; y + 2 < height; y++) {
		for (int x = 0; x + 2 < width; x++) {
			bool all = true;
			for (int v = 0; v < 3; v++)
				for (int u = 0; u < 3; u++)
					all = all && differing[(y + v) * width + x + u];
			if (!all)
				continue;
			for (int v = 0; v < 3; v++)
				for (int u = 0; u < 3; u++)
					solid[(y + v) * width + x + u] = true;
		}
	}
	// (with the round edge of the patch)
	std::vector<bool> result = solid;
	for (int y = 0; y < height; y++) {
		for (int x = 0; x < width; x++) {
			if (differing[y * width + x] && ((x > 0 && solid[y * width + x - 1]) || (x + 1 < width && solid[y * width + x + 1])
					|| (y > 0 && solid[(y - 1) * width + x]) || (y + 1 < height && solid[(y + 1) * width + x])))
				result[y * width + x] = true;
		}
	}
	return result;
}

/* Replaces a small tray picture by a large one when the program's icon is what it shows. */
static void Sharpen(std::vector<uint32_t> &pixels, int &width, int &height)
{
	if (pixels.empty() || width > 40 || height > 40)
		return;
	Picture small;
	small.width = width;
	small.height = height;
	small.pixels = pixels;
	Box box;
	BPath folder;
	if (!ContentBox(small, box) || box.width < 8 || box.height < 8
		|| find_directory(B_USER_CACHE_DIRECTORY, &folder) != B_OK || folder.Append("wine-icons") != B_OK)
		return;
	DIR *directory = opendir(folder.Path());
	if (directory == NULL)
		return;

	// the closest icon: few pixels that differ clearly (what was drawn on top), and close in the rest
	Picture best;
	Box bestBox = {0, 0, 0, 0}, bestTo = {0, 0, 0, 0};
	std::vector<bool> bestOnTop;
	float bestScore = 1e9;
	for (struct dirent *entry = readdir(directory); entry != NULL; entry = readdir(directory)) {
		const size_t length = strlen(entry->d_name);
		if (length < 5 || strcmp(entry->d_name + length - 5, ".wicn") != 0)
			continue;
		Picture large;
		Box largeBox;
		if (!ReadLarge((std::string(folder.Path()) + "/" + entry->d_name).c_str(), large) || large.width <= 40
			|| !ContentBox(large, largeBox))
			continue;
		// laid out by what shows in each, or picture on picture (something drawn on top may reach past the icon)
		for (int whole = 0; whole < 2; whole++) {
			const Box from = whole ? Box{0, 0, large.width, large.height} : largeBox;
			const Box to = whole ? Box{0, 0, width, height} : box;
			const Picture reduced = Scale(large, from, to.width, to.height);
			std::vector<bool> onTop(reduced.pixels.size(), false);
			int differing = 0;
			long sum = 0;
			for (int y = 0; y < to.height; y++) {
				for (int x = 0; x < to.width; x++) {
					const uint32_t one = small.pixels[(to.top + y) * width + to.left + x];
					const uint32_t other = reduced.pixels[y * to.width + x];
					if ((one >> 24) <= 16 && (other >> 24) <= 16)
						continue;	// empty in both says nothing
					int worst = 0, total = 0;
					for (int c = 0; c < 3; c++) {
						const int d = abs(OverGray(one, c) - OverGray(other, c));
						worst = std::max(worst, d);
						total += d;
					}
					if (worst > 72) {
						onTop[y * to.width + x] = true;
						differing++;
					} else
						sum += total;
				}
			}
			int count = 0;
			for (int y = 0; y < to.height; y++)
				for (int x = 0; x < to.width; x++)
					count += (small.pixels[(to.top + y) * width + to.left + x] >> 24) > 16
						|| (reduced.pixels[y * to.width + x] >> 24) > 16;
			const int same = count - differing;
			if (same <= 0)
				continue;
			const float part = (float)differing / count, mean = (float)sum / (3 * same);
			const float score = part * 100 + mean;
			fprintf(stderr, "wine tray: %s: %.0f%% of the pixels differ, the rest by %.1f\n", entry->d_name, part * 100, mean);
			if (part <= 0.4f && mean <= 18 && score < bestScore) {
				bestScore = score;
				best = large;
				bestBox = from;
				bestTo = to;
				bestOnTop = Patches(onTop, to.width, to.height);
			}
		}
	}
	closedir(directory);
	if (best.pixels.empty())
		return;

	const int factor = std::max(1, kSharpSide / std::max(width, height));
	const Picture content = Scale(best, bestBox, bestTo.width * factor, bestTo.height * factor);
	Picture out;
	out.width = width * factor;
	out.height = height * factor;
	out.pixels.assign((size_t)out.width * out.height, 0);
	for (int y = 0; y < content.height; y++)
		memcpy(&out.pixels[(bestTo.top * factor + y) * out.width + bestTo.left * factor],
			&content.pixels[y * content.width], content.width * 4);
	// what the program drew on top: the small picture's pixels there, smoothed between their neighbours
	for (int y = 0; y < content.height; y++) {
		for (int x = 0; x < content.width; x++) {
			const float fx = std::max(0.0f, (x + 0.5f) / factor - 0.5f), fy = std::max(0.0f, (y + 0.5f) / factor - 0.5f);
			const int x0 = std::min((int)fx, bestTo.width - 1), y0 = std::min((int)fy, bestTo.height - 1);
			const int x1 = std::min(x0 + 1, bestTo.width - 1), y1 = std::min(y0 + 1, bestTo.height - 1);
			const float ax = fx - x0, ay = fy - y0;
			const float weights[4] = {(1 - ax) * (1 - ay), ax * (1 - ay), (1 - ax) * ay, ax * ay};
			const int at[4] = {y0 * bestTo.width + x0, y0 * bestTo.width + x1, y1 * bestTo.width + x0, y1 * bestTo.width + x1};
			float cover = 0;
			for (int k = 0; k < 4; k++)
				cover += bestOnTop[at[k]] ? weights[k] : 0;
			if (cover < 0.5f)
				continue;
			uint32_t pixel = 0;
			for (int c = 0; c < 4; c++) {
				float value = 0;
				for (int k = 0; k < 4; k++) {
					const int sx = at[k] % bestTo.width, sy = at[k] / bestTo.width;
					value += weights[k] * ((small.pixels[(bestTo.top + sy) * width + bestTo.left + sx] >> (c * 8)) & 0xff);
				}
				pixel |= (uint32_t)std::min(255.0f, value + 0.5f) << (c * 8);
			}
			out.pixels[(bestTo.top * factor + y) * out.width + bestTo.left * factor + x] = pixel;
		}
	}
	pixels.swap(out.pixels);
	width = out.width;
	height = out.height;
}

}	// namespace traysharp
