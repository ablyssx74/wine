#pragma once

#include <optional>
#include <sys/mman.h>

#include "WlGlobal.h"
#include "Wayland.h"

#include <Bitmap.h>

#include <Referenceable.h>
#include <AutoDeleter.h>
#include <AutoDeleterOS.h>


class HaikuShmGlobal: public WlGlocal {
public:
	static HaikuShmGlobal *Create(struct wl_display *display);
	virtual ~HaikuShmGlobal() = default;
	void Bind(struct wl_client *wl_client, uint32_t version, uint32_t id) final;
};

class HaikuShm: public WlShm {
public:
	virtual ~HaikuShm() = default;
	void HandleCreatePool(uint32_t id, int32_t fd, int32_t size) final;
};

#ifdef __VOS__
// Vitruvian cannot make a BBitmap on memory another program gave: the pool is mapped here and each buffer copied
class HaikuShmAreaRef: public BReferenceable {
private:
	void *fMemory;
	size_t fLength;

public:
	HaikuShmAreaRef(void *memory, size_t length): fMemory(memory), fLength(length) {}
	virtual ~HaikuShmAreaRef() {munmap(fMemory, fLength);}
	uint8 *Memory() const {return (uint8*)fMemory;}
	size_t Length() const {return fLength;}
};
#else
class HaikuShmAreaRef: public BReferenceable {
private:
	AreaDeleter fArea;

public:
	HaikuShmAreaRef(area_id area): fArea(area) {}
	area_id Area() const {return fArea.Get();}
};
#endif

class HaikuShmPool: public WlShmPool {
private:
	friend class HaikuShm;
	friend class HaikuShmBuffer;

	FileDescriptorCloser fFd;
	BReference<HaikuShmAreaRef> fAreaRef;
	void *fAddress {};
	size_t fSize {};

	void Remap(int32_t size);

public:
	virtual ~HaikuShmPool() = default;
	void HandleCreateBuffer(uint32_t id, int32_t offset, int32_t width, int32_t height, int32_t stride, uint32_t format) final;
	void HandleResize(int32_t size) final;
};

class HaikuShmBuffer: public WlBuffer, public BReferenceable {
private:
	friend class HaikuShmPool;

	BReference<HaikuShmAreaRef> fAreaRef;
#ifdef __VOS__
protected:		// (HaikuDmabuf.cpp: a buffer on the graphics card is one of these too)
#endif
	std::optional<BBitmap> fBitmap;
#ifdef __VOS__
private:
#endif
#ifdef __VOS__
	int32_t fOffset {}, fStride {}, fHeight {};
#endif

public:
	static HaikuShmBuffer *FromResource(struct wl_resource *resource) {return (HaikuShmBuffer*)WlResource::FromResource(resource);}
	virtual ~HaikuShmBuffer() = default;

#ifdef __VOS__
	bool fDestroyed = false, fGone = false;

	void HandleDestroy() final {fDestroyed = true; ReleaseReference();}

	void LastReferenceReleased() final
	{
		if (fGone)
			delete this;
		else
			Destroy();
	}

	void ResourceGone() final
	{
		DropResource();
		fGone = true;
		if (CountReferences() == 0)
			delete this;
		else if (!fDestroyed) {
			fDestroyed = true;
			ReleaseReference();		// the client's own
		}
	}
#else
	void HandleDestroy() final {ReleaseReference();}

	void LastReferenceReleased() final {Destroy();}
#endif

	inline BBitmap &Bitmap() {return fBitmap.value();}
#ifdef __VOS__
	virtual void Sync();
#endif
};
