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
}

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
	const int shift = std::min({std::countl_zero(static_cast<uint64_t>(r->low)), exponent - 1, 63});
	r->low <<= shift;
	const bool isNormal = (r->low >> 63) != 0;
	r->high = (r->high & 0x8000) | (isNormal ? exponent - shift : 0);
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

static void ReadPackedDecimal(uint32_t addr, myfpr *r)
{
	const PackedDecimal packed{get_long(addr), get_long(addr + 4), get_long(addr + 8)};
	const ExtendedReal value = FromPackedDecimal(packed, CurrentDecimalRounding()).value;
	r->high = value.signAndExponent;
	r->low = value.mantissa;
}

/* The k-factor is a signed number of 7 bits */
static void WritePackedDecimal(uint32_t addr, const myfpr *xx, uint32_t kFactor)
{
	const int k = static_cast<int>((kFactor & 0x7F) ^ 0x40) - 0x40;
	const PackedDecimal packed =
		ToPackedDecimal({xx->high, xx->low}, k, CurrentDecimalRounding()).value;
	put_long(addr, packed[0]);
	put_long(addr + 4, packed[1]);
	put_long(addr + 8, packed[2]);
}

static void read_double(uint32_t addr, myfpr *r)
{
	uint32_t v1;
	uint32_t v0;

	v1 = get_long(addr + 0);
	v0 = get_long(addr + 4);

	myfp_FromDoubleFormat(r, v1, v0);
}

static void write_double(uint32_t addr, myfpr *dd)
{
	uint32_t v1;
	uint32_t v0;

	myfp_ToDoubleFormat(dd, &v1, &v0);

	put_long(addr + 0, v1);
	put_long(addr + 4, v0);
}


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

/* The frames of a 68881, from the M68000 Family Programmer's Reference Manual, 6-11 to
   6-16.  The high byte of the format word is the version of the FPU, 0 in an empty frame;
   the low byte is the size of the rest.  We never save a BUSY frame, because each instruction
   ends before the next one starts.

   The rest is in the MC68881/MC68882 User's Manual, 6-28 to 6-34.  In an idle frame of ours,
   no instruction, exception or transfer is pending: a flag of 0 would mean that one is. */
static constexpr uint16_t kFpuNullFormat = 0x0018;
static constexpr uint16_t kFpuIdleFormat = 0x1F18;
static constexpr uint32_t kFpuNullFrameSize = 4;
static constexpr uint32_t kFpuIdleFrameSize = 28;
static constexpr uint32_t kFpuNoCommand = 0x0000FFFF;
static constexpr uint32_t kFpuNothingPending = 0x7C00FFFF;

static void DoCodeFPU_Save()
{
	if (0 == V_regs.s)
	{
		DoPrivilegeViolation();
		return;
	}

	const uint16_t themode = (V_regs.CurDecOpY.v[0].ArgDat >> 3) & 7;
	const uint16_t thereg = V_regs.CurDecOpY.v[0].ArgDat & 7;
	const uint32_t size = fpu_dat.isReset ? kFpuNullFrameSize : kFpuIdleFrameSize;

	/* Predecrement, or what can be written to */
	if (3 == themode || (7 == themode && thereg > 1) || !DecodeAddrModeRegister(size))
	{
		DoCodeFPU_dflt();
		dbglog_writeln("bad address mode in FSAVE");
	}
	else if (fpu_dat.isReset)
	{
		put_long(V_regs.ArgAddr.mem, kFpuNullFormat << 16);
	}
	else
	{
		put_long(V_regs.ArgAddr.mem, kFpuIdleFormat << 16);
		put_long(V_regs.ArgAddr.mem + 4, kFpuNoCommand);
		for (uint32_t at = 8; at < kFpuIdleFrameSize - 4; at += 4)
			put_long(V_regs.ArgAddr.mem + at, 0);
		put_long(V_regs.ArgAddr.mem + kFpuIdleFrameSize - 4, kFpuNothingPending);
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
	else if (kFpuIdleFormat == format)
	{
		fpu_dat.isReset = false;
		if (3 == themode) m68k_areg(thereg) = frame + kFpuIdleFrameSize;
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
	fpu_dat.isReset = false;
	/*
		Also get here for a NOP instruction (opcode 0xF280),
		which is simply a FBF.w with offset 0
	*/
	uint16_t Dat = V_regs.CurDecOpY.v[0].ArgDat;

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
	fpu_dat.isReset = false;
	uint16_t Dat = V_regs.CurDecOpY.v[0].ArgDat;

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
	fpu_dat.isReset = false;
	uint16_t Dat = V_regs.CurDecOpY.v[0].ArgDat;
	uint16_t thereg = Dat & 7;
	uint16_t word2 = (int)nextiword();

	uint16_t predicate = word2 & 0x3F;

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
	fpu_dat.isReset = false;
	uint16_t Dat = V_regs.CurDecOpY.v[0].ArgDat;
	uint16_t thereg = Dat & 7;

	uint16_t word2 = (int)nextiword();

	uint16_t predicate = word2 & 0x3F;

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
	fpu_dat.isReset = false;
	uint16_t word2 = (int)nextiword();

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

static void DoCodeFPU_MoveCR(uint16_t word2)
{
	/* FMOVECR */
	uint16_t opcode = ((uint16_t)(V_regs.CurDecOpY.v[0].AMd) << 8) | V_regs.CurDecOpY.v[0].ArgDat;

	if (opcode != 0xF200)
	{
		DoCodeF_InvalidPlusWord();
		dbglog_writeln("bad opcode in FMOVECR");
	}
	else
	{
		uint16_t RomOffset = word2 & 0x7F;
		uint16_t DestReg = (word2 >> 7) & 0x7;

		if (!myfp_getCR(&fpu_dat.fp[DestReg], RomOffset))
		{
			DoCodeF_InvalidPlusWord();
			dbglog_writeln("Invalid constant number in FMOVECR");
		}
	}
}

static void SaveResultAndFPSR(myfpr *DestReg, myfpr *result)
{
	*DestReg = *result;
	myfp_SetConditionCodeByteFromResult(result);
}

static void DoCodeFPU_GenOp(uint16_t word2, myfpr *source)
{
	myfpr result;
	myfpr t0;
	myfpr *DestReg = &fpu_dat.fp[(word2 >> 7) & 0x7];

	switch (word2 & 0x7F)
	{

		case 0x00: /* FMOVE */
			SaveResultAndFPSR(DestReg, source);
			break;

		case 0x01: /* FINT */
			myfp_Int(&result, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x02: /* FSINH */
			myfp_Sinh(&result, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x03: /* FINTRZ */
			myfp_IntRZ(&result, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x04: /* FSQRT */
			myfp_Sqrt(&result, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x06: /* FLOGNP1 */
			myfp_LogNP1(&result, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x08: /* FETOXM1 */
			myfp_EToXM1(&result, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x09: /* FTANH */
			myfp_Tanh(&result, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x0A: /* FATAN */
			myfp_ATan(&result, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x0C: /* FASIN */
			myfp_ASin(&result, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x0D: /* FATANH */
			myfp_ATanh(&result, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x0E: /* FSIN */
			myfp_Sin(&result, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x0F: /* FTAN */
			myfp_Tan(&result, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x10: /* FETOX */
			myfp_EToX(&result, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x11: /* FTWOTOX */
			myfp_TwoToX(&result, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x12: /* FTENTOX */
			myfp_TenToX(&result, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x14: /* FLOGN */
			myfp_LogN(&result, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x15: /* FLOG10 */
			myfp_Log10(&result, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x16: /* FLOG2 */
			myfp_Log2(&result, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x18: /* FABS */
			myfp_Abs(&result, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x19: /* FCOSH */
			myfp_Cosh(&result, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x1A: /* FNEG */
			myfp_Neg(&result, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x1C: /* FACOS */
			myfp_ACos(&result, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x1D: /* FCOS */
			myfp_Cos(&result, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x1E: /* FGETEXP */
			myfp_GetExp(&result, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x1F: /* FGETMAN */
			myfp_GetMan(&result, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x20: /* FDIV */
			myfp_Div(&result, DestReg, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x21: /* FMOD */ /* 0x2D in some docs, 0x21 in others ? */
			myfp_Mod(&result, DestReg, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x22: /* FADD */
			myfp_Add(&result, DestReg, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x23: /* FMUL */
			myfp_Mul(&result, DestReg, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x24: /* FSGLDIV */
			myfp_Div(&t0, DestReg, source);
			myfp_RoundToSingle(&result, &t0);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x25: /* FREM */
			myfp_Rem(&result, DestReg, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x26: /* FSCALE */
			myfp_Scale(&result, DestReg, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x27: /* FSGLMUL */
			myfp_Mul(&t0, DestReg, source);
			myfp_RoundToSingle(&result, &t0);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x28: /* FSUB */
			myfp_Sub(&result, DestReg, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x30:
		case 0x31:
		case 0x32:
		case 0x33:
		case 0x34:
		case 0x35:
		case 0x36:
		case 0x37:
			/* FSINCOS */
			myfp_SinCos(&result, &fpu_dat.fp[word2 & 0x7], source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x38: /* FCMP */
			myfp_Sub(&result, DestReg, source);
			/* don't save result */
			myfp_SetConditionCodeByteFromResult(&result);
			break;

		case 0x3A: /* FTST */
			myfp_SetConditionCodeByteFromResult(source);
			break;

			/*
				everything after here is not in 68881/68882,
				appears first in 68040
			*/

		case 0x40: /* FSMOVE */
			myfp_RoundToSingle(&result, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x41: /* FSSQRT */
			myfp_Sqrt(&t0, source);
			myfp_RoundToSingle(&result, &t0);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x44: /* FDMOVE */
			myfp_RoundToDouble(&result, source);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x45: /* FDSQRT */
			myfp_Sqrt(&t0, source);
			myfp_RoundToDouble(&result, &t0);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x58: /* FSABS */
			myfp_Abs(&t0, source);
			myfp_RoundToSingle(&result, &t0);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x5A: /* FSNEG */
			myfp_Neg(&t0, source);
			myfp_RoundToSingle(&result, &t0);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x5C: /* FDABS */
			myfp_Abs(&t0, source);
			myfp_RoundToDouble(&result, &t0);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x5E: /* FDNEG */
			myfp_Neg(&t0, source);
			myfp_RoundToDouble(&result, &t0);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x60: /* FSDIV */
			myfp_Div(&t0, DestReg, source);
			myfp_RoundToSingle(&result, &t0);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x62: /* FSADD */
			myfp_Add(&t0, DestReg, source);
			myfp_RoundToSingle(&result, &t0);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x63: /* FSMUL */
			myfp_Mul(&t0, DestReg, source);
			myfp_RoundToSingle(&result, &t0);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x64: /* FDDIV */
			myfp_Div(&t0, DestReg, source);
			myfp_RoundToDouble(&result, &t0);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x66: /* FDADD */
			myfp_Add(&t0, DestReg, source);
			myfp_RoundToDouble(&result, &t0);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x67: /* FDMUL */
			myfp_Mul(&t0, DestReg, source);
			myfp_RoundToDouble(&result, &t0);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x68: /* FSSUB */
			myfp_Sub(&t0, DestReg, source);
			myfp_RoundToSingle(&result, &t0);
			SaveResultAndFPSR(DestReg, &result);
			break;

		case 0x6C: /* FDSUB */
			myfp_Sub(&t0, DestReg, source);
			myfp_RoundToDouble(&result, &t0);
			SaveResultAndFPSR(DestReg, &result);
			break;

		default:
			DoCodeF_InvalidPlusWord();
			dbglog_writeln("Invalid DoCodeFPU_GenOp");
			break;
	}
}

static void DoCodeFPU_GenOpReg(uint16_t word2)
{
	uint16_t regselect = (word2 >> 10) & 0x7;

	DoCodeFPU_GenOp(word2, &fpu_dat.fp[regselect]);
}

static void DoCodeFPU_GenOpEA(uint16_t word2)
{
	myfpr source;

	switch ((word2 >> 10) & 0x7)
	{
		case 0: /* long-word integer */
			if (!DecodeModeRegister(4))
			{
				DoCodeF_InvalidPlusWord();
				dbglog_writeln("DecodeModeRegister fails GetFPSource L");
			}
			else
			{
				myfp_FromLong(&source, GetArgValueL());
				DoCodeFPU_GenOp(word2, &source);
			}
			break;
		case 1: /* Single-Precision real */
			if (!DecodeModeRegister(4))
			{
				DoCodeF_InvalidPlusWord();
				dbglog_writeln("DecodeModeRegister fails GetFPSource S");
			}
			else
			{
				myfp_FromSingleFormat(&source, GetArgValueL());
				DoCodeFPU_GenOp(word2, &source);
			}
			break;
		case 2: /* extended precision real */
			if (!DecodeAddrModeRegister(12))
			{
				DoCodeF_InvalidPlusWord();
				dbglog_writeln("DecodeAddrModeRegister fails GetFPSource X");
			}
			else
			{
				read_long_double(V_regs.ArgAddr.mem, &source);
				NormalizeOperand(&source);
				DoCodeFPU_GenOp(word2, &source);
			}
			break;
		case 3: /* packed-decimal real */
			if (!DecodeAddrModeRegister(12))
			{
				DoCodeF_InvalidPlusWord();
				dbglog_writeln("DecodeAddrModeRegister fails GetFPSource P");
			}
			else
			{
				ReadPackedDecimal(V_regs.ArgAddr.mem, &source);
				DoCodeFPU_GenOp(word2, &source);
			}
			break;
		case 4: /* Word integer */
			if (!DecodeModeRegister(2))
			{
				DoCodeF_InvalidPlusWord();
				dbglog_writeln("DecodeModeRegister fails GetFPSource W");
			}
			else
			{
				myfp_FromLong(&source, GetArgValueW());
				DoCodeFPU_GenOp(word2, &source);
			}
			break;
		case 5: /* Double-precision real */
			if (!DecodeAddrModeRegister(8))
			{
				DoCodeF_InvalidPlusWord();
				dbglog_writeln("DecodeAddrModeRegister fails GetFPSource D");
			}
			else
			{
				read_double(V_regs.ArgAddr.mem, &source);
				DoCodeFPU_GenOp(word2, &source);
			}
			break;
		case 6: /* Byte Integer */
			if (!DecodeModeRegister(1))
			{
				DoCodeF_InvalidPlusWord();
				dbglog_writeln("DecodeModeRegister fails GetFPSource B");
			}
			else
			{
				myfp_FromLong(&source, GetArgValueB());
				DoCodeFPU_GenOp(word2, &source);
			}
			break;
		case 7: /* Not a valid source specifier */
			DoCodeFPU_MoveCR(word2);
			break;
		default:
			/* should not be able to get here */
			break;
	}
}

static void DoCodeFPU_Move_FP_EA(uint16_t word2)
{
	/* FMOVE FP?, <EA> */

	uint16_t SourceReg = (word2 >> 7) & 0x7;
	myfpr *source = &fpu_dat.fp[SourceReg];

	switch ((word2 >> 10) & 0x7)
	{
		case 0: /* long-word integer */
			if (!DecodeModeRegister(4))
			{
				DoCodeF_InvalidPlusWord();
				dbglog_writeln("DecodeModeRegister fails FMOVE L");
			}
			else
			{
				SetArgValueL(myfp_ToLong(source));
			}
			break;
		case 1: /* Single-Precision real */
			if (!DecodeModeRegister(4))
			{
				DoCodeF_InvalidPlusWord();
				dbglog_writeln("DecodeModeRegister fails FMOVE S");
			}
			else
			{
				SetArgValueL(myfp_ToSingleFormat(source));
			}
			break;
		case 2: /* extended precision real */
			if (!DecodeAddrModeRegister(12))
			{
				DoCodeF_InvalidPlusWord();
				dbglog_writeln("DecodeAddrModeRegister fails FMOVE X");
			}
			else
			{
				write_long_double(V_regs.ArgAddr.mem, source);
			}
			break;
		case 3: /* packed-decimal real */
		case 7:
			if (!DecodeAddrModeRegister(12))
			{
				DoCodeF_InvalidPlusWord();
				dbglog_writeln("DecodeAddrModeRegister fails FMOVE P");
			}
			else
			{
				/* The k-factor is in the instruction, or in a data register */
				const bool isInRegister = ((word2 >> 10) & 7) == 7;
				WritePackedDecimal(V_regs.ArgAddr.mem, source,
								   isInRegister ? m68k_dreg((word2 >> 4) & 7) : word2);
			}
			break;
		case 4: /* Word integer */
			if (!DecodeModeRegister(2))
			{
				DoCodeF_InvalidPlusWord();
				dbglog_writeln("DecodeModeRegister fails FMOVE W");
			}
			else
			{
				SetArgValueW(myfp_ToLong(source));
			}
			break;
		case 5: /* Double-precision real */
			if (!DecodeAddrModeRegister(8))
			{
				DoCodeF_InvalidPlusWord();
				dbglog_writeln("DecodeAddrModeRegister fails FMOVE D");
			}
			else
			{
				write_double(V_regs.ArgAddr.mem, source);
			}
			break;
		case 6: /* Byte Integer */
			if (!DecodeModeRegister(1))
			{
				DoCodeF_InvalidPlusWord();
				dbglog_writeln("DecodeModeRegister fails FMOVE B");
			}
			else
			{
				SetArgValueB(myfp_ToLong(source));
			}
			break;
		default:
			DoCodeF_InvalidPlusWord();
			dbglog_writelnNum("Bad Source Specifier in FMOVE", (word2 >> 10) & 0x7);
			break;
	}
}

static void DoCodeFPU_md60()
{
	fpu_dat.isReset = false;
	uint16_t word2 = (int)nextiword();

	switch ((word2 >> 13) & 0x7)
	{
		case 0:
			DoCodeFPU_GenOpReg(word2);
			break;
		case 2:
			DoCodeFPU_GenOpEA(word2);
			break;
		case 3:
			DoCodeFPU_Move_FP_EA(word2);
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
