/** @file
  ByosoftLogoDxe - replaces the stock OVMF boot logo with the 8 s BYOSOFT
  boot animation.

  The driver publishes EDKII_PLATFORM_LOGO_PROTOCOL, the hook the stock
  BootLogoLib (through PlatformBootManagerLib) uses to obtain the platform
  logo. GetImage() plays the animation on the GOP through LVGL (UEFI_LVGL /
  LvglPkg) and then returns the final frame as a full-screen bitmap, so
  BootLogoLib blits and registers exactly what is already on screen.

  The animation is drawn into an LVGL canvas; LVGL owns the display and the
  GOP flush (LvglUefiPort). No fonts and no bitmaps are involved.
**/

#include <Uefi.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/HiiImage.h>
#include <Protocol/PlatformLogo.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/SerialPortLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/LvglLib.h>
#include <Library/LvglUefiPort.h>

#include "BootAnim.h"
#include "Version.h"

#define ANIM_DURATION_MS  8000
#define FRAME_BUDGET_MS   33

//
//  MSVC emits a reference to __fltused in every translation unit that touches
//  floating point (lvgl.h's inline helpers pull one into AutoGen.obj). UEFI
//  does not link the CRT, so the symbol is provided here, the same way
//  CryptoPkg and RedfishPkg do it.
//
int _fltused = 1;

//
//  Final frame, kept so a later GetImage() call (for example when the console
//  is reset) can hand the logo back again without replaying the animation.
//  BootLogoLib frees the bitmap it receives, so every call gets its own copy.
//
STATIC EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *mLastFrame;
STATIC UINT32                         mLastWidth;
STATIC UINT32                         mLastHeight;
STATIC UINT32                         mBlockCount;
STATIC UINT32                         mEdgeCount;

/**
  Write one line to the serial port.

  This OVMF is built with DEBUG_ON_SERIAL_PORT off (PcdDebugPrintErrorLevel
  is 0), so DEBUG() output never reaches the log. The version stamp and the
  lifecycle lines are written straight to the UART instead, which keeps them
  independent of the debug configuration.
**/
STATIC
VOID
SerialLog (
  IN CONST CHAR8  *Format,
  ...
  )
{
  STATIC BOOLEAN  Initialized = FALSE;
  CHAR8           Line[160];
  VA_LIST         Marker;

  if (!Initialized) {
    SerialPortInitialize ();
    Initialized = TRUE;
  }

  VA_START (Marker, Format);
  AsciiVSPrint (Line, sizeof (Line), Format, Marker);
  VA_END (Marker);
  SerialPortWrite ((UINT8 *)Line, AsciiStrLen (Line));
}

/**
  Hide whatever the port put on the system layer (the mouse pointer cursor).
**/
STATIC
VOID
HidePointerCursor (
  IN lv_display_t  *Disp
  )
{
  lv_obj_t  *Sys;
  uint32_t  Count;
  uint32_t  I;

  Sys = lv_display_get_layer_sys (Disp);
  if (Sys == NULL) {
    return;
  }

  Count = lv_obj_get_child_count (Sys);
  for (I = 0; I < Count; I++) {
    lv_obj_t  *Child = lv_obj_get_child (Sys, (int32_t)I);

    if (Child != NULL) {
      lv_obj_add_flag (Child, LV_OBJ_FLAG_HIDDEN);
    }
  }
}

/**
  Play the animation once and capture the final frame from the screen.

  @param[out] Bitmap   Allocated BGRX pixels of the final frame.
  @param[out] Width    Frame width.
  @param[out] Height   Frame height.

  @retval EFI_SUCCESS            Frame captured.
  @retval EFI_OUT_OF_RESOURCES   Allocation failed.
  @retval Others                 LVGL or GOP failure.
**/
STATIC
EFI_STATUS
PlayAnimation (
  OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL  **Bitmap,
  OUT UINT32                         *Width,
  OUT UINT32                         *Height
  )
{
  EFI_STATUS                     Status;
  lv_display_t                   *Disp;
  lv_obj_t                       *Screen;
  lv_obj_t                       *Canvas;
  UINT32                         *Buf;
  UINT32                         W;
  UINT32                         H;
  UINT32                         Start;
  UINT32                         FrameStart;
  UINT32                         Frames;
  UINT32                         Elapsed;
  BA_RECT                        Dirty;
  lv_area_t                      Area;
  EFI_GRAPHICS_OUTPUT_PROTOCOL   *Gop;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Shot;
  UINT32                         T0;
  UINT32                         T1;
  UINT32                         T2;
  UINT32                         Phase;
  UINT32                         DrawMs;
  UINT32                         RefrMs;
  UINT32                         PhaseFrames[4];
  UINT32                         PhaseDraw[4];
  UINT32                         PhaseRefr[4];

  Status = LvglPortInit ();
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "[ByosoftBoot] LvglPortInit failed: %r\n", Status));
    return Status;
  }

  Disp = lv_display_get_default ();
  W    = (UINT32)lv_display_get_horizontal_resolution (Disp);
  H    = (UINT32)lv_display_get_vertical_resolution (Disp);
  HidePointerCursor (Disp);

  Buf = AllocateZeroPool ((UINTN)W * H * sizeof (UINT32));
  if (Buf == NULL) {
    LvglPortDeinit ();
    return EFI_OUT_OF_RESOURCES;
  }

  Screen = lv_screen_active ();
  lv_obj_set_style_bg_color (Screen, lv_color_black (), 0);
  lv_obj_set_style_bg_opa (Screen, LV_OPA_COVER, 0);

  Canvas = lv_canvas_create (Screen);
  if (Canvas == NULL) {
    FreePool (Buf);
    LvglPortDeinit ();
    return EFI_OUT_OF_RESOURCES;
  }

  lv_canvas_set_buffer (Canvas, Buf, (int32_t)W, (int32_t)H, LV_COLOR_FORMAT_XRGB8888);
  lv_obj_set_pos (Canvas, 0, 0);
  lv_obj_clear_flag (Canvas, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_opa (Canvas, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width (Canvas, 0, 0);
  lv_obj_set_style_outline_width (Canvas, 0, 0);
  lv_obj_set_style_radius (Canvas, 0, 0);
  lv_obj_set_style_pad_all (Canvas, 0, 0);
  lv_obj_update_layout (Canvas);

  BootAnimInit (W, H, Buf);
  BootAnimGetStats (&mBlockCount, &mEdgeCount);

  SerialLog ("[ByosoftBoot] APP_VERSION=%a\n", APP_VERSION_ASCII);
  SerialLog (
    "[ByosoftBoot] anim start %ux%u blocks=%u edges=%u\n",
    W,
    H,
    mBlockCount,
    mEdgeCount
    );
  DEBUG ((DEBUG_INFO, "[ByosoftBoot] APP_VERSION=%a\n", APP_VERSION_ASCII));

  Start  = LvglTickGetMs ();
  Frames = 0;
  DrawMs = 0;
  RefrMs = 0;
  ZeroMem (PhaseFrames, sizeof (PhaseFrames));
  ZeroMem (PhaseDraw, sizeof (PhaseDraw));
  ZeroMem (PhaseRefr, sizeof (PhaseRefr));
  for ( ; ;) {
    BOOLEAN  Last;

    FrameStart = LvglTickGetMs ();
    Elapsed    = FrameStart - Start;
    Last       = (Elapsed >= ANIM_DURATION_MS);
    if (Last) {
      Elapsed = ANIM_DURATION_MS;
    }

    T0 = LvglTickGetMs ();
    BootAnimDraw (Elapsed, &Dirty);
    T1 = LvglTickGetMs ();
    Area.x1 = Dirty.X1;
    Area.y1 = Dirty.Y1;
    Area.x2 = Dirty.X2;
    Area.y2 = Dirty.Y2;
    if ((Area.x2 >= Area.x1) && (Area.y2 >= Area.y1)) {
      lv_obj_invalidate_area (Canvas, &Area);
      lv_refr_now (Disp);
    }

    T2     = LvglTickGetMs ();
    Phase  = (Elapsed < 1500) ? 0 : ((Elapsed < 4000) ? 1 : ((Elapsed < 7000) ? 2 : 3));
    DrawMs += T1 - T0;
    RefrMs += T2 - T1;
    PhaseFrames[Phase]++;
    PhaseDraw[Phase] += T1 - T0;
    PhaseRefr[Phase] += T2 - T1;
    Frames++;
    if (Last) {
      break;
    }

    //
    //  Pace to 30 fps; LvglPortPoll() also pumps firmware events, which the
    //  timer and input drivers need in order to run at all.
    //
    while ((LvglTickGetMs () - FrameStart) < FRAME_BUDGET_MS) {
      LvglPortPoll ();
    }
  }

  SerialLog (
    "[ByosoftBoot] anim done frames=%u elapsed=%u ms draw=%u refr=%u\n",
    Frames,
    LvglTickGetMs () - Start,
    DrawMs,
    RefrMs
    );
  SerialLog ("[ByosoftBoot] phase scan  frames=%u draw=%u refr=%u\n", PhaseFrames[0], PhaseDraw[0], PhaseRefr[0]);
  SerialLog ("[ByosoftBoot] phase agg   frames=%u draw=%u refr=%u\n", PhaseFrames[1], PhaseDraw[1], PhaseRefr[1]);
  SerialLog ("[ByosoftBoot] phase bar   frames=%u draw=%u refr=%u\n", PhaseFrames[2], PhaseDraw[2], PhaseRefr[2]);
  SerialLog ("[ByosoftBoot] phase sweep frames=%u draw=%u refr=%u\n", PhaseFrames[3], PhaseDraw[3], PhaseRefr[3]);

  //
  //  Read the final frame back from the screen: what BootLogoLib gets is
  //  exactly what the user sees.
  //
  Shot   = NULL;
  Gop    = NULL;
  Status = gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop);
  if (!EFI_ERROR (Status)) {
    Shot = AllocatePool ((UINTN)W * H * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL));
    if (Shot == NULL) {
      Status = EFI_OUT_OF_RESOURCES;
    } else {
      Status = Gop->Blt (Gop, Shot, EfiBltVideoToBltBuffer, 0, 0, 0, 0, W, H, 0);
      if (EFI_ERROR (Status)) {
        FreePool (Shot);
        Shot = NULL;
      }
    }
  }

  if (!EFI_ERROR (Status)) {
    *Bitmap = Shot;
    *Width  = W;
    *Height = H;
  }

  BootAnimFree ();
  LvglPortDeinit ();
  FreePool (Buf);
  return Status;
}

/**
  Return the platform logo. The first call plays the boot animation and hands
  back its final frame; later calls return a copy of that frame.
**/
STATIC
EFI_STATUS
EFIAPI
GetImage (
  IN     EDKII_PLATFORM_LOGO_PROTOCOL        *This,
  IN OUT UINT32                              *Instance,
  OUT    EFI_IMAGE_INPUT                     *Image,
  OUT    EDKII_PLATFORM_LOGO_DISPLAY_ATTRIBUTE  *Attribute,
  OUT    INTN                                *OffsetX,
  OUT    INTN                                *OffsetY
  )
{
  EFI_STATUS                     Status;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Bitmap;
  UINT32                         W;
  UINT32                         H;

  if ((Instance == NULL) || (Image == NULL) || (Attribute == NULL) ||
      (OffsetX == NULL) || (OffsetY == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  if (*Instance != 0) {
    return EFI_NOT_FOUND;
  }

  if (mLastFrame == NULL) {
    Status = PlayAnimation (&Bitmap, &W, &H);
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "[ByosoftBoot] animation failed: %r\n", Status));
      return EFI_UNSUPPORTED;
    }

    mLastFrame = AllocatePool ((UINTN)W * H * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL));
    if (mLastFrame != NULL) {
      CopyMem (mLastFrame, Bitmap, (UINTN)W * H * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL));
      mLastWidth  = W;
      mLastHeight = H;
    }
  } else {
    W      = mLastWidth;
    H      = mLastHeight;
    Bitmap = AllocatePool ((UINTN)W * H * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL));
    if (Bitmap == NULL) {
      return EFI_OUT_OF_RESOURCES;
    }

    CopyMem (Bitmap, mLastFrame, (UINTN)W * H * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL));
  }

  *Instance   = 1;
  *Attribute  = EdkiiPlatformLogoDisplayAttributeCenter;
  *OffsetX    = 0;
  *OffsetY    = 0;
  Image->Flags  = 0;
  Image->Width  = W;
  Image->Height = H;
  Image->Bitmap = Bitmap;
  return EFI_SUCCESS;
}

STATIC EDKII_PLATFORM_LOGO_PROTOCOL  mPlatformLogo = {
  GetImage
};

/**
  Entry point: publish EDKII_PLATFORM_LOGO_PROTOCOL.
**/
EFI_STATUS
EFIAPI
ByosoftLogoDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_HANDLE  Handle;
  EFI_STATUS  Status;

  Handle = NULL;
  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Handle,
                  &gEdkiiPlatformLogoProtocolGuid,
                  &mPlatformLogo,
                  NULL
                  );
  DEBUG ((DEBUG_INFO, "[ByosoftBoot] driver entry: %r\n", Status));
  return Status;
}
