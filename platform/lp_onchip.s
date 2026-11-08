! LoopyManiac
! Copyright (C) 2026 Derek Quenneville
! SPDX-License-Identifier: GPL-2.0-or-later
!
! Code run from the CPU's on-chip RAM (tools/loopy.ld, .onchip). Taken
! unchanged from LoopyAttorney (platform/lp_onchip.s there), where a
! console approved it.
!
!     void LP_CopyRam(uint8_t *d, const uint8_t *s, unsigned n);
!
! A copy between two places in work RAM: n bytes, n and both addresses
! even, the two not overlapping. Twelve halfwords are read and then
! twelve written, so each group pays one row change for its reads and one
! for its writes, where a load-store loop (or the DMA controller, word by
! word) pays two for every halfword. That holds only while no instruction
! fetch touches work RAM between them, which is why it lives here: run
! from work RAM the same loop is slower than a plain one. Here it restores
! the cached room and z-plane every frame (src/gfx.c, MM_COPY_RAM): about
! 16 ms through memcpy from the cartridge, about 5.6 ms through this, by
! LoopyAttorney's tools/lp_cost.py.
!
! The stores go backwards through each group (SH-1 stores only
! pre-decrement), so r4 runs one group ahead.

	.section .onchip,"ax"
	.align 2
	.globl _LP_CopyRam
	.type _LP_CopyRam, @function
_LP_CopyRam:
	mov.l	r8, @-r15
	mov.l	r9, @-r15
	mov.l	r10, @-r15
	mov.l	r11, @-r15
	mov.l	r12, @-r15
	mov.l	r13, @-r15
	mov.l	r14, @-r15
	add	r5, r6			! r6: the source's end
	add	#-22, r6		! r5 is below this while a group remains
	cmp/hs	r6, r5
	bt	2f
	add	#24, r4
1:
	mov.w	@r5+, r0
	mov.w	@r5+, r1
	mov.w	@r5+, r2
	mov.w	@r5+, r3
	mov.w	@r5+, r7
	mov.w	@r5+, r8
	mov.w	@r5+, r9
	mov.w	@r5+, r10
	mov.w	@r5+, r11
	mov.w	@r5+, r12
	mov.w	@r5+, r13
	mov.w	@r5+, r14
	mov.w	r14, @-r4
	mov.w	r13, @-r4
	mov.w	r12, @-r4
	mov.w	r11, @-r4
	mov.w	r10, @-r4
	mov.w	r9, @-r4
	mov.w	r8, @-r4
	mov.w	r7, @-r4
	mov.w	r3, @-r4
	mov.w	r2, @-r4
	mov.w	r1, @-r4
	mov.w	r0, @-r4
	add	#48, r4
	cmp/hi	r5, r6
	bt	1b
	add	#-24, r4
2:
	add	#22, r6			! the end again
	cmp/hs	r6, r5
	bt	4f
3:
	mov.w	@r5+, r1
	mov.w	r1, @r4
	add	#2, r4
	cmp/hi	r5, r6
	bt	3b
4:
	mov.l	@r15+, r14
	mov.l	@r15+, r13
	mov.l	@r15+, r12
	mov.l	@r15+, r11
	mov.l	@r15+, r10
	mov.l	@r15+, r9
	rts
	mov.l	@r15+, r8
	.size _LP_CopyRam, . - _LP_CopyRam

	.end
