/*
	Big Memory: an application that needs 5 MB, to test virtual memory.

	It fills 5 MB with numbers, in an order that jumps from page to page, and checks them.
	It then writes 512 KB from the middle to a file on its own disk, spoils them, reads them
	back and checks everything again.  It ends with "Memory good", or "Memory bad" and a
	number that says where, and quits at a click.

	Build with build.py.
*/

	.set	SIZE, 5*1024*1024
	.set	PAGE, 4096
	.set	COUNT, SIZE/PAGE
	.set	JUMP, 769			/* prime: 3 MB and a page further each time */
	.set	STEP, 256			/* in a page, one long word every STEP bytes */
	.set	FILE_SIZE, 512*1024
	.set	FILE_AT, 2*1024*1024+1024	/* not at the start of a page */

	.macro trap n
	.short	\n
	.endm

	.text
	.long	0x00000001			/* CODE 1: first entry 0, one entry */

start:
	pea	-4(%a5)
	trap	0xA86E				/* InitGraf */
	trap	0xA8FE				/* InitFonts */
	trap	0xA912				/* InitWindows */
	trap	0xA850				/* InitCursor */
	trap	0xA063				/* MaxApplZone */

	clr.l	-(%sp)
	clr.l	-(%sp)
	pea	bounds(%pc)
	pea	title(%pc)
	move.w	#0x100,-(%sp)			/* visible */
	clr.w	-(%sp)
	move.l	#-1,-(%sp)
	clr.w	-(%sp)
	clr.l	-(%sp)
	trap	0xA913				/* NewWindow */
	trap	0xA873				/* SetPort: the window is already on the stack */

	moveq	#1,%d7				/* 1: no memory */
	move.l	#SIZE,%d0
	trap	0xA11E				/* NewPtr */
	move.l	%a0,%d0
	beq	bad
	move.l	%a0,%a4

	bsr	fill
	moveq	#2,%d7				/* 2: wrong after filling */
	bsr	check
	bne	bad

	/* A file, so that the disk drivers meet absent pages too */
	lea	block(%pc),%a0
	lea	fname(%pc),%a1
	move.l	%a1,18(%a0)
	clr.w	22(%a0)				/* the disk of the program */
	clr.b	26(%a0)
	clr.b	27(%a0)
	clr.l	28(%a0)
	trap	0xA009				/* Delete, if it's there */
	trap	0xA008				/* Create */
	moveq	#3,%d7				/* 3: no file */
	trap	0xA000				/* Open */
	tst.w	%d0
	bne	bad
	bsr	middle
	moveq	#4,%d7				/* 4: writing failed */
	trap	0xA003				/* Write */
	tst.w	%d0
	bne	bad

	move.l	%a4,%a1				/* spoil that part, then use the rest */
	add.l	#FILE_AT,%a1
	move.l	#FILE_SIZE/4-1,%d0
1:	clr.l	(%a1)+
	subq.l	#1,%d0
	bpl	1b
	moveq	#5,%d7				/* 5: it should be wrong now */
	bsr	check
	beq	bad

	bsr	middle
	moveq	#6,%d7				/* 6: reading failed */
	trap	0xA002				/* Read */
	tst.w	%d0
	bne	bad
	trap	0xA001				/* Close */
	moveq	#7,%d7				/* 7: wrong after reading */
	bsr	check
	bne	bad

	pea	good(%pc)
	bra	show
bad:
	lea	digit(%pc),%a0
	add.b	%d7,(%a0)
	pea	wrong(%pc)
show:
	move.l	#0x001E0014,-(%sp)		/* v 30, h 20 */
	trap	0xA893				/* MoveTo */
	trap	0xA884				/* DrawString */
2:	clr.w	-(%sp)
	trap	0xA974				/* Button */
	tst.w	(%sp)+
	beq	2b
	trap	0xA9F4				/* ExitToShell */

/* The parameters to write or read the middle, in block */
middle:
	lea	block(%pc),%a0
	move.l	%a4,%d0
	add.l	#FILE_AT,%d0
	move.l	%d0,32(%a0)			/* ioBuffer */
	move.l	#FILE_SIZE,36(%a0)		/* ioReqCount */
	move.w	#1,44(%a0)			/* from the start */
	clr.l	46(%a0)
	rts

/* Each number is its place in the memory, mixed up */
fill:
	moveq	#0,%d0
	move.w	#COUNT-1,%d2
1:	bsr	page
2:	bsr	number
	move.l	%d3,(%a4,%d1.l)
	add.l	#STEP,%d1
	dbf	%d4,2b
	bsr	next
	dbf	%d2,1b
	rts

/* Z if they are all right */
check:
	moveq	#0,%d0
	move.w	#COUNT-1,%d2
1:	bsr	page
2:	bsr	number
	cmp.l	(%a4,%d1.l),%d3
	bne	3f
	add.l	#STEP,%d1
	dbf	%d4,2b
	bsr	next
	dbf	%d2,1b
	moveq	#0,%d3
3:	rts

page:	/* page D0 starts at D1, and has D4+1 numbers */
	move.l	%d0,%d1
	lsl.l	#8,%d1
	lsl.l	#4,%d1
	moveq	#PAGE/STEP-1,%d4
	rts

number:
	move.l	%d1,%d3
	eor.l	#0x5AC31E97,%d3
	rts

next:
	add.w	#JUMP,%d0
	cmp.w	#COUNT,%d0
	blo	1f
	sub.w	#COUNT,%d0
1:	rts

bounds:	.short	60, 60, 120, 320
title:	.byte	10
	.ascii	"Big Memory"
	.balign	2
good:	.byte	11
	.ascii	"Memory good"
	.balign	2
wrong:	.byte	12
	.ascii	"Memory bad "
digit:	.ascii	"0"
	.balign	2
fname:	.byte	13
	.ascii	"Big Memory da"
	.balign	2
block:	.space	80
