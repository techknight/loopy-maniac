! Copyright (C) 2026 Derek Quenneville
!
! This program is free software: you can redistribute it and/or modify it
! under the terms of the GNU General Public License as published by the GNU
! Free Software Foundation, either version 2 of the License, or (at your
! option) any later version. This program is distributed WITHOUT ANY WARRANTY.
!
! CPU exception trampolines.
!
! The stock vector table sends address errors and illegal instructions to a
! silent halt(), which on this project is the worst possible outcome: SCUMM
! resources are little-endian, the SH-1 is big-endian and traps unaligned word
! loads, so a stray `(uint16_t *)` cast anywhere in the engine produces exactly
! these exceptions. Turning a silent hang into "address error, PC=0x0E01234A"
! is worth the fifteen lines.
!
! On exception the SH-1 pushes SR then PC, so at handler entry r15 points at
! the saved PC and r15+4 at the saved SR. That is only true before any
! prologue runs, which is why this is assembly and not a C interrupt handler --
! GCC's interrupt_handler attribute emits register saves first and the frame
! layout stops being knowable.
!
! These never return; LP_FaultReport halts.

	.section .text
	.align 2

	.global _fault_cpu_address_error
	.type   _fault_cpu_address_error, @function
_fault_cpu_address_error:
	mov     r15, r4
	bra     fault_common
	mov     #1, r5              ! delay slot

	.global _fault_dma_address_error
	.type   _fault_dma_address_error, @function
_fault_dma_address_error:
	mov     r15, r4
	bra     fault_common
	mov     #2, r5              ! delay slot

	.global _fault_illegal_instruction
	.type   _fault_illegal_instruction, @function
_fault_illegal_instruction:
	mov     r15, r4
	bra     fault_common
	mov     #3, r5              ! delay slot

	.global _fault_illegal_slot
	.type   _fault_illegal_slot, @function
_fault_illegal_slot:
	mov     r15, r4
	bra     fault_common
	mov     #4, r5              ! delay slot

fault_common:
	mov.l   .L_report, r0
	jmp     @r0
	nop

	.align 2
.L_report:
	.long   _LP_FaultReport

	.end
