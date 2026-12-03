/** @file
  BYOSOFT boot animation - procedural renderer, no bitmap or font assets.
**/

#ifndef BOOT_ANIM_H_
#define BOOT_ANIM_H_

#include <Uefi.h>

//
//  Inclusive rectangle in canvas (device) coordinates. The field order is the
//  same as lv_area_t, so it can be handed to LVGL without conversion.
//
typedef struct {
  INT32  X1;
  INT32  Y1;
  INT32  X2;
  INT32  Y2;
} BA_RECT;

/**
  Prepare the renderer for a canvas of the given size.

  @param[in] Width          Canvas width in pixels.
  @param[in] Height         Canvas height in pixels.
  @param[in] CanvasBuffer   XRGB8888 pixels, memory order B,G,R,X. Kept by the
                            caller; the renderer draws straight into it.

  @retval EFI_SUCCESS            Ready.
  @retval EFI_OUT_OF_RESOURCES   The halo map could not be allocated; the
                                 renderer still works, without the soft halo.
**/
EFI_STATUS
BootAnimInit (
  IN UINT32  Width,
  IN UINT32  Height,
  IN UINT32  *CanvasBuffer
  );

VOID
BootAnimFree (
  VOID
  );

/**
  Report what the renderer built, for the serial log.

  @param[out] Blocks   Number of filled cells (pixel blocks).
  @param[out] Edges    Number of contour segments.
**/
VOID
BootAnimGetStats (
  OUT UINT32  *Blocks,
  OUT UINT32  *Edges
  );

/**
  Draw the frame at TimeMs.

  The previous frame's area is cleared first, so the caller only has to
  invalidate the returned rectangle and flush.

  @param[in]  TimeMs   Animation time in milliseconds (0..8000).
  @param[out] Dirty    Region that changed since the previous frame.
**/
VOID
BootAnimDraw (
  IN  UINT32   TimeMs,
  OUT BA_RECT  *Dirty
  );

#endif
