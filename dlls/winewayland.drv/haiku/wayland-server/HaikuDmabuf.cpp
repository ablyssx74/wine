#include "HaikuDmabuf.h"
#include "LinuxDmabufV1.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <vector>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <gbm.h>
#include <libdrm/drm_fourcc.h>


namespace {

enum { DMABUF_VERSION = 4, MAX_PLANES = 4 };

struct Format {
	uint32_t fourcc;
	color_space space;
};

const Format kFormats[] = {
	{DRM_FORMAT_ARGB8888, B_RGBA32}, {DRM_FORMAT_XRGB8888, B_RGB32},
	{DRM_FORMAT_ABGR8888, B_RGBA32}, {DRM_FORMAT_XBGR8888, B_RGB32},
	{DRM_FORMAT_ABGR2101010, B_RGBA32}, {DRM_FORMAT_XBGR2101010, B_RGB32},
	{DRM_FORMAT_ARGB2101010, B_RGBA32}, {DRM_FORMAT_XRGB2101010, B_RGB32},
};

// NVIDIA's driver cannot hand its frames over in main memory, as Mesa's does (vos-wine sets MESA_VK_WSI_DEBUG=sw).
bool IsNvidia(int node)
{
	char path[64], target[256];
	snprintf(path, sizeof(path), "/sys/class/drm/renderD%d/device/driver", node);
	const ssize_t length = readlink(path, target, sizeof(target) - 1);
	if (length <= 0)
		return false;
	target[length] = '\0';
	const char *name = strrchr(target, '/');
	return name != NULL && strcmp(name + 1, "nvidia") == 0;
}

bool Forced()
{
	const char *env = getenv("HAIWAY_DMABUF");
	return env != NULL && strcmp(env, "1") == 0;
}

/* The card. Used by the thread that runs the Wayland events only. */
struct Card {
	bool tried = false, ok = false;
	dev_t device = 0;
	EGLDisplay display = EGL_NO_DISPLAY;
	EGLContext context = EGL_NO_CONTEXT;
	PFNEGLCREATEIMAGEKHRPROC createImage = NULL;
	PFNEGLDESTROYIMAGEKHRPROC destroyImage = NULL;
	PFNGLEGLIMAGETARGETTEXTURE2DOESPROC imageTarget = NULL;
	PFNEGLQUERYDMABUFMODIFIERSEXTPROC queryModifiers = NULL;

	bool Current()
	{
		if (!tried) {
			tried = true;
			ok = Open();
			if (!ok)
				fprintf(stderr, "haiway-server: no graphics card for dmabufs (EGL error 0x%x)\n", eglGetError());
		}
		return ok && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context);
	}

	bool Open()
	{
		int fd = -1;
		for (int i = 128; i < 136 && fd < 0; i++) {
			if (!Forced() && !IsNvidia(i))
				continue;
			char path[32];
			snprintf(path, sizeof(path), "/dev/dri/renderD%d", i);
			fd = open(path, O_RDWR | O_CLOEXEC);
		}
		struct stat node;
		if (fd < 0 || fstat(fd, &node) != 0)
			return false;
		this->device = node.st_rdev;
		struct gbm_device *gbm = gbm_create_device(fd);
		PFNEGLGETPLATFORMDISPLAYEXTPROC platformDisplay
			= (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
		if (gbm == NULL || platformDisplay == NULL)
			return false;
		display = platformDisplay(EGL_PLATFORM_GBM_KHR, gbm, NULL);
		if (display == EGL_NO_DISPLAY || !eglInitialize(display, NULL, NULL) || !eglBindAPI(EGL_OPENGL_ES_API))
			return false;
		const EGLint attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
		context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
		createImage = (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
		destroyImage = (PFNEGLDESTROYIMAGEKHRPROC)eglGetProcAddress("eglDestroyImageKHR");
		imageTarget = (PFNGLEGLIMAGETARGETTEXTURE2DOESPROC)eglGetProcAddress("glEGLImageTargetTexture2DOES");
		queryModifiers = (PFNEGLQUERYDMABUFMODIFIERSEXTPROC)eglGetProcAddress("eglQueryDmaBufModifiersEXT");
		return context != EGL_NO_CONTEXT && createImage != NULL && destroyImage != NULL && imageTarget != NULL
			&& queryModifiers != NULL && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context);
	}
};

Card sCard;

/* What the card can give and Sync() can read back: a format and the layout of its memory (the layout of a feedback's
 * format table, which is what these entries are). */
struct Entry {
	uint32_t fourcc;
	uint32_t pad;
	uint64_t modifier;
};

const std::vector<Entry> &Entries()
{
	static std::vector<Entry> entries;
	if (!entries.empty() || !sCard.Current())
		return entries;
	for (const Format &format : kFormats) {
		EGLuint64KHR modifiers[128];
		EGLBoolean external[128];
		EGLint count = 0;
		if (!sCard.queryModifiers(sCard.display, format.fourcc, 128, modifiers, external, &count))
			continue;
		for (EGLint i = 0; i < count; i++) {
			// (one that can only be sampled from could not be read back the way Sync() does)
			if (!external[i])
				entries.push_back({format.fourcc, 0, modifiers[i]});
		}
	}
	return entries;
}

struct Plane {
	int fd = -1;
	uint32_t offset = 0, stride = 0;
	uint64_t modifier = DRM_FORMAT_MOD_INVALID;
};


class HaikuDmabufBuffer: public HaikuShmBuffer {
private:
	EGLImageKHR fImage = EGL_NO_IMAGE_KHR;
	GLuint fTexture = 0, fSource = 0, fTarget = 0, fPlain = 0;
	int32_t fWidth = 0, fRows = 0;

public:
	~HaikuDmabufBuffer()
	{
		if (!sCard.Current())
			return;
		glDeleteFramebuffers(1, &fSource);
		glDeleteFramebuffers(1, &fTarget);
		glDeleteRenderbuffers(1, &fPlain);
		glDeleteTextures(1, &fTexture);
		if (fImage != EGL_NO_IMAGE_KHR)
			sCard.destroyImage(sCard.display, fImage);
	}

	bool Import(int32_t width, int32_t height, const Format &format, const Plane *planes)
	{
		if (!sCard.Current())
			return false;
		static const EGLint kNames[MAX_PLANES][5] = {
			{EGL_DMA_BUF_PLANE0_FD_EXT, EGL_DMA_BUF_PLANE0_OFFSET_EXT, EGL_DMA_BUF_PLANE0_PITCH_EXT,
				EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT},
			{EGL_DMA_BUF_PLANE1_FD_EXT, EGL_DMA_BUF_PLANE1_OFFSET_EXT, EGL_DMA_BUF_PLANE1_PITCH_EXT,
				EGL_DMA_BUF_PLANE1_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE1_MODIFIER_HI_EXT},
			{EGL_DMA_BUF_PLANE2_FD_EXT, EGL_DMA_BUF_PLANE2_OFFSET_EXT, EGL_DMA_BUF_PLANE2_PITCH_EXT,
				EGL_DMA_BUF_PLANE2_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE2_MODIFIER_HI_EXT},
			{EGL_DMA_BUF_PLANE3_FD_EXT, EGL_DMA_BUF_PLANE3_OFFSET_EXT, EGL_DMA_BUF_PLANE3_PITCH_EXT,
				EGL_DMA_BUF_PLANE3_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE3_MODIFIER_HI_EXT},
		};
		std::vector<EGLint> a = {EGL_WIDTH, width, EGL_HEIGHT, height, EGL_LINUX_DRM_FOURCC_EXT, (EGLint)format.fourcc};
		for (int i = 0; i < MAX_PLANES; i++) {
			if (planes[i].fd < 0)
				continue;
			a.insert(a.end(), {kNames[i][0], planes[i].fd, kNames[i][1], (EGLint)planes[i].offset,
				kNames[i][2], (EGLint)planes[i].stride});
			if (planes[i].modifier != DRM_FORMAT_MOD_INVALID) {
				a.insert(a.end(), {kNames[i][3], (EGLint)(planes[i].modifier & 0xffffffff),
					kNames[i][4], (EGLint)(planes[i].modifier >> 32)});
			}
		}
		a.push_back(EGL_NONE);
		fImage = sCard.createImage(sCard.display, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, a.data());
		if (fImage == EGL_NO_IMAGE_KHR) {
			fprintf(stderr, "haiway-server: cannot import a %dx%d dmabuf (EGL error 0x%x)\n", width, height, eglGetError());
			return false;
		}
		fWidth = width;
		fRows = height;
		while (glGetError() != GL_NO_ERROR) {}
		glGenTextures(1, &fTexture);
		glBindTexture(GL_TEXTURE_2D, fTexture);
		sCard.imageTarget(GL_TEXTURE_2D, (GLeglImageOES)fImage);
		glGenFramebuffers(1, &fSource);
		glBindFramebuffer(GL_FRAMEBUFFER, fSource);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, fTexture, 0);
		const bool source = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
		// whatever the buffer's layout, it is read out of a plain 8-bit copy
		glGenRenderbuffers(1, &fPlain);
		glBindRenderbuffer(GL_RENDERBUFFER, fPlain);
		glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, width, height);
		glGenFramebuffers(1, &fTarget);
		glBindFramebuffer(GL_FRAMEBUFFER, fTarget);
		glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, fPlain);
		if (!source || glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE || glGetError() != GL_NO_ERROR) {
			fprintf(stderr, "haiway-server: cannot read a %dx%d dmabuf\n", width, height);
			return false;
		}
		fBitmap.emplace(BRect(0, 0, width - 1, height - 1), 0, format.space);
		return fBitmap->InitCheck() == B_OK;
	}

	void Sync() override
	{
		if (!fBitmap.has_value() || !sCard.Current())
			return;
		glBindFramebuffer(GL_READ_FRAMEBUFFER, fSource);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fTarget);
		glBlitFramebuffer(0, 0, fWidth, fRows, 0, 0, fWidth, fRows, GL_COLOR_BUFFER_BIT, GL_NEAREST);
		glBindFramebuffer(GL_READ_FRAMEBUFFER, fTarget);
		glPixelStorei(GL_PACK_ALIGNMENT, 4);
		glPixelStorei(GL_PACK_ROW_LENGTH, fBitmap->BytesPerRow() / 4);
		glReadPixels(0, 0, fWidth, fRows, GL_BGRA_EXT, GL_UNSIGNED_BYTE, fBitmap->Bits());
	}
};


class HaikuDmabufParams: public ZwpLinuxBufferParamsV1 {
private:
	Plane fPlanes[MAX_PLANES];

	void Make(uint32_t buffer_id, int32_t width, int32_t height, uint32_t fourcc, uint32_t flags, bool immediate)
	{
		const Format *format = NULL;
		for (const Format &f : kFormats) {
			if (f.fourcc == fourcc)
				format = &f;
		}
		HaikuDmabufBuffer *buffer = NULL;
		if (format != NULL && flags == 0 && fPlanes[0].fd >= 0 && width > 0 && height > 0 && width <= 16384
				&& height <= 16384) {
			buffer = new(std::nothrow) HaikuDmabufBuffer();
			if (buffer != NULL && !buffer->Import(width, height, *format, fPlanes)) {
				delete buffer;
				buffer = NULL;
			}
		}
		if (buffer == NULL) {
			if (immediate)
				wl_resource_post_error(ToResource(), errorInvalidWlBuffer, "cannot use this dmabuf");
			else
				SendFailed();
			return;
		}
		if (!buffer->Init(Client(), 1, buffer_id))
			return;
		if (!immediate)
			SendCreated(buffer->ToResource());
	}

public:
	~HaikuDmabufParams()
	{
		for (Plane &plane : fPlanes) {
			if (plane.fd >= 0)
				close(plane.fd);
		}
	}

	void HandleAdd(int32_t fd, uint32_t index, uint32_t offset, uint32_t stride, uint32_t high, uint32_t low) final
	{
		if (index >= MAX_PLANES || fPlanes[index].fd >= 0) {
			close(fd);
			wl_resource_post_error(ToResource(), errorPlaneIdx, "bad plane");
			return;
		}
		fPlanes[index] = {fd, offset, stride, ((uint64_t)high << 32) | low};
	}

	void HandleCreate(int32_t width, int32_t height, uint32_t format, uint32_t flags) final
	{
		Make(0, width, height, format, flags, false);
	}

	void HandleCreateImmed(uint32_t id, int32_t width, int32_t height, uint32_t format, uint32_t flags) final
	{
		Make(id, width, height, format, flags, true);
	}
};


class HaikuDmabufFeedback: public ZwpLinuxDmabufFeedbackV1 {
public:
	// one tranche: everything, on the one card
	void Send()
	{
		const std::vector<Entry> &entries = Entries();
		const size_t size = entries.size() * sizeof(Entry);
		const int fd = size > 0 ? memfd_create("haiway-formats", MFD_CLOEXEC) : -1;
		if (fd < 0 || write(fd, entries.data(), size) != (ssize_t)size) {
			if (fd >= 0)
				close(fd);
			return;
		}
		SendFormatTable(fd, size);
		close(fd);
		dev_t device = sCard.device;
		struct wl_array devices;
		wl_array_init(&devices);
		memcpy(wl_array_add(&devices, sizeof(device)), &device, sizeof(device));
		SendMainDevice(&devices);
		SendTrancheTargetDevice(&devices);
		SendTrancheFlags(0);
		struct wl_array indices;
		wl_array_init(&indices);
		for (uint16_t i = 0; i < entries.size(); i++)
			*(uint16_t*)wl_array_add(&indices, sizeof(i)) = i;
		SendTrancheFormats(&indices);
		SendTrancheDone();
		SendDone();
		wl_array_release(&indices);
		wl_array_release(&devices);
	}
};


class HaikuDmabuf: public ZwpLinuxDmabufV1 {
private:
	void Feedback(uint32_t id)
	{
		HaikuDmabufFeedback *feedback = new(std::nothrow) HaikuDmabufFeedback();
		if (feedback == NULL) {
			wl_client_post_no_memory(Client());
			return;
		}
		if (feedback->Init(Client(), Version(), id))
			feedback->Send();
	}

public:
	void HandleGetDefaultFeedback(uint32_t id) final {Feedback(id);}
	void HandleGetSurfaceFeedback(uint32_t id, struct wl_resource *) final {Feedback(id);}

	void HandleCreateParams(uint32_t id) final
	{
		HaikuDmabufParams *params = new(std::nothrow) HaikuDmabufParams();
		if (params == NULL) {
			wl_client_post_no_memory(Client());
			return;
		}
		params->Init(Client(), Version(), id);
	}
};

}	// namespace


// Offered with NVIDIA's driver only (HAIWAY_DMABUF=1: with any card): programs on Mesa's keep handing their frames over in main memory.
static bool HaikuDmabufWanted()
{
	if (Forced())
		return true;
	for (int i = 128; i < 136; i++) {
		if (IsNvidia(i))
			return true;
	}
	return false;
}


HaikuDmabufGlobal *HaikuDmabufGlobal::Create(struct wl_display *display)
{
	HaikuDmabufGlobal *global = new(std::nothrow) HaikuDmabufGlobal();
	if (global == NULL)
		return NULL;
	// (a card that cannot be used is not offered: a client would wait for ever for what it can do. The server goes on without.)
	if (!HaikuDmabufWanted() || Entries().empty())
		return global;
	if (!global->Init(display, &zwp_linux_dmabuf_v1_interface, DMABUF_VERSION)) {
		delete global;
		return NULL;
	}
	return global;
}


void HaikuDmabufGlobal::Bind(struct wl_client *wl_client, uint32_t version, uint32_t id)
{
	HaikuDmabuf *resource = new(std::nothrow) HaikuDmabuf();
	if (resource == NULL) {
		wl_client_post_no_memory(wl_client);
		return;
	}
	// (from version 4 on the client asks for a feedback instead of being told at once)
	if (!resource->Init(wl_client, version, id) || version >= 4)
		return;
	uint32_t last = 0;
	for (const Entry &entry : Entries()) {
		if (entry.fourcc != last)
			resource->SendFormat(entry.fourcc);
		last = entry.fourcc;
		if (version >= 3)
			resource->SendModifier(entry.fourcc, entry.modifier >> 32, entry.modifier & 0xffffffff);
	}
}
