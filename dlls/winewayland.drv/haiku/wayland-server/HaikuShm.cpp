#include "HaikuShm.h"

#include <stdio.h>
#include <string.h>

#include <OS.h>
#ifndef __VOS__
#include <syscalls.h>
#include <vm_defs.h>
#endif



enum {
	SHM_VERSION = 1,
};


HaikuShmGlobal *HaikuShmGlobal::Create(struct wl_display *display)
{
	ObjectDeleter<HaikuShmGlobal> global(new(std::nothrow) HaikuShmGlobal());
	if (!global.IsSet()) return NULL;
	if (!global->Init(display, &wl_shm_interface, SHM_VERSION)) return NULL;
	return global.Detach();
}

void HaikuShmGlobal::Bind(struct wl_client *wl_client, uint32_t version, uint32_t id)
{
	HaikuShm *res = new(std::nothrow) HaikuShm();
	if (res == NULL) {
		wl_client_post_no_memory(wl_client);
		return;
	}
	if (!res->Init(wl_client, version, id)) {
		return;
	}
	res->SendFormat(WlShm::formatArgb8888);
	res->SendFormat(WlShm::formatXrgb8888);
}


void HaikuShm::HandleCreatePool(uint32_t id, int32_t fd, int32_t size)
{
	FileDescriptorCloser fdCloser(fd);
	HaikuShmPool *pool = new(std::nothrow) HaikuShmPool();
	if (pool == NULL) {
		wl_client_post_no_memory(Client());
		return;
	}
	if (!pool->Init(Client(), Version(), id)) {
		return;
	}

	pool->fFd.SetTo(fdCloser.Detach());
	pool->Remap(size);
}


void HaikuShmPool::HandleCreateBuffer(uint32_t id, int32_t offset, int32_t width, int32_t height, int32_t stride, uint32_t format)
{
	HaikuShmBuffer *buffer = new(std::nothrow) HaikuShmBuffer();
	if (buffer == NULL) {
		wl_client_post_no_memory(Client());
		return;
	}
	if (!buffer->Init(Client(), Version(), id)) {
		return;
	}

	color_space colorSpace;
	switch (format) {
	case WlShm::formatArgb8888:
		colorSpace = B_RGBA32;
		break;
	case WlShm::formatXrgb8888:
		colorSpace = B_RGB32;
		break;
	default:
		wl_resource_post_error(ToResource(), HaikuShm::errorInvalidFormat, "unsupported format: %" PRIu32, format);
		return;
	}
	buffer->fAreaRef = fAreaRef;
#ifdef __VOS__
	if (!fAreaRef.IsSet() || offset < 0 || width <= 0 || height <= 0 || stride < width * 4
			|| (uint64)offset + (uint64)stride * height > fAreaRef->Length()) {
		wl_resource_post_error(ToResource(), HaikuShm::errorInvalidStride, "buffer outside the pool");
		return;
	}
	buffer->fOffset = offset;
	buffer->fStride = stride;
	buffer->fHeight = height;
	buffer->fBitmap.emplace(BRect(0, 0, width - 1, height - 1), 0, colorSpace);
#else
	buffer->fBitmap.emplace(fAreaRef->Area(), offset, BRect(0, 0, width - 1, height - 1), 0, colorSpace, stride);
#endif
	if (buffer->fBitmap.value().InitCheck() < B_OK) {
		wl_resource_post_error(ToResource(), HaikuShm::errorInvalidFormat, "failed to create BBitmap: %s", strerror(buffer->fBitmap.value().InitCheck()));
		return;
	}
}

#ifdef __VOS__
void HaikuShmPool::Remap(int32_t size)
{
	void *memory = size > 0 ? mmap(NULL, size, PROT_READ, MAP_SHARED, fFd.Get(), 0) : MAP_FAILED;
	if (memory == MAP_FAILED) {
		wl_resource_post_error(ToResource(), HaikuShm::errorInvalidFd, "failed mmap fd %d", fFd.Get());
		return;
	}
	fAreaRef.SetTo(new(std::nothrow) HaikuShmAreaRef(memory, size), true);
	fSize = size;
}

void HaikuShmBuffer::Sync()
{
	if (!fBitmap.has_value() || fBitmap->InitCheck() != B_OK)
		return;
	const uint8 *from = fAreaRef->Memory() + fOffset;
	uint8 *to = (uint8*)fBitmap->Bits();
	int32 row = fBitmap->BytesPerRow();
	size_t length = min_c(row, fStride);
	for (int32 y = 0; y < fHeight; y++)
		memcpy(to + y * row, from + y * fStride, length);
}

#else
void HaikuShmPool::Remap(int32_t size)
{
#if 0
	fAddress = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fFd.Get(), 0);
	if (fAddress == MAP_FAILED) {
		fArea.SetTo(errno);
	} else {
		fArea.SetTo(area_for(fAddress));
		set_area_protection(fArea.Get(), B_READ_AREA | B_WRITE_AREA | B_CLONEABLE_AREA);
	}
#endif
	AreaDeleter area(_kern_map_file(
		"wl_shm",
		&fAddress,
		B_ANY_ADDRESS,
		size,
		B_READ_AREA | B_WRITE_AREA | B_CLONEABLE_AREA,
		REGION_NO_PRIVATE_MAP,
		true,
		fFd.Get(),
		0
	));
	if (!area.IsSet()) {
		wl_resource_post_error(ToResource(), HaikuShm::errorInvalidFd, "failed mmap fd %d: %s", fFd.Get(), strerror(area.Get()));
		return;
	}
	fAreaRef.SetTo(new(std::nothrow) HaikuShmAreaRef(area.Get()), true);
	if (!fAreaRef.IsSet()) {
		wl_client_post_no_memory(Client());
		return;
	}
	area.Detach();
	fSize = size;
}

#endif
void HaikuShmPool::HandleResize(int32_t size)
{
	Remap(size);
}
