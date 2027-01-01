#pragma once

/*
	Floating Point CoProcessor Emulated Device
	(included by MINEM68K.c)
*/

/*
	REPORT_ABNORMAL_ID unused 0x0304 - 0x03FF
*/


static struct fpustruct
{
	myfpr fp[8];
	uint32_t FPIAR; /* Floating point instruction address register */
	bool isReset;	/* and no instruction since: FSAVE then saves an empty frame */

	/* The last instruction asked for an exception, which the next one takes */
	bool isExceptionPending;
	myfpr exceptionalOperand;
} fpu_dat;

static void myfp_SetFPIAR(uint32_t v)
{
	fpu_dat.FPIAR = v;
}

static uint32_t myfp_GetFPIAR()
{
	return fpu_dat.FPIAR;
}

static void ResetFPU()
{
	for (myfpr &r : fpu_dat.fp)
		myfp_FromExtendedFormat(&r, 0x7FFF, 0xFFFFFFFF, 0xFFFFFFFF);
	myfp_SetFPCR(0);
	myfp_SetFPSR(0);
	myfp_SetFPIAR(0);
	fpu_dat.isReset = true;
	fpu_dat.isExceptionPending = false;
	fpu_dat.exceptionalOperand = {};
}

/* ── Exceptions ───────────────────────────────────────── */

/* The vector of the first exception that happened and is enabled, or 0 (6.1.9, 6.1.10) */
static int EnabledFpuException()
{
	static constexpr std::pair<uint32_t, int> kVectors[] = {
		{kFpuBranchOnUnordered, 48}, {kFpuSignalingNaN, 54},  {kFpuOperandError, 52},
		{kFpuOverflow, 53},			 {kFpuUnderflow, 51},	  {kFpuDivideByZero, 50},
		{kFpuInexact, 49},			 {kFpuInexactDecimal, 49}};

	uint32_t happened = myfp_GetFPSR();
	/* An overflow is inexact too */
	if ((happened & kFpuOverflow) != 0) happened |= kFpuInexact;
	for (const auto &[exception, vector] : kVectors)
	{
		if ((happened & myfp_GetFPCR() & exception) != 0) return vector;
	}
	return 0;
}

/* 2.3.4: the accrued exceptions stay until the program clears them */
static void AccrueFpuExceptions(uint32_t exceptions)
{
	constexpr uint32_t kInvalid = 0x80, kOverflow = 0x40, kUnderflow = 0x20, kZero = 0x10,
					   kInexact = 0x08;
	uint32_t accrued = 0;
	if ((exceptions & (kFpuBranchOnUnordered | kFpuSignalingNaN | kFpuOperandError)) != 0)
		accrued |= kInvalid;
	if ((exceptions & kFpuOverflow) != 0) accrued |= kOverflow;
	if ((exceptions & kFpuUnderflow) != 0 && (exceptions & kFpuInexact) != 0) accrued |= kUnderflow;
	if ((exceptions & kFpuDivideByZero) != 0) accrued |= kZero;
	if ((exceptions & (kFpuInexact | kFpuInexactDecimal | kFpuOverflow)) != 0) accrued |= kInexact;
	myfp_SetFPSR(myfp_GetFPSR() | accrued);
}

/* What an instruction found, in place of what the previous one did */
static void SetFpuExceptions(uint32_t exceptions, const myfpr &operand)
{
	myfp_SetFPSR((myfp_GetFPSR() & ~kFpuAllExceptions) | exceptions);
	AccrueFpuExceptions(exceptions);
	fpu_dat.exceptionalOperand = operand;
}

/* Interrupts the instruction before it does anything: it starts again after the handler */
static void TakePreInstructionException(uint32_t instruction, int vector)
{
	m68k_setpc(instruction);
	Exception(vector);
}

/*
	Every instruction starts here, except FSAVE and FRESTORE.  The 68881 works
	on its own: it reports an exception when the program gives it the next
	instruction.  Returns true if this one must not run.

	The manual says that FMOVE of a control register and FMOVEM don't report it
	(4-68, 4-72).  Apple's MacTest Pro only passes if they do: it divides by
	zero, reads the FPSR, and expects that its handler ran.
*/
static bool StartFpuInstruction(uint32_t instruction)
{
	fpu_dat.isReset = false;
	if (!fpu_dat.isExceptionPending) return false;

	fpu_dat.isExceptionPending = false;
	const int vector = EnabledFpuException();
	if (vector == 0) return false;
	TakePreInstructionException(instruction, vector);
	return true;
}

/* 6.1.1: half of the conditions don't expect a NaN.  Returns true if the instruction must not
   run. */
static bool IsStoppedByUnordered(uint32_t instruction, uint16_t predicate)
{
	const bool expectsNoNaN = (predicate & 0x10) != 0;
	const bool isUnordered = (myfp_GetConditionCodeByte() & 1) != 0;
	if (!expectsNoNaN || !isUnordered) return false;

	myfp_SetFPSR(myfp_GetFPSR() | kFpuBranchOnUnordered);
	AccrueFpuExceptions(kFpuBranchOnUnordered);
	if ((myfp_GetFPCR() & kFpuBranchOnUnordered) == 0) return false;
	TakePreInstructionException(instruction, 48);
	return true;
}

/* 2.4: only a program that enabled an exception needs to know which instruction caused it */
static void NoteInstructionAddress(uint32_t instruction)
{
	if ((myfp_GetFPCR() & kFpuAllExceptions & ~kFpuBranchOnUnordered) != 0)
		myfp_SetFPIAR(instruction);
}

/* ── Operands ─────────────────────────────────────────── */

static bool DecodeAddrModeRegister(uint32_t sz)
{
	uint16_t Dat = V_regs.CurDecOpY.v[0].ArgDat;
	uint16_t themode = (Dat >> 3) & 7;
	uint16_t thereg = Dat & 7;

	switch (themode)
	{
		case 2:
		case 3:
		case 4:
		case 5:
		case 6:
			return DecodeModeRegister(sz);
			break;
		case 7:
			switch (thereg)
			{
				case 0:
				case 1:
				case 2:
				case 3:
				case 4:
					return DecodeModeRegister(sz);
					break;
				default:
					return false;
					break;
			}
			break;
		default:
			return false;
			break;
	}
}

static void read_long_double(uint32_t addr, myfpr *r)
{
	uint16_t v2;
	uint32_t v1;
	uint32_t v0;

	v2 = get_word(addr + 0);
	/* ignore word at offset 2 */
	v1 = get_long(addr + 4);
	v0 = get_long(addr + 8);

	myfp_FromExtendedFormat(r, v2, v1, v0);
}

static void write_long_double(uint32_t addr, myfpr *xx)
{
	uint16_t v2;
	uint32_t v1;
	uint32_t v0;

	myfp_ToExtendedFormat(xx, &v2, &v1, &v0);

	put_word(addr + 0, v2);
	put_word(addr + 2, 0);
	put_long(addr + 4, v1);
	put_long(addr + 8, v0);
}

static DecimalRounding CurrentDecimalRounding()
{
	switch (float_rounding_mode)
	{
		case float_round_to_zero:
			return DecimalRounding::ToZero;
		case float_round_down:
			return DecimalRounding::Down;
		case float_round_up:
			return DecimalRounding::Up;
		default:
			return DecimalRounding::Nearest;
	}
}

/* A number from memory, as the instructions use it */
struct FpuOperand
{
	myfpr value;
	uint32_t exceptions = 0;
};

static FpuOperand ReadExtended(uint32_t addr)
{
	FpuOperand operand;
	read_long_double(addr, &operand.value);
	return operand;
}

static FpuOperand ReadPackedDecimal(uint32_t addr)
{
	const PackedDecimal packed{get_long(addr), get_long(addr + 4), get_long(addr + 8)};
	const UnpackedResult number = FromPackedDecimal(packed, CurrentDecimalRounding());
	return {{number.value.mantissa, number.value.signAndExponent},
			number.inexact ? kFpuInexactDecimal : 0};
}

/* The library would make a signaling NaN quiet, and the program would never know */
static FpuOperand FpuSingleOperand(uint32_t x)
{
	FpuOperand operand;
	myfp_FromSingleFormat(&operand.value, x);
	if (FpuIsNaN(operand.value)) operand.value.low = kFpuTopBit | (uint64_t{x & 0x7FFFFF} << 40);
	return operand;
}

static FpuOperand ReadDouble(uint32_t addr)
{
	const uint32_t high = get_long(addr), low = get_long(addr + 4);
	FpuOperand operand;
	myfp_FromDoubleFormat(&operand.value, high, low);
	if (FpuIsNaN(operand.value))
		operand.value.low = kFpuTopBit | (uint64_t{high & 0xFFFFF} << 43) | (uint64_t{low} << 11);
	return operand;
}

static FpuOperand FpuIntegerOperand(uint32_t x)
{
	FpuOperand operand;
	myfp_FromLong(&operand.value, x);
	return operand;
}

static void WriteDouble(uint32_t addr, myfpr value)
{
	uint32_t high, low;
	myfp_ToDoubleFormat(&value, &high, &low);
	put_long(addr, high);
	put_long(addr + 4, low);
}

/* The k-factor is a signed number of 7 bits.  Returns the exceptions. */
static uint32_t WritePackedDecimal(uint32_t addr, const myfpr &value, uint32_t kFactor)
{
	const int k = static_cast<int>((kFactor & 0x7F) ^ 0x40) - 0x40;
	const myfpr quiet = FpuQuiet(value);
	const PackedResult packed =
		ToPackedDecimal({quiet.high, quiet.low}, k, CurrentDecimalRounding());
	put_long(addr, packed.value[0]);
	put_long(addr + 4, packed.value[1]);
	put_long(addr + 8, packed.value[2]);

	if (FpuIsSignalingNaN(value)) return kFpuSignalingNaN;
	return (packed.inexact ? kFpuInexact : 0) | (packed.operandError ? kFpuOperandError : 0);
}

/* ── Conditions ───────────────────────────────────────── */

static int CheckFPCondition(uint16_t predicate)
{
	int condition_true = 0;

	uint8_t cc = myfp_GetConditionCodeByte();

	int c_nan = (cc) & 1;
	/* int c_inf  = (cc >> 1) & 1; */
	int c_zero = (cc >> 2) & 1;
	int c_neg = (cc >> 3) & 1;

	/*
		printf(
			"FPSR Checked: c_nan=%d, c_zero=%d, c_neg=%d,"
			" predicate=0x%04x\n",
			c_nan, c_zero, c_neg, predicate);
	*/

	switch (predicate)
	{
		case 0x11: /* SEQ */
		case 0x01: /* EQ */
			condition_true = c_zero;
			break;
		case 0x1E: /* SNE */
		case 0x0E: /* NE */
			condition_true = !c_zero;
			break;
		case 0x02: /* OGT */
		case 0x12: /* GT */
			condition_true = (!c_neg) && (!c_zero) && (!c_nan);
			break;
		case 0x0D: /* ULE */
		case 0x1D: /* NGT */
			condition_true = c_neg || c_zero || c_nan;
			break;
		case 0x03: /* OGE */
		case 0x13: /* GE */
			condition_true = c_zero || ((!c_neg) && (!c_nan));
			break;
		case 0x0C: /* ULT */
		case 0x1C: /* NGE */
			condition_true = c_nan || ((!c_zero) && c_neg);
			break;
		case 0x04: /* OLT */
		case 0x14: /* LT */
			condition_true = c_neg && (!c_nan) && (!c_zero);
			break;
		case 0x0B: /* UGE */
		case 0x1B: /* NLT */
			condition_true = c_nan || c_zero || (!c_neg);
			break;
		case 0x05: /* OLE */
		case 0x15: /* LE */
			condition_true = ((!c_nan) && c_neg) || c_zero;
			break;
		case 0x0A: /* UGT */
		case 0x1A: /* NLE */
			condition_true = c_nan || ((!c_neg) && (!c_zero));
			break;
		case 0x06: /* OGL */
		case 0x16: /* GL */
			condition_true = (!c_nan) && (!c_zero);
			break;
		case 0x09: /* UEQ */
		case 0x19: /* NGL */
			condition_true = c_nan || c_zero;
			break;
		case 0x07: /* OR */
		case 0x17: /* GLE */
			condition_true = !c_nan;
			break;
		case 0x08: /* NGLE */
		case 0x18: /* NGLE */
			condition_true = c_nan;
			break;
		case 0x00: /* SFALSE */
		case 0x10: /* FALSE */
			condition_true = 0;
			break;
		case 0x0F: /* STRUE */
		case 0x1F: /* TRUE */
			condition_true = 1;
			break;
	}

	/* printf("condition_true=%d\n", condition_true); */

	return condition_true;
}

static void DoCodeFPU_dflt()
{
	REPORT_ABNORMAL_ID(AbnormalID::kFPU_unimplemented_Floating_Point_Instruction,
					   "unimplemented Floating Point Instruction");
	{
		uint16_t opcode =
			((uint16_t)(V_regs.CurDecOpY.v[0].AMd) << 8) | V_regs.CurDecOpY.v[0].ArgDat;

		dbglog_writelnNum("opcode", opcode);
	}
	DoCodeFdefault();
}

/* The frames of a 68881 or a 68882, from the M68000 Family Programmer's Reference Manual, 6-11 to
   6-16.  The high byte of the format word is the version of the FPU, 0 in an empty frame;
   the low byte is the size of the rest.  We never save a BUSY frame, because each instruction
   ends before the next one starts.

   The rest is in the MC68881/MC68882 User's Manual, 6-28 to 6-34.  In an idle frame of ours,
   no instruction or transfer is pending, and an exception can be: a flag of 0 means that it is.

   That of a 68882 has 32 bytes more, before the operand of the exception.  They are internal to the
   chip: ours are 0.  It is also the only difference between the two that software sees, besides
   the speed. */
static constexpr uint16_t kFpuIdleVersion = 0x1F00;
static constexpr uint32_t kFpuNullFrameSize = 4;
static constexpr uint32_t kFpuIdleFrameSize = 28;
static constexpr uint32_t kFpuInternalSize = 32; /* of a 68882 */
static constexpr uint32_t kFpuNoCommand = 0x0000FFFF;
static constexpr uint32_t kFpuNothingPending = 0x7C00FFFF;
static constexpr uint32_t kFpuNoExceptionPending = 0x08000000;

/* The Macs with a 68030 have a 68882 */
static uint32_t FpuInternalSize()
{
	return s_cpuConfig->has68030() ? kFpuInternalSize : 0;
}

static uint16_t FpuFrameFormat(uint16_t version)
{
	return static_cast<uint16_t>(version | (kFpuIdleFrameSize + FpuInternalSize() - 4));
}

static void DoCodeFPU_Save()
{
	if (0 == V_regs.s)
	{
		DoPrivilegeViolation();
		return;
	}

	const uint16_t themode = (V_regs.CurDecOpY.v[0].ArgDat >> 3) & 7;
	const uint16_t thereg = V_regs.CurDecOpY.v[0].ArgDat & 7;
	const uint32_t size = fpu_dat.isReset ? kFpuNullFrameSize
												  : kFpuIdleFrameSize + FpuInternalSize();

	/* Predecrement, or what can be written to */
	if (3 == themode || (7 == themode && thereg > 1) || !DecodeAddrModeRegister(size))
	{
		DoCodeFPU_dflt();
		dbglog_writeln("bad address mode in FSAVE");
	}
	else if (fpu_dat.isReset)
	{
		put_long(V_regs.ArgAddr.mem, FpuFrameFormat(0) << 16);
	}
	else
	{
		put_long(V_regs.ArgAddr.mem, FpuFrameFormat(kFpuIdleVersion) << 16);
		put_long(V_regs.ArgAddr.mem + 4, kFpuNoCommand);
		const uint32_t internalSize = FpuInternalSize();
		for (uint32_t i = 0; i < internalSize; i += 4)
			put_long(V_regs.ArgAddr.mem + 8 + i, 0);
		const uint32_t rest = V_regs.ArgAddr.mem + internalSize;
		write_long_double(rest + 8, &fpu_dat.exceptionalOperand);
		put_long(rest + 20, 0); /* operand register */
		put_long(rest + 24,
				 kFpuNothingPending & ~(fpu_dat.isExceptionPending ? kFpuNoExceptionPending : 0));
		fpu_dat.isExceptionPending = false;
	}
}

static void DoCodeFPU_Restore()
{
	if (0 == V_regs.s)
	{
		DoPrivilegeViolation();
		return;
	}

	const uint16_t themode = (V_regs.CurDecOpY.v[0].ArgDat >> 3) & 7;
	const uint16_t thereg = V_regs.CurDecOpY.v[0].ArgDat & 7;
	const uint32_t pc = m68k_getpc() - 2;

	/* Postincrement, or any place in memory */
	if (4 == themode || (7 == themode && thereg > 3) || !DecodeAddrModeRegister(4))
	{
		DoCodeFPU_dflt();
		dbglog_writeln("bad address mode in FRESTORE");
		return;
	}

	const uint32_t frame = V_regs.ArgAddr.mem;
	const uint16_t format = get_long(frame) >> 16;
	if (0 == (format >> 8))
	{
		ResetFPU();
	}
	else if (FpuFrameFormat(kFpuIdleVersion) == format)
	{
		fpu_dat.isReset = false;
		const uint32_t rest = frame + FpuInternalSize();
		read_long_double(rest + 8, &fpu_dat.exceptionalOperand);
		/* The handler can change this flag, to clear an exception or to cause one */
		fpu_dat.isExceptionPending = (get_long(rest + 24) & kFpuNoExceptionPending) == 0;
		if (3 == themode) m68k_areg(thereg) = rest + kFpuIdleFrameSize;
	}
	else
	{
		/* Not a frame of this FPU: a format error, as if nothing had been done */
		if (3 == themode) m68k_areg(thereg) = frame;
		m68k_setpc(pc);
		Exception(14);
	}
}

static void DoCodeFPU_FBccW()
{
	const uint32_t instruction = m68k_getpc() - 2;
	if (StartFpuInstruction(instruction)) return;
	/*
		Also get here for a NOP instruction (opcode 0xF280),
		which is simply a FBF.w with offset 0
	*/
	uint16_t Dat = V_regs.CurDecOpY.v[0].ArgDat;
	if (IsStoppedByUnordered(instruction, Dat & 0x3F)) return;

	if (CheckFPCondition(Dat & 0x3F))
	{
		DoCodeBraW();
	}
	else
	{
		SkipiWord();
	}

	/* printf("pc_p set to 0x%p in FBcc (32bit)\n", V_pc_p); */
}

static void DoCodeFPU_FBccL()
{
	const uint32_t instruction = m68k_getpc() - 2;
	if (StartFpuInstruction(instruction)) return;
	uint16_t Dat = V_regs.CurDecOpY.v[0].ArgDat;
	if (IsStoppedByUnordered(instruction, Dat & 0x3F)) return;

	if (CheckFPCondition(Dat & 0x3F))
	{
		DoCodeBraL();
	}
	else
	{
		SkipiLong();
	}
}

static void DoCodeFPU_DBcc()
{
	const uint32_t instruction = m68k_getpc() - 2;
	if (StartFpuInstruction(instruction)) return;
	uint16_t Dat = V_regs.CurDecOpY.v[0].ArgDat;
	uint16_t thereg = Dat & 7;
	uint16_t word2 = (int)nextiword();

	uint16_t predicate = word2 & 0x3F;
	if (IsStoppedByUnordered(instruction, predicate)) return;

	int condition_true = CheckFPCondition(predicate);

	if (!condition_true)
	{
		uint32_t fdb_count = static_cast<uint32_t>(static_cast<int16_t>(m68k_dreg(thereg))) - 1;

		m68k_dreg(thereg) = (m68k_dreg(thereg) & ~0xFFFF) | (fdb_count & 0xFFFF);
		if ((int32_t)fdb_count == -1)
		{
			SkipiWord();
		}
		else
		{
			DoCodeBraW();
		}
	}
	else
	{
		SkipiWord();
	}
}

static void DoCodeFPU_Trapcc()
{
	const uint32_t instruction = m68k_getpc() - 2;
	if (StartFpuInstruction(instruction)) return;
	uint16_t Dat = V_regs.CurDecOpY.v[0].ArgDat;
	uint16_t thereg = Dat & 7;

	uint16_t word2 = (int)nextiword();

	uint16_t predicate = word2 & 0x3F;
	if (IsStoppedByUnordered(instruction, predicate)) return;

	int condition_true = CheckFPCondition(predicate);

	if (thereg == 2)
	{
		(void)nextiword();
	}
	else if (thereg == 3)
	{
		(void)nextilong();
	}
	else if (thereg == 4)
	{
	}
	else
	{
		REPORT_ABNORMAL_ID(AbnormalID::kFPU_Invalid_FTRAPcc, "Invalid FTRAPcc (?");
	}

	if (condition_true)
	{
		REPORT_ABNORMAL_ID(AbnormalID::kFPU_FTRAPcc_trapping, "FTRAPcc trapping");
		Exception(7);
	}
}

static void DoCodeFPU_Scc()
{
	const uint32_t instruction = m68k_getpc() - 2;
	if (StartFpuInstruction(instruction)) return;
	uint16_t word2 = (int)nextiword();
	if (IsStoppedByUnordered(instruction, word2 & 0x3F)) return;

	if (!DecodeModeRegister(1))
	{
		DoCodeFPU_dflt();
		dbglog_writeln("bad mode/reg in DoCodeFPU_Scc");
	}
	else
	{
		if (CheckFPCondition(word2 & 0x3F))
		{
			SetArgValueB(0xFFFF);
		}
		else
		{
			SetArgValueB(0x0000);
		}
	}
}

static void DoCodeF_InvalidPlusWord()
{
	BackupPC();
	DoCodeFPU_dflt();
}

static int CountCSIAlist(uint16_t word2)
{
	uint16_t regselect = (word2 >> 10) & 0x7;
	int num = 0;

	if (regselect & 1)
	{
		num++;
	}
	if (regselect & 2)
	{
		num++;
	}
	if (regselect & 4)
	{
		num++;
	}

	return num;
}

static void DoCodeFPU_Move_EA_CSIA(uint16_t word2)
{
	int n;
	uint32_t ea_value[3];
	uint16_t regselect = (word2 >> 10) & 0x7;
	int num = CountCSIAlist(word2);

	if (regselect == 0)
	{
		DoCodeF_InvalidPlusWord();
		dbglog_writeln("Invalid FMOVE instruction");
		return;
	}

	/* FMOVEM.L <EA>, <FP CR,SR,IAR list> */

	if (!DecodeModeRegister(4 * num))
	{
		DoCodeF_InvalidPlusWord();
		dbglog_writeln("bad mode/reg in DoCodeFPU_Move_EA_CSIA");
	}
	else
	{
		ea_value[0] = GetArgValueL();
		if (num > 1)
		{
			ea_value[1] = get_long(V_regs.ArgAddr.mem + 4);
		}
		if (num > 2)
		{
			ea_value[2] = get_long(V_regs.ArgAddr.mem + 8);
		}

		n = 0;
		if (regselect & (1 << 2))
		{
			myfp_SetFPCR(ea_value[n++]);
		}
		if (regselect & (1 << 1))
		{
			myfp_SetFPSR(ea_value[n++]);
		}
		if (regselect & (1 << 0))
		{
			myfp_SetFPIAR(ea_value[n++]);
		}
	}
}

static void DoCodeFPU_MoveM_CSIA_EA(uint16_t word2)
{
	int n;
	uint32_t ea_value[3];
	int num = CountCSIAlist(word2);

	uint16_t regselect = (word2 >> 10) & 0x7;

	/* FMOVEM.L <FP CR,SR,IAR list>, <EA> */

	if (0 == regselect)
	{
		DoCodeF_InvalidPlusWord();
		dbglog_writeln("Invalid FMOVE instruction");
	}
	else if (!DecodeModeRegister(4 * num))
	{
		DoCodeF_InvalidPlusWord();
		dbglog_writeln("bad mode/reg in DoCodeFPU_MoveM_CSIA_EA");
	}
	else
	{
		n = 0;
		if (regselect & (1 << 2))
		{
			ea_value[n++] = myfp_GetFPCR();
		}
		if (regselect & (1 << 1))
		{
			ea_value[n++] = myfp_GetFPSR();
		}
		if (regselect & (1 << 0))
		{
			ea_value[n++] = myfp_GetFPIAR();
		}

		SetArgValueL(ea_value[0]);
		if (num > 1)
		{
			put_long(V_regs.ArgAddr.mem + 4, ea_value[1]);
		}
		if (num > 2)
		{
			put_long(V_regs.ArgAddr.mem + 8, ea_value[2]);
		}
	}
}

static void DoCodeFPU_MoveM_EA_list(uint16_t word2)
{
	int i;
	uint32_t myaddr;
	uint32_t count;
	uint16_t register_list = word2;

	uint16_t fmove_mode = (word2 >> 11) & 0x3;

	/* FMOVEM.X <ea>, <list> */

	if ((fmove_mode == 0) || (fmove_mode == 1))
	{
		DoCodeF_InvalidPlusWord();
		dbglog_writeln("Invalid FMOVEM.X instruction");
		return;
	}

	if (fmove_mode == 3)
	{
		/* Dynamic mode */
		register_list = V_regs.regs[(word2 >> 4) & 7];
	}

	count = 0;
	for (i = 0; i <= 7; i++)
	{
		int j = 1 << (7 - i);
		if (j & register_list)
		{
			++count;
		}
	}

	if (!DecodeModeRegister(12 * count))
	{
		DoCodeF_InvalidPlusWord();
		dbglog_writeln("DecodeModeRegister fails DoCodeFPU_MoveM_EA_list");
	}
	else
	{
		/* Postincrement mode or Control mode */

		myaddr = V_regs.ArgAddr.mem;

		for (i = 0; i <= 7; i++)
		{
			int j = 1 << (7 - i);
			if (j & register_list)
			{
				read_long_double(myaddr, &fpu_dat.fp[i]);
				myaddr += 12;
			}
		}
	}
}

static void DoCodeFPU_MoveM_list_EA(uint16_t word2)
{
	/* FMOVEM.X <list>, <ea> */

	int i;
	uint32_t myaddr;
	uint32_t count;
	uint16_t register_list = word2;
	uint16_t Dat = V_regs.CurDecOpY.v[0].ArgDat;
	uint16_t themode = (Dat >> 3) & 7;

	uint16_t fmove_mode = (word2 >> 11) & 0x3;

	if ((fmove_mode == 1) || (fmove_mode == 3))
	{
		/* Dynamic mode */
		register_list = V_regs.regs[(word2 >> 4) & 7];
	}

	count = 0;
	for (i = 7; i >= 0; i--)
	{
		int j = 1 << i;
		if (j & register_list)
		{
			++count;
		}
	}

	if (!DecodeModeRegister(12 * count))
	{
		DoCodeF_InvalidPlusWord();
		dbglog_writeln("DecodeModeRegister fails DoCodeFPU_MoveM_list_EA");
	}
	else
	{
		if (themode == 4)
		{
			/* Predecrement mode */

			myaddr = V_regs.ArgAddr.mem + 12 * count;

			for (i = 7; i >= 0; i--)
			{
				int j = 1 << i;
				if (j & register_list)
				{
					myaddr -= 12;
					write_long_double(myaddr, &fpu_dat.fp[i]);
				}
			}
		}
		else
		{
			/* Control mode */

			myaddr = V_regs.ArgAddr.mem;

			for (i = 0; i <= 7; i++)
			{
				int j = 1 << (7 - i);
				if (j & register_list)
				{
					write_long_double(myaddr, &fpu_dat.fp[i]);
					myaddr += 12;
				}
			}
		}
	}
}

/*
	A mantissa can have leading zeros: the 68881 accepts such an operand, and
	normalizes it.  SANE relies on it to load a 64-bit integer, with the
	exponent that makes its lowest bit worth 1.  The library below doesn't
	know these numbers, and would give 0 or a NaN.
*/
static void NormalizeOperand(myfpr *r)
{
	const int exponent = r->high & 0x7FFF;
	const bool isNumber = exponent != 0 && exponent != 0x7FFF;
	if (!isNumber) return;

	/* 63 at most: a mantissa of 0 has 64 zeros, and C++ doesn't define a shift by 64 */
	const int shift = std::min({std::countl_zero(static_cast<uint64_t>(r->low)), exponent, 63});
	r->low <<= shift;
	const bool isNormal = (r->low >> 63) != 0;
	r->high = (r->high & 0x8000) | (isNormal ? exponent - shift : 0);
}

/* Ends an instruction that gives a number.  With a trap for a NaN, an operand error or a
   division by zero, the handler must supply the result: ours is not stored. */
static void FinishFpuOperation(FpuResult result, uint32_t inputExceptions, myfpr *destination)
{
	SetFpuExceptions(result.exceptions | inputExceptions, result.exceptionalOperand);
	myfp_SetConditionCodeByteFromResult(&result.value);

	constexpr uint32_t kWithoutResult = kFpuSignalingNaN | kFpuOperandError | kFpuDivideByZero;
	if ((result.exceptions & myfp_GetFPCR() & kWithoutResult) == 0) *destination = result.value;
	fpu_dat.isExceptionPending = EnabledFpuException() != 0;
}

static void DoCodeFPU_MoveCR(uint16_t word2, uint32_t instruction)
{
	/* FMOVECR */
	uint16_t opcode = ((uint16_t)(V_regs.CurDecOpY.v[0].AMd) << 8) | V_regs.CurDecOpY.v[0].ArgDat;

	if (opcode != 0xF200)
	{
		DoCodeF_InvalidPlusWord();
		dbglog_writeln("bad opcode in FMOVECR");
		return;
	}
	NoteInstructionAddress(instruction);
	FinishFpuOperation(FpuConstant(word2 & 0x7F), 0, &fpu_dat.fp[(word2 >> 7) & 0x7]);
}

/* FCMP and FTST: only the condition codes change */
static void DoCodeFPU_Compare(bool isTest, const myfpr &destination, const FpuOperand &source)
{
	const uint16_t operation = isTest ? 0x3A : 0x38;
	FpuResult result{};
	if (FpuIsNaN(source.value) || (!isTest && FpuIsNaN(destination)))
	{
		result = FpuNaNResult(operation, destination, source.value);
		myfp_SetConditionCodeByteFromResult(&result.value);
	}
	else if (isTest)
	{
		myfpr value = source.value;
		myfp_SetConditionCodeByteFromResult(&value);
	}
	else
	{
		myfp_SetConditionCodeByte(FpuCompare(destination, source.value));
	}
	SetFpuExceptions(result.exceptions | source.exceptions, result.exceptionalOperand);
	fpu_dat.isExceptionPending = EnabledFpuException() != 0;
}

static void DoCodeFPU_GenOp(uint16_t word2, uint32_t instruction, FpuOperand source)
{
	const uint16_t operation = word2 & 0x7F;
	myfpr *destination = &fpu_dat.fp[(word2 >> 7) & 0x7];
	NormalizeOperand(&source.value);
	myfpr first = *destination;
	NormalizeOperand(&first);

	if (operation == 0x38 || operation == 0x3A)
	{
		NoteInstructionAddress(instruction);
		DoCodeFPU_Compare(operation == 0x3A, first, source);
		return;
	}

	const bool isNaN = FpuIsNaN(source.value) || (FpuHasTwoOperands(operation) && FpuIsNaN(first));
	myfpr cosine{};
	std::optional<FpuResult> result =
		FpuCalculate(operation, first, isNaN ? myfpr{} : source.value, cosine);
	if (!result)
	{
		DoCodeF_InvalidPlusWord();
		dbglog_writeln("Invalid DoCodeFPU_GenOp");
		return;
	}
	if (isNaN)
	{
		result = FpuNaNResult(operation, first, source.value);
		cosine = result->value;
	}

	NoteInstructionAddress(instruction);
	if (FpuIsSinCos(operation))
	{
		/* The cosine first: the sine wins if both go to the same register */
		FpuResult onlyCosine = *result;
		onlyCosine.value = cosine;
		FinishFpuOperation(onlyCosine, source.exceptions, &fpu_dat.fp[word2 & 0x7]);
	}
	FinishFpuOperation(*result, source.exceptions, destination);
}

static void DoCodeFPU_GenOpReg(uint16_t word2, uint32_t instruction)
{
	DoCodeFPU_GenOp(word2, instruction, {fpu_dat.fp[(word2 >> 10) & 0x7]});
}

static void DoCodeFPU_GenOpEA(uint16_t word2, uint32_t instruction)
{
	/* The size of the operand, and whether it can be in a data register, for each format */
	static constexpr uint32_t kSizes[7] = {4, 4, 12, 12, 2, 8, 1};
	const uint16_t format = (word2 >> 10) & 0x7;
	if (format == 7)
	{
		DoCodeFPU_MoveCR(word2, instruction);
		return;
	}

	const uint32_t size = kSizes[format];
	if (!(size > 4 ? DecodeAddrModeRegister(size) : DecodeModeRegister(size)))
	{
		DoCodeF_InvalidPlusWord();
		dbglog_writeln("DecodeModeRegister fails in DoCodeFPU_GenOpEA");
		return;
	}

	FpuOperand source;
	switch (format)
	{
		case 0: /* long-word integer */
			source = FpuIntegerOperand(GetArgValueL());
			break;
		case 1: /* Single-Precision real */
			source = FpuSingleOperand(GetArgValueL());
			break;
		case 2: /* extended precision real */
			source = ReadExtended(V_regs.ArgAddr.mem);
			break;
		case 3: /* packed-decimal real */
			source = ReadPackedDecimal(V_regs.ArgAddr.mem);
			break;
		case 4: /* Word integer */
			source = FpuIntegerOperand(GetArgValueW());
			break;
		case 5: /* Double-precision real */
			source = ReadDouble(V_regs.ArgAddr.mem);
			break;
		default: /* Byte Integer */
			source = FpuIntegerOperand(GetArgValueB());
			break;
	}
	DoCodeFPU_GenOp(word2, instruction, source);
}

/* The number is in memory, and the 68881 reports at once what went wrong */
static void FinishFpuStore(uint32_t exceptions, const myfpr &operand, uint32_t instruction,
						   uint16_t opcode, bool isInMemory)
{
	SetFpuExceptions(exceptions, operand);
	const int vector = EnabledFpuException();
	if (vector == 0) return;

	s_coprocessorFault = {instruction, opcode, isInMemory ? V_regs.ArgAddr.mem : 0};
	Exception(vector);
	s_coprocessorFault.reset();
}

static void DoCodeFPU_Move_FP_EA(uint16_t word2, uint32_t instruction)
{
	/* FMOVE FP?, <EA> */

	static constexpr uint32_t kSizes[8] = {4, 4, 12, 12, 2, 8, 1, 12};
	const uint16_t opcode =
		((uint16_t)(V_regs.CurDecOpY.v[0].AMd) << 8) | V_regs.CurDecOpY.v[0].ArgDat;
	const bool isInMemory = ((opcode >> 3) & 7) != 0;
	const uint16_t format = (word2 >> 10) & 0x7;
	const uint32_t size = kSizes[format];
	if (!(size > 4 ? DecodeAddrModeRegister(size) : DecodeModeRegister(size)))
	{
		DoCodeF_InvalidPlusWord();
		dbglog_writeln("DecodeModeRegister fails in DoCodeFPU_Move_FP_EA");
		return;
	}

	myfpr source = fpu_dat.fp[(word2 >> 7) & 0x7];
	NormalizeOperand(&source);
	uint32_t exceptions = 0;
	myfpr exceptionalOperand = source;
	NoteInstructionAddress(instruction);
	switch (format)
	{
		case 0: /* long-word integer */
		case 4: /* Word integer */
		case 6: /* Byte Integer */
		{
			const FpuIntegerResult result = FpuToInteger(source, static_cast<int>(size * 8));
			if (size == 4)
				SetArgValueL(result.value);
			else if (size == 2)
				SetArgValueW(result.value);
			else
				SetArgValueB(result.value);
			exceptions = result.exceptions;
			break;
		}
		case 3: /* packed-decimal real */
		case 7:
			/* The k-factor is in the instruction, or in a data register */
			exceptions = WritePackedDecimal(V_regs.ArgAddr.mem, source,
											format == 7 ? m68k_dreg((word2 >> 4) & 7) : word2);
			break;
		default:
		{
			const FpuFormat &precision =
				format == 1 ? kFpuSingle : (format == 5 ? kFpuDouble : kFpuExtended);
			FpuResult result = FpuForMemory(source, precision);
			if (format == 1)
				SetArgValueL(myfp_ToSingleFormat(&result.value));
			else if (format == 5)
				WriteDouble(V_regs.ArgAddr.mem, result.value);
			else
				write_long_double(V_regs.ArgAddr.mem, &result.value);
			exceptions = result.exceptions;
			exceptionalOperand = result.exceptionalOperand;
			break;
		}
	}
	FinishFpuStore(exceptions, exceptions != 0 ? exceptionalOperand : myfpr{}, instruction, opcode,
				   isInMemory);
}

static void DoCodeFPU_md60()
{
	const uint32_t instruction = m68k_getpc() - 2;
	uint16_t word2 = (int)nextiword();
	if (StartFpuInstruction(instruction)) return;

	switch ((word2 >> 13) & 0x7)
	{
		case 0:
			DoCodeFPU_GenOpReg(word2, instruction);
			break;
		case 2:
			DoCodeFPU_GenOpEA(word2, instruction);
			break;
		case 3:
			DoCodeFPU_Move_FP_EA(word2, instruction);
			break;
		case 4:
			DoCodeFPU_Move_EA_CSIA(word2);
			break;
		case 5:
			DoCodeFPU_MoveM_CSIA_EA(word2);
			break;
		case 6:
			DoCodeFPU_MoveM_EA_list(word2);
			break;
		case 7:
			DoCodeFPU_MoveM_list_EA(word2);
			break;
		default:
			DoCodeF_InvalidPlusWord();
			dbglog_writelnNum("Invalid DoCodeFPU_md60", (word2 >> 13) & 0x7);
			break;
	}
}
