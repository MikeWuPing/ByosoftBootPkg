/** @file
  BYOSOFT boot animation renderer.

  A port of byosoft_boot.html (Canvas 2D) to a software renderer that draws
  into an XRGB8888 canvas buffer (memory order B,G,R,X, identical to
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL). Everything is procedural: the wordmark is a
  hand-authored 8x11 cell grid, there are no fonts and no bitmaps.

  All geometry lives in a 1920x1080 design space and is mapped onto the real
  canvas with a uniform scale plus a centring offset, so the animation is
  pixel-identical at 1920x1080 and stays correct at any other size.

  Timeline (seconds):
    0.0 - 1.5  display power-on: a scanline sweeps top to bottom and lights the
               wordmark contour row by row (contour complete at ~0.37 s)
    1.5 - 4.0  the wordmark aggregates out of flying pixel blocks
    4.0 - 7.0  a thin progress bar fills from the left
    7.0 - 8.0  one highlight sweep across everything
**/

#include "BootAnim.h"

#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>

//
//  Design space.
//
#define DW  1920.0
#define DH  1080.0
#define PI  3.14159265358979323846

typedef struct {
  UINT8  R;
  UINT8  G;
  UINT8  B;
} BA_RGB;

#define BRAND_R  64
#define BRAND_G  224
#define BRAND_B  255
#define HOT_R    236
#define HOT_G    252
#define HOT_B    255

//
//  Timeline, seconds.
//
#define T_SCAN_END     1.3
#define T_AGG_START    1.5
#define T_AGG_END      4.0
#define T_BAR_START    4.0
#define T_BAR_END      7.0
#define T_SWEEP_START  7.0
#define T_SWEEP_END    7.85

//
//  Wordmark geometry, design pixels.
//
#define GLYPH_W     8
#define GLYPH_H     11
#define LETTER_GAP  2
#define WORD_LEN    7
#define CELL        24.0
#define COLS        (WORD_LEN * GLYPH_W + (WORD_LEN - 1) * LETTER_GAP)
#define ROWS        GLYPH_H
#define MARK_W      (COLS * CELL)
#define MARK_H      (ROWS * CELL)
#define OX          ((DW - MARK_W) / 2.0)
#define OY          ((DH - MARK_H) / 2.0)

#define BAR_X  480.0
#define BAR_Y  1004.0
#define BAR_W  960.0
#define BAR_H  4.0

#define MAX_BLOCKS  400
#define MAX_EDGES   (4 * MAX_BLOCKS)

typedef struct {
  INT32   Col;
  INT32   Row;
  double  X;        ///< target, top-left of the cell
  double  Y;
  double  Sx;       ///< start position of the flight
  double  Sy;
  double  T0;       ///< take-off time, seconds
  double  Dur;      ///< flight duration, seconds
  double  Tone;     ///< per-block brightness
  double  Lag;      ///< trail spacing
  BA_RGB  Color;
} BA_BLOCK;

typedef struct {
  double  X1;
  double  Y1;
  double  X2;
  double  Y2;
} BA_EDGE;

//
//  BYOSOFT, one 8x11 bitmap per letter, 2-cell stroke.
//
STATIC CONST CHAR8  *mGlyphs[WORD_LEN][GLYPH_H] = {
  { "11111110", "11111111", "11000011", "11000011", "11111110", "11111111",
    "11000011", "11000011", "11000011", "11111111", "11111110" },   // B
  { "11000011", "11000011", "11000011", "11000011", "01100110", "00111100",
    "00011000", "00011000", "00011000", "00011000", "00011000" },   // Y
  { "00111100", "01111110", "11000011", "11000011", "11000011", "11000011",
    "11000011", "11000011", "11000011", "01111110", "00111100" },   // O
  { "01111110", "11111111", "11000011", "11000000", "11111110", "01111111",
    "00000011", "00000011", "11000011", "11111111", "01111110" },   // S
  { "00111100", "01111110", "11000011", "11000011", "11000011", "11000011",
    "11000011", "11000011", "11000011", "01111110", "00111100" },   // O
  { "11111111", "11111111", "11000000", "11000000", "11111110", "11111110",
    "11000000", "11000000", "11000000", "11000000", "11000000" },   // F
  { "11111111", "11111111", "00011000", "00011000", "00011000", "00011000",
    "00011000", "00011000", "00011000", "00011000", "00011000" }    // T
};

STATIC UINT32    mWidth;
STATIC UINT32    mHeight;
STATIC double    mScale;
STATIC double    mOffX;
STATIC double    mOffY;
STATIC UINT32    *mBuf;

STATIC UINT8     mGrid[ROWS][COLS];
STATIC BA_BLOCK  mBlocks[MAX_BLOCKS];
STATIC UINT32    mBlockCount;
STATIC BA_EDGE   mEdges[MAX_EDGES];
STATIC UINT32    mEdgeCount;
STATIC UINT32    mSeed;

//
//  Rectangles in device coordinates, inclusive. Only content that actually
//  changes is tracked: mDirty collects the moving parts of the current frame,
//  mPrev remembers the previous frame's so it can be erased. Layers that are
//  merely put back (settled blocks, the halo, the static contour) are clipped
//  to mPrev and drawn with mSilent set, so they never grow the dirty area.
//
STATIC INT32     mDirtyX1;
STATIC INT32     mDirtyY1;
STATIC INT32     mDirtyX2;
STATIC INT32     mDirtyY2;
STATIC INT32     mPrevX1;
STATIC INT32     mPrevY1;
STATIC INT32     mPrevX2;
STATIC INT32     mPrevY2;
STATIC BOOLEAN   mSilent;
STATIC double    mPrevScanY;

//
//  Design-space clip line used by the power-on sweep: nothing is drawn at or
//  below it. Negative disables the clip.
//
STATIC double    mRevealY;

//
//  Device-space clip (inclusive) applied to every primitive. During the
//  power-on sweep it is the band around the beam, so a frame only touches the
//  rows that actually change.
//
STATIC INT32     mClipX1;
STATIC INT32     mClipY1;
STATIC INT32     mClipX2;
STATIC INT32     mClipY2;
STATIC double    mPrevHaloG;

//
//  Blurred silhouette of the wordmark (soft halo), device resolution, stored
//  for the sub-rectangle mHaloX..mHaloX+mHaloW-1, mHaloY..mHaloY+mHaloH-1.
//
STATIC UINT8     *mHalo;
STATIC INT32     mHaloX;
STATIC INT32     mHaloY;
STATIC INT32     mHaloW;
STATIC INT32     mHaloH;

//
//  ---------------------------------------------------------------------------
//  Small maths helpers (no libm in UEFI, so cos/sin are polynomial).
//  ---------------------------------------------------------------------------
//
STATIC
double
Clamp01 (
  double  V
  )
{
  return (V < 0.0) ? 0.0 : ((V > 1.0) ? 1.0 : V);
}

STATIC
double
Lerp (
  double  A,
  double  B,
  double  U
  )
{
  return A + (B - A) * U;
}

STATIC
double
Smoothstep (
  double  A,
  double  B,
  double  V
  )
{
  double  U = Clamp01 ((V - A) / (B - A));

  return U * U * (3.0 - 2.0 * U);
}

STATIC
double
EaseOutCubic (
  double  U
  )
{
  double  K = 1.0 - U;

  return 1.0 - K * K * K;
}

//
//  cos(U * pi) for U in [0, 1]; Taylor series on [0, pi/2], mirrored.
//
STATIC
double
CosPi (
  double  U
  )
{
  double  X;
  double  X2;
  double  R;
  double  Sign = 1.0;

  X = U * PI;
  if (X > PI / 2.0) {
    X    = PI - X;
    Sign = -1.0;
  }

  X2 = X * X;
  R  = 1.0
       - X2 / 2.0
       + X2 * X2 / 24.0
       - X2 * X2 * X2 / 720.0
       + X2 * X2 * X2 * X2 / 40320.0
       - X2 * X2 * X2 * X2 * X2 / 3628800.0
       + X2 * X2 * X2 * X2 * X2 * X2 / 479001600.0;
  return Sign * R;
}

STATIC
double
EaseInOutSine (
  double  U
  )
{
  return 0.5 - 0.5 * CosPi (U);
}

//
//  cos(2 * pi * U) and sin(2 * pi * U) for U in [0, 1).
//
STATIC
double
Cos2Pi (
  double  U
  )
{
  return (U < 0.5) ? CosPi (U * 2.0) : -CosPi (U * 2.0 - 1.0);
}

STATIC
double
Sin2Pi (
  double  U
  )
{
  double  V = U - 0.25;

  if (V < 0.0) {
    V += 1.0;
  }

  return Cos2Pi (V);
}

STATIC
INT32
FloorI (
  double  V
  )
{
  INT32  I = (INT32)V;

  return (V < (double)I) ? I - 1 : I;
}

STATIC
INT32
CeilI (
  double  V
  )
{
  INT32  I = (INT32)V;

  return (V > (double)I) ? I + 1 : I;
}

STATIC
INT32
RoundI (
  double  V
  )
{
  return FloorI (V + 0.5);
}

//
//  Round to the nearest UINT8, clamped to 0..255. CSS clamps an out-of-range
//  channel; a plain (UINT8) cast would wrap (255 * 1.06 -> 14).
//
STATIC
UINT8
Clamp8 (
  double  V
  )
{
  if (V >= 255.0) {
    return 255;
  }

  if (V <= 0.0) {
    return 0;
  }

  return (UINT8)(V + 0.5);
}

//
//  Deterministic PRNG (mulberry32), same sequence as the JavaScript version.
//
STATIC
double
Rnd (
  VOID
  )
{
  UINT32  T;

  mSeed += 0x6D2B79F5u;
  T      = mSeed;
  T      = T ^ (T >> 15);
  T      = T * (T | 1u);
  T     ^= T + (T ^ (T >> 7));
  T      = T * (T | 61u);
  T      = T ^ (T >> 14);
  return (double)T / 4294967296.0;
}

//
//  ---------------------------------------------------------------------------
//  Pixel plumbing
//  ---------------------------------------------------------------------------
//
STATIC
UINT32
Div255 (
  UINT32  V
  )
{
  UINT32  T = V + 128;

  return (T + (T >> 8)) >> 8;
}

//
//  "Over" blend of a solid colour onto Count pixels.
//
STATIC
VOID
BlendSpan (
  UINT32  *P,
  UINT32  Count,
  BA_RGB  C,
  UINT32  A
  )
{
  UINT32  Ia = 255 - A;
  UINT32  Ar = C.R * A;
  UINT32  Ag = C.G * A;
  UINT32  Ab = C.B * A;

  for ( ; Count > 0; Count--, P++) {
    UINT32  D = *P;
    UINT32  R = Div255 (Ar + ((D >> 16) & 0xFF) * Ia);
    UINT32  G = Div255 (Ag + ((D >> 8) & 0xFF) * Ia);
    UINT32  B = Div255 (Ab + (D & 0xFF) * Ia);

    *P = (R << 16) | (G << 8) | B;
  }
}

//
//  Additive blend (canvas 'lighter').
//
STATIC
VOID
AddSpan (
  UINT32  *P,
  UINT32  Count,
  BA_RGB  C,
  UINT32  A
  )
{
  UINT32  Ar = Div255 (C.R * A);
  UINT32  Ag = Div255 (C.G * A);
  UINT32  Ab = Div255 (C.B * A);

  for ( ; Count > 0; Count--, P++) {
    UINT32  D = *P;
    UINT32  R = ((D >> 16) & 0xFF) + Ar;
    UINT32  G = ((D >> 8) & 0xFF) + Ag;
    UINT32  B = (D & 0xFF) + Ab;

    if (R > 255) {
      R = 255;
    }

    if (G > 255) {
      G = 255;
    }

    if (B > 255) {
      B = 255;
    }

    *P = (R << 16) | (G << 8) | B;
  }
}

STATIC
VOID
DirtyReset (
  VOID
  )
{
  mDirtyX1 = MAX_INT32;
  mDirtyY1 = MAX_INT32;
  mDirtyX2 = -1;
  mDirtyY2 = -1;
}

STATIC
VOID
DirtyAdd (
  INT32  X1,
  INT32  Y1,
  INT32  X2,
  INT32  Y2
  )
{
  if (X1 < mDirtyX1) {
    mDirtyX1 = X1;
  }

  if (Y1 < mDirtyY1) {
    mDirtyY1 = Y1;
  }

  if (X2 > mDirtyX2) {
    mDirtyX2 = X2;
  }

  if (Y2 > mDirtyY2) {
    mDirtyY2 = Y2;
  }
}

//
//  Select the clip rectangle and whether drawing into it counts as a change.
//
STATIC
VOID
UseClip (
  INT32    X1,
  INT32    Y1,
  INT32    X2,
  INT32    Y2,
  BOOLEAN  Silent
  )
{
  mClipX1 = X1;
  mClipY1 = Y1;
  mClipX2 = X2;
  mClipY2 = Y2;
  mSilent = Silent;
}

//
//  Put back what the erase of the previous frame's moving parts removed.
//
STATIC
VOID
UseRestoreClip (
  VOID
  )
{
  UseClip (mPrevX1, mPrevY1, mPrevX2, mPrevY2, TRUE);
}

STATIC
VOID
UseFullClip (
  IN BOOLEAN  Silent
  )
{
  UseClip (0, 0, (INT32)mWidth - 1, (INT32)mHeight - 1, Silent);
}

//
//  The band around the beam during the power-on sweep. It spans the previous
//  beam position as well: that band was erased at the start of the frame, so
//  anything inside it has to be put back.
//
STATIC
VOID
UseBandClip (
  IN double   Sy,
  IN double   SyPrev,
  IN BOOLEAN  Silent
  )
{
  INT32  Top = FloorI (mOffY + (MIN (Sy, SyPrev) - 264.0) * mScale);
  INT32  Bot = CeilI (mOffY + (Sy + 12.0) * mScale) - 1;

  UseClip (
    0,
    (Top < 0) ? 0 : Top,
    (INT32)mWidth - 1,
    (Bot > (INT32)mHeight - 1) ? (INT32)mHeight - 1 : Bot,
    Silent
    );
}

/**
  Fill a rectangle given in design coordinates.

  @param[in] X,Y,W,H   Rectangle, design pixels.
  @param[in] C         Colour.
  @param[in] A         Alpha, 0..1.
  @param[in] Additive  TRUE for an additive blend.
**/
STATIC
VOID
FillRectD (
  double   X,
  double   Y,
  double   W,
  double   H,
  BA_RGB   C,
  double   A,
  BOOLEAN  Additive
  )
{
  INT32   X1;
  INT32   Y1;
  INT32   X2;
  INT32   Y2;
  INT32   Row;
  UINT32  A8;

  if ((W <= 0.0) || (H <= 0.0) || (A <= 0.0)) {
    return;
  }

  X1 = FloorI (mOffX + X * mScale);
  Y1 = FloorI (mOffY + Y * mScale);
  X2 = CeilI (mOffX + (X + W) * mScale) - 1;
  Y2 = CeilI (mOffY + (Y + H) * mScale) - 1;

  if (mRevealY >= 0.0) {
    INT32  R = CeilI (mOffY + mRevealY * mScale) - 1;

    if (Y2 > R) {
      Y2 = R;
    }
  }

  if (X1 < 0) {
    X1 = 0;
  }

  if (Y1 < 0) {
    Y1 = 0;
  }

  if (X2 > (INT32)mWidth - 1) {
    X2 = (INT32)mWidth - 1;
  }

  if (Y2 > (INT32)mHeight - 1) {
    Y2 = (INT32)mHeight - 1;
  }

  if (X1 < mClipX1) {
    X1 = mClipX1;
  }

  if (Y1 < mClipY1) {
    Y1 = mClipY1;
  }

  if (X2 > mClipX2) {
    X2 = mClipX2;
  }

  if (Y2 > mClipY2) {
    Y2 = mClipY2;
  }

  if ((X2 < X1) || (Y2 < Y1)) {
    return;
  }

  A8 = (UINT32)(A * 255.0 + 0.5);
  if (A8 > 255) {
    A8 = 255;
  }

  if (A8 == 0) {
    return;
  }

  if (!mSilent) {
    DirtyAdd (X1, Y1, X2, Y2);
  }

  for (Row = Y1; Row <= Y2; Row++) {
    UINT32  *P = mBuf + (UINTN)Row * mWidth + X1;

    if (Additive) {
      AddSpan (P, (UINT32)(X2 - X1 + 1), C, A8);
    } else {
      BlendSpan (P, (UINT32)(X2 - X1 + 1), C, A8);
    }
  }
}

STATIC
UINT8
GridAt (
  INT32  C,
  INT32  R
  )
{
  if ((C < 0) || (C >= COLS) || (R < 0) || (R >= ROWS)) {
    return 0;
  }

  return mGrid[R][C];
}

STATIC
BOOLEAN
InMark (
  double  X,
  double  Y
  )
{
  INT32  C;
  INT32  R;

  if ((X < OX) || (Y < OY) || (X >= OX + MARK_W) || (Y >= OY + MARK_H)) {
    return FALSE;
  }

  C = (INT32)((X - OX) / CELL);
  R = (INT32)((Y - OY) / CELL);
  return GridAt (C, R) != 0;
}

STATIC
BOOLEAN
InBar (
  double  X,
  double  Y
  )
{
  return (X >= BAR_X) && (X < BAR_X + BAR_W) && (Y >= BAR_Y) && (Y < BAR_Y + BAR_H);
}

//
//  Scanline position: fast through the logo band, settling toward the bottom.
//
STATIC
double
ScanY (
  double  T
  )
{
  return 8.0 + (DH + 10.0) * EaseOutCubic (Clamp01 (T / T_SCAN_END));
}

//
//  ---------------------------------------------------------------------------
//  Layers
//  ---------------------------------------------------------------------------
//

//
//  Power-on raster: one faint line every 4 design pixels, revealed by the beam.
//
STATIC
VOID
DrawRaster (
  double  T
  )
{
  double  A;
  double  Sy;
  double  Y;
  BA_RGB  C = { BRAND_R, BRAND_G, BRAND_B };

  if (T >= 1.5) {
    return;
  }

  A = 0.05 * (1.0 - Smoothstep (1.3, 1.5, T));
  if (A <= 0.0) {
    return;
  }

  Sy = ScanY (T);
  if (Sy > DH) {
    Sy = DH;
  }

  mRevealY = Sy;
  for (Y = 2.0; Y < Sy; Y += 4.0) {
    if ((T < T_SCAN_END) && (Y < mPrevScanY)) {
      //
      //  Revealed in an earlier frame: put back only what the erase removed,
      //  and do not report it as a change.
      //
      UseRestoreClip ();
    } else if (T < T_SCAN_END) {
      //
      //  Newly revealed by the beam.
      //
      UseBandClip (Sy, mPrevScanY, FALSE);
    } else {
      //
      //  Fading out: every row changes.
      //
      UseFullClip (FALSE);
    }

    FillRectD (0.0, Y, DW, 1.0, C, A, FALSE);
  }

  mRevealY = -1.0;
}

STATIC
double
OutlineAlpha (
  double  T
  )
{
  if (T < T_AGG_START) {
    return 1.0;
  }

  if (T < 2.4) {
    return Lerp (1.0, 0.34, EaseInOutSine ((T - T_AGG_START) / 0.9));
  }

  if (T < 3.4) {
    return 0.34;
  }

  if (T < 3.9) {
    return 0.34 * (1.0 - (T - 3.4) / 0.5);
  }

  return 0.0;
}

//
//  Wordmark contour, revealed row by row by the beam. Rows near the beam are
//  still white-hot; a two-step wider stroke stands in for the canvas glow.
//
STATIC
VOID
DrawOutline (
  double  T
  )
{
  double  A;
  double  Sy;
  UINT32  I;
  BA_RGB  Brand = { BRAND_R, BRAND_G, BRAND_B };

  A = OutlineAlpha (T);
  if (A <= 0.0) {
    return;
  }

  Sy        = ScanY (T);
  mRevealY  = Sy;

  //
  //  The contour changes only while the beam is near it (colour) or while
  //  its alpha is fading; at any other time it is put back silently.
  //
  if (T < T_SCAN_END) {
    UseBandClip (Sy, mPrevScanY, FALSE);
  } else if (((T >= T_AGG_START) && (T < 2.4)) || ((T >= 3.4) && (T < 3.9))) {
    UseFullClip (FALSE);
  } else {
    UseRestoreClip ();
  }

  for (I = 0; I < mEdgeCount; I++) {
    double  X1   = mEdges[I].X1;
    double  Y1   = mEdges[I].Y1;
    double  W    = mEdges[I].X2 - X1;
    double  H    = mEdges[I].Y2 - Y1;
    double  Ymid = Y1 + H / 2.0;
    double  K;
    BA_RGB  C;

    if ((Ymid >= Sy) || ((T < T_SCAN_END) && (Ymid < mPrevScanY - 264.0))) {
      continue;
    }

    K   = (T < T_SCAN_END) ? Clamp01 ((Ymid - (Sy - 260.0)) / 260.0) : 0.0;
    C.R = (UINT8)(BRAND_R + (HOT_R - BRAND_R) * K + 0.5);
    C.G = (UINT8)(BRAND_G + (HOT_G - BRAND_G) * K + 0.5);
    C.B = (UINT8)(BRAND_B + (HOT_B - BRAND_B) * K + 0.5);

    FillRectD (X1 - 5.0, Y1 - 5.0, W + 10.0, H + 10.0, Brand, A * 0.10, FALSE);
    FillRectD (X1 - 3.0, Y1 - 3.0, W + 6.0, H + 6.0, Brand, A * 0.18, FALSE);
    FillRectD (X1 - 1.0, Y1 - 1.0, W + 2.0, H + 2.0, C, A, FALSE);
  }

  mRevealY = -1.0;
}

//
//  The beam itself: a phosphor trail above it and a white-hot core.
//
STATIC
VOID
DrawScanline (
  double  T
  )
{
  double  Sy;
  double  A;
  double  Y;
  BA_RGB  Brand = { BRAND_R, BRAND_G, BRAND_B };
  BA_RGB  Hot   = { HOT_R, HOT_G, HOT_B };

  if (T >= T_SCAN_END) {
    return;
  }

  Sy = ScanY (T);
  A  = 1.0 - Smoothstep (1.12, T_SCAN_END, T);
  UseFullClip (FALSE);

  for (Y = Sy - 220.0; Y < Sy; Y += 2.0) {
    double  K = (Y - (Sy - 220.0)) / 220.0;

    FillRectD (0.0, Y, DW, 2.0, Brand, 0.16 * A * K, FALSE);
  }

  FillRectD (0.0, Sy - 5.0, DW, 10.0, Hot, 0.20 * A, TRUE);
  FillRectD (0.0, Sy - 1.0, DW, 2.0, Hot, A, FALSE);
}

//
//  Soft halo behind the solid wordmark (blurred silhouette, additive).
//
STATIC
VOID
DrawHalo (
  double  T
  )
{
  double  G;
  INT32   Row;
  INT32   Col;
  INT32   X1;
  INT32   Y1;
  INT32   X2;
  INT32   Y2;
  UINT32  I;
  UINT8   TabR[256];
  UINT8   TabG[256];
  UINT8   TabB[256];

  G = 0.4 * Smoothstep (3.5, T_AGG_END, T) + 0.3 * Smoothstep (7.2, 7.9, T);
  if ((G <= 0.0) || (mHalo == NULL)) {
    mPrevHaloG = G;
    return;
  }

  //
  //  Unchanged strength: put back only what the erase removed, without
  //  reporting a change. Changing strength: redraw the whole halo.
  //
  if (G == mPrevHaloG) {
    UseRestoreClip ();
  } else {
    UseFullClip (FALSE);
  }

  mPrevHaloG = G;

  X1 = mHaloX;
  Y1 = mHaloY;
  X2 = mHaloX + mHaloW - 1;
  Y2 = mHaloY + mHaloH - 1;
  if (X1 < mClipX1) {
    X1 = mClipX1;
  }

  if (Y1 < mClipY1) {
    Y1 = mClipY1;
  }

  if (X2 > mClipX2) {
    X2 = mClipX2;
  }

  if (Y2 > mClipY2) {
    Y2 = mClipY2;
  }

  if ((X2 < X1) || (Y2 < Y1)) {
    return;
  }

  if (!mSilent) {
    DirtyAdd (X1, Y1, X2, Y2);
  }

  //
  //  Per-level additive contribution for this strength, so the inner loop is
  //  three table lookups and adds instead of three divisions per pixel.
  //
  for (I = 0; I < 256; I++) {
    UINT32  A8 = (UINT32)(I * G);

    TabR[I] = (UINT8)Div255 (BRAND_R * A8);
    TabG[I] = (UINT8)Div255 (BRAND_G * A8);
    TabB[I] = (UINT8)Div255 (BRAND_B * A8);
  }

  for (Row = Y1; Row <= Y2; Row++) {
    UINT32       *P = mBuf + (UINTN)Row * mWidth + X1;
    CONST UINT8  *H = mHalo + (UINTN)(Row - mHaloY) * mHaloW + (X1 - mHaloX);

    for (Col = X1; Col <= X2; Col++, P++, H++) {
      UINT32  V = *H;
      UINT32  D;
      UINT32  R;
      UINT32  Gc;
      UINT32  B;

      if (V == 0) {
        continue;
      }

      D  = *P;
      R  = ((D >> 16) & 0xFF) + TabR[V];
      Gc = ((D >> 8) & 0xFF) + TabG[V];
      B  = (D & 0xFF) + TabB[V];
      if (R > 255) {
        R = 255;
      }

      if (Gc > 255) {
        Gc = 255;
      }

      if (B > 255) {
        B = 255;
      }

      *P = (R << 16) | (Gc << 8) | B;
    }
  }
}

//
//  One pixel block: flat fill, optional landing flash, 2px bevel.
//
STATIC
VOID
PaintBlock (
  double  Cx,
  double  Cy,
  double  S,
  double  A,
  BA_RGB  C,
  double  Flash
  )
{
  double  X  = (double)RoundI (Cx - S / 2.0);
  double  Y  = (double)RoundI (Cy - S / 2.0);
  double  Sz = (S < 1.0) ? 1.0 : (double)RoundI (S);
  BA_RGB  White = { 255, 255, 255 };
  BA_RGB  Black = { 0, 0, 0 };

  FillRectD (X, Y, Sz, Sz, C, A, FALSE);
  if (Flash > 0.0) {
    FillRectD (X, Y, Sz, Sz, White, Flash, FALSE);
  }

  if (Sz >= 6.0) {
    FillRectD (X, Y, Sz, 2.0, White, 0.22 * A, FALSE);
    FillRectD (X, Y, 2.0, Sz, White, 0.10 * A, FALSE);
    FillRectD (X, Y + Sz - 2.0, Sz, 2.0, Black, 0.28 * A, FALSE);
    FillRectD (X + Sz - 2.0, Y, 2.0, Sz, Black, 0.16 * A, FALSE);
  }
}

//
//  Pixel blocks converging into the wordmark.
//
STATIC
VOID
DrawBlocks (
  double  T
  )
{
  double  Full = CELL - 2.0;
  UINT32  I;

  if (T < T_AGG_START) {
    return;
  }

  for (I = 0; I < mBlockCount; I++) {
    BA_BLOCK  *B = &mBlocks[I];
    double    U  = (T - B->T0) / B->Dur;

    if (U <= 0.0) {
      continue;
    }

    UseFullClip (FALSE);
    if (U < 1.0) {
      double  A = 0.9 * Clamp01 (U / 0.12);
      double  E;
      INT32   K;

      for (K = 3; K >= 1; K--) {
        double  Uk = U - B->Lag * K * 2.2;
        double  Ek;

        if (Uk <= 0.0) {
          continue;
        }

        Ek = EaseOutCubic (Uk);
        PaintBlock (
          Lerp (B->Sx, B->X, Ek) + Full / 2.0,
          Lerp (B->Sy, B->Y, Ek) + Full / 2.0,
          Full * (0.4 + 0.6 * Ek),
          A * 0.14 * (4 - K) / 3.0,
          B->Color,
          0.0
          );
      }

      E = EaseOutCubic (U);
      PaintBlock (
        Lerp (B->Sx, B->X, E) + Full / 2.0,
        Lerp (B->Sy, B->Y, E) + Full / 2.0,
        Full * (0.4 + 0.6 * E),
        A,
        B->Color,
        0.0
        );
    } else {
      double  Dt    = T - (B->T0 + B->Dur);
      double  Flash = (Dt < 0.28) ? (1.0 - Dt / 0.28) * (1.0 - Dt / 0.28) * 0.85 : 0.0;

      //
      //  A settled block that this frame's clear did not touch is still on
      //  screen; redrawing it would only enlarge the dirty rectangle.
      //
      if (Flash <= 0.0) {
        INT32  Bx1 = FloorI (mOffX + B->X * mScale) - 2;

        UseRestoreClip ();
        INT32  By1 = FloorI (mOffY + B->Y * mScale) - 2;
        INT32  Bx2 = CeilI (mOffX + (B->X + CELL) * mScale) + 1;
        INT32  By2 = CeilI (mOffY + (B->Y + CELL) * mScale) + 1;

        if ((mPrevX2 < mPrevX1) || (Bx2 < mPrevX1) || (Bx1 > mPrevX2) ||
            (By2 < mPrevY1) || (By1 > mPrevY2))
        {
          continue;
        }
      }

      PaintBlock (B->X + Full / 2.0, B->Y + Full / 2.0, Full, 1.0, B->Color, Flash);
    }
  }
}

STATIC
double
BarProgress (
  double  T
  )
{
  double  U = Clamp01 ((T - T_BAR_START) / (T_BAR_END - T_BAR_START));

  return 0.4 * U + 0.6 * EaseInOutSine (U);
}

//
//  Thin progress bar at the bottom.
//
STATIC
VOID
DrawBar (
  double  T
  )
{
  double  Fin;
  double  Fw;
  double  X;
  BA_RGB  Brand = { BRAND_R, BRAND_G, BRAND_B };
  BA_RGB  Hot   = { HOT_R, HOT_G, HOT_B };

  if (T < T_BAR_START) {
    return;
  }

  UseFullClip (FALSE);
  Fin = Smoothstep (T_BAR_START, T_BAR_START + 0.25, T);
  FillRectD (BAR_X, BAR_Y, BAR_W, BAR_H, Brand, 0.16 * Fin, FALSE);

  Fw = BAR_W * BarProgress (T);
  if (Fw <= 0.0) {
    return;
  }

  FillRectD (BAR_X, BAR_Y - 3.0, Fw, BAR_H + 6.0, Brand, 0.10, TRUE);
  for (X = 0.0; X < Fw; X += 4.0) {
    double  K = X / BAR_W;
    double  W = ((Fw - X) < 4.0) ? (Fw - X) : 4.0;

    FillRectD (BAR_X + X, BAR_Y, W, BAR_H, Brand, 0.55 + 0.45 * K, FALSE);
  }

  {
    double  Head = 1.0 - 0.7 * Smoothstep (T_BAR_END - 0.05, T_BAR_END + 0.1, T);

    FillRectD (BAR_X + Fw - 14.0, BAR_Y - 3.0, 18.0, BAR_H + 6.0, Hot, 0.18 * Head, TRUE);
    FillRectD (BAR_X + Fw - 10.0, BAR_Y, 10.0, BAR_H, Hot, Head, FALSE);
  }
}

//
//  Cross-section of the highlight band, k in 0..1.
//
STATIC
double
BandAlpha (
  double  K
  )
{
  if ((K <= 0.0) || (K >= 1.0)) {
    return 0.0;
  }

  if (K < 0.32) {
    return 0.38 * (K / 0.32);
  }

  if (K < 0.5) {
    return 0.38 + 0.62 * ((K - 0.32) / 0.18);
  }

  if (K < 0.68) {
    return 1.0 - 0.62 * ((K - 0.5) / 0.18);
  }

  return 0.38 * (1.0 - (K - 0.68) / 0.32);
}

//
//  Final highlight: a leaning band crossing everything, faint over the whole
//  panel and bright where it passes over the wordmark or the bar.
//
STATIC
VOID
DrawSweep (
  double  T
  )
{
  double  U;
  double  Cx;
  double  Bw    = 220.0;
  double  Slant = 0.32;
  INT32   Row;
  BA_RGB  Hot = { HOT_R, HOT_G, HOT_B };

  if ((T < T_SWEEP_START) || (T >= T_SWEEP_END)) {
    return;
  }

  UseFullClip (FALSE);
  U  = Clamp01 ((T - T_SWEEP_START) / (T_SWEEP_END - T_SWEEP_START));
  Cx = Lerp (OX - 280.0, OX + MARK_W + 280.0, EaseInOutSine (U));

  for (Row = mClipY1; Row <= mClipY2; Row++) {
    double  Y      = ((double)Row - mOffY) / mScale;
    double  Center = Cx - Slant * (Y - DH / 2.0);
    double  Left   = Center - Bw / 2.0;
    INT32   Xa     = FloorI (mOffX + Left * mScale);
    INT32   Xb     = CeilI (mOffX + (Left + Bw) * mScale);
    UINT32  *Line  = mBuf + (UINTN)Row * mWidth;
    INT32   X;

    if (Xa < 0) {
      Xa = 0;
    }

    if (Xb > (INT32)mWidth) {
      Xb = (INT32)mWidth;
    }

    if (Xa < mClipX1) {
      Xa = mClipX1;
    }

    if (Xb > mClipX2 + 1) {
      Xb = mClipX2 + 1;
    }

    if (Xb <= Xa) {
      continue;
    }

    DirtyAdd (Xa, Row, Xb - 1, Row);
    for (X = Xa; X < Xb; X++) {
      double  Xd = ((double)X - mOffX) / mScale;
      double  Al = BandAlpha ((Xd - Left) / Bw);
      double  Peak;
      UINT32  A8;
      UINT32  D;
      UINT32  R;
      UINT32  G;
      UINT32  B;

      if (Al <= 0.0) {
        continue;
      }

      //
      //  Faint glint over the whole panel, full strength on the wordmark and
      //  the bar; both are additive, so they go in as a single blend.
      //
      Peak = (InMark (Xd, Y) || InBar (Xd, Y)) ? 1.0 : 0.05;
      A8   = (UINT32)(Al * Peak * 255.0 + 0.5);
      if (A8 == 0) {
        continue;
      }

      D = Line[X];
      R = ((D >> 16) & 0xFF) + Div255 (HOT_R * A8);
      G = ((D >> 8) & 0xFF) + Div255 (HOT_G * A8);
      B = (D & 0xFF) + Div255 (HOT_B * A8);
      if (R > 255) {
        R = 255;
      }

      if (G > 255) {
        G = 255;
      }

      if (B > 255) {
        B = 255;
      }

      Line[X] = (R << 16) | (G << 8) | B;
    }
  }
}

//
//  ---------------------------------------------------------------------------
//  Halo map: wordmark silhouette at 1/8 resolution, blurred, upsampled.
//  ---------------------------------------------------------------------------
//
STATIC
VOID
HaloBuild (
  VOID
  )
{
  INT32    Mx1;
  INT32    My1;
  INT32    Mx2;
  INT32    My2;
  INT32    Margin;
  INT32    X;
  INT32    Y;
  INT32    W;
  INT32    H;
  INT32    Lw;
  INT32    Lh;
  INT32    Pass;
  INT32    Row;
  INT32    Col;
  UINT32   I;
  UINT16   *A;
  UINT16   *B;

  Mx1    = FloorI (mOffX + OX * mScale);
  My1    = FloorI (mOffY + OY * mScale);
  Mx2    = CeilI (mOffX + (OX + MARK_W) * mScale);
  My2    = CeilI (mOffY + (OY + MARK_H) * mScale);
  Margin = (INT32)(110.0 * mScale) + 8;

  X = Mx1 - Margin;
  Y = My1 - Margin;
  W = (Mx2 - Mx1) + 2 * Margin;
  H = (My2 - My1) + 2 * Margin;

  if (X < 0) {
    W += X;
    X  = 0;
  }

  if (Y < 0) {
    H += Y;
    Y  = 0;
  }

  if (X + W > (INT32)mWidth) {
    W = (INT32)mWidth - X;
  }

  if (Y + H > (INT32)mHeight) {
    H = (INT32)mHeight - Y;
  }

  if ((W <= 0) || (H <= 0)) {
    return;
  }

  Lw = (W + 7) / 8;
  Lh = (H + 7) / 8;
  A  = AllocateZeroPool ((UINTN)Lw * Lh * sizeof (UINT16));
  B  = AllocateZeroPool ((UINTN)Lw * Lh * sizeof (UINT16));
  mHalo = AllocateZeroPool ((UINTN)W * H);
  if ((A == NULL) || (B == NULL) || (mHalo == NULL)) {
    if (A != NULL) {
      FreePool (A);
    }

    if (B != NULL) {
      FreePool (B);
    }

    if (mHalo != NULL) {
      FreePool (mHalo);
      mHalo = NULL;
    }

    return;
  }

  mHaloX = X;
  mHaloY = Y;
  mHaloW = W;
  mHaloH = H;

  //
  //  1. Binary mask of the wordmark.
  //
  for (I = 0; I < mBlockCount; I++) {
    INT32  Bx1 = FloorI (mOffX + mBlocks[I].X * mScale) - X;
    INT32  By1 = FloorI (mOffY + mBlocks[I].Y * mScale) - Y;
    INT32  Bx2 = CeilI (mOffX + (mBlocks[I].X + CELL) * mScale) - X;
    INT32  By2 = CeilI (mOffY + (mBlocks[I].Y + CELL) * mScale) - Y;

    for (Row = By1 / 8; Row <= (By2 - 1) / 8; Row++) {
      for (Col = Bx1 / 8; Col <= (Bx2 - 1) / 8; Col++) {
        if ((Row >= 0) && (Row < Lh) && (Col >= 0) && (Col < Lw)) {
          A[Row * Lw + Col] = 255;
        }
      }
    }
  }

  //
  //  2. Three box-blur passes of radius 3: about a gaussian with sigma 3.5
  //     low-resolution pixels, i.e. ~28 px at 1080p.
  //
  for (Pass = 0; Pass < 3; Pass++) {
    for (Row = 0; Row < Lh; Row++) {
      for (Col = 0; Col < Lw; Col++) {
        UINT32  Sum = 0;
        INT32   K;

        for (K = -3; K <= 3; K++) {
          INT32  C2 = Col + K;

          if (C2 < 0) {
            C2 = 0;
          }

          if (C2 >= Lw) {
            C2 = Lw - 1;
          }

          Sum += A[Row * Lw + C2];
        }

        B[Row * Lw + Col] = (UINT16)((Sum + 3) / 7);
      }
    }

    for (Row = 0; Row < Lh; Row++) {
      for (Col = 0; Col < Lw; Col++) {
        UINT32  Sum = 0;
        INT32   K;

        for (K = -3; K <= 3; K++) {
          INT32  R2 = Row + K;

          if (R2 < 0) {
            R2 = 0;
          }

          if (R2 >= Lh) {
            R2 = Lh - 1;
          }

          Sum += B[R2 * Lw + Col];
        }

        A[Row * Lw + Col] = (UINT16)((Sum + 3) / 7);
      }
    }
  }

  //
  //  3. Bilinear upsample.
  //
  for (Row = 0; Row < H; Row++) {
    double  V  = ((double)Row + 0.5) / 8.0 - 0.5;
    INT32   V0 = FloorI (V);
    double  Fv = V - (double)V0;
    INT32   V1 = V0 + 1;

    if (V0 < 0) {
      V0 = 0;
    }

    if (V1 > Lh - 1) {
      V1 = Lh - 1;
    }

    for (Col = 0; Col < W; Col++) {
      double  U  = ((double)Col + 0.5) / 8.0 - 0.5;
      INT32   U0 = FloorI (U);
      double  Fu = U - (double)U0;
      INT32   U1 = U0 + 1;
      double  Top;
      double  Bot;

      if (U0 < 0) {
        U0 = 0;
      }

      if (U1 > Lw - 1) {
        U1 = Lw - 1;
      }

      Top = (double)A[V0 * Lw + U0] * (1.0 - Fu) + (double)A[V0 * Lw + U1] * Fu;
      Bot = (double)A[V1 * Lw + U0] * (1.0 - Fu) + (double)A[V1 * Lw + U1] * Fu;
      mHalo[(UINTN)Row * W + Col] = (UINT8)(Top * (1.0 - Fv) + Bot * Fv + 0.5);
    }
  }

  FreePool (A);
  FreePool (B);
}

//
//  ---------------------------------------------------------------------------
//  Public entry points
//  ---------------------------------------------------------------------------
//
EFI_STATUS
BootAnimInit (
  IN UINT32  Width,
  IN UINT32  Height,
  IN UINT32  *CanvasBuffer
  )
{
  UINT32  L;
  INT32   R;
  INT32   C;
  UINT32  I;

  mWidth  = Width;
  mHeight = Height;
  mBuf    = CanvasBuffer;
  mScale  = MIN ((double)Width / DW, (double)Height / DH);
  mOffX   = ((double)Width - DW * mScale) / 2.0;
  mOffY   = ((double)Height - DH * mScale) / 2.0;

  //
  //  Cell grid of the wordmark.
  //
  ZeroMem (mGrid, sizeof (mGrid));
  for (L = 0; L < WORD_LEN; L++) {
    for (R = 0; R < ROWS; R++) {
      for (C = 0; C < GLYPH_W; C++) {
        if (mGlyphs[L][R][C] == '1') {
          mGrid[R][L * (GLYPH_W + LETTER_GAP) + C] = 1;
        }
      }
    }
  }

  //
  //  Filled cells become blocks, filled/empty borders become contour edges.
  //
  mBlockCount = 0;
  mEdgeCount  = 0;
  for (R = 0; R < ROWS; R++) {
    for (C = 0; C < COLS; C++) {
      double     X;
      double     Y;
      BA_BLOCK   *Bl;

      if (GridAt (C, R) == 0) {
        continue;
      }

      X  = OX + (double)C * CELL;
      Y  = OY + (double)R * CELL;
      Bl = &mBlocks[mBlockCount++];
      Bl->Col = C;
      Bl->Row = R;
      Bl->X   = X;
      Bl->Y   = Y;

      if ((GridAt (C, R - 1) == 0) && (mEdgeCount < MAX_EDGES)) {
        mEdges[mEdgeCount].X1 = X;
        mEdges[mEdgeCount].Y1 = Y;
        mEdges[mEdgeCount].X2 = X + CELL;
        mEdges[mEdgeCount].Y2 = Y;
        mEdgeCount++;
      }

      if ((GridAt (C, R + 1) == 0) && (mEdgeCount < MAX_EDGES)) {
        mEdges[mEdgeCount].X1 = X;
        mEdges[mEdgeCount].Y1 = Y + CELL;
        mEdges[mEdgeCount].X2 = X + CELL;
        mEdges[mEdgeCount].Y2 = Y + CELL;
        mEdgeCount++;
      }

      if ((GridAt (C - 1, R) == 0) && (mEdgeCount < MAX_EDGES)) {
        mEdges[mEdgeCount].X1 = X;
        mEdges[mEdgeCount].Y1 = Y;
        mEdges[mEdgeCount].X2 = X;
        mEdges[mEdgeCount].Y2 = Y + CELL;
        mEdgeCount++;
      }

      if ((GridAt (C + 1, R) == 0) && (mEdgeCount < MAX_EDGES)) {
        mEdges[mEdgeCount].X1 = X + CELL;
        mEdges[mEdgeCount].Y1 = Y;
        mEdges[mEdgeCount].X2 = X + CELL;
        mEdges[mEdgeCount].Y2 = Y + CELL;
        mEdgeCount++;
      }
    }
  }

  //
  //  Flight parameters, drawn in the same order as the JavaScript version so
  //  both animations are identical.
  //
  mSeed = 0xB1050F7u;
  for (I = 0; I < mBlockCount; I++) {
    BA_BLOCK  *Bl    = &mBlocks[I];
    double    Ang    = Rnd () * 2.0 * PI;
    double    Dist   = 420.0 + Rnd () * 1100.0;
    double    K;

    Bl->Sx   = Bl->X + Cos2Pi (Ang / (2.0 * PI)) * Dist;
    Bl->Sy   = Bl->Y + Sin2Pi (Ang / (2.0 * PI)) * Dist;
    Bl->T0   = T_AGG_START + 0.35 * ((double)Bl->Col / (double)COLS) + Rnd () * 0.6;
    Bl->Dur  = 1.1 + Rnd () * 0.3;
    Bl->Tone = 0.9 + Rnd () * 0.2;
    Bl->Lag  = 0.018 + Rnd () * 0.02;

    K = Bl->Tone * (1.0 - 0.2 * ((double)Bl->Row / (double)(ROWS - 1)));
    Bl->Color.R = Clamp8 (BRAND_R * K);
    Bl->Color.G = Clamp8 (BRAND_G * K);
    Bl->Color.B = Clamp8 (BRAND_B * K);
  }

  HaloBuild ();

  DirtyReset ();
  mPrevX1  = MAX_INT32;
  mPrevY1  = MAX_INT32;
  mPrevX2  = -1;
  mPrevY2  = -1;
  mRevealY = -1.0;
  mPrevHaloG = 0.0;
  mPrevScanY = 0.0;
  mSilent    = FALSE;
  mClipX1 = 0;
  mClipY1 = 0;
  mClipX2 = (INT32)mWidth - 1;
  mClipY2 = (INT32)mHeight - 1;

  DEBUG ((
    DEBUG_INFO,
    "[ByosoftBoot] renderer %ux%u scale=%d.%03d blocks=%u edges=%u halo=%dx%d\n",
    mWidth,
    mHeight,
    (INT32)mScale,
    (INT32)((mScale - (double)(INT32)mScale) * 1000.0),
    mBlockCount,
    mEdgeCount,
    mHaloW,
    mHaloH
    ));
  return EFI_SUCCESS;
}

VOID
BootAnimFree (
  VOID
  )
{
  if (mHalo != NULL) {
    FreePool (mHalo);
    mHalo = NULL;
  }

  mBuf = NULL;
}

VOID
BootAnimGetStats (
  OUT UINT32  *Blocks,
  OUT UINT32  *Edges
  )
{
  *Blocks = mBlockCount;
  *Edges  = mEdgeCount;
}

VOID
BootAnimDraw (
  IN  UINT32   TimeMs,
  OUT BA_RECT  *Dirty
  )
{
  double  T = (double)TimeMs / 1000.0;
  INT32   Row;

  //
  //  Erase what the previous frame's moving parts left behind. Everything
  //  else is still on the canvas and is never touched.
  //
  if ((mPrevX2 >= mPrevX1) && (mPrevY2 >= mPrevY1)) {
    for (Row = mPrevY1; Row <= mPrevY2; Row++) {
      SetMem (
        mBuf + (UINTN)Row * mWidth + mPrevX1,
        (UINTN)(mPrevX2 - mPrevX1 + 1) * sizeof (UINT32),
        0
        );
    }
  }

  DirtyReset ();
  mRevealY = -1.0;
  UseFullClip (FALSE);

  DrawRaster (T);
  DrawOutline (T);
  DrawHalo (T);
  DrawBlocks (T);
  DrawBar (T);
  DrawSweep (T);
  DrawScanline (T);

  if (mPrevX2 < mPrevX1) {
    Dirty->X1 = mDirtyX1;
    Dirty->Y1 = mDirtyY1;
    Dirty->X2 = mDirtyX2;
    Dirty->Y2 = mDirtyY2;
  } else if (mDirtyX2 < mDirtyX1) {
    Dirty->X1 = mPrevX1;
    Dirty->Y1 = mPrevY1;
    Dirty->X2 = mPrevX2;
    Dirty->Y2 = mPrevY2;
  } else {
    Dirty->X1 = MIN (mPrevX1, mDirtyX1);
    Dirty->Y1 = MIN (mPrevY1, mDirtyY1);
    Dirty->X2 = MAX (mPrevX2, mDirtyX2);
    Dirty->Y2 = MAX (mPrevY2, mDirtyY2);
  }

  mPrevX1 = mDirtyX1;
  mPrevY1 = mDirtyY1;
  mPrevX2 = mDirtyX2;
  mPrevY2 = mDirtyY2;

  mPrevScanY = (T < T_SCAN_END) ? ScanY (T) : DH;
}
