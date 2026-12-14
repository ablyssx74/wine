/* The Windows program's own icon, for this server's copy that stands for the program.
 *
 * The Deskbar and docks show the icon of a team's program file, and that file is the copy of haiway-server vos-wine made
 * for the program. So the icon is taken out of the .exe and written to the copy before the server registers with the
 * system. A dock that draws large icons also gets the picture at full size, as ~/config/cache/wine-icons/<team>.wicn
 * (the file the Haiku port's winewayland writes).
 */
#include <Bitmap.h>
#include <FindDirectory.h>
#include <File.h>
#include <Node.h>
#include <NodeInfo.h>
#include <Path.h>

#include <algorithm>
#include <string>
#include <vector>

#include <png.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "programicon.h"


namespace {

struct Picture {
	int width = 0;
	int height = 0;
	std::vector<uint32_t> pixels;		// B_RGBA32, not premultiplied
};

/* A .exe file, read where it lies. Every offset comes from the file, so every read is checked. */
class Program {
public:
	explicit Program(const char *path): fFile(fopen(path, "rb")) {}
	~Program() { if (fFile != NULL) fclose(fFile); }

	bool Read(uint64_t offset, void *data, size_t size)
	{
		return fFile != NULL && fseeko(fFile, (off_t)offset, SEEK_SET) == 0 && fread(data, 1, size, fFile) == size;
	}

	uint16_t U16(uint64_t offset) { uint16_t v = 0; Read(offset, &v, 2); return v; }
	uint32_t U32(uint64_t offset) { uint32_t v = 0; Read(offset, &v, 4); return v; }

	bool Open()
	{
		if (U16(0) != 0x5a4d)
			return false;
		const uint32_t nt = U32(0x3c);
		if (U32(nt) != 0x4550)
			return false;
		const int count = std::min<int>(U16(nt + 6), 96);
		const uint32_t optional = nt + 24;
		const uint16_t magic = U16(optional);
		if (magic != 0x10b && magic != 0x20b)
			return false;
		// the third data directory: resources
		const uint32_t resources = U32(optional + (magic == 0x20b ? 112 : 96) + 2 * 8);
		const uint32_t sections = optional + U16(nt + 20);
		for (int i = 0; i < count; i++) {
			Section section;
			section.address = U32(sections + i * 40 + 12);
			section.size = U32(sections + i * 40 + 16);
			section.offset = U32(sections + i * 40 + 20);
			fSections.push_back(section);
		}
		fResources = Offset(resources);
		return resources != 0 && fResources != 0;
	}

	/* The data of resource `name` (0: the first) of a type. */
	bool Resource(uint32_t type, uint32_t name, std::vector<uint8_t> &data)
	{
		uint32_t found = Entry(0, type);
		if (found == 0 || (found = Entry(found, name)) == 0 || (found = Entry(found, 0)) == 0)
			return false;
		const uint32_t at = fResources + (found & 0x7fffffff);
		const uint32_t offset = Offset(U32(at));
		const uint32_t size = U32(at + 4);
		if (offset == 0 || size == 0 || size > 4 * 1024 * 1024)
			return false;
		data.resize(size);
		return Read(offset, data.data(), size);
	}

private:
	struct Section {
		uint32_t address, size, offset;
	};

	uint32_t Offset(uint32_t address)
	{
		for (const Section &s : fSections) {
			if (address >= s.address && address - s.address < s.size)
				return address - s.address + s.offset;
		}
		return 0;
	}

	/* The entry `id` of a resource directory (the first one when id is 0): its offset field, 0 when there is none. */
	uint32_t Entry(uint32_t directory, uint32_t id)
	{
		const uint32_t at = fResources + (directory & 0x7fffffff);
		const int count = std::min(U16(at + 12) + U16(at + 14), 4096);
		for (int i = 0; i < count; i++) {
			const uint32_t name = U32(at + 16 + i * 8);
			if (id == 0 || name == id)
				return U32(at + 16 + i * 8 + 4);
		}
		return 0;
	}

	FILE *fFile;
	std::vector<Section> fSections;
	uint32_t fResources = 0;
};


/* One picture of an icon: a PNG, or a 32-bit bitmap without its file header. */
bool Decode(const std::vector<uint8_t> &data, Picture &picture)
{
	// (libpng and not the Translation Kit: that needs app_server, which there is no way to before registering)
	if (data.size() > 8 && memcmp(data.data(), "\x89PNG", 4) == 0) {
		png_image image;
		memset(&image, 0, sizeof(image));
		image.version = PNG_IMAGE_VERSION;
		if (!png_image_begin_read_from_memory(&image, data.data(), data.size()))
			return false;
		image.format = PNG_FORMAT_BGRA;
		if (image.width == 0 || image.height == 0 || image.width > 512 || image.height > 512) {
			png_image_free(&image);
			return false;
		}
		picture.width = image.width;
		picture.height = image.height;
		picture.pixels.resize((size_t)image.width * image.height);
		return png_image_finish_read(&image, NULL, picture.pixels.data(), 0, NULL) != 0;
	}

	uint32_t size, compression;
	int32_t width, height;
	uint16_t bits;
	if (data.size() < 40)
		return false;
	memcpy(&size, &data[0], 4);
	memcpy(&width, &data[4], 4);
	memcpy(&height, &data[8], 4);
	memcpy(&bits, &data[14], 2);
	memcpy(&compression, &data[16], 4);
	height /= 2;		// the picture and its mask
	if (bits != 32 || compression != 0 || width <= 0 || height <= 0 || width > 256 || height > 256
		|| size + (size_t)width * height * 4 > data.size())
		return false;
	picture.width = width;
	picture.height = height;
	picture.pixels.resize((size_t)width * height);
	for (int y = 0; y < height; y++)	// the rows run from the bottom
		memcpy(&picture.pixels[y * width], &data[size + (size_t)(height - 1 - y) * width * 4], width * 4);
	return true;
}


/* The first icon of the file is the program's: of its pictures, the largest with the most colors. */
bool ReadIcon(const char *path, Picture &picture)
{
	Program program(path);
	std::vector<uint8_t> group, data;
	if (!program.Open() || !program.Resource(14 /* RT_GROUP_ICON */, 0, group) || group.size() < 6)
		return false;
	const size_t count = group[4] | (group[5] << 8);
	int best = -1, bestWidth = 0;
	for (size_t i = 0; i < count && 6 + (i + 1) * 14 <= group.size(); i++) {
		const uint8_t *entry = &group[6 + i * 14];
		const int width = entry[0] != 0 ? entry[0] : 256;
		if ((entry[6] | (entry[7] << 8)) < 32)
			continue;
		if (width > bestWidth) {
			best = entry[12] | (entry[13] << 8);
			bestWidth = width;
		}
	}
	return best >= 0 && program.Resource(3 /* RT_ICON */, best, data) && Decode(data, picture);
}


/* The picture brought to size x size, each pixel the average of what it covers. */
Picture Scale(const Picture &from, int size)
{
	Picture to;
	to.width = to.height = size;
	to.pixels.resize((size_t)size * size);
	for (int y = 0; y < size; y++) {
		const int top = y * from.height / size;
		const int bottom = std::max((y + 1) * from.height / size, top + 1);
		for (int x = 0; x < size; x++) {
			const int left = x * from.width / size;
			const int right = std::max((x + 1) * from.width / size, left + 1);
			uint64_t sum[3] = {0, 0, 0}, alpha = 0, count = 0;
			for (int v = top; v < bottom; v++) {
				for (int u = left; u < right; u++) {
					const uint32_t pixel = from.pixels[v * from.width + u];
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
			to.pixels[y * size + x] = pixel;
		}
	}
	return to;
}


bool SetIcon(BNodeInfo &info, const Picture &picture, icon_size size)
{
	const Picture small = Scale(picture, size);
	const BRect bounds(0, 0, size - 1, size - 1);
	BBitmap bitmap(bounds, B_BITMAP_NO_SERVER_LINK, B_CMAP8);
	if (bitmap.InitCheck() != B_OK)
		return false;
	// an icon of this kind has no alpha: a pixel is there or it is not
	std::vector<uint32_t> pixels = small.pixels;
	for (uint32_t &pixel : pixels)
		pixel = (pixel >> 24) < 128 ? B_TRANSPARENT_MAGIC_RGBA32 : (pixel | 0xff000000);
	if (bitmap.ImportBits(pixels.data(), pixels.size() * 4, size * 4, 0, B_RGBA32) != B_OK)
		return false;
	return info.SetIcon(&bitmap, size) == B_OK;
}


/* The file a program's argument names: a path as it stands, or a Windows one in the prefix. */
std::string ProgramFile(const char *argument)
{
	std::string path = argument;
	if (path.size() > 2 && path[1] == ':') {
		const char drive = (char)tolower((unsigned char)path[0]);
		std::replace(path.begin(), path.end(), '\\', '/');
		const char *prefix = getenv("WINEPREFIX");
		const char *home = getenv("HOME");
		std::string root = prefix != NULL && prefix[0] != '\0' ? prefix
			: std::string(home != NULL ? home : "") + "/.wine";
		if (drive == 'c')
			root += "/drive_c";
		else
			root += std::string("/dosdevices/") + drive + ":";
		path = root + path.substr(2);
	}
	return path;
}


void SaveLargePicture(const Picture &picture)
{
	BPath folder;
	if (find_directory(B_USER_CACHE_DIRECTORY, &folder) != B_OK || folder.Append("wine-icons") != B_OK)
		return;
	mkdir(folder.Path(), 0755);
	char name[1100], temporary[1110];
	snprintf(name, sizeof(name), "%s/%d.wicn", folder.Path(), (int)getpid());
	snprintf(temporary, sizeof(temporary), "%s.new", name);
	FILE *file = fopen(temporary, "wb");
	if (file == NULL)
		return;
	const int32_t size[2] = {picture.width, picture.height};
	const bool written = fwrite("WICN", 1, 4, file) == 4 && fwrite(size, 4, 2, file) == 2
		&& fwrite(picture.pixels.data(), 4, picture.pixels.size(), file) == picture.pixels.size();
	if (fclose(file) != 0 || !written || rename(temporary, name) != 0)
		unlink(temporary);
}

}	// namespace


void UseProgramIcon(int argc, char **argv)
{
	// argv: this server, Wine, the program, its arguments. "wine start ..." names the program further on.
	Picture picture;
	for (int i = 2; i < argc; i++) {
		const size_t length = strlen(argv[i]);
		if (length < 4 || strcasecmp(argv[i] + length - 4, ".exe") != 0)
			continue;
		if (ReadIcon(ProgramFile(argv[i]).c_str(), picture))
			break;
		return;
	}
	if (picture.pixels.empty())
		return;

	SaveLargePicture(picture);
	char self[4096];
	const ssize_t length = readlink("/proc/self/exe", self, sizeof(self) - 1);
	if (length <= 0)
		return;
	self[length] = '\0';
	BNode node(self);
	BNodeInfo info(&node);
	if (info.InitCheck() != B_OK || !SetIcon(info, picture, B_MINI_ICON) || !SetIcon(info, picture, B_LARGE_ICON))
		return;
	// the server's own drawing would be shown in place of these
	node.RemoveAttr("BEOS:ICON");
}
