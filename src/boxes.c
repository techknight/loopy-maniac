//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// Walkboxes.
//
// A room's walkable area is a set of trapezoids with horizontal top and bottom
// edges and possibly slanted sides. Actors may only stand inside one, and may
// only cross between boxes the room's connection matrix says are adjacent.
//
// The one structural difference from every other module here: boxes are the
// only room data the game *writes*. o3_setBoxFlags changes a box's flags, and
// the box table lives inside the room resource -- which on this target is in
// cartridge ROM. So unlike scripts, object code and tile data, boxes cannot be
// used in place; they are copied into a RAM shadow on room load and all access
// goes through that.
//
// Transcribed from ScummVM's engines/scumm/boxes.cpp, version 2 paths only.
//

#include <string.h>

#include "gfx.h"
#include "mm.h"
#include "vm/vars.h"

// Byte offset in the room header holding the offset of the box data. Note it
// is a *byte* for v1/v2 and a little-endian word from v3 on.
#define ROOM_BOX_PTR 0x15

// The v2 on-disk box: eight bytes, in this order.
#define BOX_UY    0
#define BOX_LY    1
#define BOX_ULX   2
#define BOX_URX   3
#define BOX_LLX   4
#define BOX_LRX   5
#define BOX_MASK  6
#define BOX_FLAGS 7
#define SIZEOF_BOX_V2 8

#define MM_MAX_BOXES 64

#define BOX_FLAG_INVISIBLE MM_BOX_FLAG_INVISIBLE

// The matrix is one row-start byte per box followed by the rows themselves,
// so it needs one more row's worth of space than a plain NxN table.
#define MM_MATRIX_MAX (MM_MAX_BOXES * (MM_MAX_BOXES + 1))

static uint8_t box_shadow[MM_MAX_BOXES * SIZEOF_BOX_V2];
static uint8_t box_matrix[MM_MATRIX_MAX];
static int num_boxes;
static int matrix_len;

//
// Copy the room's boxes into RAM.
//
// Called on every room change. The matrix that follows the box table says, for
// each pair of boxes, which box to step to next when travelling between them;
// it is read-only in practice but is copied alongside for locality.
//
void mm_load_boxes(const uint8_t *room)
{
	const uint8_t *ptr;
	int offset, size, i;

	num_boxes = 0;
	matrix_len = 0;

	if (!room)
		return;

	// A byte offset, not a word -- v3 widened this field.
	offset = room[ROOM_BOX_PTR];
	if (!offset)
		return;

	ptr = room + offset;
	num_boxes = *ptr;

	if (num_boxes > MM_MAX_BOXES) {
		mm_debug("room has %d boxes, clamping to %d", num_boxes,
		         MM_MAX_BOXES);
		num_boxes = MM_MAX_BOXES;
	}

	size = num_boxes * SIZEOF_BOX_V2;
	memcpy(box_shadow, ptr + 1, (size_t) size);

	// The connection matrix follows the box table. It is *not* a bare NxN
	// table: the first num_boxes bytes are the start offset of each row,
	// and the rows follow. Copying only num_boxes*num_boxes bytes and
	// indexing [from * num_boxes + to] reads the row-offset header as if
	// it were the first row -- every route one row out, and the last row
	// missing entirely. See getNextBox() in ScummVM's boxes.cpp.
	ptr += 1 + size;
	matrix_len = num_boxes + num_boxes * num_boxes;
	if (matrix_len > (int) sizeof box_matrix)
		matrix_len = (int) sizeof box_matrix;
	for (i = 0; i < matrix_len; i++)
		box_matrix[i] = ptr[i];
}

int mm_get_num_boxes(void)
{
	return num_boxes;
}

static uint8_t *box_at(int box)
{
	if (box < 0 || box >= num_boxes)
		return 0;
	return box_shadow + box * SIZEOF_BOX_V2;
}

//
// Box flags. These are the reason the shadow exists: o3_setBoxFlags writes
// here, and the original data is in ROM.
//
int mm_get_box_flags(int box)
{
	const uint8_t *b = box_at(box);

	return b ? b[BOX_FLAGS] : 0;
}

void mm_set_box_flags(int box, int value)
{
	uint8_t *b = box_at(box);

	if (b)
		b[BOX_FLAGS] = (uint8_t) value;
}

//
// A box's z-plane number, which for this game is a flag: non-zero means an
// actor standing in the box is clipped by the room's mask, zero means it is
// drawn over everything. See mm_draw_actor().
//
// The invalid-box case is ScummVM's getMaskFromBox() workaround for its bugs
// #791 and #897, and it is deliberately *masked* rather than unmasked: an actor
// that has ended up on box 255 is somewhere the room has no walkable ground
// for, and the original engine's out-of-bounds read happened to clip it.
//
int mm_get_box_mask(int box)
{
	const uint8_t *b;

	if (box == MM_INVALID_BOX)
		return 1;

	b = box_at(box);

	return b ? b[BOX_MASK] : 0;
}

//
// A box's four corners.
//
// Top and bottom edges are horizontal -- both upper corners share one y, both
// lower corners another -- so a box is a trapezoid, never an arbitrary quad.
//
int mm_get_box_coords(int box, struct mm_box_coords *out)
{
	const uint8_t *b = box_at(box);

	if (!b)
		return 0;

	out->ulx = b[BOX_ULX];
	out->urx = b[BOX_URX];
	out->llx = b[BOX_LLX];
	out->lrx = b[BOX_LRX];
	out->uy  = b[BOX_UY];
	out->ly  = b[BOX_LY];

	return 1;
}

//
// Which side of an oriented edge a point falls on, from compareSlope().
//
// The comparison is on cross products, so it never divides and never needs the
// edge to be axis-aligned. Note it is <=, not <: a point exactly on the edge
// counts as inside, which is what makes two boxes that share an edge both
// contain the points along it.
//
static int compare_slope(int x1, int y1, int x2, int y2, int x3, int y3)
{
	return (y2 - y1) * (x3 - x1) <= (y3 - y1) * (x2 - x1);
}

//
// Is (x,y) inside this box?
//
// Transcribed from checkXYInBoxBounds. The quick rejects come first, then
// containment in a convex quadrangle: the point has to be on the inside of all
// four oriented sides.
//
// Not the same thing as interpolating the box's horizontal span at the point's
// height, which is what this used to do. The two agree for an upright
// trapezoid and disagree on the degenerate boxes -- single lines, zero-height
// slivers -- that Maniac Mansion's rooms are full of, because they are how the
// original marks doorways and stair treads.
//
int mm_check_xy_in_box(int box, int x, int y)
{
	struct mm_box_coords c;

	if (box < 0 || !mm_get_box_coords(box, &c))
		return 0;

	// Strictly outside every corner in one axis means outside the box.
	// The y test names only two corners because a v2 box stores one y for
	// both upper corners and one for both lower ones.
	if (x < c.ulx && x < c.urx && x < c.lrx && x < c.llx)
		return 0;
	if (x > c.ulx && x > c.urx && x > c.lrx && x > c.llx)
		return 0;
	if (y < c.uy && y < c.ly)
		return 0;
	if (y > c.uy && y > c.ly)
		return 0;

	if (!compare_slope(c.ulx, c.uy, c.urx, c.uy, x, y))
		return 0;
	if (!compare_slope(c.urx, c.uy, c.lrx, c.ly, x, y))
		return 0;
	if (!compare_slope(c.lrx, c.ly, c.llx, c.ly, x, y))
		return 0;
	if (!compare_slope(c.llx, c.ly, c.ulx, c.uy, x, y))
		return 0;

	return 1;
}

//
// The point on a line segment closest to p, from closestPtOnLine().
//
// Integer arithmetic throughout, including the divisions -- this is not an
// approximation of the real projection, it *is* what the original computes,
// and rounding it differently moves actors to different pixels.
//
static void closest_pt_on_line(int sx, int sy, int ex, int ey,
                               int px, int py, int *ox, int *oy)
{
	int lxdiff = ex - sx;
	int lydiff = ey - sy;
	int rx, ry;

	if (ex == sx) {
		rx = sx;
		ry = py;
	} else if (ey == sy) {
		rx = px;
		ry = sy;
	} else {
		int dist = lxdiff * lxdiff + lydiff * lydiff;
		int a, b, c;

		if (MM_ABS(lxdiff) > MM_ABS(lydiff)) {
			a = sx * lydiff / lxdiff;
			b = px * lxdiff / lydiff;
			c = (a + b - sy + py) * lydiff * lxdiff / dist;
			rx = c;
			ry = c * lydiff / lxdiff - a + sy;
		} else {
			a = sy * lxdiff / lydiff;
			b = py * lydiff / lxdiff;
			c = (a + b - sx + px) * lydiff * lxdiff / dist;
			rx = c * lxdiff / lydiff - a + sx;
			ry = c;
		}
	}

	// Clamp back onto the segment, along whichever axis it is longer in.
	if (MM_ABS(lydiff) < MM_ABS(lxdiff)) {
		if (lxdiff > 0) {
			if (rx < sx) { rx = sx; ry = sy; }
			else if (rx > ex) { rx = ex; ry = ey; }
		} else {
			if (rx > sx) { rx = sx; ry = sy; }
			else if (rx < ex) { rx = ex; ry = ey; }
		}
	} else {
		if (lydiff > 0) {
			if (ry < sy) { rx = sx; ry = sy; }
			else if (ry > ey) { rx = ex; ry = ey; }
		} else {
			if (ry > sy) { rx = sx; ry = sy; }
			else if (ry < ey) { rx = ex; ry = ey; }
		}
	}

	*ox = rx;
	*oy = ry;
}

//
// The point on a box's perimeter closest to (x,y), and how far away it is.
//
// Squared distance, as getClosestPtOnBox returns -- callers compare it against
// squared thresholds and never need the root.
//
long mm_closest_pt_on_box(int box, int x, int y, int *outx, int *outy)
{
	struct mm_box_coords c;
	long best = 0xFFFFFFL;
	int i;

	if (!mm_get_box_coords(box, &c))
		return best;

	// The four sides, in ScummVM's order: ul-ur, ur-lr, lr-ll, ll-ul.
	{
		const int sx[4] = { c.ulx, c.urx, c.lrx, c.llx };
		const int sy[4] = { c.uy,  c.uy,  c.ly,  c.ly  };
		const int ex[4] = { c.urx, c.lrx, c.llx, c.ulx };
		const int ey[4] = { c.uy,  c.ly,  c.ly,  c.uy  };

		for (i = 0; i < 4; i++) {
			int tx, ty;
			long dx, dy, dist;

			closest_pt_on_line(sx[i], sy[i], ex[i], ey[i], x, y,
			                   &tx, &ty);
			dx = tx - x;
			dy = ty - y;
			dist = dx * dx + dy * dy;

			if (dist < best) {
				best = dist;
				*outx = tx;
				*outy = ty;
			}
		}
	}

	return best;
}

//
// The box a point is in, or -1.
//
// Searched from the highest box number down, matching ScummVM: later boxes
// take precedence where they overlap.
//
int mm_get_box_at(int x, int y)
{
	int i;

	for (i = num_boxes - 1; i >= 0; i--)
		if (mm_check_xy_in_box(i, x, y))
			return i;

	return -1;
}

//
// The closest point inside one box, and a coarse distance to it.
//
// This is the *static* checkXYInBoxBounds in ScummVM's actor.cpp -- not the
// same function as ScummEngine::checkXYInBoxBounds, which only answers
// yes/no. Two functions, one name, and only the v1/v2 walk code uses this one.
//
// The distance is deliberately coarse: y is divided by four before it counts,
// because actor coordinates are 8x2 pixel units and the original measures in
// 8x8 blocks. That is not a detail to tidy away -- it is what makes a box four
// rows below the point count as no farther than one directly beside it, and it
// is why the kids land where they do at the top of the mansion path.
//
static int closest_pt_in_box(int box, int x, int y, int *destx, int *desty)
{
	struct mm_box_coords c;
	int xmin, xmax, xdist, ydist;

	if (!mm_get_box_coords(box, &c)) {
		*destx = x;
		*desty = y;
		return 0xFF;
	}

	if (y < c.uy) {
		// Above the box.
		*desty = c.uy;
		xmin = c.ulx;
		xmax = c.urx;
	} else if (y >= c.ly) {
		// Below it.
		*desty = c.ly;
		xmin = c.llx;
		xmax = c.lrx;
	} else if (x >= c.ulx && x >= c.llx && x < c.urx && x < c.lrx) {
		// Strictly inside.
		*destx = x;
		*desty = y;
		xmin = xmax = x;
	} else {
		// Beside it: y is unchanged and the horizontal span at that
		// height has to be found.
		//
		// By binary search, halving the box until its middle row is
		// the row wanted. A slope calculation would give the same
		// answer in one step for a true trapezoid -- but the original
		// searched, so the rounding is the search's rounding, and that
		// is what decides the pixel an actor stands on.
		int ul = c.ulx, ll = c.llx;
		int ur = c.urx, lr = c.lrx;
		int top = c.uy, bottom = c.ly;
		int cury;

		*desty = y;
		do {
			xmin = (ul + ll) / 2;
			xmax = (ur + lr) / 2;
			cury = (top + bottom) / 2;

			if (cury < y) {
				top = cury;
				ul = xmin;
				ur = xmax;
			} else if (cury > y) {
				bottom = cury;
				ll = xmin;
				lr = xmax;
			}
		} while (cury != y);
	}

	if (x < xmin)
		*destx = xmin;
	else if (x > xmax)
		*destx = xmax;
	else
		*destx = x;

	xdist = x - *destx;
	if (xdist < 0)
		xdist = -xdist;
	ydist = y - *desty;
	if (ydist < 0)
		ydist = -ydist;
	ydist /= 4;

	if (xdist < ydist)
		return (xdist >> 1) + ydist;
	return (ydist >> 1) + xdist;
}

//
// Move a point to the nearest spot inside a walkable box.
//
// Used whenever a script sends an actor somewhere that is not walkable -- to
// an object's position, say, which is usually on scenery rather than floor.
// Returns the box chosen, or -1 if the room has none.
//
// Transcribed from Actor_v2::adjustXYToBeInBox, which is a v2 *override* and
// not the three-threshold search in the base Actor. Reaching for the base
// version instead puts an actor in the geometrically nearest box, which is a
// different box: at the top of the mansion path the point is four rows above
// one box and one column beside another, and only the coarse metric above
// makes the second one win.
//
// Boxes are searched from the highest number down and ties go to the first
// found, so a later box overlapping an earlier one takes precedence.
//
int mm_adjust_xy_to_be_in_box(int *x, int *y)
{
	int dst_x = *x;
	int dst_y = *y;
	int best_dist = 0xFF;
	int best_box = -1;
	int i;

	for (i = num_boxes - 1; i >= 0; i--) {
		int fx = dst_x, fy = dst_y;
		int dist;

		if (mm_get_box_flags(i) & BOX_FLAG_INVISIBLE)
			continue;

		dist = closest_pt_in_box(i, dst_x, dst_y, &fx, &fy);

		if (dist == 0) {
			*x = fx;
			*y = fy;
			return i;
		}
		if (dist < best_dist) {
			best_dist = dist;
			*x = fx;
			*y = fy;
			best_box = i;
		}
	}

	return best_box;
}

//
// Which box to step to next when travelling from one box to another.
//
// The matrix is the room's precomputed routing table: entry [from][to] names
// the neighbour to move through. Without it an actor would walk in a straight
// line through walls.
//
// Transcribed from getNextBox(). Two details are load bearing. The row is
// found through the offset header rather than by multiplying, and the entry is
// *signed* -- a negative value means there is no route, which the walk code
// turns into "this is the last leg" rather than a step to box 254.
//
int mm_get_next_box(int from, int to)
{
	int row, idx;

	if (from == to)
		return to;
	if (to < 0 || to >= num_boxes)
		return -1;
	if (from < 0 || from >= num_boxes)
		return to;

	row = num_boxes + box_matrix[from];
	idx = row + to;
	if (idx >= matrix_len)
		return -1;

	return (int) (int8_t) box_matrix[idx];
}

//
// Serialize the part of the box shadow that scripts change.
//
// Only the flags byte: everything else in the shadow is a verbatim copy of the
// room resource, which is in ROM and cannot have drifted. o3_setBoxFlags is the
// one thing in the game that writes room data, and this is what makes that
// write survive a save. Restored after mm_load_boxes(), which necessarily
// re-reads the unmodified original.
//
unsigned mm_boxes_state_size(void)
{
	return MM_MAX_BOXES;
}

void mm_boxes_state_save(uint8_t *p)
{
	int i;

	for (i = 0; i < MM_MAX_BOXES; i++)
		p[i] = box_shadow[i * SIZEOF_BOX_V2 + BOX_FLAGS];
}

void mm_boxes_state_load(const uint8_t *p)
{
	int i;

	for (i = 0; i < num_boxes && i < MM_MAX_BOXES; i++)
		box_shadow[i * SIZEOF_BOX_V2 + BOX_FLAGS] = p[i];
}
