/* What Wine's driver (systray_vitruvian.c) writes to vos-wine-tray (tray.cpp): a request, then tip_length bytes of UTF-8,
 * then width x height pixels (B_RGBA32, not premultiplied). The clicks come back as struct wine_tray_event
 * (../../haikutray.h). */
#ifndef VOS_WINE_TRAY_H
#define VOS_WINE_TRAY_H

#include <stdint.h>

#define VOS_TRAY_SET 1
#define VOS_TRAY_REMOVE 2
#define VOS_TRAY_MAX_SIDE 96	/* (a larger BMessage to another team stays allocated in the sender: keep under 40 KB) */
#define VOS_TRAY_MAX_TIP 511

struct vos_tray_request
{
    uint32_t command;
    uint32_t serial;
    int32_t width, height;
    uint32_t tip_length;
};

#endif
