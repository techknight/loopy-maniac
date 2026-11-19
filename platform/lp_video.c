//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// Casio Loopy video backend.
//
// The frame is composited into a plain byte array in work RAM and then moved
// to VRAM in one pass by the on-chip DMAC. Drawing straight into VRAM would
// mean read-modify-write over the VDP bus for every masked sprite pixel, which
// is far slower than main RAM even before the blit is counted -- this is the
// arrangement the sibling Sopwith and DOOM ports both converged on, and the
// DMA path here is carried over from Sopwith unchanged.
//
// The bitmap layer has no base-address register. BM_MODE_8BPP_SHARED instead
// presents the whole 128 KB of bitmap VRAM as a 256x512 canvas, so two 240-row
// pages fit with room to spare and a page flip is a single 16-bit write to
// BM_SCROLLY[0].
//

#include <string.h>

#include "loopy.h"
#include "lp_platform.h"
#include "lp_profile.h"
#include "lp_res.h"
#include "lp_video.h"

// Vertical centring within the 240-line field. At 240p this is zero; kept as
// an expression so a future 224p build stays correct.
#define PRESENT_Y ((MM_SCREEN_H - MM_SCREEN_H) / 2)

// In shared mode VRAM reads as 256x512, i.e. two 256x256 pages of 0x10000
// bytes. A 240-row frame occupies the top of each.
#define VRAM_PAGE_STRIDE 0x10000
#define PAGE_SCROLLY(p)  ((p) ? 256 : 0)

// Aligned for MM_COPY_RAM (src/mm.h), which restores the room into it.
static uint8_t framebuffer[MM_SCREEN_W * MM_SCREEN_H] __attribute__((aligned(4)));
static int back_page;
static uint32_t frame_count;

uint8_t *LP_Framebuffer(void)
{
	return framebuffer;
}

uint32_t LP_FrameCount(void)
{
	return frame_count;
}

// ---------------------------------------------------------------------------
// Palette
// ---------------------------------------------------------------------------

// The archive carries the 64 NES colours pre-converted to RGB555, big-endian
// and 2-byte aligned, so this is a straight copy rather than a conversion.
static uint16_t NESColour(int index)
{
	const uint8_t *table = LP_ResPaletteTable();

	if (!table)
		return 0;

	index &= 0x3F;
	return (uint16_t) ((table[index * 2] << 8) | table[index * 2 + 1]);
}

// Palette RAM is the VDP's memory, fetched for every visible pixel, and a
// CPU store landing during active display collides with that fetch. This
// was the hardware dot-row glitch: a burst of palette writes straying past
// vblank drew a one-frame row of random-coloured dots wherever the beam
// was, every few seconds, on hardware only -- LoopyMSE models no bus
// contention, so the emulator never showed it, and the A/B cartridge test
// (2026-08) pinned it to the palette burst specifically. So the palette is
// staged here and published by LP_Present inside the blanking window, at
// the same flip that reveals the frame composed with it. No ISR touches
// any of this; it is all main-loop state.
static uint16_t pal_shadow[32];
static uint16_t backdrop_shadow;
static int pal_dirty;

void LP_SetNESPalette(const uint8_t *bg16, const uint8_t *spr16)
{
	// The call is per rendered frame but the values change only on a
	// room change, the lights, or a costume swap, so a 16-byte compare
	// keeps the publish for frames where it does something.
	static uint8_t last_bg[16], last_spr[16];
	static int bg_valid, spr_valid;
	int i;

	if (bg16 && (!bg_valid || memcmp(bg16, last_bg, 16) != 0)) {
		memcpy(last_bg, bg16, 16);
		bg_valid = 1;
		for (i = 0; i < 16; i++)
			pal_shadow[MM_SLOT_BG_BASE + i] = NESColour(bg16[i]);

		// Palette index 0 is not a colour on this hardware. The
		// bitmap layer skips zero-valued pixels entirely, so whatever
		// the engine meant by "background sub-palette 0, colour 0"
		// shows BACKDROP_A instead -- black, before this line existed,
		// which drew a black slab over every 16x16 cell whose
		// attribute picked sub-palette 0 and whose pixels were plain
		// background. The kid-select screen is where it was finally
		// seen: five of the seven portrait cells sit on such
		// attributes, and the blue panel behind them went black on the
		// VDP while every desktop renderer (which reads PALETTE[0]
		// like any other slot) showed the room correctly. The NES has
		// the same rule in the other direction -- colour 0 of every
		// background sub-palette mirrors one universal backdrop -- so
		// keeping BACKDROP_A equal to the room's colour 0 reproduces
		// the original exactly, palette flashes included.
		backdrop_shadow = NESColour(bg16[0]);
		pal_dirty = 1;
	}
	if (spr16 && (!spr_valid || memcmp(spr16, last_spr, 16) != 0)) {
		memcpy(last_spr, spr16, 16);
		spr_valid = 1;
		for (i = 0; i < 16; i++)
			pal_shadow[MM_SLOT_SPR_BASE + i] = NESColour(spr16[i]);
		pal_dirty = 1;
	}
}

void LP_StagePalette(int slot, uint16_t rgb555)
{
	pal_shadow[slot] = rgb555;
	pal_dirty = 1;
}

void LP_StageBackdrop(uint16_t rgb555)
{
	backdrop_shadow = rgb555;
	pal_dirty = 1;
}

// The printer's palette: every slot a framebuffer byte can hold, resolved to
// RGB555 the way the screen resolves it. pal_shadow covers only the staged
// 32 screen slots and the absolute mirror lives only in VDP registers, so
// the table is built here rather than snapshotted from either. Entry 0 is
// pal_shadow[0], which is also what BACKDROP_A shows for a zero pixel -- the
// sticker agrees with the screen by construction.
void LP_PrintPalette(uint16_t out[256])
{
	int i;

	for (i = 0; i < 256; i++)
		out[i] = NESColour(MM_NES_BLACK);
	for (i = 0; i < 32; i++)
		out[i] = pal_shadow[i];
	for (i = 0; i < 64; i++)
		out[MM_SLOT_NES_BASE + i] = NESColour(i);
}

// The absolute-colour escape hatch: slots 64-127 mirror the NES palette
// one-for-one, so code that names a real NES colour can do so directly.
static void LoadAbsolutePalette(void)
{
	int i;

	for (i = 0; i < 64; i++)
		VDP.PALETTE[MM_SLOT_NES_BASE + i] = NESColour(i);
}

// ---------------------------------------------------------------------------
// Present
// ---------------------------------------------------------------------------

#ifdef LP_BLIT_CPU

// The escape hatch. A DMA burst stalls the CPU, so if sound or input ever
// misbehave in a way that points at the DMAC, this isolates it in one flag.
static void BlitToPage(int page)
{
	const uint32_t *src = (const uint32_t *) framebuffer;
	volatile uint32_t *dst = (volatile uint32_t *)
	    &VDP.BITMAP_VRAM_8BIT[page * VRAM_PAGE_STRIDE];
	int n = (int) (sizeof(framebuffer) / (4 * 8));

	// 8-way unrolled longword copy. 61440 bytes divides evenly by 32, so
	// there is no tail to handle.
	while (n--) {
		dst[0] = src[0];
		dst[1] = src[1];
		dst[2] = src[2];
		dst[3] = src[3];
		dst[4] = src[4];
		dst[5] = src[5];
		dst[6] = src[6];
		dst[7] = src[7];
		dst += 8;
		src += 8;
	}
}

static void BlitInit(void)
{
}

#else

// SH7021 on-chip DMAC, channel 0: DE (enable), 16-bit transfers to match the
// VDP's data bus, burst mode, auto-request, both addresses incrementing.
// Measured on the sibling ports at roughly 7.5 MB/s, about 3.6x the CPU copy.
//
// Bit 2 (interrupt enable) must stay clear -- LoopyMSE asserts on a DMA
// transfer with it set, and asserts are live in the shipped emulator build.
#define DMAC_CHCR_BLIT 0x5C19
#define DMAC_CHCR_TE   0x0002
#define DMA_SPIN_MAX   100000u

// Rows per burst.
//
// One burst for the whole frame would be simpler and would also break the
// sound: burst mode holds the bus until the count expires, stalling the CPU so
// interrupts cannot land. A full 240-row frame is around 8 ms, which is four
// missed ticks of the 500 Hz ITU1 handler that clocks both MIDI output and
// input sampling. Eight rows is 1024 words, roughly 0.27 ms, comfortably
// inside one tick -- and 240 divides evenly by 8, so no short final burst.
#define BLIT_ROWS_PER_BURST 8

static void BlitToPage(int page)
{
	const uint8_t *src = framebuffer;
	uint32_t dst = (uint32_t) &VDP.BITMAP_VRAM_8BIT[page * VRAM_PAGE_STRIDE];
	int left = MM_SCREEN_H;

	while (left > 0) {
		int rows = left < BLIT_ROWS_PER_BURST ? left
		                                      : BLIT_ROWS_PER_BURST;
		uint32_t spin = 0;

		DMAC_SAR0 = (uint32_t) src;
		DMAC_DAR0 = dst;
		DMAC_TCR0 = (uint16_t) (rows * (MM_SCREEN_W / 2));
		DMAC_CHCR0 = DMAC_CHCR_BLIT; // writing DE=1 kicks the burst

		// Bounded: a DMAC that never raises TE would hang the console
		// outright, and a torn frame is a better failure than a dead one.
		while (!(DMAC_CHCR0 & DMAC_CHCR_TE) && spin < DMA_SPIN_MAX)
			++spin;

		src += rows * MM_SCREEN_W;
		dst += (uint32_t) (rows * MM_SCREEN_W);
		left -= rows;
	}
}

static void BlitInit(void)
{
	sys_setDmaEnabled(true);
}

#endif // LP_BLIT_CPU

void LP_Present(void)
{
	uint32_t sr;
	int i;

	// Build into the page the VDP is not scanning out. This deliberately
	// runs during active display; that is the point of having two pages.
	LP_PROF_ENTER(LP_PHASE_BLIT);
	BlitToPage(back_page);
	LP_PROF_LEAVE(LP_PHASE_BLIT);

	LP_PROF_ENTER(LP_PHASE_WAIT);
	bios_vsync();
	LP_PROF_LEAVE(LP_PHASE_WAIT);

	// Everything the VDP re-reads while drawing is published here, inside
	// the blanking window bios_vsync() just entered. Interrupts are held
	// off so the 2 ms ITU1 tick cannot land between the stores and push
	// the tail of the burst out into active display; the whole publish is
	// a few dozen 16-bit stores against a window of ~two milliseconds, so
	// the tick is delayed by microseconds, not lost.
	sr = IrqBlock();

	if (pal_dirty) {
		pal_dirty = 0;
		for (i = 0; i < 16; i++) {
			VDP.PALETTE[MM_SLOT_BG_BASE + i] =
			    pal_shadow[MM_SLOT_BG_BASE + i];
			VDP.PALETTE[MM_SLOT_SPR_BASE + i] =
			    pal_shadow[MM_SLOT_SPR_BASE + i];
		}
		VDP.BACKDROP_A = backdrop_shadow;
	}

	// The flip. One 16-bit store inside the blanking window: the VDP
	// re-reads this register every scanline and nothing latches it, so a
	// write landing mid-frame is a raster split rather than a flip. Writing
	// BM_SCROLLY[0] alone also keeps it a 16-bit access -- the adjacent
	// BM_SCROLLY[1] is precisely why the VDP struct is volatile, so GCC
	// cannot fold the pair into one 32-bit store that the hardware decodes
	// as a different operation entirely.
	VDP.BM_SCROLLY[0] = PAGE_SCROLLY(back_page);

	IrqRestore(sr);

	back_page ^= 1;

	frame_count++;
}

// ---------------------------------------------------------------------------
// Cursor
//
// The one thing that goes on the VDP's sprite hardware rather than into the
// framebuffer. It is always on top, needs no z-masking against the room, and
// moves every frame -- compositing it in software would dirty a band wherever
// it went, which is exactly what the banded blit in M6 is meant to avoid.
//
// The glyph is NES sprite tile 0xFA, the same one the original uses.
// ---------------------------------------------------------------------------

#define CURSOR_TILE      0xFA
#define CURSOR_OAM_SLOT  0
#define CURSOR_VRAM_TILE 0     // where we stage it in tile VRAM

// OAM entry layout, from LoopyMSE's renderer: bits 0-8 x, 9 high y bit,
// 10-11 size, 12-13 palette, 14 x-flip, 15 y-flip, 16-23 y, 24-31 tile.
#define OAM_SIZE_8X8   (0u << 10)
#define OAM_PALETTE(n) (((uint32_t) (n) & 3) << 12)

// An entry parked one line below the 511-line coordinate space's visible
// part: y = 256 (the bit-9 high y), x = 0. This is what LoopyMSE's own
// reset writes to every slot, and the same value serves here both to hide
// the cursor and to neutralise the 127 slots this engine never uses --
// which on real hardware power up holding DRAM garbage, i.e. random
// sprites, unless something parks them. The emulator parks them for us,
// which is exactly why leaving them alone looked fine there.
#define OAM_PARKED 0x00000200u

// Sprite tile fetches do not start at tile VRAM offset zero. The OBJ and
// BG tile data region sits after the BG tilemaps, whose size is set by
// BG_CTRL: with BG_CTRL = 0 (two 64x64 maps, not shared) the data region
// begins 0x4000 bytes in, and CHARBASE offsets fetches from there. A
// glyph staged at offset zero is invisible -- the fetch reads zeroed VRAM
// and every pixel is transparent. LP_VideoInit writes BG_CTRL = 0
// explicitly so this offset is a constant rather than whatever the BIOS
// left behind.
#define OBJ_TILE_DATA_BASE 0x4000

void LP_CursorInit(const uint8_t *sprite_pattern)
{
	const uint8_t *tile;
	int i;

	if (!sprite_pattern)
		return;

	tile = sprite_pattern + CURSOR_TILE * 16;

	// Expand the 2bpp NES tile into the VDP's 4bpp tile format: one
	// nibble per pixel, four bytes per row, packed two pixels to a byte
	// and written as the 16-bit words the VDP bus wants -- both byte
	// lanes, or half the columns land transparent.
	for (i = 0; i < 8; i++) {
		uint8_t c0 = tile[i];
		uint8_t c1 = tile[i + 8];
		uint8_t row[4];
		unsigned base;
		int j;

		for (j = 0; j < 8; j += 2) {
			int hi = ((c0 >> (7 - j)) & 1) | (((c1 >> (7 - j)) & 1) << 1);
			int lo = ((c0 >> (6 - j)) & 1) | (((c1 >> (6 - j)) & 1) << 1);

			row[j / 2] = (uint8_t) ((hi << 4) | lo);
		}

		base = (OBJ_TILE_DATA_BASE + CURSOR_VRAM_TILE * 32 + i * 4) / 2;
		VDP.TILE_VRAM[base]     = (uint16_t) ((row[0] << 8) | row[1]);
		VDP.TILE_VRAM[base + 1] = (uint16_t) ((row[2] << 8) | row[3]);
	}
}

// The game publishes the cursor once per frame, but a frame is 20-30 fps in
// a room and a mouse moving at that rate visibly jumps (the hardware
// play-test's word was "choppy"). The sprite costs nothing to move, so the
// input ISR glides it between frames at sample rate through a shadow
// position: LP_SetCursor records the authoritative spot each frame,
// LP_CursorGlide nudges the shadow and rewrites the entry. Both apply the
// same shaped deltas, so the per-frame resync lands within a pixel of where
// the glide already was -- smoothness without the hit-testing ever seeing a
// position the game did not compute.
static volatile int cursor_live_x;
static volatile int cursor_live_y;
static volatile int cursor_live_visible;

// The last entry actually stored to the register. The store itself is the
// hazard: OAM is the VDP's memory, and a CPU write landing while the beam is
// in active display collides with the per-scanline OAM fetch -- seen on
// hardware (never in LoopyMSE, which has no bus contention) as a one-frame
// row of garbage dots. Most of these writes re-store an unchanged entry --
// the cursor is stationary or parked -- so skipping those removes almost all
// of the mid-display traffic. Written under IrqBlock from the main loop and
// from ISR context by the glide, which cannot be preempted by the main loop,
// so no further locking is needed.
static volatile uint32_t oam_written = OAM_PARKED;

static void OamPublish(uint32_t entry)
{
	if (entry == oam_written)
		return;
	oam_written = entry;
	VDP.OAM[CURSOR_OAM_SLOT] = entry;
}

static void CursorWrite(int x, int y)
{
	OamPublish(((uint32_t) CURSOR_VRAM_TILE << 24) |
	           (((uint32_t) y & 0xFF) << 16) |
	           OAM_PALETTE(0) | OAM_SIZE_8X8 |
	           (((uint32_t) y & 0x100) ? (1u << 9) : 0u) |
	           ((uint32_t) x & 0x1FF));
}

void LP_SetCursor(int x, int y, int visible)
{
	uint32_t sr = IrqBlock();

	cursor_live_x = x;
	cursor_live_y = y;
	cursor_live_visible = visible;

	if (!visible) {
		// Park it off-screen; the VDP has no per-sprite enable.
		OamPublish(OAM_PARKED);
	} else {
		CursorWrite(x, y);
	}
	IrqRestore(sr);
}

//
// Interrupt context. Deltas are already shaped (signed, divided) pixels.
//
void LP_CursorGlide(int dx, int dy)
{
	int x, y;

	if (!cursor_live_visible)
		return;

	x = cursor_live_x + dx;
	y = cursor_live_y + dy;
	if (x < 0)
		x = 0;
	if (x >= MM_SCREEN_W)
		x = MM_SCREEN_W - 1;
	if (y < 0)
		y = 0;
	if (y >= MM_SCREEN_H)
		y = MM_SCREEN_H - 1;

	cursor_live_x = x;
	cursor_live_y = y;
	CursorWrite(x, y);
}

// ---------------------------------------------------------------------------
// Init
// ---------------------------------------------------------------------------

void LP_VideoInit(void)
{
	int i;

	// The absolute black slot. Rows the game never draws keep this, and a
	// bare MM_NES_BLACK would be slot 0x1D, one of the sprite colours.
	memset(framebuffer, MM_SLOT_NES_BASE + MM_NES_BLACK, sizeof framebuffer);

	// Blank the display while reprogramming it.
	VDP.SCREENPRIO = 0;
	VDP.BACKDROP_A = 0;
	VDP.BACKDROP_B = 0;

	// The sprite path, all of it explicit. None of these registers is
	// otherwise written, and every one of them changes where or how the
	// cursor's tile data is fetched -- inheriting the BIOS's or the
	// power-up state means the cursor renders on one machine and not on
	// another.
	//
	// BG_CTRL sizes the tilemap area and therefore fixes where the OBJ
	// tile data region starts (OBJ_TILE_DATA_BASE above). OBJ_SUBPAL[0]'s
	// low nibble is the palette bank for OAM entries with palette
	// descriptor 0: bank 1 is palette slots 16-31, where the NES sprite
	// sub-palettes live -- bank 0 would colour the cursor from the
	// background slots.
	VDP.BG_CTRL      = 0;
	VDP.OBJ_CTRL     = OBJ_FORMAT_4BPP;
	VDP.OBJ_SUBPAL[0] = 1;
	VDP.OBJ_SUBPAL[1] = 0;
	VDP.CHARBASE     = 0;

	// Park every OAM slot, not just the cursor's. The emulator's reset
	// does this for us; real hardware powers up with OAM holding garbage,
	// which is 127 sprites of random tiles at random positions -- seen on
	// hardware as a sparse band of flickering pixels over the intro.
	for (i = 0; i < (int) (sizeof VDP.OAM / sizeof VDP.OAM[0]); i++)
		VDP.OAM[i] = OAM_PARKED;

	VDP.BLEND         = BLEND_MATH;
	VDP.BM_SCROLLX[0] = 0;
	VDP.BM_SCROLLY[0] = 0;
	VDP.BM_SCREENX[0] = 0;
	VDP.BM_SCREENY[0] = PRESENT_Y;
	VDP.BM_WIDTH[0]   = MM_SCREEN_W - 1;
	VDP.BM_HEIGHT[0]  = MM_SCREEN_H - 1;
	VDP.BM_CTRL       = BM_MODE_8BPP_SHARED;
	// Must be explicit. The sub-palette selector offsets every index the
	// bitmap layer looks up, so leaving it at whatever the VDP powered up
	// holding sends our slot numbers somewhere else entirely.
	VDP.BM_SUBPAL     = BM_SUBPAL(0, 0, 0, 0);
	VDP.BM_COL_LATCH[0] = 0;

	LoadAbsolutePalette();

	BlitInit();

	// Prime both pages so the first flip cannot expose uninitialised VRAM.
	BlitToPage(0);
	BlitToPage(1);
	back_page = 1;

	VDP.BACKDROP_A = NESColour(MM_NES_BLACK);
	VDP.BACKDROP_B = NESColour(MM_NES_BLACK);

	VDP.SCREENPRIO = SCREEN_A_ENABLE | PRIORITY_BM_A | PRIORITY_BG0_A |
	                 PRIORITY_OBJ0_A;
	VDP.LAYER_CTRL = LAYER_SCREEN(LAYER_SCREEN_A, LAYER_SCREEN_A,
	                              LAYER_SCREEN_A, LAYER_SCREEN_A) |
	                 LAYER_ENABLE_BM0 | LAYER_ENABLE_OBJ0;

	// Scan both the gamepad and the mouse every vblank -- the only mode
	// that can *detect* either device. It is a detection mode, not a
	// working mode: measured on hardware (2026-08-12), the mouse delta
	// counters never accumulate while the pad scan bit is also set, so
	// PollInput demotes to CONTROL_MODE_MOUSE alone as soon as a mouse
	// reports present, and re-arms this mode when it goes away.
	LP_VideoScan(0);
}

// Bitmap VRAM's memory control (0x0C05E000; the Megadoc's BM_MEM_CTRL, bit
// 0 FBM): the VDP holds the CPU's wait one cycle shorter on every bitmap
// access. Measured on a console by LoopyAttorney (BENCH=mem, 2026-10-26): a
// DMA from work RAM into the bitmap takes 4.5 cycles a word normally and 3.5
// with it, which takes the blit from about 8.8 ms to about 6.9; data written
// and read in either mode came back right. The BIOS's own fast DMA list type
// sets it too. bios_vdpMode() may rewrite it, so it is set after each one,
// which is why every scan change goes through here.
#define BM_MEM_FAST 1u

void LP_VideoScan(int mouse_only)
{
	bios_vdpMode(mouse_only ? CONTROL_MODE_MOUSE
	                        : CONTROL_MODE_GAMEPAD | CONTROL_MODE_MOUSE,
	             VIDEO_HEIGHT_240P);
	VDP.UNK_5E000 = BM_MEM_FAST;
}
