// vos-wine-gpu: exit 0 when there is a graphics card DXVK can use (a Vulkan 1.3 device that is not the processor
// itself, as Mesa's lavapipe is), 1 otherwise. Run by vos-wine before each program. The few Vulkan declarations are
// here, so that building it needs no Vulkan headers.
//   gcc -O2 gpucheck.c -o vos-wine-gpu -ldl
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef void* Handle;
typedef void (*Func)(void);
struct AppInfo { int sType; const void* pNext; const char* app; uint32_t appVersion; const char* engine;
	uint32_t engineVersion, apiVersion; };
struct CreateInfo { int sType; const void* pNext; uint32_t flags; const struct AppInfo* app; uint32_t layerCount;
	const char* const* layers; uint32_t extensionCount; const char* const* extensions; };
// the start of VkPhysicalDeviceProperties; the rest of it is under 1 KiB
struct Properties { uint32_t apiVersion, driverVersion, vendorID, deviceID, deviceType; char name[256];
	uint64_t rest[512]; };

#define VERSION_1_3 ((1u << 22) | (3u << 12))
#define TYPE_CPU 4

int
main(int argc, char** argv)
{
	int verbose = argc > 1 && strcmp(argv[1], "-v") == 0;
	void* library = dlopen("libvulkan.so.1", RTLD_NOW);
	if (library == NULL)
		return 1;
	Func (*get)(Handle, const char*) = (Func (*)(Handle, const char*))dlsym(library, "vkGetInstanceProcAddr");
	if (get == NULL)
		return 1;
	int (*create)(const struct CreateInfo*, const void*, Handle*)
		= (int (*)(const struct CreateInfo*, const void*, Handle*))get(NULL, "vkCreateInstance");
	struct AppInfo app = { 0 /* APPLICATION_INFO */, NULL, "vos-wine-gpu", 0, NULL, 0, VERSION_1_3 };
	struct CreateInfo info = { 1 /* INSTANCE_CREATE_INFO */, NULL, 0, &app, 0, NULL, 0, NULL };
	Handle instance = NULL;
	if (create == NULL || create(&info, NULL, &instance) != 0)
		return 1;
	int (*enumerate)(Handle, uint32_t*, Handle*)
		= (int (*)(Handle, uint32_t*, Handle*))get(instance, "vkEnumeratePhysicalDevices");
	void (*properties)(Handle, struct Properties*)
		= (void (*)(Handle, struct Properties*))get(instance, "vkGetPhysicalDeviceProperties");
	Handle devices[16];
	uint32_t count = 16;
	if (enumerate == NULL || properties == NULL || enumerate(instance, &count, devices) < 0)
		return 1;
	int found = 1;
	for (uint32_t i = 0; i < count; i++) {
		static struct Properties p;
		properties(devices[i], &p);
		if (verbose)
			printf("%s: Vulkan %u.%u, type %u\n", p.name, (p.apiVersion >> 22) & 0x7f, (p.apiVersion >> 12) & 0x3ff,
				p.deviceType);
		if (p.deviceType != TYPE_CPU && p.apiVersion >= VERSION_1_3)
			found = 0;
	}
	// (not destroyed: the process ends here, and some drivers are slow to leave)
	return found;
}
