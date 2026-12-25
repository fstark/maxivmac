| maxivmac Ethernet: an INIT that installs the driver .ENET0.
|
| MacTCP (and AppleTalk) know how to use a driver with that name.  This one has
| no hardware: it exchanges whole frames with maxivmac, see src/devices/ethernet.cpp.
| The calls are those of Inside Macintosh VI, chapter 32 (Ethernet Driver).
|
| Build with build.py.  GNU as, Motorola operands.

| ---- maxivmac registers, from the base found with SonyVars ----
	.equ	SonyVars, 0x134
	.equ	CheckVal, 0x841339E2
	.equ	rCommand, 0x60
	.equ	rResult, 0x62
	.equ	rP0, 0x64
	.equ	rP1, 0x68

	.equ	kVersion, 1
	.equ	kAddress, 2
	.equ	kSend, 3
	.equ	kNext, 4
	.equ	kRead, 5
	.equ	kDone, 6
	.equ	kInterrupt, 7

| ---- Mac OS ----
	.equ	UTableBase, 0x11C
	.equ	UnitNtryCnt, 0x1D2
	.equ	JIODone, 0x8FC
	.equ	Level3, 0x6C		| autovector of our interrupt
	.equ	CPUFlag, 0x12F		| 2 or more: 68020 and up
	.equ	MMU32Bit, 0xCB2		| current addressing mode

	.equ	ioTrap, 6
	.equ	csCode, 26
	.equ	csParam, 28

	.equ	controlErr, -17
	.equ	openErr, -23
	.equ	lapProtErr, -94
	.equ	excessCollsns, -95

	.equ	kHandlers, 8		| most protocols attached at once

| ================================================================
| INIT: put the driver in the system heap and in the unit table
| ================================================================
	.globl	_start
_start:
	movem.l	d0-d7/a0-a6, -(sp)
	bsr	FindMaxivmac
	beq	9f
	move.w	#kVersion, rCommand(a2)
	tst.w	rResult(a2)
	bne	9f			| no --ethernet: leave the Mac as it is

	move.l	#(DriverEnd-Driver), d0
	.short	0xA71E			| NewPtrSysClear
	move.l	a0, d0
	beq	9f
	move.l	a0, a3			| a3: the driver
	move.l	a0, a1
	lea	Driver(pc), a0
	move.l	#(DriverEnd-Driver), d0
	.short	0xA02E			| BlockMove
	move.l	a2, (Base-Driver)(a3)
	move.b	MMU32Bit, (Mode-Driver)(a3)

	| a free unit, from the end: the first ones belong to known drivers
	move.l	UTableBase, a4
	move.w	UnitNtryCnt, d4
1:	subq.w	#1, d4
	cmp.w	#39, d4
	ble	9f
	move.w	d4, d0
	lsl.w	#2, d0
	tst.l	(a4, d0.w)
	bne	1b

	move.w	d4, d5
	not.w	d5			| d5: reference number
	move.l	a3, a0
	move.w	d5, d0
	ext.l	d0
	.short	0xA03D			| DrvrInstall
	tst.w	d0
	bne	9f

	| DrvrInstall doesn't fill all of the device control entry
	move.w	d4, d0
	lsl.w	#2, d0
	move.l	(a4, d0.w), d0
	beq	9f
	move.l	d0, a0
	.short	0xA029			| HLock
	move.l	(a0), a1
	move.l	a3, (a1)		| dCtlDriver, a pointer
	move.w	(a3), d0
	and.w	#0xFFBF, d0		| not a handle
	move.w	d0, 4(a1)		| dCtlFlags
	move.w	d5, 24(a1)		| dCtlRefNum
9:	movem.l	(sp)+, d0-d7/a0-a6
	rts

| -> a2: registers, or Z if this is not maxivmac
FindMaxivmac:
	move.l	SonyVars, d0
	beq	1f
	move.l	d0, a0
	move.l	(a0), d1
	or.l	4(a0), d1
	or.l	8(a0), d1
	bne	2f
	cmp.l	#CheckVal, 16(a0)
	bne	2f
	move.l	20(a0), d0
	move.l	d0, a2
	tst.l	d0
1:	rts
2:	moveq	#0, d0
	rts

| ================================================================
| The driver
| ================================================================
	.balign	2
Driver:
	.short	0x4C00			| locked, answers Control and Status
	.short	0, 0, 0
	.short	Open-Driver
	.short	Prime-Driver
	.short	Control-Driver
	.short	Status-Driver
	.short	Close-Driver
	.byte	6
	.ascii	".ENET0"
	.byte	1			| version
	.balign	2

Base:	.long	0			| maxivmac registers
OldLevel3: .long 0
Mode:	.word	0			| byte: the Mac's normal addressing mode
Table:	.space	kHandlers*8		| protocol.w, in use.w, handler.l

| Room to read a header.  The protocol handlers expect the frame's 14 bytes just
| before a3, and may read the next ones after it.
Header:	.space	8+14+32

Open:
	movem.l	a0-a2, -(sp)
	lea	OldLevel3(pc), a1
	tst.l	(a1)
	bne	1f			| open already
	move.l	Level3, (a1)
	lea	Interrupt(pc), a0
	move.l	a0, Level3
	move.l	Base(pc), a2
	move.l	#1, rP0(a2)
	move.w	#kInterrupt, rCommand(a2)
1:	moveq	#0, d0
	movem.l	(sp)+, a0-a2
	rts

| Stays open: others may use it
Close:
	moveq	#0, d0
	rts

Prime:
Status:
	moveq	#controlErr, d0
	bra	Finish

| a0: parameter block, a1: device control entry
Control:
	movem.l	d1-d3/a0-a3, -(sp)
	move.l	Base(pc), a2
	move.w	csCode(a0), d0
	cmp.w	#249, d0
	beq	Write
	cmp.w	#247, d0
	beq	Attach
	cmp.w	#248, d0
	beq	Detach
	cmp.w	#252, d0
	beq	GetInfo
	cmp.w	#253, d0		| ESetGeneral: large frames, always possible
	beq	Good
	cmp.w	#246, d0		| EAddMulti
	beq	Good
	cmp.w	#245, d0		| EDelMulti
	beq	Good
	moveq	#controlErr, d0
	bra	ControlEnd
Good:	moveq	#0, d0
ControlEnd:
	movem.l	(sp)+, d1-d3/a0-a3

| d0: result, a0: parameter block, a1: device control entry
Finish:
	btst	#1, ioTrap(a0)		| an immediate call isn't in the queue
	bne	1f
	move.l	JIODone, -(sp)
1:	rts

| EWrite.  Our interrupt sends too (MacTCP answers from there): not both at once.
Write:
	move.w	sr, d1
	or.w	#0x0700, sr
	move.l	csParam+2(a0), rP0(a2)
	move.w	#kSend, rCommand(a2)
	move.w	rResult(a2), d0
	move.w	d1, sr
	tst.w	d0
	beq	Good
	moveq	#excessCollsns, d0
	bra	ControlEnd

GetInfo:
	move.l	csParam+2(a0), a3
	move.w	csParam+6(a0), d2	| room there
	move.w	d2, d1
	move.l	a3, a1
	bra	2f
1:	clr.b	(a1)+
2:	dbra	d1, 1b
	cmp.w	#6, d2
	blt	Good
	move.w	sr, d1
	or.w	#0x0700, sr
	move.l	a3, rP0(a2)
	move.w	#kAddress, rCommand(a2)
	move.w	d1, sr
	bra	Good

Attach:
	move.w	csParam(a0), d2
	bsr	FindProtocol
	beq	BadProtocol		| there already
	lea	Table(pc), a3
	moveq	#kHandlers-1, d1
1:	tst.w	2(a3)
	beq	2f
	addq.l	#8, a3
	dbra	d1, 1b
	bra	BadProtocol		| no room
2:	move.w	d2, (a3)
	move.l	csParam+2(a0), 4(a3)
	beq	BadProtocol		| without a handler, for ERead: not supported
	move.w	#1, 2(a3)
	bra	Good

Detach:
	move.w	csParam(a0), d2
	bsr	FindProtocol
	bne	BadProtocol
	clr.w	2(a3)
	bra	Good

BadProtocol:
	moveq	#lapProtErr, d0
	bra	ControlEnd

| d2: protocol -> Z and a3: its entry.  Changes d1.
FindProtocol:
	lea	Table(pc), a3
	moveq	#kHandlers-1, d1
1:	tst.w	2(a3)
	beq	2f
	cmp.w	(a3), d2
	beq	3f
2:	addq.l	#8, a3
	dbra	d1, 1b
	moveq	#1, d1			| not Z
3:	rts

| ---- A frame arrived ----
Interrupt:
	movem.l	d0-d7/a0-a6, -(sp)

	| QuickDraw may be in 32-bit mode on a Mac that normally uses 24 bits.
	| MacTCP's pointers, starting with its handler's, only work in the normal mode.
	moveq	#-1, d0			| nothing to restore
	cmp.b	#2, CPUFlag
	bcs	1f
	move.b	Mode(pc), d1
	cmp.b	MMU32Bit, d1
	beq	1f
	move.b	d1, d0
	.short	0xA05D			| SwapMMUMode -> d0.b: the mode before
	and.l	#0xFF, d0
1:	move.l	d0, -(sp)

NextFrame:
	move.l	Base(pc), a2
	lea	Header+8(pc), a3
	move.l	a3, rP0(a2)
	move.w	#kNext, rCommand(a2)
	move.l	rP0(a2), d1		| bytes after the header
	bmi	9f			| no more frames

	move.w	12(a3), d2
	cmp.w	#1500, d2
	bhi	1f
	moveq	#0, d2			| a length: 802.3, attached as protocol 0
1:	move.l	d1, d3
	bsr	FindProtocol
	bne	2f
	move.l	4(a3), a5
	move.l	d3, d1
	lea	Header+8+14(pc), a3
	lea	ReadPacket(pc), a4
	move.l	a2, a0
	move.l	a2, a1
	jsr	(a5)
2:	move.l	Base(pc), a2
	move.w	#kDone, rCommand(a2)
	bra	NextFrame
9:	move.l	(sp)+, d0
	bmi	1f
	.short	0xA05D			| SwapMMUMode
1:	movem.l	(sp)+, d0-d7/a0-a6
	rte

| The handler calls ReadPacket at (a4), any number of times, then ReadRest at 2(a4).
| a3: where, d3: how many bytes, a2: registers.  Keep a0-a2, a4 and d2.
| -> a3: after the last byte, d1: bytes left in the frame, d0 and Z: result
ReadPacket:
	bra.s	DoReadPacket

| -> d3: room not used, or minus what didn't fit
ReadRest:
	and.l	#0xFFFF, d3
	and.l	#0xFFFF, d1
	move.l	d3, d0
	sub.l	d1, d0			| room left
	move.l	d0, -(sp)
	bpl	1f
	move.l	d3, d1			| only what fits
1:	bsr	Read
	move.w	#kDone, rCommand(a2)
	move.l	(sp)+, d3
	moveq	#0, d1
	moveq	#0, d0
	rts

DoReadPacket:
	and.l	#0xFFFF, d3
	and.l	#0xFFFF, d1
	cmp.l	d1, d3
	bhi	2f			| the frame is too short
	move.l	d1, -(sp)
	move.l	d3, d1
	bsr	Read
	move.l	(sp)+, d1
	sub.l	d3, d1
	moveq	#0, d3
	moveq	#0, d0
	rts
2:	moveq	#-1, d0
	rts

| d1: bytes to put at a3, which moves after them
Read:
	move.l	a3, rP0(a2)
	move.l	d1, rP1(a2)
	move.w	#kRead, rCommand(a2)
	add.l	d1, a3
	rts
	.balign	2
DriverEnd:
