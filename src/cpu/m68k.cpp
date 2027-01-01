/*
	EMulator of 68K cpu with GENeric c code (not assembly)

	This code descends from a simple 68000 emulator that I
	(Paul C. Pratt) wrote long ago. That emulator ran on a 680x0,
	and used the cpu it ran on to do some of the work. This
	descendent fills in those holes with code from the
	Un*x Amiga Emulator by Bernd Schmidt, as found being used in vMac.

	This emulator is about 10 times smaller than the UAE,
	at the cost of being 2 to 3 times slower.

	FPU Emulation added 9/12/2009 by Ross Martin
		(this code now located in "FPCPEMDV.h")
*/

#include "core/common.h"
#include "core/machine_config.h"
#include "core/state_recorder.hpp"
#include "core/abnormal_ids.h"
#include "core/diag.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <deque>
#include <utility>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <optional>

#include "cpu/m68k_tables.h"

#include "cpu/disasm.h"

#include "cpu/m68k.h"
#include "cpu/mmu_68030.h"
#include "cpu/packed_decimal.h"
#include "cpu/trap_counter.h"
#include "cpu/trap_tracer.h"
#include "debugger/debugger.h"
#include "guest/asked_disk.h"
#include "guest/flush_volumes.h"

/*
	REPORT_ABNORMAL_ID unused 0x0123 - 0x01FF
*/


typedef unsigned char flagtype; /* must be 0 or 1, not boolean */


/* Memory Address Translation Cache record */

struct MATCr
{
	uint32_t cmpmask;
	uint32_t cmpvalu;
	uint32_t usemask;
	uint8_t *usebase;
};
using MATCp = MATCr *;


#define AKMemory 0
#define AKRegister 1

union ArgAddrT
{
	uint32_t mem;
	uint32_t *rga;
};

enum
{
	kLazyFlagsDefault,
	kLazyFlagsTstB,
	kLazyFlagsTstW,
	kLazyFlagsTstL,
	kLazyFlagsCmpB,
	kLazyFlagsCmpW,
	kLazyFlagsCmpL,
	kLazyFlagsSubB,
	kLazyFlagsSubW,
	kLazyFlagsSubL,
	kLazyFlagsAddB,
	kLazyFlagsAddW,
	kLazyFlagsAddL,
	kLazyFlagsNegB,
	kLazyFlagsNegW,
	kLazyFlagsNegL,
	kLazyFlagsAsrB,
	kLazyFlagsAsrW,
	kLazyFlagsAsrL,
	kLazyFlagsAslB,
	kLazyFlagsAslW,
	kLazyFlagsAslL,
	kLazyFlagsZSet,

	kNumLazyFlagsKinds
};

typedef void (*ArgSetDstP)(uint32_t f);

static struct regstruct
{
	uint32_t regs[16]; /* Data and Address registers */

	uint8_t *pc_p;
	uint8_t *pc_pHi;
	int32_t MaxCyclesToGo;

	DecOpR *CurDecOp;
	DecOpYR CurDecOpY;

	uint8_t LazyFlagKind;
	uint8_t LazyXFlagKind;
	uint8_t LazyFlagZSavedKind;
	uint32_t LazyFlagArgSrc;
	uint32_t LazyFlagArgDst;
	uint32_t LazyXFlagArgSrc;
	uint32_t LazyXFlagArgDst;

	ArgAddrT ArgAddr;
	ArgSetDstP ArgSetDst;
	uint32_t SrcVal;

	uint8_t *pc_pLo;
	uint32_t pc; /* Program Counter */

	MATCr MATCrdB;
	MATCr MATCwrB;
	MATCr MATCrdW;
	MATCr MATCwrW;
	ATTEntryPtr HeadATTel;

	int32_t MoreCyclesToGo;
	int32_t ResidualCycles;
	uint8_t fakeword[2];

	/* Status Register */
	uint32_t intmask; /* bits 10-8 : interrupt priority mask */
	flagtype t1;	  /* bit 15: Trace mode 1 */
	flagtype t0;	  /* bit 14: Trace mode 0 */
	flagtype s;		  /* bit 13: Supervisor or user privilege level */
	flagtype m;		  /* bit 12: Master or interrupt mode */

	flagtype x; /* bit 4: eXtend */
	flagtype n; /* bit 3: Negative */
	flagtype z; /* bit 2: Zero */
	flagtype v; /* bit 1: oVerflow */
	flagtype c; /* bit 0: Carry */

	uint32_t ArgKind;

	bool TracePending;
	bool ExternalInterruptPending;
	bool Stopped; /* by STOP, until the next exception */
	bool Halted;  /* until a reset: see m68k_waitForReset and TakeAddressError */
	uint8_t *fIPL;
#ifdef r_regs
	struct regstruct *save_regs;
#endif

	uint32_t usp;  /* User Stack Pointer */
	uint32_t isp;  /* Interrupt Stack Pointer */
	uint32_t msp;  /* Master Stack Pointer */
	uint32_t sfc;  /* Source Function Code register */
	uint32_t dfc;  /* Destination Function Code register */
	uint32_t vbr;  /* Vector Base Register */
	uint32_t cacr; /* Cache Control Register */
				   /*
					   bit 0 : Enable Cache
					   bit 1 : Freeze Cache
					   bit 2 : Clear Entry In Cache (write only)
					   bit 3 : Clear Cache (write only)
				   */
	uint32_t caar; /* Cache Address Register */

#define disp_table_sz (256 * 256)
	DecOpR disp_table[disp_table_sz];
} regs;

/* Cached pointer to MachineConfig for runtime CPU-feature checks.
   Set once in MINEM68K_Init(). */
static const MachineConfig *s_cpuConfig = nullptr;

/* Global instruction counter, and logging window [g_logStart, g_logEnd). */
InstructionCount g_instructionCount = 0;
InstructionCount g_logStart = 0;
InstructionCount g_logEnd = 0;

static inline uint16_t CurrentOpcode()
{
	return static_cast<uint16_t>(regs.CurDecOp - regs.disp_table);
}

#define ui5r_MSBisSet(x) (((int32_t)(x)) < 0)

#define Bool2Bit(x) ((x) ? 1 : 0)


#ifdef r_regs
register struct regstruct *g_regs asm(r_regs);
#define V_regs (*g_regs)
#else
#define V_regs regs
#endif

#ifdef r_pc_p
register uint8_t *g_pc_p asm(r_pc_p);
#define V_pc_p g_pc_p
#else
#define V_pc_p V_regs.pc_p
#endif

#ifdef r_MaxCyclesToGo
register int32_t g_MaxCyclesToGo asm(r_MaxCyclesToGo);
#define V_MaxCyclesToGo g_MaxCyclesToGo
#else
#define V_MaxCyclesToGo V_regs.MaxCyclesToGo
#endif

#ifdef r_pc_pHi
register uint8_t *g_pc_pHi asm(r_pc_pHi);
#define V_pc_pHi g_pc_pHi
#else
#define V_pc_pHi V_regs.pc_pHi
#endif

#define ZFLG V_regs.z
#define NFLG V_regs.n
#define CFLG V_regs.c
#define VFLG V_regs.v
#define XFLG V_regs.x

#define m68k_dreg(num) (V_regs.regs[(num)])
#define m68k_areg(num) (V_regs.regs[(num) + 8])


#ifndef WantDumpTable
#define WantDumpTable 0
#endif

#if WantDumpTable
static uint32_t DumpTable[kNumIKinds];
#endif

/* Set once in MINEM68K_Init, as s_cpuConfig */
static bool s_is68030 = false;

static void Recalc_PC_Block();
static void NextPCBlock();
static uint32_t NextPCBlockReturnUi5r(uint32_t v);
static void CheckFetched();

static inline uint16_t nextiword()
/* NOT sign extended */
{
	uint16_t r = do_get_mem_word(V_pc_p);
	V_pc_p += 2;

	if (V_pc_p >= V_pc_pHi) [[unlikely]]
	{
		NextPCBlock();
	}

	return r;
}

static inline uint32_t nextiSByte()
{
	uint32_t r = static_cast<uint32_t>(static_cast<int8_t>(do_get_mem_byte(V_pc_p + 1)));
	V_pc_p += 2;

	if (V_pc_p >= V_pc_pHi) [[unlikely]]
	{
		return NextPCBlockReturnUi5r(r);
	}

	return r;
}

static inline uint32_t nextiSWord()
/* NOT sign extended */
{
	uint32_t r = static_cast<uint32_t>(static_cast<int16_t>(do_get_mem_word(V_pc_p)));
	V_pc_p += 2;

	if (V_pc_p >= V_pc_pHi) [[unlikely]]
	{
		return NextPCBlockReturnUi5r(r);
	}

	return r;
}

static uint32_t nextilong_ext();

static inline uint32_t nextilong()
{
	uint32_t r = do_get_mem_long(V_pc_p);
	V_pc_p += 4;

	/* could be two words in different blocks */
	if (V_pc_p >= V_pc_pHi) [[unlikely]]
	{
		r = nextilong_ext();
	}

	return r;
}

static inline void BackupPC()
{
	V_pc_p -= 2;

	if (V_pc_p < V_regs.pc_pLo) [[unlikely]]
	{
		Recalc_PC_Block();
	}
}

/*
	Bytes of the current instruction already fetched but not yet executed: 2
	while the debugger looks at it, 0 otherwise.
*/
static uint32_t s_fetchedBytes = 0;

/* The debugger changed the PC or memory: the fetched instruction is stale */
static bool s_refetch = false;

static inline uint32_t m68k_getpc()
{
	return V_regs.pc + (V_pc_p - V_regs.pc_pLo);
}

/* ── Address errors ─────────────────────────────────────

	A 68000 refuses words and longs at odd addresses, and a 68020 too when it
	fetches an instruction.  The error comes in the middle of an instruction:
	it is a C++ exception, which m68k_go_nCycles catches to start the handler.
*/

struct AddressError
{
	uint32_t addr;
	enum Kind
	{
		Read,
		Write,
		Jump
	} kind;
	bool instruction = true; /* false while handling another exception */
};

/* ── Bus errors ──────────────────────────────────────────

	Of a 68030, when its MMU refuses an access, or nothing answers.  The same way.
	See m68k_030.h.
*/

struct AccessFault
{
	uint32_t addr;
	uint8_t size;
	bool isWrite;
	bool isFetch; /* of an instruction */
	uint8_t functionCode;
	uint32_t data; /* that it wanted to write */
};

/* The CPU is running, and not reading or writing for the emulator or the debugger */
static bool s_cpuAccess = false;

/* A command of the Mac to the host is running, and can stop at a page that isn't in memory */
static bool s_isHostCommand = false;

/* The emulator reads or writes for itself: no watchpoint should see it */
static bool s_isUnwatched = false;

static uint32_t s_instructionPC = 0;

/* The PC changed other than by going to the next instruction, or the status register
   changed. For the trace of a 68020, T0. */
static bool s_flowChanged = false;

/* While one lives, memory is accessed for the host: any address will do */
class HostAccess
{
public:
	~HostAccess() { s_cpuAccess = saved_; }

private:
	const bool saved_ = std::exchange(s_cpuAccess, false);
};

/* Only the slow paths call this: SetUpMATC callers keep odd addresses out of the
   fast one */
static void CheckOddData(uint32_t addr, AddressError::Kind kind)
{
	if (s_cpuAccess && !s_cpuConfig->has68020()) throw AddressError{addr, kind};
}

/* Before the PC changes: the 68000 saves the one it had */
static inline void CheckJump(uint32_t newpc)
{
	if ((newpc & 1) != 0 && s_cpuAccess) [[unlikely]]
		throw AddressError{newpc, AddressError::Jump};
}

/* Forward declaration — defined later but needed by the StateRecorder hook in the main loop */
static uint16_t m68k_getSR();

static void DoCodeTst();
static void DoCodeCmpB();
static void DoCodeCmpW();
static void DoCodeCmpL();
static void DoCodeBccB();
static void DoCodeBccW();
static void DoCodeBraB();
static void DoCodeBraW();
static void DoCodeDBcc();
static void DoCodeDBF();
static void DoCodeSwap();
static void DoCodeMoveL();
static void DoCodeMoveW();
static void DoCodeMoveB();
static void DoCodeMoveA();
static void DoCodeMoveQ();
static void DoCodeAddB();
static void DoCodeAddW();
static void DoCodeAddL();
static void DoCodeSubB();
static void DoCodeSubW();
static void DoCodeSubL();
static void DoCodeLea();
static void DoCodePEA();
static void DoCodeA();
static void DoCodeBsrB();
static void DoCodeBsrW();
static void DoCodeJsr();
static void DoCodeLinkA6();
static void DoCodeMOVEMRmML();
static void DoCodeMOVEMApRL();
static void DoCodeUnlkA6();
static void DoCodeRts();
static void DoCodeJmp();
static void DoCodeClr();
static void DoCodeAddA();
static void DoCodeSubA();
static void DoCodeCmpA();
static void DoCodeAddXB();
static void DoCodeAddXW();
static void DoCodeAddXL();
static void DoCodeSubXB();
static void DoCodeSubXW();
static void DoCodeSubXL();
static void DoCodeAslB();
static void DoCodeAslW();
static void DoCodeAslL();
static void DoCodeAsrB();
static void DoCodeAsrW();
static void DoCodeAsrL();
static void DoCodeLslB();
static void DoCodeLslW();
static void DoCodeLslL();
static void DoCodeLsrB();
static void DoCodeLsrW();
static void DoCodeLsrL();
static void DoCodeRxlB();
static void DoCodeRxlW();
static void DoCodeRxlL();
static void DoCodeRxrB();
static void DoCodeRxrW();
static void DoCodeRxrL();
static void DoCodeRolB();
static void DoCodeRolW();
static void DoCodeRolL();
static void DoCodeRorB();
static void DoCodeRorW();
static void DoCodeRorL();
static void DoCodeBTstB();
static void DoCodeBChgB();
static void DoCodeBClrB();
static void DoCodeBSetB();
static void DoCodeBTstL();
static void DoCodeBChgL();
static void DoCodeBClrL();
static void DoCodeBSetL();
static void DoCodeAnd();
static void DoCodeOr();
static void DoCodeEor();
static void DoCodeNot();
static void DoCodeScc();
static void DoCodeNegXB();
static void DoCodeNegXW();
static void DoCodeNegXL();
static void DoCodeNegB();
static void DoCodeNegW();
static void DoCodeNegL();
static void DoCodeEXTW();
static void DoCodeEXTL();
static void DoCodeMulU();
static void DoCodeMulS();
static void DoCodeDivU();
static void DoCodeDivS();
static void DoCodeExg();
static void DoCodeMoveEaCR();
static void DoCodeMoveSREa();
static void DoCodeMoveEaSR();
static void DoCodeOrISR();
static void DoCodeAndISR();
static void DoCodeEorISR();
static void DoCodeOrICCR();
static void DoCodeAndICCR();
static void DoCodeEorICCR();
static void DoCodeMOVEMApRW();
static void DoCodeMOVEMRmMW();
static void DoCodeMOVEMrmW();
static void DoCodeMOVEMrmL();
static void DoCodeMOVEMmrW();
static void DoCodeMOVEMmrL();
static void DoCodeAbcd();
static void DoCodeSbcd();
static void DoCodeNbcd();
static void DoCodeRte();
static void DoCodeNop();
static void DoCodeMoveP0();
static void DoCodeMoveP1();
static void DoCodeMoveP2();
static void DoCodeMoveP3();
static void op_illg();
static void DoCodeChk();
static void DoCodeTrap();
static void DoCodeTrapV();
static void DoCodeRtr();
static void DoCodeLink();
static void DoCodeUnlk();
static void DoCodeMoveRUSP();
static void DoCodeMoveUSPR();
static void DoCodeTas();
static void DoCodeFdefault();
static void DoCodeStop();
static void DoCodeReset();

static void DoCodeCallMorRtm();
static void DoCodeBraL();
static void DoCodeBccL();
static void DoCodeBsrL();
static void DoCodeEXTBL();
static void DoCodeTRAPcc();
static void DoCodeBkpt();
static void DoCodeDivL();
static void DoCodeMulL();
static void DoCodeRtd();
static void DoCodeMoveCCREa();
static void DoMoveFromControl();
static void DoMoveToControl();
static void DoCodeLinkL();
static void DoCodePack();
static void DoCodeUnpk();
static void DoCHK2orCMP2();
static void DoCAS2();
static void DoCAS();
static void DoMOVES();
static void DoBitField();

static void DoCodeMMU();

static void DoCodeFPU_md60();
static void DoCodeFPU_DBcc();
static void DoCodeFPU_Trapcc();
static void DoCodeFPU_Scc();
static void DoCodeFPU_FBccW();
static void DoCodeFPU_FBccL();
static void DoCodeFPU_Save();
static void DoCodeFPU_Restore();
static void DoCodeFPU_dflt();

typedef void (*func_pointer_t)();

static const func_pointer_t OpDispatch[kNumIKinds + 1] = {DoCodeTst /* kIKindTst */,
														  DoCodeCmpB /* kIKindCmpB */,
														  DoCodeCmpW /* kIKindCmpW */,
														  DoCodeCmpL /* kIKindCmpL */,
														  DoCodeBccB /* kIKindBccB */,
														  DoCodeBccW /* kIKindBccW */,
														  DoCodeBraB /* kIKindBraB */,
														  DoCodeBraW /* kIKindBraW */,
														  DoCodeDBcc /* kIKindDBcc */,
														  DoCodeDBF /* kIKindDBF */,
														  DoCodeSwap /* kIKindSwap */,
														  DoCodeMoveL /* kIKindMoveL */,
														  DoCodeMoveW /* kIKindMoveW */,
														  DoCodeMoveB /* kIKindMoveB */,
														  DoCodeMoveA /* kIKindMoveAL */,
														  DoCodeMoveA /* kIKindMoveAW */,
														  DoCodeMoveQ /* kIKindMoveQ */,
														  DoCodeAddB /* kIKindAddB */,
														  DoCodeAddW /* kIKindAddW */,
														  DoCodeAddL /* kIKindAddL */,
														  DoCodeSubB /* kIKindSubB */,
														  DoCodeSubW /* kIKindSubW */,
														  DoCodeSubL /* kIKindSubL */,
														  DoCodeLea /* kIKindLea */,
														  DoCodePEA /* kIKindPEA */,
														  DoCodeA /* kIKindA */,
														  DoCodeBsrB /* kIKindBsrB */,
														  DoCodeBsrW /* kIKindBsrW */,
														  DoCodeJsr /* kIKindJsr */,
														  DoCodeLinkA6 /* kIKindLinkA6 */,
														  DoCodeMOVEMRmML /* kIKindMOVEMRmML */,
														  DoCodeMOVEMApRL /* kIKindMOVEMApRL */,
														  DoCodeUnlkA6 /* kIKindUnlkA6 */,
														  DoCodeRts /* kIKindRts */,
														  DoCodeJmp /* kIKindJmp */,
														  DoCodeClr /* kIKindClr */,
														  DoCodeAddA /* kIKindAddA */,
														  DoCodeAddA /* kIKindAddQA */,
														  DoCodeSubA /* kIKindSubA */,
														  DoCodeSubA /* kIKindSubQA */,
														  DoCodeCmpA /* kIKindCmpA */,
														  DoCodeAddXB /* kIKindAddXB */,
														  DoCodeAddXW /* kIKindAddXW */,
														  DoCodeAddXL /* kIKindAddXL */,
														  DoCodeSubXB /* kIKindSubXB */,
														  DoCodeSubXW /* kIKindSubXW */,
														  DoCodeSubXL /* kIKindSubXL */,
														  DoCodeAslB /* kIKindAslB */,
														  DoCodeAslW /* kIKindAslW */,
														  DoCodeAslL /* kIKindAslL */,
														  DoCodeAsrB /* kIKindAsrB */,
														  DoCodeAsrW /* kIKindAsrW */,
														  DoCodeAsrL /* kIKindAsrL */,
														  DoCodeLslB /* kIKindLslB */,
														  DoCodeLslW /* kIKindLslW */,
														  DoCodeLslL /* kIKindLslL */,
														  DoCodeLsrB /* kIKindLsrB */,
														  DoCodeLsrW /* kIKindLsrW */,
														  DoCodeLsrL /* kIKindLsrL */,
														  DoCodeRxlB /* kIKindRxlB */,
														  DoCodeRxlW /* kIKindRxlW */,
														  DoCodeRxlL /* kIKindRxlL */,
														  DoCodeRxrB /* kIKindRxrB */,
														  DoCodeRxrW /* kIKindRxrW */,
														  DoCodeRxrL /* kIKindRxrL */,
														  DoCodeRolB /* kIKindRolB */,
														  DoCodeRolW /* kIKindRolW */,
														  DoCodeRolL /* kIKindRolL */,
														  DoCodeRorB /* kIKindRorB */,
														  DoCodeRorW /* kIKindRorW */,
														  DoCodeRorL /* kIKindRorL */,
														  DoCodeBTstB /* kIKindBTstB */,
														  DoCodeBChgB /* kIKindBChgB */,
														  DoCodeBClrB /* kIKindBClrB */,
														  DoCodeBSetB /* kIKindBSetB */,
														  DoCodeBTstL /* kIKindBTstL */,
														  DoCodeBChgL /* kIKindBChgL */,
														  DoCodeBClrL /* kIKindBClrL */,
														  DoCodeBSetL /* kIKindBSetL */,
														  DoCodeAnd /* kIKindAndI */,
														  DoCodeAnd /* kIKindAndEaD */,
														  DoCodeAnd /* kIKindAndDEa */,
														  DoCodeOr /* kIKindOrI */,
														  DoCodeOr /* kIKindOrDEa */,
														  DoCodeOr /* kIKindOrEaD */,
														  DoCodeEor /* kIKindEor */,
														  DoCodeEor /* kIKindEorI */,
														  DoCodeNot /* kIKindNot */,
														  DoCodeScc /* kIKindScc */,
														  DoCodeNegXB /* kIKindNegXB */,
														  DoCodeNegXW /* kIKindNegXW */,
														  DoCodeNegXL /* kIKindNegXL */,
														  DoCodeNegB /* kIKindNegB */,
														  DoCodeNegW /* kIKindNegW */,
														  DoCodeNegL /* kIKindNegL */,
														  DoCodeEXTW /* kIKindEXTW */,
														  DoCodeEXTL /* kIKindEXTL */,
														  DoCodeMulU /* kIKindMulU */,
														  DoCodeMulS /* kIKindMulS */,
														  DoCodeDivU /* kIKindDivU */,
														  DoCodeDivS /* kIKindDivS */,
														  DoCodeExg /* kIKindExg */,
														  DoCodeMoveEaCR /* kIKindMoveEaCCR */,
														  DoCodeMoveSREa /* kIKindMoveSREa */,
														  DoCodeMoveEaSR /* kIKindMoveEaSR */,
														  DoCodeOrISR /* kIKindOrISR */,
														  DoCodeAndISR /* kIKindAndISR */,
														  DoCodeEorISR /* kIKindEorISR */,
														  DoCodeOrICCR /* kIKindOrICCR */,
														  DoCodeAndICCR /* kIKindAndICCR */,
														  DoCodeEorICCR /* kIKindEorICCR */,
														  DoCodeMOVEMApRW /* kIKindMOVEMApRW */,
														  DoCodeMOVEMRmMW /* kIKindMOVEMRmMW */,
														  DoCodeMOVEMrmW /* kIKindMOVEMrmW */,
														  DoCodeMOVEMrmL /* kIKindMOVEMrmL */,
														  DoCodeMOVEMmrW /* kIKindMOVEMmrW */,
														  DoCodeMOVEMmrL /* kIKindMOVEMmrL */,
														  DoCodeAbcd /* kIKindAbcd */,
														  DoCodeSbcd /* kIKindSbcd */,
														  DoCodeNbcd /* kIKindNbcd */,
														  DoCodeRte /* kIKindRte */,
														  DoCodeNop /* kIKindNop */,
														  DoCodeMoveP0 /* kIKindMoveP0 */,
														  DoCodeMoveP1 /* kIKindMoveP1 */,
														  DoCodeMoveP2 /* kIKindMoveP2 */,
														  DoCodeMoveP3 /* kIKindMoveP3 */,
														  op_illg /* kIKindIllegal */,
														  DoCodeChk /* kIKindChkW */,
														  DoCodeTrap /* kIKindTrap */,
														  DoCodeTrapV /* kIKindTrapV */,
														  DoCodeRtr /* kIKindRtr */,
														  DoCodeLink /* kIKindLink */,
														  DoCodeUnlk /* kIKindUnlk */,
														  DoCodeMoveRUSP /* kIKindMoveRUSP */,
														  DoCodeMoveUSPR /* kIKindMoveUSPR */,
														  DoCodeTas /* kIKindTas */,
														  DoCodeFdefault /* kIKindFdflt */,
														  DoCodeStop /* kIKindStop */,
														  DoCodeReset /* kIKindReset */,

														  DoCodeCallMorRtm /* kIKindCallMorRtm */,
														  DoCodeBraL /* kIKindBraL */,
														  DoCodeBccL /* kIKindBccL */,
														  DoCodeBsrL /* kIKindBsrL */,
														  DoCodeEXTBL /* kIKindEXTBL */,
														  DoCodeTRAPcc /* kIKindTRAPcc */,
														  DoCodeChk /* kIKindChkL */,
														  DoCodeBkpt /* kIKindBkpt */,
														  DoCodeDivL /* kIKindDivL */,
														  DoCodeMulL /* kIKindMulL */,
														  DoCodeRtd /* kIKindRtd */,
														  DoCodeMoveCCREa /* kIKindMoveCCREa */,
														  DoMoveFromControl /* kIKindMoveCEa */,
														  DoMoveToControl /* kIKindMoveEaC */,
														  DoCodeLinkL /* kIKindLinkL */,
														  DoCodePack /* kIKindPack */,
														  DoCodeUnpk /* kIKindUnpk */,
														  DoCHK2orCMP2 /* kIKindCHK2orCMP2 */,
														  DoCAS2 /* kIKindCAS2 */,
														  DoCAS /* kIKindCAS */,
														  DoMOVES /* kIKindMoveS */,
														  DoBitField /* kIKindBitField */,
														  DoCodeMMU /* kIKindMMU */,
														  DoCodeFPU_md60 /* kIKindFPUmd60 */,
														  DoCodeFPU_DBcc /* kIKindFPUDBcc */,
														  DoCodeFPU_Trapcc /* kIKindFPUTrapcc */,
														  DoCodeFPU_Scc /* kIKindFPUScc */,
														  DoCodeFPU_FBccW /* kIKindFPUFBccW */,
														  DoCodeFPU_FBccL /* kIKindFPUFBccL */,
														  DoCodeFPU_Save /* kIKindFPUSave */,
														  DoCodeFPU_Restore /* kIKindFPURestore */,
														  DoCodeFPU_dflt /* kIKindFPUdflt */,

														  0};

#ifndef WantBreakPoint
#define WantBreakPoint 0
#endif

#if WantBreakPoint

#define BreakPointAddress 0xD198

static void BreakPointAction()
{
	dbglog_StartLine();
	dbglog_writeCStr("breakpoint A0=");
	dbglog_writeHex(m68k_areg(0));
	dbglog_writeCStr(" A1=");
	dbglog_writeHex(m68k_areg(1));
	dbglog_writeReturn();
}

#endif

static inline void DecodeNextInstruction(func_pointer_t *d, uint16_t *Cycles, DecOpYR *y)
{
	uint32_t opcode;
	DecOpR *p;
	uint16_t MainClas;

	opcode = nextiword();

	p = &V_regs.disp_table[opcode];

	V_regs.CurDecOp = p;
	MainClas = p->x.MainClas;
	*Cycles = p->x.Cycles;
	*y = p->y;
#if WantDumpTable
	DumpTable[MainClas]++;
#endif
	*d = OpDispatch[MainClas];
}

static inline void UnDecodeNextInstruction(uint16_t Cycles)
{
	V_MaxCyclesToGo += Cycles;

	BackupPC();

#if WantDumpTable
	{
		uint32_t opcode = do_get_mem_word(V_pc_p);
		DecOpR *p = &V_regs.disp_table[opcode];
		uint16_t MainClas = p->x.MainClas;

		DumpTable[MainClas]--;
	}
#endif
}

/* The log, the tests and the debugger, once the opcode is fetched.  True if the debugger changed
   the PC or the instruction. */
[[gnu::always_inline]] static inline bool BeforeInstruction()
{
	/* Log instructions in [g_logStart, g_logEnd) to stderr */
	{
		uint32_t pc = m68k_getpc() - 2;
		if (g_logEnd > 0)
		{
			if (g_instructionCount >= g_logStart && g_instructionCount < g_logEnd)
			{
				uint16_t opcode = static_cast<uint16_t>(V_regs.CurDecOp - V_regs.disp_table);
				std::fprintf(
					stdout,
					"%" PRIu64
					" %08X: %04X c=%d D=%08X %08X %08X %08X %08X %08X %08X %08X A=%08X %08X "
					"%08X %08X %08X %08X %08X %08X\n",
					g_instructionCount, (unsigned int)pc, (unsigned int)opcode,
					(int)V_MaxCyclesToGo, (unsigned)m68k_dreg(0), (unsigned)m68k_dreg(1),
					(unsigned)m68k_dreg(2), (unsigned)m68k_dreg(3), (unsigned)m68k_dreg(4),
					(unsigned)m68k_dreg(5), (unsigned)m68k_dreg(6), (unsigned)m68k_dreg(7),
					(unsigned)m68k_areg(0), (unsigned)m68k_areg(1), (unsigned)m68k_areg(2),
					(unsigned)m68k_areg(3), (unsigned)m68k_areg(4), (unsigned)m68k_areg(5),
					(unsigned)m68k_areg(6), (unsigned)m68k_areg(7));
				std::fflush(stdout);
			}
			if (g_instructionCount == g_logEnd)
			{
				std::exit(0);
			}
		}

		/* StateRecorder hook */
		if (g_recorder.active())
		{
			uint16_t sr = m68k_getSR();
			uint32_t dregs[8] = {m68k_dreg(0), m68k_dreg(1), m68k_dreg(2), m68k_dreg(3),
								 m68k_dreg(4), m68k_dreg(5), m68k_dreg(6), m68k_dreg(7)};
			uint32_t aregs[8] = {m68k_areg(0), m68k_areg(1), m68k_areg(2), m68k_areg(3),
								 m68k_areg(4), m68k_areg(5), m68k_areg(6), m68k_areg(7)};
			g_recorder.cpu(g_instructionCount, pc, sr, dregs, aregs);
		}

		g_instructionCount++;

		if (g_tracer.active())
		{
			g_tracer.checkReturn(m68k_getpc() - 2);
		}
	}

	{
		uint32_t pc = m68k_getpc() - 2;
		DisasmOneOrSave(pc);
#if WantBreakPoint
		if (BreakPointAddress == pc)
		{
			BreakPointAction();
		}
#endif

		/* Debugger per-instruction hook */
		if (g_debuggerActive)
		{
			s_fetchedBytes = 2;
			Debugger::instance()->instructionHook(pc);
			s_fetchedBytes = 0;
			if (!s_refetch) [[likely]]
				return false;
			s_refetch = false;
			return true;
		}
	}
	return false;
}

static void m68k_go_MaxCycles()
{
	uint16_t Cycles;
	DecOpYR y;
	func_pointer_t d;

	/*
		Main loop of emulator.

		Always execute at least one instruction,
		even if V_regs.MaxInstructionsToGo == 0.
		Needed for trace flag to work.
	*/

	DecodeNextInstruction(&d, &Cycles, &y);

	V_MaxCyclesToGo -= Cycles;

	do
	{
		V_regs.CurDecOpY = y;

		if (BeforeInstruction()) [[unlikely]]
		{
			UnDecodeNextInstruction(Cycles);
			DecodeNextInstruction(&d, &Cycles, &y);
			V_MaxCyclesToGo -= Cycles;
			V_regs.CurDecOpY = y;
		}

		s_instructionPC = m68k_getpc() - 2;
		d();

		DecodeNextInstruction(&d, &Cycles, &y);

	} while (((int32_t)(V_MaxCyclesToGo -= Cycles)) > 0);

	/* abort instruction that have started to decode */

	UnDecodeNextInstruction(Cycles);
}

static uint32_t get_byte_ext(uint32_t addr);

static uint32_t get_byte(uint32_t addr)
{
	uint8_t *m = (addr & V_regs.MATCrdB.usemask) + V_regs.MATCrdB.usebase;

	if ((addr & V_regs.MATCrdB.cmpmask) == V_regs.MATCrdB.cmpvalu)
	{
		return static_cast<uint32_t>(static_cast<int8_t>(*m));
	}
	else
	{
		return get_byte_ext(addr);
	}
}

static void put_byte_ext(uint32_t addr, uint32_t b);

static void put_byte(uint32_t addr, uint32_t b)
{
	uint8_t *m = (addr & V_regs.MATCwrB.usemask) + V_regs.MATCwrB.usebase;
	if ((addr & V_regs.MATCwrB.cmpmask) == V_regs.MATCwrB.cmpvalu)
	{
		*m = b;
	}
	else
	{
		put_byte_ext(addr, b);
	}
}

static uint32_t get_word_ext(uint32_t addr);

static uint32_t get_word(uint32_t addr)
{
	uint8_t *m = (addr & V_regs.MATCrdW.usemask) + V_regs.MATCrdW.usebase;
	if ((addr & V_regs.MATCrdW.cmpmask) == V_regs.MATCrdW.cmpvalu)
	{
		return static_cast<uint32_t>(static_cast<int16_t>(do_get_mem_word(m)));
	}
	else
	{
		return get_word_ext(addr);
	}
}

static void put_word_ext(uint32_t addr, uint32_t w);

static void put_word(uint32_t addr, uint32_t w)
{
	uint8_t *m = (addr & V_regs.MATCwrW.usemask) + V_regs.MATCwrW.usebase;
	if ((addr & V_regs.MATCwrW.cmpmask) == V_regs.MATCwrW.cmpvalu)
	{
		do_put_mem_word(m, w);
	}
	else
	{
		put_word_ext(addr, w);
	}
}

static uint32_t get_long_misaligned_ext(uint32_t addr);

static uint32_t get_long_misaligned(uint32_t addr)
{
	uint32_t addr2 = addr + 2;
	uint8_t *m = (addr & V_regs.MATCrdW.usemask) + V_regs.MATCrdW.usebase;
	uint8_t *m2 = (addr2 & V_regs.MATCrdW.usemask) + V_regs.MATCrdW.usebase;
	if (((addr & V_regs.MATCrdW.cmpmask) == V_regs.MATCrdW.cmpvalu) &&
		((addr2 & V_regs.MATCrdW.cmpmask) == V_regs.MATCrdW.cmpvalu))
	{
		uint32_t hi = do_get_mem_word(m);
		uint32_t lo = do_get_mem_word(m2);
		uint32_t Data = ((hi << 16) & 0xFFFF0000) | (lo & 0x0000FFFF);

		return static_cast<uint32_t>(Data);
	}
	else
	{
		return get_long_misaligned_ext(addr);
	}
}

#define get_long get_long_misaligned

static void put_long_misaligned_ext(uint32_t addr, uint32_t l);

static void put_long_misaligned(uint32_t addr, uint32_t l)
{
	uint32_t addr2 = addr + 2;
	uint8_t *m = (addr & V_regs.MATCwrW.usemask) + V_regs.MATCwrW.usebase;
	uint8_t *m2 = (addr2 & V_regs.MATCwrW.usemask) + V_regs.MATCwrW.usebase;
	if (((addr & V_regs.MATCwrW.cmpmask) == V_regs.MATCwrW.cmpvalu) &&
		((addr2 & V_regs.MATCwrW.cmpmask) == V_regs.MATCwrW.cmpvalu))
	{
		do_put_mem_word(m, l >> 16);
		do_put_mem_word(m2, l);
	}
	else
	{
		put_long_misaligned_ext(addr, l);
	}
}

#define put_long put_long_misaligned

/* An operand's address is being read, and not yet the operand: only for a 68030 */
static bool s_isReadingPointer = false;

/* Of a memory indirect address */
static uint32_t ReadPointer(uint32_t addr)
{
	if (!s_is68030) return get_long(addr);
	s_isReadingPointer = true;
	const uint32_t v = get_long(addr);
	s_isReadingPointer = false;
	return v;
}

static uint32_t get_disp_ea(uint32_t base)
{
	uint16_t dp = nextiword();
	int regno = (dp >> 12) & 0x0F;
	int32_t regd = V_regs.regs[regno];
	if ((dp & 0x0800) == 0)
	{
		regd = (int32_t)(int16_t)regd;
	}
	if (s_cpuConfig->has68020())
	{
		regd <<= (dp >> 9) & 3;
		if (dp & 0x0100)
		{
			if ((dp & 0x80) != 0)
			{
				base = 0;
				/* ReportAbnormal("Extension Word: suppress base"); */
				/* used by Sys 7.5.5 boot */
			}
			if ((dp & 0x40) != 0)
			{
				regd = 0;
				/* ReportAbnormal("Extension Word: suppress regd"); */
				/* used by Mac II boot */
			}

			switch ((dp >> 4) & 0x03)
			{
				case 0:
					/* reserved */
					REPORT_ABNORMAL_ID(AbnormalID::kCPU_Extension_Word_dp_reserved,
									   "Extension Word: dp reserved");
					break;
				case 1:
					/* no displacement */
					/* ReportAbnormal("Extension Word: no displacement"); */
					/* used by Sys 7.5.5 boot */
					break;
				case 2:
					base += nextiSWord();
					/*
						ReportAbnormal("Extension Word: word displacement");
					*/
					/* used by Sys 7.5.5 boot */
					break;
				case 3:
					base += nextilong();
					/*
						ReportAbnormal("Extension Word: long displacement");
					*/
					/* used by Mac II boot from system 6.0.8? */
					break;
			}

			if ((dp & 0x03) == 0)
			{
				base += regd;
				if ((dp & 0x04) != 0)
				{
					REPORT_ABNORMAL_ID(AbnormalID::kCPU_Extension_Word_reserved_dp_form,
									   "Extension Word: reserved dp form");
				}
				/* ReportAbnormal("Extension Word: noindex"); */
				/* used by Sys 7.5.5 boot */
			}
			else
			{
				if ((dp & 0x04) != 0)
				{
					base = ReadPointer(base);
					base += regd;
					/* ReportAbnormal("Extension Word: postindex"); */
					/* used by Sys 7.5.5 boot */
				}
				else
				{
					base += regd;
					base = ReadPointer(base);
					/* ReportAbnormal("Extension Word: preindex"); */
					/* used by Sys 7.5.5 boot */
				}
				switch (dp & 0x03)
				{
					case 1:
						/* null outer displacement */
						/*
							ReportAbnormal(
								"Extension Word: null outer displacement");
						*/
						/* used by Sys 7.5.5 boot */
						break;
					case 2:
						base += nextiSWord();
						/*
							ReportAbnormal(
								"Extension Word: word outer displacement");
						*/
						/* used by Mac II boot from system 6.0.8? */
						break;
					case 3:
						base += nextilong();
						/*
							ReportAbnormal(
								"Extension Word: long outer displacement");
						*/
						/* used by Mac II boot from system 6.0.8? */
						break;
				}
			}

			return base;
		}
	}
	return base + (int8_t)(dp) + regd;
}

static uint32_t DecodeAddr_Indirect(uint8_t ArgDat)
{
	return V_regs.regs[ArgDat];
}

static uint32_t DecodeAddr_APosIncB(uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];
	uint32_t a = *p;

	*p = a + 1;

	return a;
}

static uint32_t DecodeAddr_APosIncW(uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];
	uint32_t a = *p;

	*p = a + 2;

	return a;
}

static uint32_t DecodeAddr_APosIncL(uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];
	uint32_t a = *p;

	*p = a + 4;

	return a;
}

static uint32_t DecodeAddr_APreDecB(uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];
	uint32_t a = *p - 1;

	*p = a;

	return a;
}

static uint32_t DecodeAddr_APreDecW(uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];
	uint32_t a = *p - 2;

	*p = a;

	return a;
}

static uint32_t DecodeAddr_APreDecL(uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];
	uint32_t a = *p - 4;

	*p = a;

	return a;
}

static uint32_t DecodeAddr_ADisp(uint8_t ArgDat)
{
	return V_regs.regs[ArgDat] + nextiSWord();
}

static uint32_t DecodeAddr_AIndex(uint8_t ArgDat)
{
	return get_disp_ea(V_regs.regs[ArgDat]);
}

static uint32_t DecodeAddr_AbsW(uint8_t ArgDat)
{
	UNUSED(ArgDat);
	return nextiSWord();
}

static uint32_t DecodeAddr_AbsL(uint8_t ArgDat)
{
	UNUSED(ArgDat);
	return nextilong();
}

static uint32_t DecodeAddr_PCDisp(uint8_t ArgDat)
{
	uint32_t pc = m68k_getpc();

	UNUSED(ArgDat);
	return pc + nextiSWord();
}

static uint32_t DecodeAddr_PCIndex(uint8_t ArgDat)
{
	UNUSED(ArgDat);
	return get_disp_ea(m68k_getpc());
}

typedef uint32_t (*DecodeAddrP)(uint8_t ArgDat);

static const DecodeAddrP DecodeAddrDispatch[kNumAMds] = {
	(DecodeAddrP) nullptr /* kAMdRegB */,	 (DecodeAddrP) nullptr /* kAMdRegW */,
	(DecodeAddrP) nullptr /* kAMdRegL */,	 DecodeAddr_Indirect /* kAMdIndirectB */,
	DecodeAddr_Indirect /* kAMdIndirectW */, DecodeAddr_Indirect /* kAMdIndirectL */,
	DecodeAddr_APosIncB /* kAMdAPosIncB */,	 DecodeAddr_APosIncW /* kAMdAPosIncW */,
	DecodeAddr_APosIncL /* kAMdAPosIncL */,	 DecodeAddr_APosIncW /* kAMdAPosInc7B */,
	DecodeAddr_APreDecB /* kAMdAPreDecB */,	 DecodeAddr_APreDecW /* kAMdAPreDecW */,
	DecodeAddr_APreDecL /* kAMdAPreDecL */,	 DecodeAddr_APreDecW /* kAMdAPreDec7B */,
	DecodeAddr_ADisp /* kAMdADispB */,		 DecodeAddr_ADisp /* kAMdADispW */,
	DecodeAddr_ADisp /* kAMdADispL */,		 DecodeAddr_AIndex /* kAMdAIndexB */,
	DecodeAddr_AIndex /* kAMdAIndexW */,	 DecodeAddr_AIndex /* kAMdAIndexL */,
	DecodeAddr_AbsW /* kAMdAbsWB */,		 DecodeAddr_AbsW /* kAMdAbsWW */,
	DecodeAddr_AbsW /* kAMdAbsWL */,		 DecodeAddr_AbsL /* kAMdAbsLB */,
	DecodeAddr_AbsL /* kAMdAbsLW */,		 DecodeAddr_AbsL /* kAMdAbsLL */,
	DecodeAddr_PCDisp /* kAMdPCDispB */,	 DecodeAddr_PCDisp /* kAMdPCDispW */,
	DecodeAddr_PCDisp /* kAMdPCDispL */,	 DecodeAddr_PCIndex /* kAMdPCIndexB */,
	DecodeAddr_PCIndex /* kAMdPCIndexW */,	 DecodeAddr_PCIndex /* kAMdPCIndexL */,
	(DecodeAddrP) nullptr /* kAMdImmedB */,	 (DecodeAddrP) nullptr /* kAMdImmedW */,
	(DecodeAddrP) nullptr /* kAMdImmedL */,	 (DecodeAddrP) nullptr /* kAMdDat4 */
};

static inline uint32_t DecodeAddrSrcDst(DecArgR *f)
{
	return (DecodeAddrDispatch[f->AMd])(f->ArgDat);
}

static uint32_t DecodeGetSrcDst_RegB(uint8_t ArgDat)
{
	return static_cast<uint32_t>(static_cast<int8_t>(V_regs.regs[ArgDat]));
}

static uint32_t DecodeGetSrcDst_RegW(uint8_t ArgDat)
{
	return static_cast<uint32_t>(static_cast<int16_t>(V_regs.regs[ArgDat]));
}

static uint32_t DecodeGetSrcDst_RegL(uint8_t ArgDat)
{
	return static_cast<uint32_t>(V_regs.regs[ArgDat]);
}

static uint32_t DecodeGetSrcDst_IndirectB(uint8_t ArgDat)
{
	return get_byte(V_regs.regs[ArgDat]);
}

static uint32_t DecodeGetSrcDst_IndirectW(uint8_t ArgDat)
{
	return get_word(V_regs.regs[ArgDat]);
}

static uint32_t DecodeGetSrcDst_IndirectL(uint8_t ArgDat)
{
	return get_long(V_regs.regs[ArgDat]);
}

static uint32_t DecodeGetSrcDst_APosIncB(uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];
	uint32_t a = *p;

	*p = a + 1;

	return get_byte(a);
}

static uint32_t DecodeGetSrcDst_APosIncW(uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];
	uint32_t a = *p;

	*p = a + 2;

	return get_word(a);
}

static uint32_t DecodeGetSrcDst_APosIncL(uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];
	uint32_t a = *p;

	*p = a + 4;

	return get_long(a);
}

static uint32_t DecodeGetSrcDst_APosInc7B(uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];
	uint32_t a = *p;

	*p = a + 2;

	return get_byte(a);
}

static uint32_t DecodeGetSrcDst_APreDecB(uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];
	uint32_t a = *p - 1;

	*p = a;

	return get_byte(a);
}

static uint32_t DecodeGetSrcDst_APreDecW(uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];
	uint32_t a = *p - 2;

	*p = a;

	return get_word(a);
}

static uint32_t DecodeGetSrcDst_APreDecL(uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];
	uint32_t a = *p - 4;

	*p = a;

	return get_long(a);
}

static uint32_t DecodeGetSrcDst_APreDec7B(uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];
	uint32_t a = *p - 2;

	*p = a;

	return get_byte(a);
}

static uint32_t DecodeGetSrcDst_ADispB(uint8_t ArgDat)
{
	return get_byte(DecodeAddr_ADisp(ArgDat));
}

static uint32_t DecodeGetSrcDst_ADispW(uint8_t ArgDat)
{
	return get_word(DecodeAddr_ADisp(ArgDat));
}

static uint32_t DecodeGetSrcDst_ADispL(uint8_t ArgDat)
{
	return get_long(DecodeAddr_ADisp(ArgDat));
}

static uint32_t DecodeGetSrcDst_AIndexB(uint8_t ArgDat)
{
	return get_byte(get_disp_ea(V_regs.regs[ArgDat]));
}

static uint32_t DecodeGetSrcDst_AIndexW(uint8_t ArgDat)
{
	return get_word(get_disp_ea(V_regs.regs[ArgDat]));
}

static uint32_t DecodeGetSrcDst_AIndexL(uint8_t ArgDat)
{
	return get_long(get_disp_ea(V_regs.regs[ArgDat]));
}

static uint32_t DecodeGetSrcDst_AbsWB(uint8_t ArgDat)
{
	return get_byte(DecodeAddr_AbsW(ArgDat));
}

static uint32_t DecodeGetSrcDst_AbsWW(uint8_t ArgDat)
{
	return get_word(DecodeAddr_AbsW(ArgDat));
}

static uint32_t DecodeGetSrcDst_AbsWL(uint8_t ArgDat)
{
	return get_long(DecodeAddr_AbsW(ArgDat));
}

static uint32_t DecodeGetSrcDst_AbsLB(uint8_t ArgDat)
{
	return get_byte(DecodeAddr_AbsL(ArgDat));
}

static uint32_t DecodeGetSrcDst_AbsLW(uint8_t ArgDat)
{
	return get_word(DecodeAddr_AbsL(ArgDat));
}

static uint32_t DecodeGetSrcDst_AbsLL(uint8_t ArgDat)
{
	return get_long(DecodeAddr_AbsL(ArgDat));
}

static uint32_t DecodeGetSrcDst_PCDispB(uint8_t ArgDat)
{
	return get_byte(DecodeAddr_PCDisp(ArgDat));
}

static uint32_t DecodeGetSrcDst_PCDispW(uint8_t ArgDat)
{
	return get_word(DecodeAddr_PCDisp(ArgDat));
}

static uint32_t DecodeGetSrcDst_PCDispL(uint8_t ArgDat)
{
	return get_long(DecodeAddr_PCDisp(ArgDat));
}

static uint32_t DecodeGetSrcDst_PCIndexB(uint8_t ArgDat)
{
	return get_byte(DecodeAddr_PCIndex(ArgDat));
}

static uint32_t DecodeGetSrcDst_PCIndexW(uint8_t ArgDat)
{
	return get_word(DecodeAddr_PCIndex(ArgDat));
}

static uint32_t DecodeGetSrcDst_PCIndexL(uint8_t ArgDat)
{
	return get_long(DecodeAddr_PCIndex(ArgDat));
}

static uint32_t DecodeGetSrcDst_ImmedB(uint8_t ArgDat)
{
	UNUSED(ArgDat);
	return nextiSByte();
}

static uint32_t DecodeGetSrcDst_ImmedW(uint8_t ArgDat)
{
	UNUSED(ArgDat);
	return nextiSWord();
}

static uint32_t DecodeGetSrcDst_ImmedL(uint8_t ArgDat)
{
	UNUSED(ArgDat);
	return static_cast<uint32_t>(nextilong());
}

static uint32_t DecodeGetSrcDst_Dat4(uint8_t ArgDat)
{
	return ArgDat;
}

typedef uint32_t (*DecodeGetSrcDstP)(uint8_t ArgDat);

static const DecodeGetSrcDstP DecodeGetSrcDstDispatch[kNumAMds] = {
	DecodeGetSrcDst_RegB /* kAMdRegB */,		   DecodeGetSrcDst_RegW /* kAMdRegW */,
	DecodeGetSrcDst_RegL /* kAMdRegL */,		   DecodeGetSrcDst_IndirectB /* kAMdIndirectB */,
	DecodeGetSrcDst_IndirectW /* kAMdIndirectW */, DecodeGetSrcDst_IndirectL /* kAMdIndirectL */,
	DecodeGetSrcDst_APosIncB /* kAMdAPosIncB */,   DecodeGetSrcDst_APosIncW /* kAMdAPosIncW */,
	DecodeGetSrcDst_APosIncL /* kAMdAPosIncL */,   DecodeGetSrcDst_APosInc7B /* kAMdAPosInc7B */,
	DecodeGetSrcDst_APreDecB /* kAMdAPreDecB */,   DecodeGetSrcDst_APreDecW /* kAMdAPreDecW */,
	DecodeGetSrcDst_APreDecL /* kAMdAPreDecL */,   DecodeGetSrcDst_APreDec7B /* kAMdAPreDec7B */,
	DecodeGetSrcDst_ADispB /* kAMdADispB */,	   DecodeGetSrcDst_ADispW /* kAMdADispW */,
	DecodeGetSrcDst_ADispL /* kAMdADispL */,	   DecodeGetSrcDst_AIndexB /* kAMdAIndexB */,
	DecodeGetSrcDst_AIndexW /* kAMdAIndexW */,	   DecodeGetSrcDst_AIndexL /* kAMdAIndexL */,
	DecodeGetSrcDst_AbsWB /* kAMdAbsWB */,		   DecodeGetSrcDst_AbsWW /* kAMdAbsWW */,
	DecodeGetSrcDst_AbsWL /* kAMdAbsWL */,		   DecodeGetSrcDst_AbsLB /* kAMdAbsLB */,
	DecodeGetSrcDst_AbsLW /* kAMdAbsLW */,		   DecodeGetSrcDst_AbsLL /* kAMdAbsLL */,
	DecodeGetSrcDst_PCDispB /* kAMdPCDispB */,	   DecodeGetSrcDst_PCDispW /* kAMdPCDispW */,
	DecodeGetSrcDst_PCDispL /* kAMdPCDispL */,	   DecodeGetSrcDst_PCIndexB /* kAMdPCIndexB */,
	DecodeGetSrcDst_PCIndexW /* kAMdPCIndexW */,   DecodeGetSrcDst_PCIndexL /* kAMdPCIndexL */,
	DecodeGetSrcDst_ImmedB /* kAMdImmedB */,	   DecodeGetSrcDst_ImmedW /* kAMdImmedW */,
	DecodeGetSrcDst_ImmedL /* kAMdImmedL */,	   DecodeGetSrcDst_Dat4 /* kAMdDat4 */
};

static inline uint32_t DecodeGetSrcDst(DecArgR *f)
{
	return (DecodeGetSrcDstDispatch[f->AMd])(f->ArgDat);
}

static void DecodeSetSrcDst_RegB(uint32_t v, uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];

	*p = (*p & ~0xff) | ((v) & 0xff);
}

static void DecodeSetSrcDst_RegW(uint32_t v, uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];

	*p = (*p & ~0xffff) | ((v) & 0xffff);
}

static void DecodeSetSrcDst_RegL(uint32_t v, uint8_t ArgDat)
{
	V_regs.regs[ArgDat] = v;
}

static void DecodeSetSrcDst_IndirectB(uint32_t v, uint8_t ArgDat)
{
	put_byte(V_regs.regs[ArgDat], v);
}

static void DecodeSetSrcDst_IndirectW(uint32_t v, uint8_t ArgDat)
{
	put_word(V_regs.regs[ArgDat], v);
}

static void DecodeSetSrcDst_IndirectL(uint32_t v, uint8_t ArgDat)
{
	put_long(V_regs.regs[ArgDat], v);
}

static void DecodeSetSrcDst_APosIncB(uint32_t v, uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];
	uint32_t a = *p;

	*p = a + 1;

	put_byte(a, v);
}

static void DecodeSetSrcDst_APosIncW(uint32_t v, uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];
	uint32_t a = *p;

	*p = a + 2;

	put_word(a, v);
}

static void DecodeSetSrcDst_APosIncL(uint32_t v, uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];
	uint32_t a = *p;

	*p = a + 4;

	put_long(a, v);
}

static void DecodeSetSrcDst_APosInc7B(uint32_t v, uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];
	uint32_t a = *p;

	*p = a + 2;

	put_byte(a, v);
}

static void DecodeSetSrcDst_APreDecB(uint32_t v, uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];
	uint32_t a = *p - 1;

	*p = a;

	put_byte(a, v);
}

static void DecodeSetSrcDst_APreDecW(uint32_t v, uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];
	uint32_t a = *p - 2;

	*p = a;

	put_word(a, v);
}

static void DecodeSetSrcDst_APreDecL(uint32_t v, uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];
	uint32_t a = *p - 4;

	*p = a;

	put_long(a, v);
}

static void DecodeSetSrcDst_APreDec7B(uint32_t v, uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];
	uint32_t a = *p - 2;

	*p = a;

	put_byte(a, v);
}

static void DecodeSetSrcDst_ADispB(uint32_t v, uint8_t ArgDat)
{
	put_byte(V_regs.regs[ArgDat] + nextiSWord(), v);
}

static void DecodeSetSrcDst_ADispW(uint32_t v, uint8_t ArgDat)
{
	put_word(V_regs.regs[ArgDat] + nextiSWord(), v);
}

static void DecodeSetSrcDst_ADispL(uint32_t v, uint8_t ArgDat)
{
	put_long(V_regs.regs[ArgDat] + nextiSWord(), v);
}

static void DecodeSetSrcDst_AIndexB(uint32_t v, uint8_t ArgDat)
{
	put_byte(get_disp_ea(V_regs.regs[ArgDat]), v);
}

static void DecodeSetSrcDst_AIndexW(uint32_t v, uint8_t ArgDat)
{
	put_word(get_disp_ea(V_regs.regs[ArgDat]), v);
}

static void DecodeSetSrcDst_AIndexL(uint32_t v, uint8_t ArgDat)
{
	put_long(get_disp_ea(V_regs.regs[ArgDat]), v);
}

static void DecodeSetSrcDst_AbsWB(uint32_t v, uint8_t ArgDat)
{
	put_byte(DecodeAddr_AbsW(ArgDat), v);
}

static void DecodeSetSrcDst_AbsWW(uint32_t v, uint8_t ArgDat)
{
	put_word(DecodeAddr_AbsW(ArgDat), v);
}

static void DecodeSetSrcDst_AbsWL(uint32_t v, uint8_t ArgDat)
{
	put_long(DecodeAddr_AbsW(ArgDat), v);
}

static void DecodeSetSrcDst_AbsLB(uint32_t v, uint8_t ArgDat)
{
	put_byte(DecodeAddr_AbsL(ArgDat), v);
}

static void DecodeSetSrcDst_AbsLW(uint32_t v, uint8_t ArgDat)
{
	put_word(DecodeAddr_AbsL(ArgDat), v);
}

static void DecodeSetSrcDst_AbsLL(uint32_t v, uint8_t ArgDat)
{
	put_long(DecodeAddr_AbsL(ArgDat), v);
}

static void DecodeSetSrcDst_PCDispB(uint32_t v, uint8_t ArgDat)
{
	put_byte(DecodeAddr_PCDisp(ArgDat), v);
}

static void DecodeSetSrcDst_PCDispW(uint32_t v, uint8_t ArgDat)
{
	put_word(DecodeAddr_PCDisp(ArgDat), v);
}

static void DecodeSetSrcDst_PCDispL(uint32_t v, uint8_t ArgDat)
{
	put_long(DecodeAddr_PCDisp(ArgDat), v);
}

static void DecodeSetSrcDst_PCIndexB(uint32_t v, uint8_t ArgDat)
{
	put_byte(DecodeAddr_PCIndex(ArgDat), v);
}

static void DecodeSetSrcDst_PCIndexW(uint32_t v, uint8_t ArgDat)
{
	put_word(DecodeAddr_PCIndex(ArgDat), v);
}

static void DecodeSetSrcDst_PCIndexL(uint32_t v, uint8_t ArgDat)
{
	put_long(DecodeAddr_PCIndex(ArgDat), v);
}

typedef void (*DecodeSetSrcDstP)(uint32_t v, uint8_t ArgDat);

static const DecodeSetSrcDstP DecodeSetSrcDstDispatch[kNumAMds] = {
	DecodeSetSrcDst_RegB /* kAMdRegB */,		   DecodeSetSrcDst_RegW /* kAMdRegW */,
	DecodeSetSrcDst_RegL /* kAMdRegL */,		   DecodeSetSrcDst_IndirectB /* kAMdIndirectB */,
	DecodeSetSrcDst_IndirectW /* kAMdIndirectW */, DecodeSetSrcDst_IndirectL /* kAMdIndirectL*/,
	DecodeSetSrcDst_APosIncB /* kAMdAPosIncB */,   DecodeSetSrcDst_APosIncW /* kAMdAPosIncW */,
	DecodeSetSrcDst_APosIncL /* kAMdAPosIncL */,   DecodeSetSrcDst_APosInc7B /* kAMdAPosInc7B */,
	DecodeSetSrcDst_APreDecB /* kAMdAPreDecB */,   DecodeSetSrcDst_APreDecW /* kAMdAPreDecW */,
	DecodeSetSrcDst_APreDecL /* kAMdAPreDecL */,   DecodeSetSrcDst_APreDec7B /* kAMdAPreDec7B */,
	DecodeSetSrcDst_ADispB /* kAMdADispB */,	   DecodeSetSrcDst_ADispW /* kAMdADispW */,
	DecodeSetSrcDst_ADispL /* kAMdADispL */,	   DecodeSetSrcDst_AIndexB /* kAMdAIndexB */,
	DecodeSetSrcDst_AIndexW /* kAMdAIndexW */,	   DecodeSetSrcDst_AIndexL /* kAMdAIndexL */,
	DecodeSetSrcDst_AbsWB /* kAMdAbsWB */,		   DecodeSetSrcDst_AbsWW /* kAMdAbsWW */,
	DecodeSetSrcDst_AbsWL /* kAMdAbsWL */,		   DecodeSetSrcDst_AbsLB /* kAMdAbsLB */,
	DecodeSetSrcDst_AbsLW /* kAMdAbsLW */,		   DecodeSetSrcDst_AbsLL /* kAMdAbsLL */,
	DecodeSetSrcDst_PCDispB /* kAMdPCDispB */,	   DecodeSetSrcDst_PCDispW /* kAMdPCDispW */,
	DecodeSetSrcDst_PCDispL /* kAMdPCDispL */,	   DecodeSetSrcDst_PCIndexB /* kAMdPCIndexB */,
	DecodeSetSrcDst_PCIndexW /* kAMdPCIndexW */,   DecodeSetSrcDst_PCIndexL /* kAMdPCIndexL */,
	(DecodeSetSrcDstP) nullptr /* kAMdImmedB */,   (DecodeSetSrcDstP) nullptr /* kAMdImmedW */,
	(DecodeSetSrcDstP) nullptr /* kAMdImmedL */,   (DecodeSetSrcDstP) nullptr /* kAMdDat4 */
};

static inline void DecodeSetSrcDst(uint32_t v, DecArgR *f)
{
	(DecodeSetSrcDstDispatch[f->AMd])(v, f->ArgDat);
}

static void ArgSetDstRegBValue(uint32_t v)
{
	uint32_t *p = V_regs.ArgAddr.rga;

	*p = (*p & ~0xff) | ((v) & 0xff);
}

static void ArgSetDstRegWValue(uint32_t v)
{
	uint32_t *p = V_regs.ArgAddr.rga;

	*p = (*p & ~0xffff) | ((v) & 0xffff);
}

static void ArgSetDstRegLValue(uint32_t v)
{
	uint32_t *p = V_regs.ArgAddr.rga;

	*p = v;
}

static void ArgSetDstMemBValue(uint32_t v)
{
	put_byte(V_regs.ArgAddr.mem, v);
}

static void ArgSetDstMemWValue(uint32_t v)
{
	put_word(V_regs.ArgAddr.mem, v);
}

static void ArgSetDstMemLValue(uint32_t v)
{
	put_long(V_regs.ArgAddr.mem, v);
}

static uint32_t DecodeGetSetSrcDst_RegB(uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];

	V_regs.ArgAddr.rga = p;
	V_regs.ArgSetDst = ArgSetDstRegBValue;

	return static_cast<uint32_t>(static_cast<int8_t>(*p));
}

static uint32_t DecodeGetSetSrcDst_RegW(uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];

	V_regs.ArgAddr.rga = p;
	V_regs.ArgSetDst = ArgSetDstRegWValue;

	return static_cast<uint32_t>(static_cast<int16_t>(*p));
}

static uint32_t DecodeGetSetSrcDst_RegL(uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];

	V_regs.ArgAddr.rga = p;
	V_regs.ArgSetDst = ArgSetDstRegLValue;

	return static_cast<uint32_t>(*p);
}

static uint32_t getarg_byte(uint32_t a)
{
	V_regs.ArgAddr.mem = a;
	V_regs.ArgSetDst = ArgSetDstMemBValue;

	return get_byte(a);
}

static uint32_t getarg_word(uint32_t a)
{
	V_regs.ArgAddr.mem = a;
	V_regs.ArgSetDst = ArgSetDstMemWValue;

	return get_word(a);
}

static uint32_t getarg_long(uint32_t a)
{
	V_regs.ArgAddr.mem = a;
	V_regs.ArgSetDst = ArgSetDstMemLValue;

	return get_long(a);
}

static uint32_t DecodeGetSetSrcDst_IndirectB(uint8_t ArgDat)
{
	return getarg_byte(V_regs.regs[ArgDat]);
}

static uint32_t DecodeGetSetSrcDst_IndirectW(uint8_t ArgDat)
{
	return getarg_word(V_regs.regs[ArgDat]);
}

static uint32_t DecodeGetSetSrcDst_IndirectL(uint8_t ArgDat)
{
	return getarg_long(V_regs.regs[ArgDat]);
}

static uint32_t DecodeGetSetSrcDst_APosIncB(uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];
	uint32_t a = *p;

	*p = a + 1;

	return getarg_byte(a);
}

static uint32_t DecodeGetSetSrcDst_APosIncW(uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];
	uint32_t a = *p;

	*p = a + 2;

	return getarg_word(a);
}

static uint32_t DecodeGetSetSrcDst_APosIncL(uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];
	uint32_t a = *p;

	*p = a + 4;

	return getarg_long(a);
}

static uint32_t DecodeGetSetSrcDst_APosInc7B(uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];
	uint32_t a = *p;

	*p = a + 2;

	return getarg_byte(a);
}

static uint32_t DecodeGetSetSrcDst_APreDecB(uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];
	uint32_t a = *p - 1;

	*p = a;

	return getarg_byte(a);
}

static uint32_t DecodeGetSetSrcDst_APreDecW(uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];
	uint32_t a = *p - 2;

	*p = a;

	return getarg_word(a);
}

static uint32_t DecodeGetSetSrcDst_APreDecL(uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];
	uint32_t a = *p - 4;

	*p = a;

	return getarg_long(a);
}

static uint32_t DecodeGetSetSrcDst_APreDec7B(uint8_t ArgDat)
{
	uint32_t *p = &V_regs.regs[ArgDat];
	uint32_t a = *p - 2;

	*p = a;

	return getarg_byte(a);
}

static uint32_t DecodeGetSetSrcDst_ADispB(uint8_t ArgDat)
{
	return getarg_byte(V_regs.regs[ArgDat] + nextiSWord());
}

static uint32_t DecodeGetSetSrcDst_ADispW(uint8_t ArgDat)
{
	return getarg_word(V_regs.regs[ArgDat] + nextiSWord());
}

static uint32_t DecodeGetSetSrcDst_ADispL(uint8_t ArgDat)
{
	return getarg_long(V_regs.regs[ArgDat] + nextiSWord());
}

static uint32_t DecodeGetSetSrcDst_AIndexB(uint8_t ArgDat)
{
	return getarg_byte(get_disp_ea(V_regs.regs[ArgDat]));
}

static uint32_t DecodeGetSetSrcDst_AIndexW(uint8_t ArgDat)
{
	return getarg_word(get_disp_ea(V_regs.regs[ArgDat]));
}

static uint32_t DecodeGetSetSrcDst_AIndexL(uint8_t ArgDat)
{
	return getarg_long(get_disp_ea(V_regs.regs[ArgDat]));
}

static uint32_t DecodeGetSetSrcDst_AbsWB(uint8_t ArgDat)
{
	return getarg_byte(DecodeAddr_AbsW(ArgDat));
}

static uint32_t DecodeGetSetSrcDst_AbsWW(uint8_t ArgDat)
{
	return getarg_word(DecodeAddr_AbsW(ArgDat));
}

static uint32_t DecodeGetSetSrcDst_AbsWL(uint8_t ArgDat)
{
	return getarg_long(DecodeAddr_AbsW(ArgDat));
}

static uint32_t DecodeGetSetSrcDst_AbsLB(uint8_t ArgDat)
{
	return getarg_byte(DecodeAddr_AbsL(ArgDat));
}

static uint32_t DecodeGetSetSrcDst_AbsLW(uint8_t ArgDat)
{
	return getarg_word(DecodeAddr_AbsL(ArgDat));
}

static uint32_t DecodeGetSetSrcDst_AbsLL(uint8_t ArgDat)
{
	return getarg_long(DecodeAddr_AbsL(ArgDat));
}

static uint32_t DecodeGetSetSrcDst_PCDispB(uint8_t ArgDat)
{
	return getarg_byte(DecodeAddr_PCDisp(ArgDat));
}

static uint32_t DecodeGetSetSrcDst_PCDispW(uint8_t ArgDat)
{
	return getarg_word(DecodeAddr_PCDisp(ArgDat));
}

static uint32_t DecodeGetSetSrcDst_PCDispL(uint8_t ArgDat)
{
	return getarg_long(DecodeAddr_PCDisp(ArgDat));
}

static uint32_t DecodeGetSetSrcDst_PCIndexB(uint8_t ArgDat)
{
	return getarg_byte(DecodeAddr_PCIndex(ArgDat));
}

static uint32_t DecodeGetSetSrcDst_PCIndexW(uint8_t ArgDat)
{
	return getarg_word(DecodeAddr_PCIndex(ArgDat));
}

static uint32_t DecodeGetSetSrcDst_PCIndexL(uint8_t ArgDat)
{
	return getarg_long(DecodeAddr_PCIndex(ArgDat));
}

typedef uint32_t (*DecodeGetSetSrcDstP)(uint8_t ArgDat);

static const DecodeGetSetSrcDstP DecodeGetSetSrcDstDispatch[kNumAMds] = {
	DecodeGetSetSrcDst_RegB /* kAMdRegB */,
	DecodeGetSetSrcDst_RegW /* kAMdRegW */,
	DecodeGetSetSrcDst_RegL /* kAMdRegL */,
	DecodeGetSetSrcDst_IndirectB /* kAMdIndirectB */,
	DecodeGetSetSrcDst_IndirectW /* kAMdIndirectW */,
	DecodeGetSetSrcDst_IndirectL /* kAMdIndirectL*/,
	DecodeGetSetSrcDst_APosIncB /* kAMdAPosIncB */,
	DecodeGetSetSrcDst_APosIncW /* kAMdAPosIncW */,
	DecodeGetSetSrcDst_APosIncL /* kAMdAPosIncL */,
	DecodeGetSetSrcDst_APosInc7B /* kAMdAPosInc7B */,
	DecodeGetSetSrcDst_APreDecB /* kAMdAPreDecB */,
	DecodeGetSetSrcDst_APreDecW /* kAMdAPreDecW */,
	DecodeGetSetSrcDst_APreDecL /* kAMdAPreDecL */,
	DecodeGetSetSrcDst_APreDec7B /* kAMdAPreDec7B */,
	DecodeGetSetSrcDst_ADispB /* kAMdADispB */,
	DecodeGetSetSrcDst_ADispW /* kAMdADispW */,
	DecodeGetSetSrcDst_ADispL /* kAMdADispL */,
	DecodeGetSetSrcDst_AIndexB /* kAMdAIndexB */,
	DecodeGetSetSrcDst_AIndexW /* kAMdAIndexW */,
	DecodeGetSetSrcDst_AIndexL /* kAMdAIndexL */,
	DecodeGetSetSrcDst_AbsWB /* kAMdAbsWB */,
	DecodeGetSetSrcDst_AbsWW /* kAMdAbsWW */,
	DecodeGetSetSrcDst_AbsWL /* kAMdAbsWL */,
	DecodeGetSetSrcDst_AbsLB /* kAMdAbsLB */,
	DecodeGetSetSrcDst_AbsLW /* kAMdAbsLW */,
	DecodeGetSetSrcDst_AbsLL /* kAMdAbsLL */,
	DecodeGetSetSrcDst_PCDispB /* kAMdPCDispB */,
	DecodeGetSetSrcDst_PCDispW /* kAMdPCDispW */,
	DecodeGetSetSrcDst_PCDispL /* kAMdPCDispL */,
	DecodeGetSetSrcDst_PCIndexB /* kAMdPCIndexB */,
	DecodeGetSetSrcDst_PCIndexW /* kAMdPCIndexW */,
	DecodeGetSetSrcDst_PCIndexL /* kAMdPCIndexL */,
	(DecodeGetSetSrcDstP) nullptr /* kAMdImmedB */,
	(DecodeGetSetSrcDstP) nullptr /* kAMdImmedW */,
	(DecodeGetSetSrcDstP) nullptr /* kAMdImmedL */,
	(DecodeGetSetSrcDstP) nullptr /* kAMdDat4 */
};

static inline uint32_t DecodeGetSetSrcDst(DecArgR *f)
{
	return (DecodeGetSetSrcDstDispatch[f->AMd])(f->ArgDat);
}


static inline uint32_t DecodeDst()
{
	return DecodeAddrSrcDst(&V_regs.CurDecOpY.v[1]);
}

static inline uint32_t DecodeGetSetDstValue()
{
	return DecodeGetSetSrcDst(&V_regs.CurDecOpY.v[1]);
}

static inline void ArgSetDstValue(uint32_t v)
{
	V_regs.ArgSetDst(v);
}

static inline void DecodeSetDstValue(uint32_t v)
{
	DecodeSetSrcDst(v, &V_regs.CurDecOpY.v[1]);
}

/*
	CLR, Scc and MOVE from SR only write. The 68000 still reads the operand first, which a
	device can notice. The 68020 doesn't.
*/
static inline void DecodeReadThenSetDstValue(uint32_t v)
{
	if (s_cpuConfig->has68020())
	{
		DecodeSetDstValue(v);
	}
	else
	{
		(void)DecodeGetSetDstValue();
		ArgSetDstValue(v);
	}
}

static inline uint32_t DecodeGetSrcValue()
{
	return DecodeGetSrcDst(&V_regs.CurDecOpY.v[0]);
}

static inline uint32_t DecodeGetDstValue()
{
	return DecodeGetSrcDst(&V_regs.CurDecOpY.v[1]);
}

static inline uint32_t DecodeGetSrcSetDstValue()
{
	V_regs.SrcVal = DecodeGetSrcValue();

	return DecodeGetSetDstValue();
}

static inline uint32_t DecodeGetSrcGetDstValue()
{
	V_regs.SrcVal = DecodeGetSrcValue();

	return DecodeGetDstValue();
}


typedef void (*cond_actP)();

static void cctrue_T(cond_actP t_act, cond_actP f_act)
{
	UNUSED(f_act);
	t_act();
}

static void cctrue_F(cond_actP t_act, cond_actP f_act)
{
	UNUSED(t_act);
	f_act();
}

static void cctrue_HI(cond_actP t_act, cond_actP f_act)
{
	if (0 == (CFLG | ZFLG))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_LS(cond_actP t_act, cond_actP f_act)
{
	if (0 != (CFLG | ZFLG))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CC(cond_actP t_act, cond_actP f_act)
{
	if (0 == (CFLG))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CS(cond_actP t_act, cond_actP f_act)
{
	if (0 != (CFLG))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_NE(cond_actP t_act, cond_actP f_act)
{
	if (0 == (ZFLG))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_EQ(cond_actP t_act, cond_actP f_act)
{
	if (0 != (ZFLG))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_VC(cond_actP t_act, cond_actP f_act)
{
	if (0 == (VFLG))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_VS(cond_actP t_act, cond_actP f_act)
{
	if (0 != (VFLG))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_PL(cond_actP t_act, cond_actP f_act)
{
	if (0 == (NFLG))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_MI(cond_actP t_act, cond_actP f_act)
{
	if (0 != (NFLG))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_GE(cond_actP t_act, cond_actP f_act)
{
	if (0 == (NFLG ^ VFLG))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_LT(cond_actP t_act, cond_actP f_act)
{
	if (0 != (NFLG ^ VFLG))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_GT(cond_actP t_act, cond_actP f_act)
{
	if (0 == (ZFLG | (NFLG ^ VFLG)))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_LE(cond_actP t_act, cond_actP f_act)
{
	if (0 != (ZFLG | (NFLG ^ VFLG)))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

#if HAVE_ASR
#define Ui5rASR(x, s) ((uint32_t)(((int32_t)(x)) >> (s)))
#else
static uint32_t Ui5rASR(uint32_t x, uint32_t s)
{
	uint32_t v;

	if (ui5r_MSBisSet(x))
	{
		v = ~((~x) >> s);
	}
	else
	{
		v = x >> s;
	}

	return v;
}
#endif

static void cctrue_TstL_HI(cond_actP t_act, cond_actP f_act)
{
	if (((uint32_t)V_regs.LazyFlagArgDst) > ((uint32_t)0))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_TstL_LS(cond_actP t_act, cond_actP f_act)
{
	if (((uint32_t)V_regs.LazyFlagArgDst) <= ((uint32_t)0))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}


static void cctrue_TstL_NE(cond_actP t_act, cond_actP f_act)
{
	if (V_regs.LazyFlagArgDst != 0)
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_TstL_EQ(cond_actP t_act, cond_actP f_act)
{
	if (V_regs.LazyFlagArgDst == 0)
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_TstL_PL(cond_actP t_act, cond_actP f_act)
{
	if (((int32_t)(V_regs.LazyFlagArgDst)) >= 0)
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_TstL_MI(cond_actP t_act, cond_actP f_act)
{
	if (((int32_t)(V_regs.LazyFlagArgDst)) < 0)
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_TstL_GE(cond_actP t_act, cond_actP f_act)
{
	if (((int32_t)V_regs.LazyFlagArgDst) >= ((int32_t)0))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_TstL_LT(cond_actP t_act, cond_actP f_act)
{
	if (((int32_t)V_regs.LazyFlagArgDst) < ((int32_t)0))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_TstL_GT(cond_actP t_act, cond_actP f_act)
{
	if (((int32_t)V_regs.LazyFlagArgDst) > ((int32_t)0))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_TstL_LE(cond_actP t_act, cond_actP f_act)
{
	if (((int32_t)V_regs.LazyFlagArgDst) <= ((int32_t)0))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpB_HI(cond_actP t_act, cond_actP f_act)
{
	if (((uint8_t)V_regs.LazyFlagArgDst) > ((uint8_t)V_regs.LazyFlagArgSrc))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpB_LS(cond_actP t_act, cond_actP f_act)
{
	if (((uint8_t)V_regs.LazyFlagArgDst) <= ((uint8_t)V_regs.LazyFlagArgSrc))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpB_CC(cond_actP t_act, cond_actP f_act)
{
	if (((uint8_t)V_regs.LazyFlagArgDst) >= ((uint8_t)V_regs.LazyFlagArgSrc))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpB_CS(cond_actP t_act, cond_actP f_act)
{
	if (((uint8_t)V_regs.LazyFlagArgDst) < ((uint8_t)V_regs.LazyFlagArgSrc))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpB_NE(cond_actP t_act, cond_actP f_act)
{
	if (((uint8_t)V_regs.LazyFlagArgDst) != ((uint8_t)V_regs.LazyFlagArgSrc))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpB_EQ(cond_actP t_act, cond_actP f_act)
{
	if (((uint8_t)V_regs.LazyFlagArgDst) == ((uint8_t)V_regs.LazyFlagArgSrc))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpB_PL(cond_actP t_act, cond_actP f_act)
{
	if (((int8_t)(V_regs.LazyFlagArgDst - V_regs.LazyFlagArgSrc)) >= 0)
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpB_MI(cond_actP t_act, cond_actP f_act)
{
	if (((int8_t)(V_regs.LazyFlagArgDst - V_regs.LazyFlagArgSrc)) < 0)
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpB_GE(cond_actP t_act, cond_actP f_act)
{
	if (((int8_t)V_regs.LazyFlagArgDst) >= ((int8_t)V_regs.LazyFlagArgSrc))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpB_LT(cond_actP t_act, cond_actP f_act)
{
	if (((int8_t)V_regs.LazyFlagArgDst) < ((int8_t)V_regs.LazyFlagArgSrc))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpB_GT(cond_actP t_act, cond_actP f_act)
{
	if (((int8_t)V_regs.LazyFlagArgDst) > ((int8_t)V_regs.LazyFlagArgSrc))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpB_LE(cond_actP t_act, cond_actP f_act)
{
	if (((int8_t)V_regs.LazyFlagArgDst) <= ((int8_t)V_regs.LazyFlagArgSrc))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpW_HI(cond_actP t_act, cond_actP f_act)
{
	if (((uint16_t)V_regs.LazyFlagArgDst) > ((uint16_t)V_regs.LazyFlagArgSrc))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpW_LS(cond_actP t_act, cond_actP f_act)
{
	if (((uint16_t)V_regs.LazyFlagArgDst) <= ((uint16_t)V_regs.LazyFlagArgSrc))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpW_CC(cond_actP t_act, cond_actP f_act)
{
	if (((uint16_t)V_regs.LazyFlagArgDst) >= ((uint16_t)V_regs.LazyFlagArgSrc))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpW_CS(cond_actP t_act, cond_actP f_act)
{
	if (((uint16_t)V_regs.LazyFlagArgDst) < ((uint16_t)V_regs.LazyFlagArgSrc))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpW_NE(cond_actP t_act, cond_actP f_act)
{
	if (((uint16_t)V_regs.LazyFlagArgDst) != ((uint16_t)V_regs.LazyFlagArgSrc))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpW_EQ(cond_actP t_act, cond_actP f_act)
{
	if (((uint16_t)V_regs.LazyFlagArgDst) == ((uint16_t)V_regs.LazyFlagArgSrc))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpW_PL(cond_actP t_act, cond_actP f_act)
{
	if (((int16_t)(V_regs.LazyFlagArgDst - V_regs.LazyFlagArgSrc)) >= 0)
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpW_MI(cond_actP t_act, cond_actP f_act)
{
	if (((int16_t)(V_regs.LazyFlagArgDst - V_regs.LazyFlagArgSrc)) < 0)
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpW_GE(cond_actP t_act, cond_actP f_act)
{
	if (((int16_t)V_regs.LazyFlagArgDst) >= ((int16_t)V_regs.LazyFlagArgSrc))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpW_LT(cond_actP t_act, cond_actP f_act)
{
	if (((int16_t)V_regs.LazyFlagArgDst) < ((int16_t)V_regs.LazyFlagArgSrc))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpW_GT(cond_actP t_act, cond_actP f_act)
{
	if (((int16_t)V_regs.LazyFlagArgDst) > ((int16_t)V_regs.LazyFlagArgSrc))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpW_LE(cond_actP t_act, cond_actP f_act)
{
	if (((int16_t)V_regs.LazyFlagArgDst) <= ((int16_t)V_regs.LazyFlagArgSrc))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpL_HI(cond_actP t_act, cond_actP f_act)
{
	if (((uint32_t)V_regs.LazyFlagArgDst) > ((uint32_t)V_regs.LazyFlagArgSrc))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpL_LS(cond_actP t_act, cond_actP f_act)
{
	if (((uint32_t)V_regs.LazyFlagArgDst) <= ((uint32_t)V_regs.LazyFlagArgSrc))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpL_CC(cond_actP t_act, cond_actP f_act)
{
	if (((uint32_t)V_regs.LazyFlagArgDst) >= ((uint32_t)V_regs.LazyFlagArgSrc))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpL_CS(cond_actP t_act, cond_actP f_act)
{
	if (((uint32_t)V_regs.LazyFlagArgDst) < ((uint32_t)V_regs.LazyFlagArgSrc))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpL_NE(cond_actP t_act, cond_actP f_act)
{
	if (V_regs.LazyFlagArgDst != V_regs.LazyFlagArgSrc)
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpL_EQ(cond_actP t_act, cond_actP f_act)
{
	if (V_regs.LazyFlagArgDst == V_regs.LazyFlagArgSrc)
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpL_PL(cond_actP t_act, cond_actP f_act)
{
	if ((((int32_t)(V_regs.LazyFlagArgDst - V_regs.LazyFlagArgSrc)) >= 0))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpL_MI(cond_actP t_act, cond_actP f_act)
{
	if ((((int32_t)(V_regs.LazyFlagArgDst - V_regs.LazyFlagArgSrc)) < 0))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpL_GE(cond_actP t_act, cond_actP f_act)
{
	if (((int32_t)V_regs.LazyFlagArgDst) >= ((int32_t)V_regs.LazyFlagArgSrc))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpL_LT(cond_actP t_act, cond_actP f_act)
{
	if (((int32_t)V_regs.LazyFlagArgDst) < ((int32_t)V_regs.LazyFlagArgSrc))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpL_GT(cond_actP t_act, cond_actP f_act)
{
	if (((int32_t)V_regs.LazyFlagArgDst) > ((int32_t)V_regs.LazyFlagArgSrc))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_CmpL_LE(cond_actP t_act, cond_actP f_act)
{
	if (((int32_t)V_regs.LazyFlagArgDst) <= ((int32_t)V_regs.LazyFlagArgSrc))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_Asr_CC(cond_actP t_act, cond_actP f_act)
{
	if (0 == ((V_regs.LazyFlagArgDst >> (V_regs.LazyFlagArgSrc - 1)) & 1))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_Asr_CS(cond_actP t_act, cond_actP f_act)
{
	if (0 != ((V_regs.LazyFlagArgDst >> (V_regs.LazyFlagArgSrc - 1)) & 1))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_AslB_CC(cond_actP t_act, cond_actP f_act)
{
	if (0 == ((V_regs.LazyFlagArgDst >> (8 - V_regs.LazyFlagArgSrc)) & 1))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_AslB_CS(cond_actP t_act, cond_actP f_act)
{
	if (0 != ((V_regs.LazyFlagArgDst >> (8 - V_regs.LazyFlagArgSrc)) & 1))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_AslB_VC(cond_actP t_act, cond_actP f_act)
{
	uint32_t cnt = V_regs.LazyFlagArgSrc;
	uint32_t dst = static_cast<uint32_t>(static_cast<int8_t>(V_regs.LazyFlagArgDst << cnt));

	if (Ui5rASR(dst, cnt) == V_regs.LazyFlagArgDst)
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_AslB_VS(cond_actP t_act, cond_actP f_act)
{
	uint32_t cnt = V_regs.LazyFlagArgSrc;
	uint32_t dst = static_cast<uint32_t>(static_cast<int8_t>(V_regs.LazyFlagArgDst << cnt));

	if (Ui5rASR(dst, cnt) != V_regs.LazyFlagArgDst)
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_AslW_CC(cond_actP t_act, cond_actP f_act)
{
	if (0 == ((V_regs.LazyFlagArgDst >> (16 - V_regs.LazyFlagArgSrc)) & 1))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_AslW_CS(cond_actP t_act, cond_actP f_act)
{
	if (0 != ((V_regs.LazyFlagArgDst >> (16 - V_regs.LazyFlagArgSrc)) & 1))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_AslW_VC(cond_actP t_act, cond_actP f_act)
{
	uint32_t cnt = V_regs.LazyFlagArgSrc;
	uint32_t dst = static_cast<uint32_t>(static_cast<int16_t>(V_regs.LazyFlagArgDst << cnt));

	if (Ui5rASR(dst, cnt) == V_regs.LazyFlagArgDst)
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_AslW_VS(cond_actP t_act, cond_actP f_act)
{
	uint32_t cnt = V_regs.LazyFlagArgSrc;
	uint32_t dst = static_cast<uint32_t>(static_cast<int16_t>(V_regs.LazyFlagArgDst << cnt));

	if (Ui5rASR(dst, cnt) != V_regs.LazyFlagArgDst)
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_AslL_CC(cond_actP t_act, cond_actP f_act)
{
	if (0 == ((V_regs.LazyFlagArgDst >> (32 - V_regs.LazyFlagArgSrc)) & 1))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_AslL_CS(cond_actP t_act, cond_actP f_act)
{
	if (0 != ((V_regs.LazyFlagArgDst >> (32 - V_regs.LazyFlagArgSrc)) & 1))
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_AslL_VC(cond_actP t_act, cond_actP f_act)
{
	uint32_t cnt = V_regs.LazyFlagArgSrc;
	uint32_t dst = static_cast<uint32_t>(V_regs.LazyFlagArgDst << cnt);

	if (Ui5rASR(dst, cnt) == V_regs.LazyFlagArgDst)
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_AslL_VS(cond_actP t_act, cond_actP f_act)
{
	uint32_t cnt = V_regs.LazyFlagArgSrc;
	uint32_t dst = static_cast<uint32_t>(V_regs.LazyFlagArgDst << cnt);

	if (Ui5rASR(dst, cnt) != V_regs.LazyFlagArgDst)
	{
		t_act();
	}
	else
	{
		f_act();
	}
}

static void cctrue_Dflt(cond_actP t_act, cond_actP f_act);

#define CCdispSz (16 * kNumLazyFlagsKinds)

typedef void (*cctrueP)(cond_actP t_act, cond_actP f_act);

static const cctrueP cctrueDispatch[CCdispSz + 1] = {
	cctrue_T /* kLazyFlagsDefault T */,
	cctrue_F /* kLazyFlagsDefault F */,
	cctrue_HI /* kLazyFlagsDefault HI */,
	cctrue_LS /* kLazyFlagsDefault LS */,
	cctrue_CC /* kLazyFlagsDefault CC */,
	cctrue_CS /* kLazyFlagsDefault CS */,
	cctrue_NE /* kLazyFlagsDefault NE */,
	cctrue_EQ /* kLazyFlagsDefault EQ */,
	cctrue_VC /* kLazyFlagsDefault VC */,
	cctrue_VS /* kLazyFlagsDefault VS */,
	cctrue_PL /* kLazyFlagsDefault PL */,
	cctrue_MI /* kLazyFlagsDefault MI */,
	cctrue_GE /* kLazyFlagsDefault GE */,
	cctrue_LT /* kLazyFlagsDefault LT */,
	cctrue_GT /* kLazyFlagsDefault GT */,
	cctrue_LE /* kLazyFlagsDefault LE */,

	cctrue_T /* kLazyFlagsTstB T */,
	cctrue_F /* kLazyFlagsTstB F */,
	cctrue_Dflt /* kLazyFlagsTstB HI */,
	cctrue_Dflt /* kLazyFlagsTstB LS */,
	cctrue_Dflt /* kLazyFlagsTstB CC */,
	cctrue_Dflt /* kLazyFlagsTstB CS */,
	cctrue_Dflt /* kLazyFlagsTstB NE */,
	cctrue_Dflt /* kLazyFlagsTstB EQ */,
	cctrue_Dflt /* kLazyFlagsTstB VC */,
	cctrue_Dflt /* kLazyFlagsTstB VS */,
	cctrue_Dflt /* kLazyFlagsTstB PL */,
	cctrue_Dflt /* kLazyFlagsTstB MI */,
	cctrue_Dflt /* kLazyFlagsTstB GE */,
	cctrue_Dflt /* kLazyFlagsTstB LT */,
	cctrue_Dflt /* kLazyFlagsTstB GT */,
	cctrue_Dflt /* kLazyFlagsTstB LE */,

	cctrue_T /* kLazyFlagsTstW T */,
	cctrue_F /* kLazyFlagsTstW F */,
	cctrue_Dflt /* kLazyFlagsTstW HI */,
	cctrue_Dflt /* kLazyFlagsTstW LS */,
	cctrue_Dflt /* kLazyFlagsTstW CC */,
	cctrue_Dflt /* kLazyFlagsTstW CS */,
	cctrue_Dflt /* kLazyFlagsTstW NE */,
	cctrue_Dflt /* kLazyFlagsTstW EQ */,
	cctrue_Dflt /* kLazyFlagsTstW VC */,
	cctrue_Dflt /* kLazyFlagsTstW VS */,
	cctrue_Dflt /* kLazyFlagsTstW PL */,
	cctrue_Dflt /* kLazyFlagsTstW MI */,
	cctrue_Dflt /* kLazyFlagsTstW GE */,
	cctrue_Dflt /* kLazyFlagsTstW LT */,
	cctrue_Dflt /* kLazyFlagsTstW GT */,
	cctrue_Dflt /* kLazyFlagsTstW LE */,

	cctrue_T /* kLazyFlagsTstL T */,
	cctrue_F /* kLazyFlagsTstL F */,
	cctrue_TstL_HI /* kLazyFlagsTstL HI */,
	cctrue_TstL_LS /* kLazyFlagsTstL LS */,
	cctrue_T /* cctrue_TstL_CC */ /* kLazyFlagsTstL CC */,
	cctrue_F /* cctrue_TstL_CS */ /* kLazyFlagsTstL CS */,
	cctrue_TstL_NE /* kLazyFlagsTstL NE */,
	cctrue_TstL_EQ /* kLazyFlagsTstL EQ */,
	cctrue_T /* cctrue_Dflt */ /* kLazyFlagsTstL VC */,
	cctrue_F /* cctrue_Dflt */ /* kLazyFlagsTstL VS */,
	cctrue_TstL_PL /* kLazyFlagsTstL PL */,
	cctrue_TstL_MI /* kLazyFlagsTstL MI */,
	cctrue_TstL_GE /* kLazyFlagsTstL GE */,
	cctrue_TstL_LT /* kLazyFlagsTstL LT */,
	cctrue_TstL_GT /* kLazyFlagsTstL GT */,
	cctrue_TstL_LE /* kLazyFlagsTstL LE */,

	cctrue_T /* kLazyFlagsCmpB T */,
	cctrue_F /* kLazyFlagsCmpB F */,
	cctrue_CmpB_HI /* kLazyFlagsCmpB HI */,
	cctrue_CmpB_LS /* kLazyFlagsCmpB LS */,
	cctrue_CmpB_CC /* kLazyFlagsCmpB CC */,
	cctrue_CmpB_CS /* kLazyFlagsCmpB CS */,
	cctrue_CmpB_NE /* kLazyFlagsCmpB NE */,
	cctrue_CmpB_EQ /* kLazyFlagsCmpB EQ */,
	cctrue_Dflt /* kLazyFlagsCmpB VC */,
	cctrue_Dflt /* kLazyFlagsCmpB VS */,
	cctrue_CmpB_PL /* kLazyFlagsCmpB PL */,
	cctrue_CmpB_MI /* kLazyFlagsCmpB MI */,
	cctrue_CmpB_GE /* kLazyFlagsCmpB GE */,
	cctrue_CmpB_LT /* kLazyFlagsCmpB LT */,
	cctrue_CmpB_GT /* kLazyFlagsCmpB GT */,
	cctrue_CmpB_LE /* kLazyFlagsCmpB LE */,

	cctrue_T /* kLazyFlagsCmpW T */,
	cctrue_F /* kLazyFlagsCmpW F */,
	cctrue_CmpW_HI /* kLazyFlagsCmpW HI */,
	cctrue_CmpW_LS /* kLazyFlagsCmpW LS */,
	cctrue_CmpW_CC /* kLazyFlagsCmpW CC */,
	cctrue_CmpW_CS /* kLazyFlagsCmpW CS */,
	cctrue_CmpW_NE /* kLazyFlagsCmpW NE */,
	cctrue_CmpW_EQ /* kLazyFlagsCmpW EQ */,
	cctrue_Dflt /* kLazyFlagsCmpW VC */,
	cctrue_Dflt /* kLazyFlagsCmpW VS */,
	cctrue_CmpW_PL /* kLazyFlagsCmpW PL */,
	cctrue_CmpW_MI /* kLazyFlagsCmpW MI */,
	cctrue_CmpW_GE /* kLazyFlagsCmpW GE */,
	cctrue_CmpW_LT /* kLazyFlagsCmpW LT */,
	cctrue_CmpW_GT /* kLazyFlagsCmpW GT */,
	cctrue_CmpW_LE /* kLazyFlagsCmpW LE */,

	cctrue_T /* kLazyFlagsCmpL T */,
	cctrue_F /* kLazyFlagsCmpL F */,
	cctrue_CmpL_HI /* kLazyFlagsCmpL HI */,
	cctrue_CmpL_LS /* kLazyFlagsCmpL LS */,
	cctrue_CmpL_CC /* kLazyFlagsCmpL CC */,
	cctrue_CmpL_CS /* kLazyFlagsCmpL CS */,
	cctrue_CmpL_NE /* kLazyFlagsCmpL NE */,
	cctrue_CmpL_EQ /* kLazyFlagsCmpL EQ */,
	cctrue_Dflt /* kLazyFlagsCmpL VC */,
	cctrue_Dflt /* kLazyFlagsCmpL VS */,
	cctrue_CmpL_PL /* kLazyFlagsCmpL PL */,
	cctrue_CmpL_MI /* kLazyFlagsCmpL MI */,
	cctrue_CmpL_GE /* kLazyFlagsCmpL GE */,
	cctrue_CmpL_LT /* kLazyFlagsCmpL LT */,
	cctrue_CmpL_GT /* kLazyFlagsCmpL GT */,
	cctrue_CmpL_LE /* kLazyFlagsCmpL LE */,

	cctrue_T /* kLazyFlagsSubB T */,
	cctrue_F /* kLazyFlagsSubB F */,
	cctrue_CmpB_HI /* kLazyFlagsSubB HI */,
	cctrue_CmpB_LS /* kLazyFlagsSubB LS */,
	cctrue_CmpB_CC /* kLazyFlagsSubB CC */,
	cctrue_CmpB_CS /* kLazyFlagsSubB CS */,
	cctrue_CmpB_NE /* kLazyFlagsSubB NE */,
	cctrue_CmpB_EQ /* kLazyFlagsSubB EQ */,
	cctrue_Dflt /* kLazyFlagsSubB VC */,
	cctrue_Dflt /* kLazyFlagsSubB VS */,
	cctrue_CmpB_PL /* kLazyFlagsSubB PL */,
	cctrue_CmpB_MI /* kLazyFlagsSubB MI */,
	cctrue_CmpB_GE /* kLazyFlagsSubB GE */,
	cctrue_CmpB_LT /* kLazyFlagsSubB LT */,
	cctrue_CmpB_GT /* kLazyFlagsSubB GT */,
	cctrue_CmpB_LE /* kLazyFlagsSubB LE */,

	cctrue_T /* kLazyFlagsSubW T */,
	cctrue_F /* kLazyFlagsSubW F */,
	cctrue_CmpW_HI /* kLazyFlagsSubW HI */,
	cctrue_CmpW_LS /* kLazyFlagsSubW LS */,
	cctrue_CmpW_CC /* kLazyFlagsSubW CC */,
	cctrue_CmpW_CS /* kLazyFlagsSubW CS */,
	cctrue_CmpW_NE /* kLazyFlagsSubW NE */,
	cctrue_CmpW_EQ /* kLazyFlagsSubW EQ */,
	cctrue_Dflt /* kLazyFlagsSubW VC */,
	cctrue_Dflt /* kLazyFlagsSubW VS */,
	cctrue_CmpW_PL /* kLazyFlagsSubW PL */,
	cctrue_CmpW_MI /* kLazyFlagsSubW MI */,
	cctrue_CmpW_GE /* kLazyFlagsSubW GE */,
	cctrue_CmpW_LT /* kLazyFlagsSubW LT */,
	cctrue_CmpW_GT /* kLazyFlagsSubW GT */,
	cctrue_CmpW_LE /* kLazyFlagsSubW LE */,

	cctrue_T /* kLazyFlagsSubL T */,
	cctrue_F /* kLazyFlagsSubL F */,
	cctrue_CmpL_HI /* kLazyFlagsSubL HI */,
	cctrue_CmpL_LS /* kLazyFlagsSubL LS */,
	cctrue_CmpL_CC /* kLazyFlagsSubL CC */,
	cctrue_CmpL_CS /* kLazyFlagsSubL CS */,
	cctrue_CmpL_NE /* kLazyFlagsSubL NE */,
	cctrue_CmpL_EQ /* kLazyFlagsSubL EQ */,
	cctrue_Dflt /* kLazyFlagsSubL VC */,
	cctrue_Dflt /* kLazyFlagsSubL VS */,
	cctrue_CmpL_PL /* kLazyFlagsSubL PL */,
	cctrue_CmpL_MI /* kLazyFlagsSubL MI */,
	cctrue_CmpL_GE /* kLazyFlagsSubL GE */,
	cctrue_CmpL_LT /* kLazyFlagsSubL LT */,
	cctrue_CmpL_GT /* kLazyFlagsSubL GT */,
	cctrue_CmpL_LE /* kLazyFlagsSubL LE */,

	cctrue_T /* kLazyFlagsAddB T */,
	cctrue_F /* kLazyFlagsAddB F */,
	cctrue_Dflt /* kLazyFlagsAddB HI */,
	cctrue_Dflt /* kLazyFlagsAddB LS */,
	cctrue_Dflt /* kLazyFlagsAddB CC */,
	cctrue_Dflt /* kLazyFlagsAddB CS */,
	cctrue_Dflt /* kLazyFlagsAddB NE */,
	cctrue_Dflt /* kLazyFlagsAddB EQ */,
	cctrue_Dflt /* kLazyFlagsAddB VC */,
	cctrue_Dflt /* kLazyFlagsAddB VS */,
	cctrue_Dflt /* kLazyFlagsAddB PL */,
	cctrue_Dflt /* kLazyFlagsAddB MI */,
	cctrue_Dflt /* kLazyFlagsAddB GE */,
	cctrue_Dflt /* kLazyFlagsAddB LT */,
	cctrue_Dflt /* kLazyFlagsAddB GT */,
	cctrue_Dflt /* kLazyFlagsAddB LE */,

	cctrue_T /* kLazyFlagsAddW T */,
	cctrue_F /* kLazyFlagsAddW F */,
	cctrue_Dflt /* kLazyFlagsAddW HI */,
	cctrue_Dflt /* kLazyFlagsAddW LS */,
	cctrue_Dflt /* kLazyFlagsAddW CC */,
	cctrue_Dflt /* kLazyFlagsAddW CS */,
	cctrue_Dflt /* kLazyFlagsAddW NE */,
	cctrue_Dflt /* kLazyFlagsAddW EQ */,
	cctrue_Dflt /* kLazyFlagsAddW VC */,
	cctrue_Dflt /* kLazyFlagsAddW VS */,
	cctrue_Dflt /* kLazyFlagsAddW PL */,
	cctrue_Dflt /* kLazyFlagsAddW MI */,
	cctrue_Dflt /* kLazyFlagsAddW GE */,
	cctrue_Dflt /* kLazyFlagsAddW LT */,
	cctrue_Dflt /* kLazyFlagsAddW GT */,
	cctrue_Dflt /* kLazyFlagsAddW LE */,

	cctrue_T /* kLazyFlagsAddL T */,
	cctrue_F /* kLazyFlagsAddL F */,
	cctrue_Dflt /* kLazyFlagsAddL HI */,
	cctrue_Dflt /* kLazyFlagsAddL LS */,
	cctrue_Dflt /* kLazyFlagsAddL CC */,
	cctrue_Dflt /* kLazyFlagsAddL CS */,
	cctrue_Dflt /* kLazyFlagsAddL NE */,
	cctrue_Dflt /* kLazyFlagsAddL EQ */,
	cctrue_Dflt /* kLazyFlagsAddL VC */,
	cctrue_Dflt /* kLazyFlagsAddL VS */,
	cctrue_Dflt /* kLazyFlagsAddL PL */,
	cctrue_Dflt /* kLazyFlagsAddL MI */,
	cctrue_Dflt /* kLazyFlagsAddL GE */,
	cctrue_Dflt /* kLazyFlagsAddL LT */,
	cctrue_Dflt /* kLazyFlagsAddL GT */,
	cctrue_Dflt /* kLazyFlagsAddL LE */,

	cctrue_T /* kLazyFlagsNegB T */,
	cctrue_F /* kLazyFlagsNegB F */,
	cctrue_Dflt /* kLazyFlagsNegB HI */,
	cctrue_Dflt /* kLazyFlagsNegB LS */,
	cctrue_Dflt /* kLazyFlagsNegB CC */,
	cctrue_Dflt /* kLazyFlagsNegB CS */,
	cctrue_Dflt /* kLazyFlagsNegB NE */,
	cctrue_Dflt /* kLazyFlagsNegB EQ */,
	cctrue_Dflt /* kLazyFlagsNegB VC */,
	cctrue_Dflt /* kLazyFlagsNegB VS */,
	cctrue_Dflt /* kLazyFlagsNegB PL */,
	cctrue_Dflt /* kLazyFlagsNegB MI */,
	cctrue_Dflt /* kLazyFlagsNegB GE */,
	cctrue_Dflt /* kLazyFlagsNegB LT */,
	cctrue_Dflt /* kLazyFlagsNegB GT */,
	cctrue_Dflt /* kLazyFlagsNegB LE */,

	cctrue_T /* kLazyFlagsNegW T */,
	cctrue_F /* kLazyFlagsNegW F */,
	cctrue_Dflt /* kLazyFlagsNegW HI */,
	cctrue_Dflt /* kLazyFlagsNegW LS */,
	cctrue_Dflt /* kLazyFlagsNegW CC */,
	cctrue_Dflt /* kLazyFlagsNegW CS */,
	cctrue_Dflt /* kLazyFlagsNegW NE */,
	cctrue_Dflt /* kLazyFlagsNegW EQ */,
	cctrue_Dflt /* kLazyFlagsNegW VC */,
	cctrue_Dflt /* kLazyFlagsNegW VS */,
	cctrue_Dflt /* kLazyFlagsNegW PL */,
	cctrue_Dflt /* kLazyFlagsNegW MI */,
	cctrue_Dflt /* kLazyFlagsNegW GE */,
	cctrue_Dflt /* kLazyFlagsNegW LT */,
	cctrue_Dflt /* kLazyFlagsNegW GT */,
	cctrue_Dflt /* kLazyFlagsNegW LE */,

	cctrue_T /* kLazyFlagsNegL T */,
	cctrue_F /* kLazyFlagsNegL F */,
	cctrue_Dflt /* kLazyFlagsNegL HI */,
	cctrue_Dflt /* kLazyFlagsNegL LS */,
	cctrue_Dflt /* kLazyFlagsNegL CC */,
	cctrue_Dflt /* kLazyFlagsNegL CS */,
	cctrue_Dflt /* kLazyFlagsNegL NE */,
	cctrue_Dflt /* kLazyFlagsNegL EQ */,
	cctrue_Dflt /* kLazyFlagsNegL VC */,
	cctrue_Dflt /* kLazyFlagsNegL VS */,
	cctrue_Dflt /* kLazyFlagsNegL PL */,
	cctrue_Dflt /* kLazyFlagsNegL MI */,
	cctrue_Dflt /* kLazyFlagsNegL GE */,
	cctrue_Dflt /* kLazyFlagsNegL LT */,
	cctrue_Dflt /* kLazyFlagsNegL GT */,
	cctrue_Dflt /* kLazyFlagsNegL LE */,

	cctrue_T /* kLazyFlagsAsrB T */,
	cctrue_F /* kLazyFlagsAsrB F */,
	cctrue_Dflt /* kLazyFlagsAsrB HI */,
	cctrue_Dflt /* kLazyFlagsAsrB LS */,
	cctrue_Asr_CC /* kLazyFlagsAsrB CC */,
	cctrue_Asr_CS /* kLazyFlagsAsrB CS */,
	cctrue_Dflt /* kLazyFlagsAsrB NE */,
	cctrue_Dflt /* kLazyFlagsAsrB EQ */,
	cctrue_Dflt /* kLazyFlagsAsrB VC */,
	cctrue_Dflt /* kLazyFlagsAsrB VS */,
	cctrue_Dflt /* kLazyFlagsAsrB PL */,
	cctrue_Dflt /* kLazyFlagsAsrB MI */,
	cctrue_Dflt /* kLazyFlagsAsrB GE */,
	cctrue_Dflt /* kLazyFlagsAsrB LT */,
	cctrue_Dflt /* kLazyFlagsAsrB GT */,
	cctrue_Dflt /* kLazyFlagsAsrB LE */,

	cctrue_T /* kLazyFlagsAsrW T */,
	cctrue_F /* kLazyFlagsAsrW F */,
	cctrue_Dflt /* kLazyFlagsAsrW HI */,
	cctrue_Dflt /* kLazyFlagsAsrW LS */,
	cctrue_Asr_CC /* kLazyFlagsAsrW CC */,
	cctrue_Asr_CS /* kLazyFlagsAsrW CS */,
	cctrue_Dflt /* kLazyFlagsAsrW NE */,
	cctrue_Dflt /* kLazyFlagsAsrW EQ */,
	cctrue_Dflt /* kLazyFlagsAsrW VC */,
	cctrue_Dflt /* kLazyFlagsAsrW VS */,
	cctrue_Dflt /* kLazyFlagsAsrW PL */,
	cctrue_Dflt /* kLazyFlagsAsrW MI */,
	cctrue_Dflt /* kLazyFlagsAsrW GE */,
	cctrue_Dflt /* kLazyFlagsAsrW LT */,
	cctrue_Dflt /* kLazyFlagsAsrW GT */,
	cctrue_Dflt /* kLazyFlagsAsrW LE */,

	cctrue_T /* kLazyFlagsAsrL T */,
	cctrue_F /* kLazyFlagsAsrL F */,
	cctrue_Dflt /* kLazyFlagsAsrL HI */,
	cctrue_Dflt /* kLazyFlagsAsrL LS */,
	cctrue_Asr_CC /* kLazyFlagsAsrL CC */,
	cctrue_Asr_CS /* kLazyFlagsAsrL CS */,
	cctrue_Dflt /* kLazyFlagsAsrL NE */,
	cctrue_Dflt /* kLazyFlagsAsrL EQ */,
	cctrue_Dflt /* kLazyFlagsAsrL VC */,
	cctrue_Dflt /* kLazyFlagsAsrL VS */,
	cctrue_Dflt /* kLazyFlagsAsrL PL */,
	cctrue_Dflt /* kLazyFlagsAsrL MI */,
	cctrue_Dflt /* kLazyFlagsAsrL GE */,
	cctrue_Dflt /* kLazyFlagsAsrL LT */,
	cctrue_Dflt /* kLazyFlagsAsrL GT */,
	cctrue_Dflt /* kLazyFlagsAsrL LE */,

	cctrue_T /* kLazyFlagsAslB T */,
	cctrue_F /* kLazyFlagsAslB F */,
	cctrue_Dflt /* kLazyFlagsAslB HI */,
	cctrue_Dflt /* kLazyFlagsAslB LS */,
	cctrue_AslB_CC /* kLazyFlagsAslB CC */,
	cctrue_AslB_CS /* kLazyFlagsAslB CS */,
	cctrue_Dflt /* kLazyFlagsAslB NE */,
	cctrue_Dflt /* kLazyFlagsAslB EQ */,
	cctrue_AslB_VC /* kLazyFlagsAslB VC */,
	cctrue_AslB_VS /* kLazyFlagsAslB VS */,
	cctrue_Dflt /* kLazyFlagsAslB PL */,
	cctrue_Dflt /* kLazyFlagsAslB MI */,
	cctrue_Dflt /* kLazyFlagsAslB GE */,
	cctrue_Dflt /* kLazyFlagsAslB LT */,
	cctrue_Dflt /* kLazyFlagsAslB GT */,
	cctrue_Dflt /* kLazyFlagsAslB LE */,

	cctrue_T /* kLazyFlagsAslW T */,
	cctrue_F /* kLazyFlagsAslW F */,
	cctrue_Dflt /* kLazyFlagsAslW HI */,
	cctrue_Dflt /* kLazyFlagsAslW LS */,
	cctrue_AslW_CC /* kLazyFlagsAslW CC */,
	cctrue_AslW_CS /* kLazyFlagsAslW CS */,
	cctrue_Dflt /* kLazyFlagsAslW NE */,
	cctrue_Dflt /* kLazyFlagsAslW EQ */,
	cctrue_AslW_VC /* kLazyFlagsAslW VC */,
	cctrue_AslW_VS /* kLazyFlagsAslW VS */,
	cctrue_Dflt /* kLazyFlagsAslW PL */,
	cctrue_Dflt /* kLazyFlagsAslW MI */,
	cctrue_Dflt /* kLazyFlagsAslW GE */,
	cctrue_Dflt /* kLazyFlagsAslW LT */,
	cctrue_Dflt /* kLazyFlagsAslW GT */,
	cctrue_Dflt /* kLazyFlagsAslW LE */,

	cctrue_T /* kLazyFlagsAslL T */,
	cctrue_F /* kLazyFlagsAslL F */,
	cctrue_Dflt /* kLazyFlagsAslL HI */,
	cctrue_Dflt /* kLazyFlagsAslL LS */,
	cctrue_AslL_CC /* kLazyFlagsAslL CC */,
	cctrue_AslL_CS /* kLazyFlagsAslL CS */,
	cctrue_Dflt /* kLazyFlagsAslL NE */,
	cctrue_Dflt /* kLazyFlagsAslL EQ */,
	cctrue_AslL_VC /* kLazyFlagsAslL VC */,
	cctrue_AslL_VS /* kLazyFlagsAslL VS */,
	cctrue_Dflt /* kLazyFlagsAslL PL */,
	cctrue_Dflt /* kLazyFlagsAslL MI */,
	cctrue_Dflt /* kLazyFlagsAslL GE */,
	cctrue_Dflt /* kLazyFlagsAslL LT */,
	cctrue_Dflt /* kLazyFlagsAslL GT */,
	cctrue_Dflt /* kLazyFlagsAslL LE */,

	cctrue_T /* kLazyFlagsZSet T */,
	cctrue_F /* kLazyFlagsZSet F */,
	cctrue_Dflt /* kLazyFlagsZSet HI */,
	cctrue_Dflt /* kLazyFlagsZSet LS */,
	cctrue_Dflt /* kLazyFlagsZSet CC */,
	cctrue_Dflt /* kLazyFlagsZSet CS */,
	cctrue_NE /* kLazyFlagsZSet NE */,
	cctrue_EQ /* kLazyFlagsZSet EQ */,
	cctrue_Dflt /* kLazyFlagsZSet VC */,
	cctrue_Dflt /* kLazyFlagsZSet VS */,
	cctrue_Dflt /* kLazyFlagsZSet PL */,
	cctrue_Dflt /* kLazyFlagsZSet MI */,
	cctrue_Dflt /* kLazyFlagsZSet GE */,
	cctrue_Dflt /* kLazyFlagsZSet LT */,
	cctrue_Dflt /* kLazyFlagsZSet GT */,
	cctrue_Dflt /* kLazyFlagsZSet LE */,

	0};

static inline void cctrue(cond_actP t_act, cond_actP f_act)
{
	(cctrueDispatch[V_regs.LazyFlagKind * 16 + V_regs.CurDecOpY.v[0].ArgDat])(t_act, f_act);
}


static void NeedDefaultLazyXFlagSubB()
{
	XFLG = Bool2Bit(((uint8_t)V_regs.LazyXFlagArgDst) < ((uint8_t)V_regs.LazyXFlagArgSrc));
	V_regs.LazyXFlagKind = kLazyFlagsDefault;
}

static void NeedDefaultLazyXFlagSubW()
{
	XFLG = Bool2Bit(((uint16_t)V_regs.LazyXFlagArgDst) < ((uint16_t)V_regs.LazyXFlagArgSrc));
	V_regs.LazyXFlagKind = kLazyFlagsDefault;
}

static void NeedDefaultLazyXFlagSubL()
{
	XFLG = Bool2Bit(((uint32_t)V_regs.LazyXFlagArgDst) < ((uint32_t)V_regs.LazyXFlagArgSrc));
	V_regs.LazyXFlagKind = kLazyFlagsDefault;
}

static void NeedDefaultLazyXFlagAddB()
{
	uint8_t src = (uint8_t)V_regs.LazyXFlagArgSrc;
	uint8_t dst = (uint8_t)V_regs.LazyXFlagArgDst;
	uint8_t result = dst + src;

	XFLG = Bool2Bit(result < src);
	V_regs.LazyXFlagKind = kLazyFlagsDefault;
}

static void NeedDefaultLazyXFlagAddW()
{
	uint16_t src = (uint16_t)V_regs.LazyXFlagArgSrc;
	uint16_t dst = (uint16_t)V_regs.LazyXFlagArgDst;
	uint16_t result = dst + src;

	XFLG = Bool2Bit(result < src);
	V_regs.LazyXFlagKind = kLazyFlagsDefault;
}

static void NeedDefaultLazyXFlagAddL()
{
	uint32_t src = (uint32_t)V_regs.LazyXFlagArgSrc;
	uint32_t dst = (uint32_t)V_regs.LazyXFlagArgDst;
	uint32_t result = dst + src;

	XFLG = Bool2Bit(result < src);
	V_regs.LazyXFlagKind = kLazyFlagsDefault;
}

static void NeedDefaultLazyXFlagNegB()
{
	XFLG = Bool2Bit(((uint8_t)0) < ((uint8_t)V_regs.LazyXFlagArgDst));
	V_regs.LazyXFlagKind = kLazyFlagsDefault;
}

static void NeedDefaultLazyXFlagNegW()
{
	XFLG = Bool2Bit(((uint16_t)0) < ((uint16_t)V_regs.LazyXFlagArgDst));
	V_regs.LazyXFlagKind = kLazyFlagsDefault;
}

static void NeedDefaultLazyXFlagNegL()
{
	XFLG = Bool2Bit(((uint32_t)0) < ((uint32_t)V_regs.LazyXFlagArgDst));
	V_regs.LazyXFlagKind = kLazyFlagsDefault;
}

static void NeedDefaultLazyXFlagAsr()
{
	uint32_t cnt = V_regs.LazyXFlagArgSrc;
	uint32_t dst = V_regs.LazyXFlagArgDst;

	XFLG = ((dst >> (cnt - 1)) & 1);

	V_regs.LazyXFlagKind = kLazyFlagsDefault;
}

static void NeedDefaultLazyXFlagAslB()
{
	XFLG = (V_regs.LazyXFlagArgDst >> (8 - V_regs.LazyXFlagArgSrc)) & 1;

	V_regs.LazyXFlagKind = kLazyFlagsDefault;
}

static void NeedDefaultLazyXFlagAslW()
{
	XFLG = (V_regs.LazyXFlagArgDst >> (16 - V_regs.LazyXFlagArgSrc)) & 1;

	V_regs.LazyXFlagKind = kLazyFlagsDefault;
}

static void NeedDefaultLazyXFlagAslL()
{
	XFLG = (V_regs.LazyXFlagArgDst >> (32 - V_regs.LazyXFlagArgSrc)) & 1;

	V_regs.LazyXFlagKind = kLazyFlagsDefault;
}

static void NeedDefaultLazyXFlagDefault() {}

typedef void (*NeedLazyFlagP)();

static const NeedLazyFlagP NeedLazyXFlagDispatch[kNumLazyFlagsKinds + 1] = {
	NeedDefaultLazyXFlagDefault /* kLazyFlagsDefault */,
	0 /* kLazyFlagsTstB */,
	0 /* kLazyFlagsTstW */,
	0 /* kLazyFlagsTstL */,
	0 /* kLazyFlagsCmpB */,
	0 /* kLazyFlagsCmpW */,
	0 /* kLazyFlagsCmpL */,
	NeedDefaultLazyXFlagSubB /* kLazyFlagsSubB */,
	NeedDefaultLazyXFlagSubW /* kLazyFlagsSubW */,
	NeedDefaultLazyXFlagSubL /* kLazyFlagsSubL */,
	NeedDefaultLazyXFlagAddB /* kLazyFlagsAddB */,
	NeedDefaultLazyXFlagAddW /* kLazyFlagsAddW */,
	NeedDefaultLazyXFlagAddL /* kLazyFlagsAddL */,
	NeedDefaultLazyXFlagNegB /* kLazyFlagsNegB */,
	NeedDefaultLazyXFlagNegW /* kLazyFlagsNegW */,
	NeedDefaultLazyXFlagNegL /* kLazyFlagsNegL */,
	NeedDefaultLazyXFlagAsr /* kLazyFlagsAsrB */,
	NeedDefaultLazyXFlagAsr /* kLazyFlagsAsrW */,
	NeedDefaultLazyXFlagAsr /* kLazyFlagsAsrL */,
	NeedDefaultLazyXFlagAslB /* kLazyFlagsAslB */,
	NeedDefaultLazyXFlagAslW /* kLazyFlagsAslW */,
	NeedDefaultLazyXFlagAslL /* kLazyFlagsAslL */,
	0 /* kLazyFlagsZSet */,

	0};

static void NeedDefaultLazyXFlag()
{
	(NeedLazyXFlagDispatch[V_regs.LazyXFlagKind])();
}

static void NeedDefaultLazyFlagsTstL()
{
	uint32_t dst = V_regs.LazyFlagArgDst;

	VFLG = CFLG = 0;
	ZFLG = Bool2Bit(dst == 0);
	NFLG = Bool2Bit(ui5r_MSBisSet(dst));

	V_regs.LazyFlagKind = kLazyFlagsDefault;
	NeedDefaultLazyXFlag();
}

static void NeedDefaultLazyFlagsCmpB()
{
	uint32_t src = V_regs.LazyFlagArgSrc;
	uint32_t dst = V_regs.LazyFlagArgDst;
	uint32_t result0 = dst - src;
	uint32_t result1 = ui5r_FromUByte(dst) - ui5r_FromUByte(src);
	uint32_t result = static_cast<uint32_t>(static_cast<int8_t>(result0));

	ZFLG = Bool2Bit(result == 0);
	NFLG = Bool2Bit(ui5r_MSBisSet(result));
	VFLG = (((result0 >> 1) ^ result0) >> 7) & 1;
	CFLG = (result1 >> 8) & 1;

	V_regs.LazyFlagKind = kLazyFlagsDefault;
	NeedDefaultLazyXFlag();
}

static void NeedDefaultLazyFlagsCmpW()
{
	uint32_t result0 = V_regs.LazyFlagArgDst - V_regs.LazyFlagArgSrc;
	uint32_t result = static_cast<uint32_t>(static_cast<int16_t>(result0));

	ZFLG = Bool2Bit(result == 0);
	NFLG = Bool2Bit(ui5r_MSBisSet(result));

	VFLG = (((result0 >> 1) ^ result0) >> 15) & 1;
	{
		uint32_t result1 =
			ui5r_FromUWord(V_regs.LazyFlagArgDst) - ui5r_FromUWord(V_regs.LazyFlagArgSrc);

		CFLG = (result1 >> 16) & 1;
	}

	V_regs.LazyFlagKind = kLazyFlagsDefault;
	NeedDefaultLazyXFlag();
}

static void NeedDefaultLazyFlagsCmpL()
{
	uint32_t src = V_regs.LazyFlagArgSrc;
	uint32_t dst = V_regs.LazyFlagArgDst;
	uint32_t result = static_cast<uint32_t>(dst - src);

	ZFLG = Bool2Bit(result == 0);

	{
		flagtype flgn = Bool2Bit(ui5r_MSBisSet(result));
		flagtype flgs = Bool2Bit(ui5r_MSBisSet(src));
		flagtype flgo = Bool2Bit(ui5r_MSBisSet(dst)) ^ 1;
		flagtype flgsando = flgs & flgo;
		flagtype flgsoro = flgs | flgo;

		NFLG = flgn;
		VFLG = ((flgn | flgsoro) ^ 1) | (flgn & flgsando);
		CFLG = flgsando | (flgn & flgsoro);
	}

	V_regs.LazyFlagKind = kLazyFlagsDefault;
	NeedDefaultLazyXFlag();
}

static void NeedDefaultLazyFlagsSubB()
{
	uint32_t src = V_regs.LazyFlagArgSrc;
	uint32_t dst = V_regs.LazyFlagArgDst;
	uint32_t result0 = dst - src;
	uint32_t result1 = ui5r_FromUByte(dst) - ui5r_FromUByte(src);
	uint32_t result = static_cast<uint32_t>(static_cast<int8_t>(result0));

	ZFLG = Bool2Bit(result == 0);
	NFLG = Bool2Bit(ui5r_MSBisSet(result));
	VFLG = (((result0 >> 1) ^ result0) >> 7) & 1;
	CFLG = (result1 >> 8) & 1;

	XFLG = CFLG;
	V_regs.LazyFlagKind = kLazyFlagsDefault;
	V_regs.LazyXFlagKind = kLazyFlagsDefault;
}

static void NeedDefaultLazyFlagsSubW()
{
	uint32_t result0 = V_regs.LazyFlagArgDst - V_regs.LazyFlagArgSrc;
	uint32_t result = static_cast<uint32_t>(static_cast<int16_t>(result0));

	ZFLG = Bool2Bit(result == 0);
	NFLG = Bool2Bit(ui5r_MSBisSet(result));

	VFLG = (((result0 >> 1) ^ result0) >> 15) & 1;
	{
		uint32_t result1 =
			ui5r_FromUWord(V_regs.LazyFlagArgDst) - ui5r_FromUWord(V_regs.LazyFlagArgSrc);

		CFLG = (result1 >> 16) & 1;
	}

	XFLG = CFLG;
	V_regs.LazyFlagKind = kLazyFlagsDefault;
	V_regs.LazyXFlagKind = kLazyFlagsDefault;
}

static void NeedDefaultLazyFlagsSubL()
{
	uint32_t src = V_regs.LazyFlagArgSrc;
	uint32_t dst = V_regs.LazyFlagArgDst;
	uint32_t result = static_cast<uint32_t>(dst - src);

	ZFLG = Bool2Bit(result == 0);

	{
		flagtype flgn = Bool2Bit(ui5r_MSBisSet(result));
		flagtype flgs = Bool2Bit(ui5r_MSBisSet(src));
		flagtype flgo = Bool2Bit(ui5r_MSBisSet(dst)) ^ 1;
		flagtype flgsando = flgs & flgo;
		flagtype flgsoro = flgs | flgo;

		NFLG = flgn;
		VFLG = ((flgn | flgsoro) ^ 1) | (flgn & flgsando);
		CFLG = flgsando | (flgn & flgsoro);
	}

	XFLG = CFLG;
	V_regs.LazyFlagKind = kLazyFlagsDefault;
	V_regs.LazyXFlagKind = kLazyFlagsDefault;
}

static void NeedDefaultLazyFlagsAddB()
{
	uint32_t src = V_regs.LazyFlagArgSrc;
	uint32_t dst = V_regs.LazyFlagArgDst;
	uint32_t result0 = dst + src;
	uint32_t result1 = ui5r_FromUByte(dst) + ui5r_FromUByte(src);
	uint32_t result = static_cast<uint32_t>(static_cast<int8_t>(result0));

	ZFLG = Bool2Bit(result == 0);
	NFLG = Bool2Bit(ui5r_MSBisSet(result));
	VFLG = (((result0 >> 1) ^ result0) >> 7) & 1;
	CFLG = (result1 >> 8);

	XFLG = CFLG;
	V_regs.LazyFlagKind = kLazyFlagsDefault;
	V_regs.LazyXFlagKind = kLazyFlagsDefault;
}

static void NeedDefaultLazyFlagsAddW()
{
	uint32_t src = V_regs.LazyFlagArgSrc;
	uint32_t dst = V_regs.LazyFlagArgDst;
	uint32_t result0 = dst + src;
	uint32_t result1 = ui5r_FromUWord(dst) + ui5r_FromUWord(src);
	uint32_t result = static_cast<uint32_t>(static_cast<int16_t>(result0));

	ZFLG = Bool2Bit(result == 0);
	NFLG = Bool2Bit(ui5r_MSBisSet(result));
	VFLG = (((result0 >> 1) ^ result0) >> 15) & 1;
	CFLG = (result1 >> 16);

	XFLG = CFLG;
	V_regs.LazyFlagKind = kLazyFlagsDefault;
	V_regs.LazyXFlagKind = kLazyFlagsDefault;
}


static void NeedDefaultLazyFlagsAddL()
{
#if 1
	uint32_t src = V_regs.LazyFlagArgSrc;
	uint32_t dst = V_regs.LazyFlagArgDst;
	uint32_t result = static_cast<uint32_t>(dst + src);

	ZFLG = Bool2Bit(result == 0);
	NFLG = Bool2Bit(ui5r_MSBisSet(result));

	{
		uint32_t result1;
		uint32_t result0;
		uint32_t MidCarry = (ui5r_FromUWord(dst) + ui5r_FromUWord(src)) >> 16;

		dst >>= 16;
		src >>= 16;

		result1 = ui5r_FromUWord(dst) + ui5r_FromUWord(src) + MidCarry;
		CFLG = (result1 >> 16);
		result0 = static_cast<uint32_t>(static_cast<int16_t>(dst)) +
				  static_cast<uint32_t>(static_cast<int16_t>(src)) + MidCarry;
		VFLG = (((result0 >> 1) ^ result0) >> 15) & 1;
	}

	XFLG = CFLG;
	V_regs.LazyFlagKind = kLazyFlagsDefault;
	V_regs.LazyXFlagKind = kLazyFlagsDefault;
#else
	uint32_t result = static_cast<uint32_t>(V_regs.LazyFlagArgDst + V_regs.LazyFlagArgSrc);

	NeedDefaultLazyFlagsAddCommon(result);
#endif
}

static void NeedDefaultLazyFlagsNegCommon(uint32_t dstvalue, uint32_t result)
{
	flagtype flgs = Bool2Bit(ui5r_MSBisSet(dstvalue));
	flagtype flgn = Bool2Bit(ui5r_MSBisSet(result));

	ZFLG = Bool2Bit(result == 0);
	NFLG = flgn;
	VFLG = flgs & flgn;
	CFLG = flgs | flgn;

	XFLG = CFLG;
	V_regs.LazyFlagKind = kLazyFlagsDefault;
	V_regs.LazyXFlagKind = kLazyFlagsDefault;
}

static void NeedDefaultLazyFlagsNegB()
{
	uint32_t dstvalue = V_regs.LazyFlagArgDst;
	uint32_t result = static_cast<uint32_t>(static_cast<int8_t>(0 - dstvalue));

	NeedDefaultLazyFlagsNegCommon(dstvalue, result);
}

static void NeedDefaultLazyFlagsNegW()
{
	uint32_t dstvalue = V_regs.LazyFlagArgDst;
	uint32_t result = static_cast<uint32_t>(static_cast<int16_t>(0 - dstvalue));

	NeedDefaultLazyFlagsNegCommon(dstvalue, result);
}

static void NeedDefaultLazyFlagsNegL()
{
	uint32_t dstvalue = V_regs.LazyFlagArgDst;
	uint32_t result = static_cast<uint32_t>(0 - dstvalue);

	NeedDefaultLazyFlagsNegCommon(dstvalue, result);
}

static void NeedDefaultLazyFlagsAsr()
{
	uint32_t cnt = V_regs.LazyFlagArgSrc;
	uint32_t dst = V_regs.LazyFlagArgDst;

	NFLG = Bool2Bit(ui5r_MSBisSet(dst));
	VFLG = 0;

	CFLG = ((dst >> (cnt - 1)) & 1);
	dst = Ui5rASR(dst, cnt);
	ZFLG = Bool2Bit(dst == 0);

	XFLG = CFLG;
	V_regs.LazyXFlagKind = kLazyFlagsDefault;
	V_regs.LazyFlagKind = kLazyFlagsDefault;
}

static void NeedDefaultLazyFlagsAslB()
{
	uint32_t cnt = V_regs.LazyFlagArgSrc;
	uint32_t dst = V_regs.LazyFlagArgDst;
	uint32_t dstvalue0 = dst;
	uint32_t comparevalue;

	dst = dst << (cnt - 1);
	dst = static_cast<uint32_t>(static_cast<int8_t>(dst));
	CFLG = Bool2Bit(ui5r_MSBisSet(dst));
	dst = dst << 1;
	dst = static_cast<uint32_t>(static_cast<int8_t>(dst));
	comparevalue = Ui5rASR(dst, cnt);
	VFLG = Bool2Bit(comparevalue != dstvalue0);
	ZFLG = Bool2Bit(dst == 0);
	NFLG = Bool2Bit(ui5r_MSBisSet(dst));

	XFLG = CFLG;
	V_regs.LazyFlagKind = kLazyFlagsDefault;
	V_regs.LazyXFlagKind = kLazyFlagsDefault;
}

static void NeedDefaultLazyFlagsAslW()
{
	uint32_t cnt = V_regs.LazyFlagArgSrc;
	uint32_t dst = V_regs.LazyFlagArgDst;
	uint32_t dstvalue0 = dst;
	uint32_t comparevalue;

	dst = dst << (cnt - 1);
	dst = static_cast<uint32_t>(static_cast<int16_t>(dst));
	CFLG = Bool2Bit(ui5r_MSBisSet(dst));
	dst = dst << 1;
	dst = static_cast<uint32_t>(static_cast<int16_t>(dst));
	comparevalue = Ui5rASR(dst, cnt);
	VFLG = Bool2Bit(comparevalue != dstvalue0);
	ZFLG = Bool2Bit(dst == 0);
	NFLG = Bool2Bit(ui5r_MSBisSet(dst));

	XFLG = CFLG;
	V_regs.LazyFlagKind = kLazyFlagsDefault;
	V_regs.LazyXFlagKind = kLazyFlagsDefault;
}

static void NeedDefaultLazyFlagsAslL()
{
	uint32_t cnt = V_regs.LazyFlagArgSrc;
	uint32_t dst = V_regs.LazyFlagArgDst;
	uint32_t dstvalue0 = dst;
	uint32_t comparevalue;

	dst = dst << (cnt - 1);
	dst = static_cast<uint32_t>(dst);
	CFLG = Bool2Bit(ui5r_MSBisSet(dst));
	dst = dst << 1;
	dst = static_cast<uint32_t>(dst);
	comparevalue = Ui5rASR(dst, cnt);
	VFLG = Bool2Bit(comparevalue != dstvalue0);
	ZFLG = Bool2Bit(dst == 0);
	NFLG = Bool2Bit(ui5r_MSBisSet(dst));

	XFLG = CFLG;
	V_regs.LazyFlagKind = kLazyFlagsDefault;
	V_regs.LazyXFlagKind = kLazyFlagsDefault;
}

static void NeedDefaultLazyFlagsZSet();

static const NeedLazyFlagP NeedLazyFlagDispatch[kNumLazyFlagsKinds + 1] = {
	NeedDefaultLazyXFlag /* kLazyFlagsDefault */,
	0 /* kLazyFlagsTstB */,
	0 /* kLazyFlagsTstW */,
	NeedDefaultLazyFlagsTstL /* kLazyFlagsTstL */,
	NeedDefaultLazyFlagsCmpB /* kLazyFlagsCmpB */,
	NeedDefaultLazyFlagsCmpW /* kLazyFlagsCmpW */,
	NeedDefaultLazyFlagsCmpL /* kLazyFlagsCmpL */,
	NeedDefaultLazyFlagsSubB /* kLazyFlagsSubB */,
	NeedDefaultLazyFlagsSubW /* kLazyFlagsSubW */,
	NeedDefaultLazyFlagsSubL /* kLazyFlagsSubL */,
	NeedDefaultLazyFlagsAddB /* kLazyFlagsAddB */,
	NeedDefaultLazyFlagsAddW /* kLazyFlagsAddW */,
	NeedDefaultLazyFlagsAddL /* kLazyFlagsAddL */,
	NeedDefaultLazyFlagsNegB /* kLazyFlagsNegB */,
	NeedDefaultLazyFlagsNegW /* kLazyFlagsNegW */,
	NeedDefaultLazyFlagsNegL /* kLazyFlagsNegL */,
	NeedDefaultLazyFlagsAsr /* kLazyFlagsAsrB */,
	NeedDefaultLazyFlagsAsr /* kLazyFlagsAsrW */,
	NeedDefaultLazyFlagsAsr /* kLazyFlagsAsrL */,
	NeedDefaultLazyFlagsAslB /* kLazyFlagsAslB */,
	NeedDefaultLazyFlagsAslW /* kLazyFlagsAslW */,
	NeedDefaultLazyFlagsAslL /* kLazyFlagsAslL */,
	NeedDefaultLazyFlagsZSet /* kLazyFlagsZSet */,

	0};

static void NeedDefaultLazyAllFlags0()
{
	(NeedLazyFlagDispatch[V_regs.LazyFlagKind])();
}

#define NeedDefaultLazyAllFlags NeedDefaultLazyAllFlags0

#define HaveSetUpFlags()

static void NeedDefaultLazyFlagsZSet()
{
	flagtype SaveZFLG = ZFLG;

	V_regs.LazyFlagKind = V_regs.LazyFlagZSavedKind;
	NeedDefaultLazyAllFlags();

	ZFLG = SaveZFLG;
}

static void cctrue_Dflt(cond_actP t_act, cond_actP f_act)
{
	NeedDefaultLazyAllFlags();
	cctrue(t_act, f_act);
}


static void DoCodeCmpB()
{
	uint32_t dstvalue = DecodeGetSrcGetDstValue();

	V_regs.LazyFlagKind = kLazyFlagsCmpB;
	V_regs.LazyFlagArgSrc = V_regs.SrcVal;
	V_regs.LazyFlagArgDst = dstvalue;

	HaveSetUpFlags();
}

static void DoCodeCmpW()
{
	uint32_t dstvalue = DecodeGetSrcGetDstValue();

	V_regs.LazyFlagKind = kLazyFlagsCmpW;
	V_regs.LazyFlagArgSrc = V_regs.SrcVal;
	V_regs.LazyFlagArgDst = dstvalue;

	HaveSetUpFlags();
}

static void DoCodeCmpL()
{
	uint32_t dstvalue = DecodeGetSrcGetDstValue();

	V_regs.LazyFlagKind = kLazyFlagsCmpL;
	V_regs.LazyFlagArgSrc = V_regs.SrcVal;
	V_regs.LazyFlagArgDst = dstvalue;

	HaveSetUpFlags();
}

static void DoCodeMoveL()
{
	uint32_t src = DecodeGetSrcValue();

	V_regs.LazyFlagKind = kLazyFlagsTstL;
	V_regs.LazyFlagArgDst = src;

	HaveSetUpFlags();

	DecodeSetDstValue(src);
}

static void DoCodeMoveW()
{
	uint32_t src = DecodeGetSrcValue();

	V_regs.LazyFlagKind = kLazyFlagsTstL;
	V_regs.LazyFlagArgDst = src;

	HaveSetUpFlags();

	DecodeSetDstValue(src);
}

static void DoCodeMoveB()
{
	uint32_t src = DecodeGetSrcValue();

	V_regs.LazyFlagKind = kLazyFlagsTstL;
	V_regs.LazyFlagArgDst = src;

	HaveSetUpFlags();

	DecodeSetDstValue(src);
}

static void DoCodeTst()
{
	/* Tst 01001010ssmmmrrr */

	uint32_t srcvalue = DecodeGetDstValue();

	V_regs.LazyFlagKind = kLazyFlagsTstL;
	V_regs.LazyFlagArgDst = srcvalue;

	HaveSetUpFlags();
}

static inline void BranchBy(int32_t offset)
{
	if ((offset & 1) != 0) [[unlikely]]
		CheckJump(m68k_getpc() + offset);

	uint8_t *s = V_pc_p + offset;

	s_flowChanged = true;
	V_pc_p = s;

	if (s >= V_pc_pHi || s < V_regs.pc_pLo) [[unlikely]]
	{
		Recalc_PC_Block();
	}
}

static void DoCodeBraB()
{
	BranchBy((int32_t)(int8_t)(uint8_t)(V_regs.CurDecOpY.v[1].ArgDat));
}

static void DoCodeBraW()
{
	/* note that pc not incremented here */
	if (V_pc_p >= V_pc_pHi) [[unlikely]]
		CheckFetched();
	BranchBy((int32_t)(int16_t)(uint16_t)do_get_mem_word(V_pc_p));
}

static void DoCodeBccB_t()
{
	V_MaxCyclesToGo -= (10 * kCycleScale + 2 * RD_AVG_XTRA_CYC);
	DoCodeBraB();
}

static void DoCodeBccB_f()
{
	V_MaxCyclesToGo -= (8 * kCycleScale + RD_AVG_XTRA_CYC);
	/* do nothing */
}

static void DoCodeBccB()
{
	/* Bcc 0110ccccnnnnnnnn */
	cctrue(DoCodeBccB_t, DoCodeBccB_f);
}

static void SkipiWord()
{
	V_pc_p += 2;

	if (V_pc_p >= V_pc_pHi) [[unlikely]]
	{
		NextPCBlock();
	}
}

static void DoCodeBccW_t()
{
	V_MaxCyclesToGo -= (10 * kCycleScale + 2 * RD_AVG_XTRA_CYC);
	DoCodeBraW();
}

static void DoCodeBccW_f()
{
	V_MaxCyclesToGo -= (12 * kCycleScale + 2 * RD_AVG_XTRA_CYC);
	SkipiWord();
}

static void DoCodeBccW()
{
	/* Bcc 0110ccccnnnnnnnn */
	cctrue(DoCodeBccW_t, DoCodeBccW_f);
}


static void DoCodeDBF()
{
	/* DBcc 0101cccc11001ddd */

	uint32_t dstreg = V_regs.CurDecOpY.v[1].ArgDat;
	uint32_t *dstp = &V_regs.regs[dstreg];
	uint32_t dstvalue = static_cast<uint32_t>(static_cast<int16_t>(*dstp));

	--dstvalue;
	*dstp = (*dstp & ~0xffff) | ((dstvalue) & 0xffff);

	if (static_cast<int32_t>(dstvalue) == -1)
	{
		V_MaxCyclesToGo -= (14 * kCycleScale + 3 * RD_AVG_XTRA_CYC);
		SkipiWord();
	}
	else
	{
		V_MaxCyclesToGo -= (10 * kCycleScale + 2 * RD_AVG_XTRA_CYC);
		DoCodeBraW();
	}
}

static void DoCodeDBcc_t()
{
	V_MaxCyclesToGo -= (12 * kCycleScale + 2 * RD_AVG_XTRA_CYC);
	SkipiWord();
}

static void DoCodeDBcc()
{
	/* DBcc 0101cccc11001ddd */

	cctrue(DoCodeDBcc_t, DoCodeDBF);
}

static void DoCodeSwap()
{
	/* Swap 0100100001000rrr */
	uint32_t dstreg = V_regs.CurDecOpY.v[1].ArgDat;
	uint32_t *dstp = &V_regs.regs[dstreg];
	uint32_t src = *dstp;
	uint32_t dst = static_cast<uint32_t>(((src >> 16) & 0xFFFF) | ((src & 0xFFFF) << 16));

	V_regs.LazyFlagKind = kLazyFlagsTstL;
	V_regs.LazyFlagArgDst = dst;

	HaveSetUpFlags();

	*dstp = dst;
}

static void DoCodeMoveA() /* MOVE */
{
	uint32_t src = DecodeGetSrcValue();
	uint32_t dstreg = V_regs.CurDecOpY.v[1].ArgDat;

	m68k_areg(dstreg) = src;
}

static void DoCodeMoveQ()
{
	/* MoveQ 0111ddd0nnnnnnnn */
	uint32_t src = static_cast<uint32_t>(static_cast<int8_t>(V_regs.CurDecOpY.v[0].ArgDat));
	uint32_t dstreg = V_regs.CurDecOpY.v[1].ArgDat;

	V_regs.LazyFlagKind = kLazyFlagsTstL;
	V_regs.LazyFlagArgDst = src;

	HaveSetUpFlags();

	m68k_dreg(dstreg) = src;
}

static void DoCodeAddB()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValue();
	uint32_t srcvalue = V_regs.SrcVal;
	uint32_t result = static_cast<uint32_t>(static_cast<int8_t>(dstvalue + srcvalue));

	V_regs.LazyFlagKind = kLazyFlagsAddB;
	V_regs.LazyFlagArgSrc = srcvalue;
	V_regs.LazyFlagArgDst = dstvalue;

	V_regs.LazyXFlagKind = kLazyFlagsAddB;
	V_regs.LazyXFlagArgSrc = srcvalue;
	V_regs.LazyXFlagArgDst = dstvalue;

	HaveSetUpFlags();

	ArgSetDstValue(result);
}

static void DoCodeAddW()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValue();
	uint32_t srcvalue = V_regs.SrcVal;
	uint32_t result = static_cast<uint32_t>(static_cast<int16_t>(dstvalue + srcvalue));

	V_regs.LazyFlagKind = kLazyFlagsAddW;
	V_regs.LazyFlagArgSrc = srcvalue;
	V_regs.LazyFlagArgDst = dstvalue;

	V_regs.LazyXFlagKind = kLazyFlagsAddW;
	V_regs.LazyXFlagArgSrc = srcvalue;
	V_regs.LazyXFlagArgDst = dstvalue;

	HaveSetUpFlags();

	ArgSetDstValue(result);
}

static void DoCodeAddL()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValue();
	uint32_t srcvalue = V_regs.SrcVal;
	uint32_t result = static_cast<uint32_t>(dstvalue + srcvalue);

	V_regs.LazyFlagKind = kLazyFlagsAddL;
	V_regs.LazyFlagArgSrc = srcvalue;
	V_regs.LazyFlagArgDst = dstvalue;

	V_regs.LazyXFlagKind = kLazyFlagsAddL;
	V_regs.LazyXFlagArgSrc = srcvalue;
	V_regs.LazyXFlagArgDst = dstvalue;

	HaveSetUpFlags();

	ArgSetDstValue(result);
}

static void DoCodeSubB()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValue();
	uint32_t srcvalue = V_regs.SrcVal;
	uint32_t result = static_cast<uint32_t>(static_cast<int8_t>(dstvalue - srcvalue));

	V_regs.LazyFlagKind = kLazyFlagsSubB;
	V_regs.LazyFlagArgSrc = srcvalue;
	V_regs.LazyFlagArgDst = dstvalue;

	V_regs.LazyXFlagKind = kLazyFlagsSubB;
	V_regs.LazyXFlagArgSrc = srcvalue;
	V_regs.LazyXFlagArgDst = dstvalue;

	HaveSetUpFlags();

	ArgSetDstValue(result);
}

static void DoCodeSubW()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValue();
	uint32_t srcvalue = V_regs.SrcVal;
	uint32_t result = static_cast<uint32_t>(static_cast<int16_t>(dstvalue - srcvalue));

	V_regs.LazyFlagKind = kLazyFlagsSubW;
	V_regs.LazyFlagArgSrc = srcvalue;
	V_regs.LazyFlagArgDst = dstvalue;

	V_regs.LazyXFlagKind = kLazyFlagsSubW;
	V_regs.LazyXFlagArgSrc = srcvalue;
	V_regs.LazyXFlagArgDst = dstvalue;

	HaveSetUpFlags();

	ArgSetDstValue(result);
}

static void DoCodeSubL()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValue();
	uint32_t srcvalue = V_regs.SrcVal;
	uint32_t result = static_cast<uint32_t>(dstvalue - srcvalue);

	V_regs.LazyFlagKind = kLazyFlagsSubL;
	V_regs.LazyFlagArgSrc = srcvalue;
	V_regs.LazyFlagArgDst = dstvalue;

	V_regs.LazyXFlagKind = kLazyFlagsSubL;
	V_regs.LazyXFlagArgSrc = srcvalue;
	V_regs.LazyXFlagArgDst = dstvalue;

	HaveSetUpFlags();

	ArgSetDstValue(result);
}

static void DoCodeLea()
{
	/* Lea 0100aaa111mmmrrr */
	uint32_t DstAddr = DecodeDst();
	uint32_t dstreg = V_regs.CurDecOpY.v[0].ArgDat;

	m68k_areg(dstreg) = DstAddr;
}

static void DoCodePEA()
{
	/* PEA 0100100001mmmrrr */
	uint32_t DstAddr = DecodeDst();

	m68k_areg(7) -= 4;
	put_long(m68k_areg(7), DstAddr);
}

static void DoCodeBsrB()
{
	m68k_areg(7) -= 4;
	put_long(m68k_areg(7), m68k_getpc());
	DoCodeBraB();
}

static void DoCodeBsrW()
{
	m68k_areg(7) -= 4;
	put_long(m68k_areg(7), m68k_getpc() + 2);
	DoCodeBraW();
}

#define m68k_logExceptions 0


#ifndef WantDumpAJump
#define WantDumpAJump 0
#endif

#if WantDumpAJump
static inline void DumpAJump(uint32_t toaddr)
{
	uint32_t fromaddr = m68k_getpc();
	if ((toaddr > fromaddr) || (toaddr < V_regs.pc))
	{
		dbglog_writeHex(fromaddr);
		dbglog_writeCStr(",");
		dbglog_writeHex(toaddr);
		dbglog_writeReturn();
	}
}
#endif

static void m68k_setpc(uint32_t newpc)
{
#if WantDumpAJump
	DumpAJump(newpc);
#endif

	CheckJump(newpc);

	s_flowChanged = true;
	V_pc_p = V_regs.pc_pLo + (newpc - V_regs.pc);
	if (V_pc_p >= V_pc_pHi || V_pc_p < V_regs.pc_pLo) [[unlikely]]
	{
		Recalc_PC_Block();
	}
}

static void DoCodeJsr()
{
	/* Jsr 0100111010mmmrrr */
	uint32_t DstAddr = DecodeDst();

	/* The 68000 goes there before it saves the return address.  BSR does the reverse. */
	if (!s_cpuConfig->has68020()) CheckJump(DstAddr);

	m68k_areg(7) -= 4;
	put_long(m68k_areg(7), m68k_getpc());
	m68k_setpc(DstAddr);
}

static void DoCodeLinkA6()
{
	uint32_t stackp = m68k_areg(7);
	stackp -= 4;
	put_long(stackp, m68k_areg(6));
	m68k_areg(6) = stackp;
	m68k_areg(7) = stackp + nextiSWord();
}

static void DoCodeUnlkA6()
{
	uint32_t src = m68k_areg(6);
	m68k_areg(6) = get_long(src);
	m68k_areg(7) = src + 4;
}

static void DoCodeRts()
{
	/* Rts 0100111001110101 */
	uint32_t NewPC = get_long(m68k_areg(7));
	m68k_areg(7) += 4;
	m68k_setpc(NewPC);
}

static void DoCodeJmp()
{
	/* JMP 0100111011mmmrrr */
	uint32_t DstAddr = DecodeDst();

	m68k_setpc(DstAddr);
}

static void DoCodeClr()
{
	/* Clr 01000010ssmmmrrr */

	DecodeReadThenSetDstValue(0);

	V_regs.LazyFlagKind = kLazyFlagsTstL;
	V_regs.LazyFlagArgDst = 0;

	HaveSetUpFlags();
}

static void DoCodeAddA()
{
	/* ADDA 1101dddm11mmmrrr */
	uint32_t dstvalue = DecodeGetSrcSetDstValue();

	ArgSetDstValue(dstvalue + V_regs.SrcVal);
}

static void DoCodeSubA()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValue();

	ArgSetDstValue(dstvalue - V_regs.SrcVal);
}

static void DoCodeCmpA()
{
	uint32_t dstvalue = DecodeGetSrcGetDstValue();

	V_regs.LazyFlagKind = kLazyFlagsCmpL;
	V_regs.LazyFlagArgSrc = V_regs.SrcVal;
	V_regs.LazyFlagArgDst = dstvalue;

	HaveSetUpFlags();
}

static uint16_t m68k_getCR()
{
	NeedDefaultLazyAllFlags();

	return (XFLG << 4) | (NFLG << 3) | (ZFLG << 2) | (VFLG << 1) | CFLG;
}

static void m68k_setCR(uint16_t newcr)
{
	XFLG = (newcr >> 4) & 1;
	NFLG = (newcr >> 3) & 1;
	ZFLG = (newcr >> 2) & 1;
	VFLG = (newcr >> 1) & 1;
	CFLG = newcr & 1;

	V_regs.LazyFlagKind = kLazyFlagsDefault;
	V_regs.LazyXFlagKind = kLazyFlagsDefault;
}


static uint16_t m68k_getSR()
{
	uint16_t sr = m68k_getCR() | (V_regs.t1 << 15) | (V_regs.s << 13) | (V_regs.intmask << 8);
	if (s_cpuConfig->has68020())
	{
		sr |= (V_regs.t0 << 14) | (V_regs.m << 12);
	}
	return sr;
}

static void NeedToGetOut()
{
	if (V_MaxCyclesToGo <= 0)
	{
		/*
			already have gotten out, and exception processing has
			caused another exception, such as because a bad
			stack pointer pointing to a memory mapped device.
		*/
	}
	else
	{
		V_regs.MoreCyclesToGo += V_MaxCyclesToGo;
		/* not counting the current instruction */
		V_MaxCyclesToGo = 0;
	}
}

static void SetExternalInterruptPending()
{
	V_regs.ExternalInterruptPending = true;
	NeedToGetOut();
}

static void SupervisorChanged();
static uint32_t ReadVector(uint32_t addr);

static void m68k_setSR(uint16_t newsr)
{
	uint32_t *pnewstk;
	uint32_t *poldstk = (V_regs.s != 0)
							? ((s_cpuConfig->has68020() && V_regs.m != 0) ? &V_regs.msp : &V_regs.isp)
							: &V_regs.usp;
	uint32_t oldintmask = V_regs.intmask;
	const flagtype wasSupervisor = V_regs.s;

	V_regs.t1 = (newsr >> 15) & 1;
	if (s_cpuConfig->has68020())
	{
		V_regs.t0 = (newsr >> 14) & 1;
		if (V_regs.t0 != 0)
		{
			REPORT_ABNORMAL_ID(AbnormalID::kCPU_t0_flag_set_in_m68k_setSR,
							   "t0 flag set in m68k_setSR");
		}
	}
	V_regs.s = (newsr >> 13) & 1;
	if (s_cpuConfig->has68020())
	{
		V_regs.m = (newsr >> 12) & 1;
		if (V_regs.m != 0)
		{
			REPORT_ABNORMAL_ID(AbnormalID::kCPU_m_flag_set_in_m68k_setSR,
							   "m flag set in m68k_setSR");
		}
	}
	V_regs.intmask = (newsr >> 8) & 7;

	pnewstk = (V_regs.s != 0)
				  ? ((s_cpuConfig->has68020() && V_regs.m != 0) ? &V_regs.msp : &V_regs.isp)
				  : &V_regs.usp;

	if (poldstk != pnewstk)
	{
		*poldstk = m68k_areg(7);
		m68k_areg(7) = *pnewstk;
	}

	if (V_regs.intmask != oldintmask)
	{
		SetExternalInterruptPending();
	}

	if (V_regs.t1 != 0 || V_regs.t0 != 0)
	{
		NeedToGetOut();
	}
	s_flowChanged = true;

	m68k_setCR(newsr);
	if (s_is68030 && V_regs.s != wasSupervisor) SupervisorChanged();
}

static constexpr int kBusErrorVector = 2;
static constexpr int kAddressErrorVector = 3;
static constexpr int kMmuConfigurationVector = 56;

/* What a 68020 or a 68030 saves for a bus or address error: the long frame, format $B.  The rest
   of the frame is internal to the chip. */
struct LongFaultFrame
{
	uint16_t status = 0;
	uint32_t address = 0; /* of the data */
	uint32_t output = 0;  /* that it wanted to write */
	uint32_t stageBAddress = 0;

	/* Ours, for the RTE: see m68k_030.h */
	uint32_t token = 0;
	uint32_t pc = 0;
	uint16_t oldStatus = 0;
};
static LongFaultFrame s_faultFrame;

/* Down to its format word */
static void PushLongFaultFrame(const LongFaultFrame &f, int nr)
{
	auto word = [](uint16_t w) { put_word(m68k_areg(7) -= 2, w); };
	auto lng = [](uint32_t l) { put_long(m68k_areg(7) -= 4, l); };

	for (int i = 0; i < 6; i++)
		lng(0); /* internal registers */
	lng(uint32_t{f.oldStatus} << 16);
	lng(f.pc);
	lng(f.token);
	lng(0), lng(0);		  /* internal registers, version */
	lng(0);				  /* data input buffer */
	lng(0);				  /* internal registers */
	lng(f.stageBAddress); /* stage B address */
	lng(0), lng(0);		  /* internal registers */
	lng(f.output);		  /* data output buffer */
	lng(0);				  /* internal registers */
	lng(f.address);		  /* data cycle fault address */
	word(0), word(0);	  /* instruction pipe, stages B and C */
	word(f.status);
	word(0); /* internal register */
	word(static_cast<uint16_t>(0xB000 + nr * 4));
}

/* A 68020: software looks at the address */
static LongFaultFrame SimpleFaultFrame(uint32_t addr)
{
	static constexpr uint16_t kReadWord = 0x0060;
	static constexpr uint16_t kProgram = 0x0002, kSupervisor = 0x0004;
	LongFaultFrame f;
	f.status = kReadWord | kProgram | (V_regs.s ? kSupervisor : 0);
	f.address = f.stageBAddress = addr;
	return f;
}

/* What a coprocessor adds to the frame of an exception in the middle of its instruction */
struct CoprocessorFault
{
	uint32_t instruction;
	uint16_t opcode;
	uint32_t address; /* of the operand */
};
static std::optional<CoprocessorFault> s_coprocessorFault;

/*
	The mid-instruction frame (format $9), down to its format word
*/
static void PushCoprocessorFrame(const CoprocessorFault &fault, int nr)
{
	put_long(m68k_areg(7) -= 4, fault.address);
	put_word(m68k_areg(7) -= 2, fault.opcode);
	put_word(m68k_areg(7) -= 2, 0); /* internal register */
	put_long(m68k_areg(7) -= 4, fault.instruction);
	put_word(m68k_areg(7) -= 2, static_cast<uint16_t>(0x9000 + nr * 4));
}

static bool IsInterrupt(int nr)
{
	return nr >= 25 && nr <= 31;
}

/* The instruction was executed, and caused the exception: a trace comes after it. After the
   others, such as an illegal instruction, there is none. */
static bool IsInstructionTrap(int nr)
{
	return (nr >= 5 && nr <= 7) || (nr >= 32 && nr <= 47) || nr == kMmuConfigurationVector;
}

/*
	After the frame of an interrupt on the master stack, a 68020 goes to the interrupt
	stack, and puts a copy of the frame there. RTE uses it to come back.
*/
static void SwitchToInterruptStack(int nr, uint16_t savedSR)
{
	static constexpr uint16_t kSupervisor = 0x2000; /* always set in the copy */

	V_regs.msp = m68k_areg(7);
	V_regs.m = 0;
	m68k_areg(7) = V_regs.isp;
	put_word(m68k_areg(7) -= 2, 0x1000 + nr * 4);
	put_long(m68k_areg(7) -= 4, m68k_getpc());
	put_word(m68k_areg(7) -= 2, savedSR | kSupervisor);
}

static void ExceptionTo(uint32_t newpc, int nr)
{
	uint16_t saveSR = m68k_getSR();

	V_regs.Stopped = false;

	if (0 == V_regs.s)
	{
		V_regs.usp = m68k_areg(7);
		m68k_areg(7) = (s_cpuConfig->has68020() && V_regs.m != 0) ? V_regs.msp : V_regs.isp;
		V_regs.s = 1;
		if (s_is68030) SupervisorChanged();
	}
	if (s_cpuConfig->has68020())
	{
		switch (nr)
		{
			case 5: /* Zero Divide */
			case 6: /* CHK, CHK2 */
			case 7: /* cpTRAPcc, TRAPCcc, TRAPv */
			case 9: /* Trace */
			case kMmuConfigurationVector:
				m68k_areg(7) -= 4;
				put_long(m68k_areg(7), s_instructionPC);
				m68k_areg(7) -= 2;
				put_word(m68k_areg(7), 0x2000 + nr * 4);
				break;
			case kBusErrorVector:
			case kAddressErrorVector:
				PushLongFaultFrame(s_faultFrame, nr);
				break;
			default:
				if (s_coprocessorFault)
				{
					PushCoprocessorFrame(*s_coprocessorFault, nr);
					break;
				}
				m68k_areg(7) -= 2;
				put_word(m68k_areg(7), nr * 4);
				break;
		}
	}
	m68k_areg(7) -= 4;
	put_long(m68k_areg(7), m68k_getpc());
	m68k_areg(7) -= 2;
	put_word(m68k_areg(7), saveSR);
	V_regs.t1 = 0;
	if (s_cpuConfig->has68020())
	{
		V_regs.t0 = 0;
		if (V_regs.m != 0 && IsInterrupt(nr)) SwitchToInterruptStack(nr, saveSR);
	}
	if (!IsInstructionTrap(nr)) V_regs.TracePending = false;
	if ((newpc & 1) != 0 && s_cpuAccess) [[unlikely]]
		throw AddressError{newpc, AddressError::Jump, false};
	m68k_setpc(newpc);
}

static void Exception(int nr)
{
	uint32_t vectorAddr = 4 * nr;
	if (s_cpuConfig->has68020())
	{
		vectorAddr += V_regs.vbr;
	}
	ExceptionTo(ReadVector(vectorAddr), nr);
}


static void DoCodeA()
{
	BackupPC();
	uint16_t tw = do_get_mem_word(V_pc_p);

	if (guest::g_isFlushWanted) [[unlikely]]
	{
		if (const auto pc = guest::FlushOnTrap(tw, m68k_getPC_public()))
		{
			m68k_setpc(*pc);
			return;
		}
	}

	static constexpr uint16_t kSysError = 0xA9C9;
	if (tw == kSysError) [[unlikely]]
		guest::NoteSystemError(static_cast<uint16_t>(V_regs.regs[0]));

	trap_counter_record(tw);

	/* Debugger trap hook */
	if (g_debuggerActive)
	{
		Debugger::instance()->trapHook(tw);
	}

	g_tracer.enter(tw);
	Exception(0xA);
}

static uint16_t nextiword_nm()
/* NOT sign extended */
{
	return nextiword();
}

static void DoCodeMOVEMRmML()
{
	/* MOVEM reg to mem 01001000111100rrr */
	int16_t z;
	uint32_t regmask = nextiword_nm();
	uint32_t dstreg = V_regs.CurDecOpY.v[1].ArgDat;
	uint32_t *dstp = &V_regs.regs[dstreg];
	uint32_t p = *dstp;

	/* If it is in the list, the 68020 stores the address register minus one operand, and
	   the 68000 its initial value */
	if (s_cpuConfig->has68020()) *dstp = p - 4;
	for (z = 16; --z >= 0;)
	{
		if ((regmask & (1 << (15 - z))) != 0)
		{
			V_MaxCyclesToGo -= (8 * kCycleScale + 2 * WR_AVG_XTRA_CYC);
			p -= 4;
			put_long(p, V_regs.regs[z]);
		}
	}
	*dstp = p;
}

static void DoCodeMOVEMApRL()
{
	/* MOVEM mem to reg 01001100111011rrr */
	int16_t z;
	uint32_t regmask = nextiword_nm();
	uint32_t dstreg = V_regs.CurDecOpY.v[1].ArgDat;
	uint32_t *dstp = &V_regs.regs[dstreg];
	uint32_t p = *dstp;

	for (z = 0; z < 16; ++z)
	{
		if ((regmask & (1 << z)) != 0)
		{
			V_MaxCyclesToGo -= (8 * kCycleScale + 2 * RD_AVG_XTRA_CYC);
			V_regs.regs[z] = get_long(p);
			p += 4;
		}
	}
	*dstp = p;
}

static void SetCCRforAddX(uint32_t dstvalue, uint32_t srcvalue, uint32_t result)
{
	ZFLG &= Bool2Bit(result == 0);

	{
		flagtype flgs = Bool2Bit(ui5r_MSBisSet(srcvalue));
		flagtype flgo = Bool2Bit(ui5r_MSBisSet(dstvalue));
		flagtype flgsando = flgs & flgo;
		flagtype flgsoro = flgs | flgo;
		flagtype flgn = Bool2Bit(ui5r_MSBisSet(result));

		NFLG = flgn;
		flgn ^= 1;
		VFLG = ((flgn | flgsoro) ^ 1) | (flgn & flgsando);
		XFLG = CFLG = flgsando | (flgn & flgsoro);
	}

	ArgSetDstValue(result);
}

static void DoCodeAddXB()
{
	NeedDefaultLazyAllFlags();

	{
		uint32_t dstvalue = DecodeGetSrcSetDstValue();
		uint32_t srcvalue = V_regs.SrcVal;
		uint32_t result = static_cast<uint32_t>(static_cast<int8_t>(XFLG + dstvalue + srcvalue));

		SetCCRforAddX(dstvalue, srcvalue, result);
	}
}

static void DoCodeAddXW()
{
	if ((kLazyFlagsDefault != V_regs.LazyFlagKind) || (kLazyFlagsDefault != V_regs.LazyXFlagKind))
	{
		NeedDefaultLazyAllFlags();
	}

	{
		uint32_t dstvalue = DecodeGetSrcSetDstValue();
		uint32_t srcvalue = V_regs.SrcVal;
		uint32_t result = static_cast<uint32_t>(static_cast<int16_t>(XFLG + dstvalue + srcvalue));

		SetCCRforAddX(dstvalue, srcvalue, result);
	}
}

static void DoCodeAddXL()
{
	if (kLazyFlagsAddL == V_regs.LazyFlagKind)
	{
		uint32_t src = V_regs.LazyFlagArgSrc;
		uint32_t dst = V_regs.LazyFlagArgDst;
		uint32_t result = ui5r_FromULong(dst + src);

		ZFLG = Bool2Bit(result == 0);
		XFLG = Bool2Bit(result < src);

		V_regs.LazyFlagKind = kLazyFlagsDefault;
		V_regs.LazyXFlagKind = kLazyFlagsDefault;
	}
	else if ((kLazyFlagsDefault == V_regs.LazyFlagKind) &&
			 (kLazyFlagsDefault == V_regs.LazyXFlagKind))
	{
		/* ok */
	}
	else
	{
		NeedDefaultLazyAllFlags();
	}

	{
		uint32_t dstvalue = DecodeGetSrcSetDstValue();
		uint32_t srcvalue = V_regs.SrcVal;
		uint32_t result = static_cast<uint32_t>(XFLG + dstvalue + srcvalue);

		SetCCRforAddX(dstvalue, srcvalue, result);
	}
}

static void SetCCRforSubX(uint32_t dstvalue, uint32_t srcvalue, uint32_t result)
{
	ZFLG &= Bool2Bit(result == 0);

	{
		flagtype flgs = Bool2Bit(ui5r_MSBisSet(srcvalue));
		flagtype flgo = Bool2Bit(ui5r_MSBisSet(dstvalue)) ^ 1;
		flagtype flgsando = flgs & flgo;
		flagtype flgsoro = flgs | flgo;
		flagtype flgn = Bool2Bit(ui5r_MSBisSet(result));

		NFLG = flgn;
		VFLG = ((flgn | flgsoro) ^ 1) | (flgn & flgsando);
		XFLG = CFLG = flgsando | (flgn & flgsoro);
	}

	ArgSetDstValue(result);
}

static void DoCodeSubXB()
{
	NeedDefaultLazyAllFlags();

	{
		uint32_t dstvalue = DecodeGetSrcSetDstValue();
		uint32_t srcvalue = V_regs.SrcVal;
		uint32_t result = static_cast<uint32_t>(static_cast<int8_t>(dstvalue - srcvalue - XFLG));

		SetCCRforSubX(dstvalue, srcvalue, result);
	}
}

static void DoCodeSubXW()
{
	if ((kLazyFlagsDefault != V_regs.LazyFlagKind) || (kLazyFlagsDefault != V_regs.LazyXFlagKind))
	{
		NeedDefaultLazyAllFlags();
	}

	{
		uint32_t dstvalue = DecodeGetSrcSetDstValue();
		uint32_t srcvalue = V_regs.SrcVal;
		uint32_t result = static_cast<uint32_t>(static_cast<int16_t>(dstvalue - srcvalue - XFLG));

		SetCCRforSubX(dstvalue, srcvalue, result);
	}
}

static void DoCodeSubXL()
{
	if (kLazyFlagsSubL == V_regs.LazyFlagKind)
	{
		uint32_t src = V_regs.LazyFlagArgSrc;
		uint32_t dst = V_regs.LazyFlagArgDst;
		uint32_t result = static_cast<uint32_t>(dst - src);

		ZFLG = Bool2Bit(result == 0);
		XFLG = Bool2Bit(((uint32_t)dst) < ((uint32_t)src));

		V_regs.LazyFlagKind = kLazyFlagsDefault;
		V_regs.LazyXFlagKind = kLazyFlagsDefault;
	}
	else if ((kLazyFlagsDefault == V_regs.LazyFlagKind) &&
			 (kLazyFlagsDefault == V_regs.LazyXFlagKind))
	{
		/* ok */
	}
	else
	{
		NeedDefaultLazyAllFlags();
	}

	{
		uint32_t dstvalue = DecodeGetSrcSetDstValue();
		uint32_t srcvalue = V_regs.SrcVal;
		uint32_t result = static_cast<uint32_t>(dstvalue - srcvalue - XFLG);

		SetCCRforSubX(dstvalue, srcvalue, result);
	}
}

static void DoCodeNullShift(uint32_t dstvalue)
{
	V_regs.LazyFlagKind = kLazyFlagsTstL;
	V_regs.LazyFlagArgDst = dstvalue;

	HaveSetUpFlags();

	ArgSetDstValue(dstvalue);
}

static void DoCodeOverAsl(uint32_t dstvalue)
{
	XFLG = CFLG = 0;
	VFLG = Bool2Bit(0 != dstvalue);
	ZFLG = 1;
	NFLG = 0;

	V_regs.LazyXFlagKind = kLazyFlagsDefault;
	V_regs.LazyFlagKind = kLazyFlagsDefault;

	ArgSetDstValue(0);
}

static void DoCodeMaxAsr(uint32_t dstvalue)
{
	XFLG = CFLG = dstvalue & 1;
	VFLG = Bool2Bit(0 != dstvalue);
	ZFLG = 1;
	NFLG = 0;

	V_regs.LazyXFlagKind = kLazyFlagsDefault;
	V_regs.LazyFlagKind = kLazyFlagsDefault;

	ArgSetDstValue(0);
}

static void DoCodeAslB()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValue();
	uint32_t cnt = V_regs.SrcVal & 63;

	if (0 == cnt)
	{
		DoCodeNullShift(dstvalue);
	}
	else
	{
		V_MaxCyclesToGo -= (cnt * 2 * kCycleScale);

		if (cnt >= 8)
		{
			if (cnt == 8)
			{
				DoCodeMaxAsr(dstvalue);
			}
			else
			{
				DoCodeOverAsl(dstvalue);
			}
		}
		else
		{
			uint32_t result = static_cast<uint32_t>(static_cast<int8_t>(dstvalue << cnt));

			V_regs.LazyFlagKind = kLazyFlagsAslB;
			V_regs.LazyFlagArgSrc = cnt;
			V_regs.LazyFlagArgDst = dstvalue;

			V_regs.LazyXFlagKind = kLazyFlagsAslB;
			V_regs.LazyXFlagArgSrc = cnt;
			V_regs.LazyXFlagArgDst = dstvalue;

			HaveSetUpFlags();

			ArgSetDstValue(result);
		}
	}
}

static void DoCodeAslW()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValue();
	uint32_t cnt = V_regs.SrcVal & 63;

	if (0 == cnt)
	{
		DoCodeNullShift(dstvalue);
	}
	else
	{
		V_MaxCyclesToGo -= (cnt * 2 * kCycleScale);

		if (cnt >= 16)
		{
			if (cnt == 16)
			{
				DoCodeMaxAsr(dstvalue);
			}
			else
			{
				DoCodeOverAsl(dstvalue);
			}
		}
		else
		{
			uint32_t result = static_cast<uint32_t>(static_cast<int16_t>(dstvalue << cnt));

			V_regs.LazyFlagKind = kLazyFlagsAslW;
			V_regs.LazyFlagArgSrc = cnt;
			V_regs.LazyFlagArgDst = dstvalue;

			V_regs.LazyXFlagKind = kLazyFlagsAslW;
			V_regs.LazyXFlagArgSrc = cnt;
			V_regs.LazyXFlagArgDst = dstvalue;

			HaveSetUpFlags();

			ArgSetDstValue(result);
		}
	}
}

static void DoCodeAslL()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValue();
	uint32_t cnt = V_regs.SrcVal & 63;

	if (0 == cnt)
	{
		DoCodeNullShift(dstvalue);
	}
	else
	{
		V_MaxCyclesToGo -= (cnt * 2 * kCycleScale);

		if (cnt >= 32)
		{
			if (cnt == 32)
			{
				DoCodeMaxAsr(dstvalue);
			}
			else
			{
				DoCodeOverAsl(dstvalue);
			}
		}
		else
		{
			uint32_t result = static_cast<uint32_t>(dstvalue << cnt);

			V_regs.LazyFlagKind = kLazyFlagsAslL;
			V_regs.LazyFlagArgSrc = cnt;
			V_regs.LazyFlagArgDst = dstvalue;

			V_regs.LazyXFlagKind = kLazyFlagsAslL;
			V_regs.LazyXFlagArgSrc = cnt;
			V_regs.LazyXFlagArgDst = dstvalue;

			HaveSetUpFlags();

			ArgSetDstValue(result);
		}
	}
}

static void DoCodeOverShift()
{
	XFLG = CFLG = 0;
	ZFLG = 1;
	NFLG = 0;
	VFLG = 0;

	V_regs.LazyXFlagKind = kLazyFlagsDefault;
	V_regs.LazyFlagKind = kLazyFlagsDefault;

	ArgSetDstValue(0);
}

static void DoCodeOverShiftN()
{
	NFLG = 1;
	VFLG = 0;
	CFLG = 1;
	XFLG = CFLG;
	ZFLG = 0;

	V_regs.LazyXFlagKind = kLazyFlagsDefault;
	V_regs.LazyFlagKind = kLazyFlagsDefault;

	ArgSetDstValue(~0);
}

static void DoCodeOverAShift(uint32_t dstvalue)
{
	if (ui5r_MSBisSet(dstvalue))
	{
		DoCodeOverShiftN();
	}
	else
	{
		DoCodeOverShift();
	}
}

static void DoCodeAsrB()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValue();
	uint32_t cnt = V_regs.SrcVal & 63;

	if (0 == cnt)
	{
		DoCodeNullShift(dstvalue);
	}
	else
	{
		V_MaxCyclesToGo -= (cnt * 2 * kCycleScale);

		if (cnt >= 8)
		{
			DoCodeOverAShift(dstvalue);
		}
		else
		{
			uint32_t result = Ui5rASR(dstvalue, cnt);

			V_regs.LazyFlagKind = kLazyFlagsAsrB;
			V_regs.LazyFlagArgSrc = cnt;
			V_regs.LazyFlagArgDst = dstvalue;

			V_regs.LazyXFlagKind = kLazyFlagsAsrB;
			V_regs.LazyXFlagArgSrc = cnt;
			V_regs.LazyXFlagArgDst = dstvalue;

			HaveSetUpFlags();

			ArgSetDstValue(result);
		}
	}
}

static void DoCodeAsrW()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValue();
	uint32_t cnt = V_regs.SrcVal & 63;

	if (0 == cnt)
	{
		DoCodeNullShift(dstvalue);
	}
	else
	{
		V_MaxCyclesToGo -= (cnt * 2 * kCycleScale);

		if (cnt >= 16)
		{
			DoCodeOverAShift(dstvalue);
		}
		else
		{
			uint32_t result = Ui5rASR(dstvalue, cnt);

			V_regs.LazyFlagKind = kLazyFlagsAsrW;
			V_regs.LazyFlagArgSrc = cnt;
			V_regs.LazyFlagArgDst = dstvalue;

			V_regs.LazyXFlagKind = kLazyFlagsAsrW;
			V_regs.LazyXFlagArgSrc = cnt;
			V_regs.LazyXFlagArgDst = dstvalue;

			HaveSetUpFlags();

			ArgSetDstValue(result);
		}
	}
}

static void DoCodeAsrL()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValue();
	uint32_t cnt = V_regs.SrcVal & 63;

	if (0 == cnt)
	{
		DoCodeNullShift(dstvalue);
	}
	else
	{
		V_MaxCyclesToGo -= (cnt * 2 * kCycleScale);

		if (cnt >= 32)
		{
			DoCodeOverAShift(dstvalue);
		}
		else
		{
			uint32_t result = Ui5rASR(dstvalue, cnt);

			V_regs.LazyFlagKind = kLazyFlagsAsrL;
			V_regs.LazyFlagArgSrc = cnt;
			V_regs.LazyFlagArgDst = dstvalue;

			V_regs.LazyXFlagKind = kLazyFlagsAsrL;
			V_regs.LazyXFlagArgSrc = cnt;
			V_regs.LazyXFlagArgDst = dstvalue;

			HaveSetUpFlags();

			ArgSetDstValue(result);
		}
	}
}

static void DoCodeMaxLslShift(uint32_t dstvalue)
{
	XFLG = CFLG = dstvalue & 1;
	ZFLG = 1;
	NFLG = 0;
	VFLG = 0;

	V_regs.LazyXFlagKind = kLazyFlagsDefault;
	V_regs.LazyFlagKind = kLazyFlagsDefault;

	ArgSetDstValue(0);
}

static void DoCodeLslB()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValue();
	uint32_t cnt = V_regs.SrcVal & 63;

	if (0 == cnt)
	{
		DoCodeNullShift(dstvalue);
	}
	else
	{
		V_MaxCyclesToGo -= (cnt * 2 * kCycleScale);

		if (cnt >= 8)
		{
			if (cnt == 8)
			{
				DoCodeMaxLslShift(dstvalue);
			}
			else
			{
				DoCodeOverShift();
			}
		}
		else
		{
			CFLG = (dstvalue >> (8 - cnt)) & 1;
			dstvalue = dstvalue << cnt;
			dstvalue = static_cast<uint32_t>(static_cast<int8_t>(dstvalue));

			ZFLG = Bool2Bit(dstvalue == 0);
			NFLG = Bool2Bit(ui5r_MSBisSet(dstvalue));
			VFLG = 0;
			XFLG = CFLG;
			V_regs.LazyXFlagKind = kLazyFlagsDefault;
			V_regs.LazyFlagKind = kLazyFlagsDefault;

			ArgSetDstValue(dstvalue);
		}
	}
}

static void DoCodeLslW()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValue();
	uint32_t cnt = V_regs.SrcVal & 63;

	if (0 == cnt)
	{
		DoCodeNullShift(dstvalue);
	}
	else
	{
		V_MaxCyclesToGo -= (cnt * 2 * kCycleScale);

		if (cnt >= 16)
		{
			if (cnt == 16)
			{
				DoCodeMaxLslShift(dstvalue);
			}
			else
			{
				DoCodeOverShift();
			}
		}
		else
		{
			CFLG = (dstvalue >> (16 - cnt)) & 1;
			dstvalue = dstvalue << cnt;
			dstvalue = static_cast<uint32_t>(static_cast<int16_t>(dstvalue));

			ZFLG = Bool2Bit(dstvalue == 0);
			NFLG = Bool2Bit(ui5r_MSBisSet(dstvalue));
			VFLG = 0;
			XFLG = CFLG;
			V_regs.LazyXFlagKind = kLazyFlagsDefault;
			V_regs.LazyFlagKind = kLazyFlagsDefault;

			ArgSetDstValue(dstvalue);
		}
	}
}

static void DoCodeLslL()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValue();
	uint32_t cnt = V_regs.SrcVal & 63;

	if (0 == cnt)
	{
		DoCodeNullShift(dstvalue);
	}
	else
	{
		V_MaxCyclesToGo -= (cnt * 2 * kCycleScale);

		if (cnt >= 32)
		{
			if (cnt == 32)
			{
				DoCodeMaxLslShift(dstvalue);
			}
			else
			{
				DoCodeOverShift();
			}
		}
		else
		{
			CFLG = (dstvalue >> (32 - cnt)) & 1;
			dstvalue = dstvalue << cnt;
			dstvalue = static_cast<uint32_t>(dstvalue);

			ZFLG = Bool2Bit(dstvalue == 0);
			NFLG = Bool2Bit(ui5r_MSBisSet(dstvalue));
			VFLG = 0;
			XFLG = CFLG;
			V_regs.LazyXFlagKind = kLazyFlagsDefault;
			V_regs.LazyFlagKind = kLazyFlagsDefault;

			ArgSetDstValue(dstvalue);
		}
	}
}

static void DoCodeLsrB()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValue();
	uint32_t cnt = V_regs.SrcVal & 63;

	V_MaxCyclesToGo -= (cnt * 2 * kCycleScale);

	if (0 == cnt)
	{
		DoCodeNullShift(dstvalue);
	}
	else if (cnt > 32)
	{
		DoCodeOverShift();
	}
	else
	{
		dstvalue = ui5r_FromUByte(dstvalue);
		dstvalue = dstvalue >> (cnt - 1);
		CFLG = XFLG = (dstvalue & 1);
		dstvalue = dstvalue >> 1;
		ZFLG = Bool2Bit(dstvalue == 0);
		NFLG = 0 /* Bool2Bit(ui5r_MSBisSet(dstvalue)) */;
		/* if cnt != 0, always false */
		VFLG = 0;
		V_regs.LazyXFlagKind = kLazyFlagsDefault;
		V_regs.LazyFlagKind = kLazyFlagsDefault;

		ArgSetDstValue(dstvalue);
	}
}

static void DoCodeLsrW()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValue();
	uint32_t cnt = V_regs.SrcVal & 63;

	V_MaxCyclesToGo -= (cnt * 2 * kCycleScale);

	if (0 == cnt)
	{
		DoCodeNullShift(dstvalue);
	}
	else if (cnt > 32)
	{
		DoCodeOverShift();
	}
	else
	{
		dstvalue = ui5r_FromUWord(dstvalue);
		dstvalue = dstvalue >> (cnt - 1);
		CFLG = XFLG = (dstvalue & 1);
		dstvalue = dstvalue >> 1;
		ZFLG = Bool2Bit(dstvalue == 0);
		NFLG = 0 /* Bool2Bit(ui5r_MSBisSet(dstvalue)) */;
		/* if cnt != 0, always false */
		VFLG = 0;
		V_regs.LazyXFlagKind = kLazyFlagsDefault;
		V_regs.LazyFlagKind = kLazyFlagsDefault;

		ArgSetDstValue(dstvalue);
	}
}

static void DoCodeLsrL()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValue();
	uint32_t cnt = V_regs.SrcVal & 63;

	V_MaxCyclesToGo -= (cnt * 2 * kCycleScale);

	if (0 == cnt)
	{
		DoCodeNullShift(dstvalue);
	}
	else if (cnt > 32)
	{
		DoCodeOverShift();
	}
	else
	{
		dstvalue = ui5r_FromULong(dstvalue);
		dstvalue = dstvalue >> (cnt - 1);
		CFLG = XFLG = (dstvalue & 1);
		dstvalue = dstvalue >> 1;
		ZFLG = Bool2Bit(dstvalue == 0);
		NFLG = 0 /* Bool2Bit(ui5r_MSBisSet(dstvalue)) */;
		/* if cnt != 0, always false */
		VFLG = 0;
		V_regs.LazyXFlagKind = kLazyFlagsDefault;
		V_regs.LazyFlagKind = kLazyFlagsDefault;

		ArgSetDstValue(dstvalue);
	}
}

static uint32_t DecodeGetSrcSetDstValueDfltFlags_nm()
{
	NeedDefaultLazyAllFlags();

	return DecodeGetSrcSetDstValue();
}

static void DoCodeNullXShift(uint32_t dstvalue)
{
	CFLG = XFLG;

	ZFLG = Bool2Bit(dstvalue == 0);
	NFLG = Bool2Bit(ui5r_MSBisSet(dstvalue));
	VFLG = 0;

	ArgSetDstValue(dstvalue);
}

static void DoCodeRxlB()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValueDfltFlags_nm();
	uint32_t cnt = V_regs.SrcVal & 63;

	if (0 == cnt)
	{
		DoCodeNullXShift(dstvalue);
	}
	else
	{
		V_MaxCyclesToGo -= (cnt * 2 * kCycleScale);

		for (; cnt; --cnt)
		{
			CFLG = Bool2Bit(ui5r_MSBisSet(dstvalue));
			dstvalue = (dstvalue << 1) | XFLG;
			dstvalue = static_cast<uint32_t>(static_cast<int8_t>(dstvalue));
			XFLG = CFLG;
		}

		ZFLG = Bool2Bit(dstvalue == 0);
		NFLG = Bool2Bit(ui5r_MSBisSet(dstvalue));
		VFLG = 0;

		ArgSetDstValue(dstvalue);
	}
}

static void DoCodeRxlW()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValueDfltFlags_nm();
	uint32_t cnt = V_regs.SrcVal & 63;

	if (0 == cnt)
	{
		DoCodeNullXShift(dstvalue);
	}
	else
	{
		V_MaxCyclesToGo -= (cnt * 2 * kCycleScale);

		for (; cnt; --cnt)
		{
			CFLG = Bool2Bit(ui5r_MSBisSet(dstvalue));
			dstvalue = (dstvalue << 1) | XFLG;
			dstvalue = static_cast<uint32_t>(static_cast<int16_t>(dstvalue));
			XFLG = CFLG;
		}

		ZFLG = Bool2Bit(dstvalue == 0);
		NFLG = Bool2Bit(ui5r_MSBisSet(dstvalue));
		VFLG = 0;

		ArgSetDstValue(dstvalue);
	}
}

static void DoCodeRxlL()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValueDfltFlags_nm();
	uint32_t cnt = V_regs.SrcVal & 63;

	if (0 == cnt)
	{
		DoCodeNullXShift(dstvalue);
	}
	else
	{
		V_MaxCyclesToGo -= (cnt * 2 * kCycleScale);

		for (; cnt; --cnt)
		{
			CFLG = Bool2Bit(ui5r_MSBisSet(dstvalue));
			dstvalue = (dstvalue << 1) | XFLG;
			dstvalue = static_cast<uint32_t>(dstvalue);
			XFLG = CFLG;
		}

		ZFLG = Bool2Bit(dstvalue == 0);
		NFLG = Bool2Bit(ui5r_MSBisSet(dstvalue));
		VFLG = 0;

		ArgSetDstValue(dstvalue);
	}
}

static void DoCodeRxrB()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValueDfltFlags_nm();
	uint32_t cnt = V_regs.SrcVal & 63;

	if (0 == cnt)
	{
		DoCodeNullXShift(dstvalue);
	}
	else
	{
		V_MaxCyclesToGo -= (cnt * 2 * kCycleScale);

		dstvalue = ui5r_FromUByte(dstvalue);
		for (; cnt; --cnt)
		{
			CFLG = dstvalue & 1;
			dstvalue = (dstvalue >> 1) | (((uint32_t)XFLG) << 7);
			XFLG = CFLG;
		}
		dstvalue = static_cast<uint32_t>(static_cast<int8_t>(dstvalue));

		ZFLG = Bool2Bit(dstvalue == 0);
		NFLG = Bool2Bit(ui5r_MSBisSet(dstvalue));
		VFLG = 0;

		ArgSetDstValue(dstvalue);
	}
}

static void DoCodeRxrW()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValueDfltFlags_nm();
	uint32_t cnt = V_regs.SrcVal & 63;

	if (0 == cnt)
	{
		DoCodeNullXShift(dstvalue);
	}
	else
	{
		V_MaxCyclesToGo -= (cnt * 2 * kCycleScale);

		dstvalue = ui5r_FromUWord(dstvalue);
		for (; cnt; --cnt)
		{
			CFLG = dstvalue & 1;
			dstvalue = (dstvalue >> 1) | (((uint32_t)XFLG) << 15);
			XFLG = CFLG;
		}
		dstvalue = static_cast<uint32_t>(static_cast<int16_t>(dstvalue));

		ZFLG = Bool2Bit(dstvalue == 0);
		NFLG = Bool2Bit(ui5r_MSBisSet(dstvalue));
		VFLG = 0;

		ArgSetDstValue(dstvalue);
	}
}

static void DoCodeRxrL()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValueDfltFlags_nm();
	uint32_t cnt = V_regs.SrcVal & 63;

	if (0 == cnt)
	{
		DoCodeNullXShift(dstvalue);
	}
	else
	{
		V_MaxCyclesToGo -= (cnt * 2 * kCycleScale);

		dstvalue = ui5r_FromULong(dstvalue);
		for (; cnt; --cnt)
		{
			CFLG = dstvalue & 1;
			dstvalue = (dstvalue >> 1) | (((uint32_t)XFLG) << 31);
			XFLG = CFLG;
		}
		dstvalue = static_cast<uint32_t>(dstvalue);

		ZFLG = Bool2Bit(dstvalue == 0);
		NFLG = Bool2Bit(ui5r_MSBisSet(dstvalue));
		VFLG = 0;

		ArgSetDstValue(dstvalue);
	}
}

static void DoCodeRolB()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValue();
	uint32_t cnt = V_regs.SrcVal & 63;

	V_MaxCyclesToGo -= (cnt * 2 * kCycleScale);

	if (0 == cnt)
	{
		DoCodeNullShift(dstvalue);
	}
	else
	{
		cnt &= 7;
		if (0 != cnt)
		{
			uint8_t dst = (uint8_t)dstvalue;

			dst = (dst >> (8 - cnt)) | ((dst & ((1 << (8 - cnt)) - 1)) << cnt);

			dstvalue = (uint32_t)(int32_t)(int8_t)dst;
		}
		ZFLG = Bool2Bit(dstvalue == 0);
		NFLG = Bool2Bit(ui5r_MSBisSet(dstvalue));
		VFLG = 0;
		CFLG = (dstvalue & 1);
		V_regs.LazyFlagKind = kLazyFlagsDefault;

		ArgSetDstValue(dstvalue);
	}
}

static void DoCodeRolW()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValue();
	uint32_t cnt = V_regs.SrcVal & 63;

	V_MaxCyclesToGo -= (cnt * 2 * kCycleScale);

	if (0 == cnt)
	{
		DoCodeNullShift(dstvalue);
	}
	else
	{
		cnt &= 15;
		if (0 != cnt)
		{
			uint16_t dst = (uint16_t)dstvalue;

			dst = (dst >> (16 - cnt)) | ((dst & ((1 << (16 - cnt)) - 1)) << cnt);

			dstvalue = (uint32_t)(int32_t)(int16_t)dst;
		}
		ZFLG = Bool2Bit(dstvalue == 0);
		NFLG = Bool2Bit(ui5r_MSBisSet(dstvalue));
		VFLG = 0;
		CFLG = (dstvalue & 1);
		V_regs.LazyFlagKind = kLazyFlagsDefault;

		ArgSetDstValue(dstvalue);
	}
}

static void DoCodeRolL()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValue();
	uint32_t cnt = V_regs.SrcVal & 63;

	V_MaxCyclesToGo -= (cnt * 2 * kCycleScale);

	if (0 == cnt)
	{
		DoCodeNullShift(dstvalue);
	}
	else
	{
		cnt &= 31;
		if (0 != cnt)
		{
			uint32_t dst = (uint32_t)dstvalue;

			dst = (dst >> (32 - cnt)) | ((dst & ((1 << (32 - cnt)) - 1)) << cnt);

			dstvalue = (uint32_t)(int32_t)(int32_t)dst;
		}
		ZFLG = Bool2Bit(dstvalue == 0);
		NFLG = Bool2Bit(ui5r_MSBisSet(dstvalue));
		VFLG = 0;
		CFLG = (dstvalue & 1);
		V_regs.LazyFlagKind = kLazyFlagsDefault;

		ArgSetDstValue(dstvalue);
	}
}

static void DoCodeRorB()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValue();
	uint32_t cnt = V_regs.SrcVal & 63;

	V_MaxCyclesToGo -= (cnt * 2 * kCycleScale);

	if (0 == cnt)
	{
		DoCodeNullShift(dstvalue);
	}
	else
	{
		cnt &= 7;
		if (0 != cnt)
		{
			uint8_t dst = (uint8_t)dstvalue;

			dst = (dst >> cnt) | ((dst & ((1 << cnt) - 1)) << (8 - cnt));

			dstvalue = (uint32_t)(int32_t)(int8_t)dst;
		}
		ZFLG = Bool2Bit(dstvalue == 0);
		NFLG = Bool2Bit(ui5r_MSBisSet(dstvalue));
		VFLG = 0;
		CFLG = NFLG;

		V_regs.LazyFlagKind = kLazyFlagsDefault;

		ArgSetDstValue(dstvalue);
	}
}

static void DoCodeRorW()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValue();
	uint32_t cnt = V_regs.SrcVal & 63;

	V_MaxCyclesToGo -= (cnt * 2 * kCycleScale);

	if (0 == cnt)
	{
		DoCodeNullShift(dstvalue);
	}
	else
	{
		cnt &= 15;
		if (0 != cnt)
		{
			uint16_t dst = (uint16_t)dstvalue;

			dst = (dst >> cnt) | ((dst & ((1 << cnt) - 1)) << (16 - cnt));

			dstvalue = (uint32_t)(int32_t)(int16_t)dst;
		}
		ZFLG = Bool2Bit(dstvalue == 0);
		NFLG = Bool2Bit(ui5r_MSBisSet(dstvalue));
		VFLG = 0;
		CFLG = NFLG;

		V_regs.LazyFlagKind = kLazyFlagsDefault;

		ArgSetDstValue(dstvalue);
	}
}

static void DoCodeRorL()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValue();
	uint32_t cnt = V_regs.SrcVal & 63;

	V_MaxCyclesToGo -= (cnt * 2 * kCycleScale);

	if (0 == cnt)
	{
		DoCodeNullShift(dstvalue);
	}
	else
	{
		cnt &= 31;
		if (0 != cnt)
		{
			uint32_t dst = (uint32_t)dstvalue;

			dst = (dst >> cnt) | ((dst & ((1 << cnt) - 1)) << (32 - cnt));

			dstvalue = (uint32_t)(int32_t)(int32_t)dst;
		}
		ZFLG = Bool2Bit(dstvalue == 0);
		NFLG = Bool2Bit(ui5r_MSBisSet(dstvalue));
		VFLG = 0;
		CFLG = NFLG;

		V_regs.LazyFlagKind = kLazyFlagsDefault;

		ArgSetDstValue(dstvalue);
	}
}


static void WillSetZFLG()
{
	if (kLazyFlagsZSet == V_regs.LazyFlagKind)
	{
		/* ok */
	}
	else if (kLazyFlagsDefault == V_regs.LazyFlagKind)
	{
		/* also ok */
	}
	else
	{
		V_regs.LazyFlagZSavedKind = V_regs.LazyFlagKind;
		V_regs.LazyFlagKind = kLazyFlagsZSet;
	}
}

static inline uint32_t DecodeGetSrcGetDstValueSetZ()
{
	WillSetZFLG();

	return DecodeGetSrcGetDstValue();
}

static void DoCodeBTstB()
{
	uint32_t dstvalue = DecodeGetSrcGetDstValueSetZ();
	uint32_t srcvalue = V_regs.SrcVal & 7;

	ZFLG = ((dstvalue >> srcvalue) ^ 1) & 1;
}

static void DoCodeBTstL()
{
	uint32_t dstvalue = DecodeGetSrcGetDstValueSetZ();
	uint32_t srcvalue = V_regs.SrcVal & 31;

	ZFLG = ((dstvalue >> srcvalue) ^ 1) & 1;
}

static inline uint32_t DecodeGetSrcSetDstValueSetZ()
{
	WillSetZFLG();

	return DecodeGetSrcSetDstValue();
}

static void DoCodeBChgB()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValueSetZ();
	uint32_t srcvalue = V_regs.SrcVal & 7;

	ZFLG = ((dstvalue >> srcvalue) ^ 1) & 1;

	dstvalue ^= (1 << srcvalue);
	ArgSetDstValue(dstvalue);
}

static void DoCodeBChgL()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValueSetZ();
	uint32_t srcvalue = V_regs.SrcVal & 31;

	ZFLG = ((dstvalue >> srcvalue) ^ 1) & 1;

	dstvalue ^= (1 << srcvalue);
	ArgSetDstValue(dstvalue);
}

static void DoCodeBClrB()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValueSetZ();
	uint32_t srcvalue = V_regs.SrcVal & 7;

	ZFLG = ((dstvalue >> srcvalue) ^ 1) & 1;

	dstvalue &= ~(1 << srcvalue);
	ArgSetDstValue(dstvalue);
}

static void DoCodeBClrL()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValueSetZ();
	uint32_t srcvalue = V_regs.SrcVal & 31;

	ZFLG = ((dstvalue >> srcvalue) ^ 1) & 1;

	dstvalue &= ~(1 << srcvalue);
	ArgSetDstValue(dstvalue);
}

static void DoCodeBSetB()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValueSetZ();
	uint32_t srcvalue = V_regs.SrcVal & 7;

	ZFLG = ((dstvalue >> srcvalue) ^ 1) & 1;

	dstvalue |= (1 << srcvalue);
	ArgSetDstValue(dstvalue);
}

static void DoCodeBSetL()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValueSetZ();
	uint32_t srcvalue = V_regs.SrcVal & 31;

	ZFLG = ((dstvalue >> srcvalue) ^ 1) & 1;

	dstvalue |= (1 << srcvalue);
	ArgSetDstValue(dstvalue);
}

static void DoCodeAnd()
{
	/* DoBinOpAnd(DecodeI_xxxxxxxxssmmmrrr()); */
	uint32_t dstvalue = DecodeGetSrcSetDstValue();

	dstvalue &= V_regs.SrcVal;
	/*
		don't need to extend, since excess high
		bits all the same as desired high bit.
	*/

	V_regs.LazyFlagKind = kLazyFlagsTstL;
	V_regs.LazyFlagArgDst = dstvalue;

	HaveSetUpFlags();

	ArgSetDstValue(dstvalue);
}

static void DoCodeOr()
{
	/* DoBinOr(DecodeI_xxxxxxxxssmmmrrr()); */
	uint32_t dstvalue = DecodeGetSrcSetDstValue();

	dstvalue |= V_regs.SrcVal;
	/*
		don't need to extend, since excess high
		bits all the same as desired high bit.
	*/

	V_regs.LazyFlagKind = kLazyFlagsTstL;
	V_regs.LazyFlagArgDst = dstvalue;

	HaveSetUpFlags();

	ArgSetDstValue(dstvalue);
}

static void DoCodeEor()
{
	/* Eor 1011ddd1ssmmmrrr */
	/* DoBinOpEor(DecodeDEa_xxxxdddxssmmmrrr()); */
	uint32_t dstvalue = DecodeGetSrcSetDstValue();

	dstvalue ^= V_regs.SrcVal;
	/*
		don't need to extend, since excess high
		bits all the same as desired high bit.
	*/

	V_regs.LazyFlagKind = kLazyFlagsTstL;
	V_regs.LazyFlagArgDst = dstvalue;

	HaveSetUpFlags();

	ArgSetDstValue(dstvalue);
}

static void DoCodeNot()
{
	/* Not 01000110ssmmmrrr */
	uint32_t dstvalue = DecodeGetSetDstValue();

	dstvalue = ~dstvalue;

	V_regs.LazyFlagKind = kLazyFlagsTstL;
	V_regs.LazyFlagArgDst = dstvalue;

	HaveSetUpFlags();

	ArgSetDstValue(dstvalue);
}

static void DoCodeScc_t()
{
	if (kAMdRegB == V_regs.CurDecOpY.v[1].AMd)
	{
		V_MaxCyclesToGo -= (2 * kCycleScale);
	}
	DecodeReadThenSetDstValue(0xff);
}

static void DoCodeScc_f()
{
	DecodeReadThenSetDstValue(0);
}

static void DoCodeScc()
{
	/* Scc 0101cccc11mmmrrr */
	cctrue(DoCodeScc_t, DoCodeScc_f);
}

static void DoCodeEXTL()
{
	/* EXT.L */
	uint32_t dstreg = V_regs.CurDecOpY.v[1].ArgDat;
	uint32_t *dstp = &V_regs.regs[dstreg];
	uint32_t dstvalue = static_cast<uint32_t>(static_cast<int16_t>(*dstp));

	V_regs.LazyFlagKind = kLazyFlagsTstL;
	V_regs.LazyFlagArgDst = dstvalue;

	HaveSetUpFlags();

	*dstp = dstvalue;
}

static void DoCodeEXTW()
{
	/* EXT.W */
	uint32_t dstreg = V_regs.CurDecOpY.v[1].ArgDat;
	uint32_t *dstp = &V_regs.regs[dstreg];
	uint32_t dstvalue = static_cast<uint32_t>(static_cast<int8_t>(*dstp));

	V_regs.LazyFlagKind = kLazyFlagsTstL;
	V_regs.LazyFlagArgDst = dstvalue;

	HaveSetUpFlags();

	*dstp = (*dstp & ~0xffff) | (dstvalue & 0xffff);
}

static void DoCodeNegB()
{
	uint32_t dstvalue = DecodeGetSetDstValue();
	uint32_t result = static_cast<uint32_t>(static_cast<int8_t>(0 - dstvalue));

	V_regs.LazyFlagKind = kLazyFlagsNegB;
	V_regs.LazyFlagArgDst = dstvalue;
	V_regs.LazyXFlagKind = kLazyFlagsNegB;
	V_regs.LazyXFlagArgDst = dstvalue;

	HaveSetUpFlags();

	ArgSetDstValue(result);
}

static void DoCodeNegW()
{
	uint32_t dstvalue = DecodeGetSetDstValue();
	uint32_t result = static_cast<uint32_t>(static_cast<int16_t>(0 - dstvalue));

	V_regs.LazyFlagKind = kLazyFlagsNegW;
	V_regs.LazyFlagArgDst = dstvalue;
	V_regs.LazyXFlagKind = kLazyFlagsNegW;
	V_regs.LazyXFlagArgDst = dstvalue;

	HaveSetUpFlags();

	ArgSetDstValue(result);
}

static void DoCodeNegL()
{
	uint32_t dstvalue = DecodeGetSetDstValue();
	uint32_t result = static_cast<uint32_t>(0 - dstvalue);

	V_regs.LazyFlagKind = kLazyFlagsNegL;
	V_regs.LazyFlagArgDst = dstvalue;
	V_regs.LazyXFlagKind = kLazyFlagsNegL;
	V_regs.LazyXFlagArgDst = dstvalue;

	HaveSetUpFlags();

	ArgSetDstValue(result);
}

static void SetCCRforNegX(uint32_t dstvalue, uint32_t result)
{
	ZFLG &= Bool2Bit(result == 0);

	{
		flagtype flgs = Bool2Bit(ui5r_MSBisSet(dstvalue));
		flagtype flgn = Bool2Bit(ui5r_MSBisSet(result));

		NFLG = flgn;
		VFLG = flgs & flgn;
		XFLG = CFLG = flgs | flgn;
	}

	ArgSetDstValue(result);
}

static void DoCodeNegXB()
{
	NeedDefaultLazyAllFlags();

	{
		uint32_t dstvalue = DecodeGetSetDstValue();
		uint32_t result = static_cast<uint32_t>(static_cast<int8_t>(0 - (XFLG + dstvalue)));

		SetCCRforNegX(dstvalue, result);
	}
}

static void DoCodeNegXW()
{
	if ((kLazyFlagsDefault != V_regs.LazyFlagKind) || (kLazyFlagsDefault != V_regs.LazyXFlagKind))
	{
		NeedDefaultLazyAllFlags();
	}

	{
		uint32_t dstvalue = DecodeGetSetDstValue();
		uint32_t result = static_cast<uint32_t>(static_cast<int16_t>(0 - (XFLG + dstvalue)));

		SetCCRforNegX(dstvalue, result);
	}
}

static void DoCodeNegXL()
{
	if (kLazyFlagsNegL == V_regs.LazyFlagKind)
	{
		NeedDefaultLazyFlagsNegL();
	}
	else if ((kLazyFlagsDefault == V_regs.LazyFlagKind) &&
			 (kLazyFlagsDefault == V_regs.LazyXFlagKind))
	{
		/* ok */
	}
	else
	{
		NeedDefaultLazyAllFlags();
	}

	{
		uint32_t dstvalue = DecodeGetSetDstValue();
		uint32_t result = static_cast<uint32_t>(0 - (XFLG + dstvalue));

		SetCCRforNegX(dstvalue, result);
	}
}

static void DoCodeMulU()
{
	/* MulU 1100ddd011mmmrrr */
	uint32_t srcvalue = DecodeGetSrcValue();
	uint32_t dstreg = V_regs.CurDecOpY.v[1].ArgDat;
	uint32_t *dstp = &V_regs.regs[dstreg];
	uint32_t dstvalue = *dstp;

	dstvalue = static_cast<uint32_t>(ui5r_FromUWord(dstvalue) * ui5r_FromUWord(srcvalue));
	/* 2 clocks for each 1 of the source */
	V_MaxCyclesToGo -= 2 * kCycleScale * std::popcount(static_cast<uint16_t>(srcvalue));

	V_regs.LazyFlagKind = kLazyFlagsTstL;
	V_regs.LazyFlagArgDst = dstvalue;

	HaveSetUpFlags();

	*dstp = dstvalue;
}

static void DoCodeMulS()
{
	/* MulS 1100ddd111mmmrrr */
	uint32_t srcvalue = DecodeGetSrcValue();
	uint32_t dstreg = V_regs.CurDecOpY.v[1].ArgDat;
	uint32_t *dstp = &V_regs.regs[dstreg];
	uint32_t dstvalue = *dstp;

	dstvalue = static_cast<uint32_t>((int32_t)(int16_t)dstvalue * (int32_t)(int16_t)srcvalue);
	/* 2 clocks for each 01 or 10 of the source, with a 0 added on its right */
	V_MaxCyclesToGo -=
		2 * kCycleScale * std::popcount(static_cast<uint16_t>(srcvalue ^ (srcvalue << 1)));

	V_regs.LazyFlagKind = kLazyFlagsTstL;
	V_regs.LazyFlagArgDst = dstvalue;

	HaveSetUpFlags();

	*dstp = dstvalue;
}

static void DoCodeDivU()
{
	/* DivU 1000ddd011mmmrrr */
	uint32_t srcvalue = DecodeGetSrcValue();
	uint32_t dstreg = V_regs.CurDecOpY.v[1].ArgDat;
	uint32_t *dstp = &V_regs.regs[dstreg];
	uint32_t dstvalue = *dstp;

	if (srcvalue == 0)
	{
		V_MaxCyclesToGo -= (38 * kCycleScale + 3 * RD_AVG_XTRA_CYC + 3 * WR_AVG_XTRA_CYC);
		Exception(5);
#if m68k_logExceptions
		dbglog_WriteNote("*** zero devide exception");
#endif
	}
	else
	{
		uint32_t newv = (uint32_t)dstvalue / (uint32_t)(uint16_t)srcvalue;
		uint32_t rem = (uint32_t)dstvalue % (uint32_t)(uint16_t)srcvalue;
		V_MaxCyclesToGo -= (133 * kCycleScale);
		if (newv > 0xffff)
		{
			NeedDefaultLazyAllFlags();

			VFLG = NFLG = 1;
			CFLG = 0;
		}
		else
		{
			VFLG = CFLG = 0;
			ZFLG = Bool2Bit(((int16_t)(newv)) == 0);
			NFLG = Bool2Bit(((int16_t)(newv)) < 0);

			V_regs.LazyFlagKind = kLazyFlagsDefault;

			newv = (newv & 0xffff) | ((uint32_t)rem << 16);
			dstvalue = newv;
		}
	}

	*dstp = dstvalue;
}

static void DoCodeDivS()
{
	/* DivS 1000ddd111mmmrrr */
	uint32_t srcvalue = DecodeGetSrcValue();
	uint32_t dstreg = V_regs.CurDecOpY.v[1].ArgDat;
	uint32_t *dstp = &V_regs.regs[dstreg];
	uint32_t dstvalue = *dstp;

	if (srcvalue == 0)
	{
		V_MaxCyclesToGo -= (38 * kCycleScale + 3 * RD_AVG_XTRA_CYC + 3 * WR_AVG_XTRA_CYC);
		Exception(5);
#if m68k_logExceptions
		dbglog_WriteNote("*** zero devide exception");
#endif
	}
	else
	{
		/* In 64 bits: $80000000 / -1 overflows 32 bits, and a trap would end the emulator */
		const int64_t dividend = static_cast<int32_t>(dstvalue);
		const int64_t divisor = static_cast<int16_t>(srcvalue);
		const int64_t quotient = dividend / divisor;
		V_MaxCyclesToGo -= (150 * kCycleScale);
		if (quotient != static_cast<int16_t>(quotient))
		{
			NeedDefaultLazyAllFlags();

			VFLG = NFLG = 1;
			CFLG = 0;
		}
		else
		{
			VFLG = CFLG = 0;
			ZFLG = Bool2Bit(quotient == 0);
			NFLG = Bool2Bit(quotient < 0);

			V_regs.LazyFlagKind = kLazyFlagsDefault;

			/* The remainder has the sign of the dividend, as in C++ */
			dstvalue = (static_cast<uint32_t>(quotient) & 0xFFFF) |
					   (static_cast<uint32_t>(dividend % divisor) << 16);
		}
	}

	*dstp = dstvalue;
}

static void DoCodeExg()
{
	/* Exg dd 1100ddd101000rrr, opsize = 4 */
	/* Exg aa 1100ddd101001rrr, opsize = 4 */
	/* Exg da 1100ddd110001rrr, opsize = 4 */

	uint32_t srcreg = V_regs.CurDecOpY.v[0].ArgDat;
	uint32_t *srcp = &V_regs.regs[srcreg];
	uint32_t dstreg = V_regs.CurDecOpY.v[1].ArgDat;
	uint32_t *dstp = &V_regs.regs[dstreg];
	uint32_t srcvalue = *srcp;

	*srcp = *dstp;
	*dstp = srcvalue;
}

static void DoCodeMoveEaCR()
{
	/* 0100010011mmmrrr */
	m68k_setCR(DecodeGetDstValue());
}

static void DoPrivilegeViolation()
{
	V_MaxCyclesToGo += GetDcoCycles(V_regs.CurDecOp);
	V_MaxCyclesToGo -= (34 * kCycleScale + 4 * RD_AVG_XTRA_CYC + 3 * WR_AVG_XTRA_CYC);
	BackupPC();
	Exception(8);
#if m68k_logExceptions
	dbglog_WriteNote("*** Privilege Violation exception");
#endif
}

static void DoCodeMoveSREa()
{
	/* Move from SR 0100000011mmmrrr */
	if (s_cpuConfig->has68020() && 0 == V_regs.s)
	{
		DoPrivilegeViolation();
	}
	else
	{
		DecodeReadThenSetDstValue(m68k_getSR());
	}
}

static void DoCodeMoveEaSR()
{
	/* 0100011011mmmrrr */
	if (0 == V_regs.s)
	{
		DoPrivilegeViolation();
	}
	else
	{
		m68k_setSR(DecodeGetDstValue());
	}
}

static void DoCodeOrISR()
{
	if (0 == V_regs.s)
	{
		DoPrivilegeViolation();
	}
	else
	{
		V_regs.SrcVal = nextiword_nm();

		m68k_setSR(m68k_getSR() | V_regs.SrcVal);
	}
}

static void DoCodeAndISR()
{
	if (0 == V_regs.s)
	{
		DoPrivilegeViolation();
	}
	else
	{
		V_regs.SrcVal = nextiword_nm();

		m68k_setSR(m68k_getSR() & V_regs.SrcVal);
	}
}

static void DoCodeEorISR()
{
	if (0 == V_regs.s)
	{
		DoPrivilegeViolation();
	}
	else
	{
		V_regs.SrcVal = nextiword_nm();

		m68k_setSR(m68k_getSR() ^ V_regs.SrcVal);
	}
}

static void DoCodeOrICCR()
{
	V_regs.SrcVal = nextiword_nm();

	m68k_setCR(m68k_getCR() | V_regs.SrcVal);
}

static void DoCodeAndICCR()
{
	V_regs.SrcVal = nextiword_nm();

	m68k_setCR(m68k_getCR() & V_regs.SrcVal);
}

static void DoCodeEorICCR()
{
	V_regs.SrcVal = nextiword_nm();

	m68k_setCR(m68k_getCR() ^ V_regs.SrcVal);
}

static void DoCodeMOVEMApRW()
{
	/* MOVEM mem to reg 01001100110011rrr */
	int16_t z;
	uint32_t regmask = nextiword_nm();
	uint32_t dstreg = V_regs.CurDecOpY.v[1].ArgDat;
	uint32_t *dstp = &V_regs.regs[dstreg];
	uint32_t p = *dstp;

	for (z = 0; z < 16; ++z)
	{
		if ((regmask & (1 << z)) != 0)
		{
			V_MaxCyclesToGo -= (4 * kCycleScale + RD_AVG_XTRA_CYC);
			V_regs.regs[z] = get_word(p);
			p += 2;
		}
	}
	*dstp = p;
}

static void DoCodeMOVEMRmMW()
{
	/* MOVEM reg to mem 01001000110100rrr */
	int16_t z;
	uint32_t regmask = nextiword_nm();
	uint32_t dstreg = V_regs.CurDecOpY.v[1].ArgDat;
	uint32_t *dstp = &V_regs.regs[dstreg];
	uint32_t p = *dstp;

	/* If it is in the list, the 68020 stores the address register minus one operand, and
	   the 68000 its initial value */
	if (s_cpuConfig->has68020()) *dstp = p - 2;
	for (z = 16; --z >= 0;)
	{
		if ((regmask & (1 << (15 - z))) != 0)
		{
			V_MaxCyclesToGo -= (4 * kCycleScale + WR_AVG_XTRA_CYC);
			p -= 2;
			put_word(p, V_regs.regs[z]);
		}
	}
	*dstp = p;
}

static void DoCodeMOVEMrmW()
{
	/* MOVEM reg to mem 010010001ssmmmrrr */
	int16_t z;
	uint32_t regmask = nextiword_nm();
	uint32_t p = DecodeDst();

	for (z = 0; z < 16; ++z)
	{
		if ((regmask & (1 << z)) != 0)
		{
			V_MaxCyclesToGo -= (4 * kCycleScale + WR_AVG_XTRA_CYC);
			put_word(p, V_regs.regs[z]);
			p += 2;
		}
	}
}

static void DoCodeMOVEMrmL()
{
	/* MOVEM reg to mem 010010001ssmmmrrr */
	int16_t z;
	uint32_t regmask = nextiword_nm();
	uint32_t p = DecodeDst();

	for (z = 0; z < 16; ++z)
	{
		if ((regmask & (1 << z)) != 0)
		{
			V_MaxCyclesToGo -= (8 * kCycleScale + 2 * WR_AVG_XTRA_CYC);
			put_long(p, V_regs.regs[z]);
			p += 4;
		}
	}
}

static void DoCodeMOVEMmrW()
{
	/* MOVEM mem to reg 0100110011smmmrrr */
	int16_t z;
	uint32_t regmask = nextiword_nm();
	uint32_t p = DecodeDst();

	for (z = 0; z < 16; ++z)
	{
		if ((regmask & (1 << z)) != 0)
		{
			V_MaxCyclesToGo -= (4 * kCycleScale + RD_AVG_XTRA_CYC);
			V_regs.regs[z] = get_word(p);
			p += 2;
		}
	}
}

static void DoCodeMOVEMmrL()
{
	/* MOVEM mem to reg 0100110011smmmrrr */
	int16_t z;
	uint32_t regmask = nextiword_nm();
	uint32_t p = DecodeDst();

	for (z = 0; z < 16; ++z)
	{
		if ((regmask & (1 << z)) != 0)
		{
			V_MaxCyclesToGo -= (8 * kCycleScale + 2 * RD_AVG_XTRA_CYC);
			V_regs.regs[z] = get_long(p);
			p += 4;
		}
	}
}

static void DoCodeAbcd()
{
	/* ABCD r 1100ddd100000rrr */
	/* ABCD m 1100ddd100001rrr */

	uint32_t dstvalue = DecodeGetSrcSetDstValueDfltFlags_nm();
	uint32_t srcvalue = V_regs.SrcVal;

	{
		/* if (V_regs.opsize != 1) a bug */
		int flgs = ui5r_MSBisSet(srcvalue);
		int flgo = ui5r_MSBisSet(dstvalue);
		uint16_t newv_lo = (srcvalue & 0xF) + (dstvalue & 0xF) + XFLG;
		uint16_t newv_hi = (srcvalue & 0xF0) + (dstvalue & 0xF0);
		uint16_t newv;

		if (newv_lo > 9)
		{
			newv_lo += 6;
		}
		newv = newv_hi + newv_lo;
		CFLG = XFLG = Bool2Bit((newv & 0x1F0) > 0x90);
		if (CFLG != 0)
		{
			newv += 0x60;
		}
		dstvalue = static_cast<uint32_t>(static_cast<int8_t>(newv));
		if (dstvalue != 0)
		{
			ZFLG = 0;
		}
		NFLG = Bool2Bit(ui5r_MSBisSet(dstvalue));
		VFLG = Bool2Bit((flgs != flgo) && ((NFLG != 0) != flgo));
		/*
			but according to my reference book,
			VFLG is Undefined for ABCD
		*/
	}

	ArgSetDstValue(dstvalue);
}

static void DoCodeSbcd()
{
	uint32_t dstvalue = DecodeGetSrcSetDstValueDfltFlags_nm();
	uint32_t srcvalue = V_regs.SrcVal;

	{
		int flgs = ui5r_MSBisSet(srcvalue);
		int flgo = ui5r_MSBisSet(dstvalue);
		uint16_t newv_lo = (dstvalue & 0xF) - (srcvalue & 0xF) - XFLG;
		uint16_t newv_hi = (dstvalue & 0xF0) - (srcvalue & 0xF0);
		uint16_t newv;

		if (newv_lo > 9)
		{
			newv_lo -= 6;
			newv_hi -= 0x10;
		}
		newv = newv_hi + (newv_lo & 0xF);
		CFLG = XFLG = Bool2Bit((newv_hi & 0x1F0) > 0x90);
		if (CFLG != 0)
		{
			newv -= 0x60;
		}
		dstvalue = static_cast<uint32_t>(static_cast<int8_t>(newv));
		if (dstvalue != 0)
		{
			ZFLG = 0;
		}
		NFLG = Bool2Bit(ui5r_MSBisSet(dstvalue));
		VFLG = Bool2Bit((flgs != flgo) && ((NFLG != 0) != flgo));
		/*
			but according to my reference book,
			VFLG is Undefined for SBCD
		*/
	}

	ArgSetDstValue(dstvalue);
}

static void DoCodeNbcd()
{
	/* Nbcd 0100100000mmmrrr */
	uint32_t dstvalue = DecodeGetSetDstValue();

	NeedDefaultLazyAllFlags();

	{
		uint16_t newv_lo = -(dstvalue & 0xF) - XFLG;
		uint16_t newv_hi = -(dstvalue & 0xF0);
		uint16_t newv;

		if (newv_lo > 9)
		{
			newv_lo -= 6;
			newv_hi -= 0x10;
		}
		newv = newv_hi + (newv_lo & 0xF);
		CFLG = XFLG = Bool2Bit((newv_hi & 0x1F0) > 0x90);
		if (CFLG != 0)
		{
			newv -= 0x60;
		}

		dstvalue = static_cast<uint32_t>(static_cast<int8_t>(newv));
		NFLG = Bool2Bit(ui5r_MSBisSet(dstvalue));
		if (dstvalue != 0)
		{
			ZFLG = 0;
		}
	}

	ArgSetDstValue(dstvalue);
}

/* The faulty data stays where it is, for the handler */
static void FormatError()
{
	m68k_setpc(s_instructionPC);
	Exception(14);
}

/* What the handler of a bus error left in the frame, for a 68030: see m68k_030.h */
struct ReturnFrame
{
	uint16_t status, oldStatus, stageB;
	uint32_t address, stageBAddress, input, token, pc;
};
static std::optional<ReturnFrame> ReadReturnFrame(uint32_t frame);
static void ResumeFrom(const ReturnFrame &f, uint32_t pc);

static void DoCodeRte()
{
	/* Rte 0100111001110011 */
	if (0 == V_regs.s)
	{
		DoPrivilegeViolation();
	}
	else
	{
		uint32_t NewPC;
		uint32_t NewSR;
		uint32_t stackp;
		bool isCopy;
		std::optional<ReturnFrame> faultFrame;
		do
		{
			isCopy = false;
			stackp = m68k_areg(7);
			NewSR = get_word(stackp);
			stackp += 2;
			NewPC = get_long(stackp);
			stackp += 4;

			if (s_cpuConfig->has68020())
			{
				uint16_t format = get_word(stackp);
				stackp += 2;

				switch ((format >> 12) & 0x0F)
				{
					case 0:
						/* ReportAbnormal("rte stack frame format 0"); */
						break;
					case 1:
						REPORT_ABNORMAL_ID(AbnormalID::kCPU_rte_stack_frame_format_1,
										   "rte stack frame format 1");
						/* A copy: the real frame is on the stack that its SR selects */
						m68k_areg(7) = stackp;
						m68k_setSR(NewSR);
						isCopy = true;
						break;
					case 2:
						REPORT_ABNORMAL_ID(AbnormalID::kCPU_rte_stack_frame_format_2,
										   "rte stack frame format 2");
						stackp += 4;
						break;
					case 9: /* the FPU, in the middle of a store */
						stackp += 12;
						break;
					case 10:
						REPORT_ABNORMAL_ID(AbnormalID::kCPU_rte_stack_frame_format_10,
										   "rte stack frame format 10");
						stackp += 24;
						break;
					case 11:
						REPORT_ABNORMAL_ID(AbnormalID::kCPU_rte_stack_frame_format_11,
										   "rte stack frame format 11");
						if (s_is68030)
						{
							faultFrame = ReadReturnFrame(m68k_areg(7));
							if (!faultFrame)
							{
								FormatError();
								return;
							}
						}
						stackp += 84;
						break;
					default:
						REPORT_ABNORMAL_ID(AbnormalID::kCPU_unknown_rte_stack_frame_format,
										   "unknown rte stack frame format");
						FormatError();
						return;
				}
			}
		} while (isCopy);
		m68k_areg(7) = stackp;
		m68k_setSR(NewSR);
		if (faultFrame) ResumeFrom(*faultFrame, NewPC);
		m68k_setpc(NewPC);
	}
}

static void DoCodeNop()
{
	/* Nop 0100111001110001 */
}

static void DoCodeMoveP0()
{
	/* MoveP 0000ddd1mm001aaa */
	uint32_t srcreg = V_regs.CurDecOpY.v[0].ArgDat;
	uint32_t *srcp = &V_regs.regs[srcreg];
	uint32_t dstreg = V_regs.CurDecOpY.v[1].ArgDat;
	uint32_t *dstp = &V_regs.regs[dstreg];

	uint32_t memp = *srcp + nextiSWord();

	uint16_t val = ((get_byte(memp) & 0x00FF) << 8) | (get_byte(memp + 2) & 0x00FF);

	*dstp = (*dstp & ~0xffff) | (val & 0xffff);
}

static void DoCodeMoveP1()
{
	/* MoveP 0000ddd1mm001aaa */
	uint32_t srcreg = V_regs.CurDecOpY.v[0].ArgDat;
	uint32_t *srcp = &V_regs.regs[srcreg];
	uint32_t dstreg = V_regs.CurDecOpY.v[1].ArgDat;
	uint32_t *dstp = &V_regs.regs[dstreg];

	uint32_t memp = *srcp + nextiSWord();

	uint32_t val = ((get_byte(memp) & 0x00FF) << 24) | ((get_byte(memp + 2) & 0x00FF) << 16) |
				   ((get_byte(memp + 4) & 0x00FF) << 8) | (get_byte(memp + 6) & 0x00FF);

	*dstp = val;
}

static void DoCodeMoveP2()
{
	/* MoveP 0000ddd1mm001aaa */
	uint32_t srcreg = V_regs.CurDecOpY.v[0].ArgDat;
	uint32_t *srcp = &V_regs.regs[srcreg];
	uint32_t dstreg = V_regs.CurDecOpY.v[1].ArgDat;
	uint32_t *dstp = &V_regs.regs[dstreg];

	uint32_t memp = *srcp + nextiSWord();

	uint16_t val = *dstp;

	put_byte(memp, val >> 8);
	put_byte(memp + 2, val);
}

static void DoCodeMoveP3()
{
	/* MoveP 0000ddd1mm001aaa */
	uint32_t srcreg = V_regs.CurDecOpY.v[0].ArgDat;
	uint32_t *srcp = &V_regs.regs[srcreg];
	uint32_t dstreg = V_regs.CurDecOpY.v[1].ArgDat;
	uint32_t *dstp = &V_regs.regs[dstreg];

	uint32_t memp = *srcp + nextiSWord();

	uint32_t val = *dstp;

	put_byte(memp, val >> 24);
	put_byte(memp + 2, val >> 16);
	put_byte(memp + 4, val >> 8);
	put_byte(memp + 6, val);
}

static void op_illg()
{
	m68k_setpc(s_instructionPC); /* MOVEC finds out after its second word */
	Exception(4);
#if m68k_logExceptions
	dbglog_WriteNote("*** illegal instruction exception");
#endif
}

static void DoCodeChk()
{
	uint32_t dstvalue = DecodeGetSrcGetDstValue();
	uint32_t srcvalue = V_regs.SrcVal;

	if (ui5r_MSBisSet(srcvalue))
	{
		NeedDefaultLazyAllFlags();

		V_MaxCyclesToGo -= (30 * kCycleScale + 3 * RD_AVG_XTRA_CYC + 3 * WR_AVG_XTRA_CYC);
		NFLG = 1;
		Exception(6);
	}
	else if (((int32_t)srcvalue) > ((int32_t)dstvalue))
	{
		NeedDefaultLazyAllFlags();

		V_MaxCyclesToGo -= (30 * kCycleScale + 3 * RD_AVG_XTRA_CYC + 3 * WR_AVG_XTRA_CYC);
		NFLG = 0;
		Exception(6);
	}
}

static void DoCodeTrap()
{
	/* Trap 010011100100vvvv */
	Exception(V_regs.CurDecOpY.v[1].ArgDat);
}

static void DoCodeTrapV()
{
	/* TrapV 0100111001110110 */
	NeedDefaultLazyAllFlags();

	if (VFLG != 0)
	{
		V_MaxCyclesToGo += GetDcoCycles(V_regs.CurDecOp);
		V_MaxCyclesToGo -= (34 * kCycleScale + 4 * RD_AVG_XTRA_CYC + 3 * WR_AVG_XTRA_CYC);
		Exception(7);
	}
}

static void DoCodeRtr()
{
	/* Rtr 0100111001110111 */
	uint32_t NewPC;
	uint32_t stackp = m68k_areg(7);
	uint32_t NewCR = get_word(stackp);
	stackp += 2;
	NewPC = get_long(stackp);
	stackp += 4;
	m68k_areg(7) = stackp;
	m68k_setCR(NewCR);
	m68k_setpc(NewPC);
}

static void DoCodeLink()
{
	uint32_t dstreg = V_regs.CurDecOpY.v[1].ArgDat;
	uint32_t *dstp = &V_regs.regs[dstreg];
	uint32_t stackp = m68k_areg(7);

	stackp -= 4;
	m68k_areg(7) = stackp; /* only matters if dstreg == 7 + 8 */
	put_long(stackp, *dstp);
	*dstp = stackp;
	m68k_areg(7) += static_cast<uint32_t>(static_cast<int16_t>(nextiword_nm()));
}

static void DoCodeUnlk()
{
	uint32_t dstreg = V_regs.CurDecOpY.v[1].ArgDat;
	uint32_t *dstp = &V_regs.regs[dstreg];

	if (dstreg != 7 + 8)
	{
		uint32_t src = *dstp;
		*dstp = get_long(src);
		m68k_areg(7) = src + 4;
	}
	else
	{
		/* wouldn't expect this to happen */
		m68k_areg(7) = get_long(m68k_areg(7)) + 4;
	}
}

static void DoCodeMoveRUSP()
{
	/* MOVE USP 0100111001100aaa */
	if (0 == V_regs.s)
	{
		DoPrivilegeViolation();
	}
	else
	{
		uint32_t dstreg = V_regs.CurDecOpY.v[1].ArgDat;
		uint32_t *dstp = &V_regs.regs[dstreg];

		V_regs.usp = *dstp;
	}
}

static void DoCodeMoveUSPR()
{
	/* MOVE USP 0100111001101aaa */
	if (0 == V_regs.s)
	{
		DoPrivilegeViolation();
	}
	else
	{
		uint32_t dstreg = V_regs.CurDecOpY.v[1].ArgDat;
		uint32_t *dstp = &V_regs.regs[dstreg];

		*dstp = V_regs.usp;
	}
}

static void ProbeReadModifyWrite(uint32_t addr, unsigned size);

static void DoCodeTas()
{
	/* Tas 0100101011mmmrrr */
	uint32_t dstvalue = DecodeGetSetDstValue();

	V_regs.LazyFlagKind = kLazyFlagsTstL;
	V_regs.LazyFlagArgDst = dstvalue;

	HaveSetUpFlags();

	const bool isInMemory = (CurrentOpcode() & 0x38) != 0;
	if (isInMemory) ProbeReadModifyWrite(V_regs.ArgAddr.mem, 1);

	dstvalue |= 0x80;

	ArgSetDstValue(dstvalue);
}

/* On a 68030, all the instructions of the coprocessor 0, its MMU, are for the supervisor, those
   that it doesn't have too: 9-65 in its manual */
static bool IsForSupervisorMMU()
{
	static constexpr uint32_t kCoprocessorMask = 0x0E00;
	const auto opcode = static_cast<uint32_t>(V_regs.CurDecOp - V_regs.disp_table);
	return s_cpuConfig->has68030() && (opcode & kCoprocessorMask) == 0;
}

static void DoCodeFdefault()
{
	if (0 == V_regs.s && IsForSupervisorMMU())
	{
		DoPrivilegeViolation();
		return;
	}
	BackupPC();
	Exception(0xB);
}

static void m68k_setstopped()
{
	/* m68k_go_nCycles does the waiting */
	V_regs.Stopped = true;
	NeedToGetOut();
}

static void DoCodeStop()
{
	/* Stop 0100111001110010 */
	if (0 == V_regs.s)
	{
		DoPrivilegeViolation();
	}
	else
	{
		m68k_setSR(nextiword_nm());
		s_flowChanged = false; /* only T1 traces it, and then it doesn't stop */
		m68k_setstopped();
	}
}

static void local_customreset();

static void DoCodeReset()
{
	/* Reset 0100111001110000 */
	if (0 == V_regs.s)
	{
		DoPrivilegeViolation();
	}
	else
	{
		local_customreset();
	}
}

/*
	Modules of the 68020: APPENDIX D of its manual.

	CALLM saves the state of the caller in a frame, and enters a module through its
	descriptor. A module can ask for other access rights (type $01), which some hardware must
	grant. No Mac has it: nothing answers, and that is a format error.
*/
namespace module_call
{

constexpr uint32_t kFrameSize = 0x18;
constexpr uint32_t kArgumentsOnStack = 0, kArgumentsByPointer = 4;

/* The first byte of a descriptor or of a frame: how arguments are passed, and the type */
static bool IsSupported(uint32_t control)
{
	const uint32_t option = control >> 5, type = control & 0x1F;
	return type == 0 && (option == kArgumentsOnStack || option == kArgumentsByPointer);
}

static void Call()
{
	const uint32_t argumentCount = nextiword_nm() & 0xFF;
	const uint32_t descriptor = DecodeDst();
	const uint32_t control = get_byte(descriptor) & 0xFF;
	if (!IsSupported(control))
	{
		FormatError();
		return;
	}

	/* The module starts with a word that names a register for its data */
	const uint32_t entry = get_long(descriptor + 4);
	CheckJump(entry);
	uint32_t &dataPointer = V_regs.regs[(get_word(entry) >> 12) & 0xF];

	const uint32_t callerStack = m68k_areg(7);
	const uint32_t frame = callerStack - kFrameSize;
	put_word(frame, control << 8);
	put_word(frame + 2, m68k_getCR());
	put_word(frame + 4, argumentCount);
	put_long(frame + 8, descriptor);
	put_long(frame + 0xC, m68k_getpc());
	put_long(frame + 0x10, dataPointer);
	if ((control >> 5) == kArgumentsByPointer) put_long(frame + 0x14, callerStack);

	dataPointer = get_long(descriptor + 8);
	m68k_areg(7) = frame; /* last: the register can be A7 */
	m68k_setpc(entry + 2);
}

static void Return()
{
	const uint32_t frame = m68k_areg(7);
	if (!IsSupported(get_byte(frame) & 0xFF))
	{
		FormatError();
		return;
	}
	const uint32_t argumentCount = get_word(frame + 4) & 0xFF;
	const uint32_t returnAddress = get_long(frame + 0xC);
	CheckJump(returnAddress);
	m68k_setCR(get_word(frame + 2));
	V_regs.regs[V_regs.CurDecOpY.v[1].ArgDat] = get_long(frame + 0x10);
	m68k_areg(7) = frame + kFrameSize + argumentCount; /* last: the register can be A7 */
	m68k_setpc(returnAddress);
}

} // namespace module_call

static void DoCodeCallMorRtm()
{
	/* CALLM or RTM 0000011011mmmrrr */
	REPORT_ABNORMAL_ID(AbnormalID::kCPU_CALLM_or_RTM_instruction, "CALLM or RTM instruction");
	if (V_regs.CurDecOpY.v[0].ArgDat != 0)
		module_call::Return();
	else
		module_call::Call();
}

static void DoCodeMoveCCREa()
{
	/* Move from CCR 0100001011mmmrrr */
	DecodeSetDstValue(m68k_getCR());
}

static void DoCodeBraL()
{
	/* Bra 0110ccccnnnnnnnn */
	const int32_t offset = ((int32_t)(uint32_t)nextilong()) - 4;
	BranchBy(offset);
}

static void SkipiLong()
{
	V_pc_p += 4;

	if (V_pc_p >= V_pc_pHi) [[unlikely]]
	{
		if (s_is68030)
		{
			/* Each word can be missing */
			V_pc_p -= 4;
			SkipiWord();
			SkipiWord();
			return;
		}
		Recalc_PC_Block();
	}
}

static void DoCodeBccL()
{
	/* Bcc 0110ccccnnnnnnnn */
	cctrue(DoCodeBraL, SkipiLong);
}

static void DoCodeBsrL()
{
	const int32_t offset = ((int32_t)(uint32_t)nextilong()) - 4;

	m68k_areg(7) -= 4;
	put_long(m68k_areg(7), m68k_getpc());
	BranchBy(offset);

	/* ReportAbnormal("long branch in DoCode6"); */
	/* Used by various Apps */
}

static void DoCodeEXTBL()
{
	/* EXTB.L */
	uint32_t dstreg = V_regs.CurDecOpY.v[1].ArgDat;
	uint32_t *dstp = &V_regs.regs[dstreg];
	uint32_t dstvalue = static_cast<uint32_t>(static_cast<int8_t>(*dstp));

	V_regs.LazyFlagKind = kLazyFlagsTstL;
	V_regs.LazyFlagArgDst = dstvalue;

	HaveSetUpFlags();

	*dstp = dstvalue;
}

static void DoCHK2orCMP2()
{
	/* CHK2 or CMP2 00000ss011mmmrrr */
	uint32_t regv;
	uint32_t lower;
	uint32_t upper;
	uint32_t extra = nextiword_nm();
	uint32_t DstAddr = DecodeDst();
	uint32_t srcreg = (extra >> 12) & 0x0F;
	uint32_t *srcp = &V_regs.regs[srcreg];

	/* ReportAbnormal("CHK2 or CMP2 instruction"); */
	switch (V_regs.CurDecOpY.v[0].ArgDat)
	{
		case 1:
			if ((extra & 0x8000) == 0)
			{
				regv = static_cast<uint32_t>(static_cast<int8_t>(*srcp));
			}
			else
			{
				regv = static_cast<uint32_t>(*srcp);
			}
			lower = get_byte(DstAddr);
			upper = get_byte(DstAddr + 1);
			break;
		case 2:
			if ((extra & 0x8000) == 0)
			{
				regv = static_cast<uint32_t>(static_cast<int16_t>(*srcp));
			}
			else
			{
				regv = static_cast<uint32_t>(*srcp);
			}
			lower = get_word(DstAddr);
			upper = get_word(DstAddr + 2);
			break;
		default:
			if ((extra & 0x8000) == 0)
			{
				regv = static_cast<uint32_t>(*srcp);
			}
			else
			{
				regv = static_cast<uint32_t>(*srcp);
			}
			lower = get_long(DstAddr);
			upper = get_long(DstAddr + 4);
			break;
	}

	NeedDefaultLazyAllFlags();

	ZFLG = Bool2Bit((upper == regv) || (lower == regv));
	/*
		The bounds can be signed or unsigned. All values are sign-extended here, so an
		unsigned range that crosses the sign bit has lower > upper, and what is outside
		it is the gap between the two.
	*/
	CFLG =
		Bool2Bit((((int32_t)lower) <= ((int32_t)upper))
					 ? (((int32_t)regv) < ((int32_t)lower) || ((int32_t)regv) > ((int32_t)upper))
					 : (((int32_t)regv) > ((int32_t)upper) && ((int32_t)regv) < ((int32_t)lower)));

	if ((extra & 0x800) && (CFLG != 0))
	{
		Exception(6);
	}
}

static void DoCAS()
{
	/* CAS 00001ss011mmmrrr */
	uint32_t srcvalue;
	uint32_t dstvalue;

	uint16_t src = nextiword_nm();
	int ru = (src >> 6) & 7;
	int rc = src & 7;

	REPORT_ABNORMAL_ID(AbnormalID::kCPU_CAS_instruction, "CAS instruction");
	switch (V_regs.CurDecOpY.v[0].ArgDat)
	{
		case 1:
			srcvalue = static_cast<uint32_t>(static_cast<int8_t>(V_regs.regs[rc]));
			break;
		case 2:
			srcvalue = static_cast<uint32_t>(static_cast<int16_t>(V_regs.regs[rc]));
			break;
		default:
			srcvalue = static_cast<uint32_t>(V_regs.regs[rc]);
			break;
	}
	dstvalue = DecodeGetSetDstValue();
	ProbeReadModifyWrite(V_regs.ArgAddr.mem, V_regs.CurDecOpY.v[0].ArgDat);

	{
		int flgs = ((int32_t)srcvalue) < 0;
		int flgo = ((int32_t)dstvalue) < 0;
		uint32_t newv = dstvalue - srcvalue;
		if (V_regs.CurDecOpY.v[0].ArgDat == 1)
		{
			newv = static_cast<uint32_t>(static_cast<int8_t>(newv));
		}
		else if (V_regs.CurDecOpY.v[0].ArgDat == 2)
		{
			newv = static_cast<uint32_t>(static_cast<int16_t>(newv));
		}
		else
		{
			newv = static_cast<uint32_t>(newv);
		}
		ZFLG = Bool2Bit(((int32_t)newv) == 0);
		NFLG = Bool2Bit(((int32_t)newv) < 0);
		VFLG = Bool2Bit((flgs != flgo) && ((NFLG != 0) != flgo));
		CFLG = Bool2Bit((flgs && !flgo) || ((NFLG != 0) && ((!flgo) || flgs)));

		V_regs.LazyFlagKind = kLazyFlagsDefault;

		if (ZFLG != 0)
		{
			ArgSetDstValue(m68k_dreg(ru));
		}
		else
		{
			V_regs.ArgAddr.rga = &V_regs.regs[rc];

			if (V_regs.CurDecOpY.v[0].ArgDat == 2)
			{
				*V_regs.ArgAddr.rga = (*V_regs.ArgAddr.rga & ~0xffff) | ((dstvalue) & 0xffff);
			}
			else if (V_regs.CurDecOpY.v[0].ArgDat < 2)
			{
				*V_regs.ArgAddr.rga = (*V_regs.ArgAddr.rga & ~0xff) | ((dstvalue) & 0xff);
			}
			else
			{
				*V_regs.ArgAddr.rga = dstvalue;
			}
		}
	}
}

/* Sets the flags for destination - source. Words must be sign-extended. */
static void CompareForCAS2(int32_t destination, int32_t source, bool isWord)
{
	const int64_t difference = int64_t{destination} - source;
	const int32_t result =
		isWord ? static_cast<int16_t>(difference) : static_cast<int32_t>(difference);

	ZFLG = Bool2Bit(result == 0);
	NFLG = Bool2Bit(result < 0);
	VFLG = Bool2Bit(result != difference);
	CFLG = Bool2Bit(static_cast<uint32_t>(destination) < static_cast<uint32_t>(source));
	V_regs.LazyFlagKind = kLazyFlagsDefault;
}

static void DoCAS2()
{
	/* CAS2 00001ss011111100 */
	const uint32_t extra = nextilong();
	const uint32_t address1 = V_regs.regs[(extra >> 28) & 0x0F];
	const uint32_t address2 = V_regs.regs[(extra >> 12) & 0x0F];
	const uint32_t update1 = m68k_dreg((extra >> 22) & 7);
	const uint32_t update2 = m68k_dreg((extra >> 6) & 7);
	uint32_t &compare1 = m68k_dreg((extra >> 16) & 7);
	uint32_t &compare2 = m68k_dreg(extra & 7);
	const bool isWord = V_regs.CurDecOpY.v[0].ArgDat == 2;

	const auto sized = [isWord](uint32_t v)
	{ return isWord ? static_cast<int16_t>(v) : static_cast<int32_t>(v); };
	const auto load = [isWord](uint32_t &reg, uint32_t v)
	{ reg = isWord ? (reg & ~0xFFFFu) | (v & 0xFFFF) : v; };

	REPORT_ABNORMAL_ID(AbnormalID::kCPU_DoCAS2_instruction, "DoCAS2 instruction");

	const int32_t memory1 = sized(isWord ? get_word(address1) : get_long(address1));
	const int32_t memory2 = sized(isWord ? get_word(address2) : get_long(address2));
	ProbeReadModifyWrite(address1, isWord ? 2 : 4);
	ProbeReadModifyWrite(address2, isWord ? 2 : 4);

	NeedDefaultLazyAllFlags(); /* X doesn't change */
	CompareForCAS2(memory1, sized(compare1), isWord);
	if (ZFLG != 0) CompareForCAS2(memory2, sized(compare2), isWord);

	if (ZFLG == 0)
	{
		/* In this order: if both are the same register, it gets the first operand */
		load(compare2, memory2);
		load(compare1, memory1);
	}
	else if (isWord)
	{
		put_word(address1, update1);
		put_word(address2, update2);
	}
	else
	{
		put_long(address1, update1);
		put_long(address2, update2);
	}
}

/*
	The CPU space is where the chips that help the CPU are.  Software looks for the FPU there: in a
	Mac without it, nothing answers, and that is a bus error.
*/
static bool IsMissingCoprocessor(uint32_t functionCode, uint32_t addr)
{
	static constexpr uint32_t kCpuSpace = 7;
	static constexpr uint32_t kCoprocessors = 2;
	static constexpr uint32_t kFpu = 1;
	if (functionCode != kCpuSpace || ((addr >> 16) & 0xF) != kCoprocessors) return false;
	return ((addr >> 13) & 7) != kFpu || !s_cpuConfig->emFPU;
}

static void TakeBusError(uint32_t addr)
{
	s_faultFrame = SimpleFaultFrame(addr);
	m68k_setpc(s_instructionPC);
	Exception(kBusErrorVector);
}

static void DoMOVES030(uint16_t extra);

static void DoMOVES()
{
	/* MoveS 00001110ssmmmrrr */
	REPORT_ABNORMAL_ID(AbnormalID::kCPU_MoveS_instruction, "MoveS instruction");
	if (0 == V_regs.s)
	{
		DoPrivilegeViolation();
	}
	else
	{
		uint16_t extra = nextiword_nm();
		if (s_is68030)
		{
			DoMOVES030(extra);
			return;
		}
		if (extra & 0x0800)
		{
			uint32_t src = V_regs.regs[(extra >> 12) & 0x0F];
			DecodeSetDstValue(src);
		}
		else
		{
			uint32_t srcvalue = DecodeGetSetDstValue();
			if (IsMissingCoprocessor(V_regs.sfc, V_regs.ArgAddr.mem)) return TakeBusError(V_regs.ArgAddr.mem);
			uint32_t rr = (extra >> 12) & 7;
			if (extra & 0x8000)
			{
				m68k_areg(rr) = srcvalue;
			}
			else
			{
				V_regs.ArgAddr.rga = &V_regs.regs[rr];

				if (V_regs.CurDecOpY.v[0].ArgDat == 2)
				{
					*V_regs.ArgAddr.rga = (*V_regs.ArgAddr.rga & ~0xffff) | ((srcvalue) & 0xffff);
				}
				else if (V_regs.CurDecOpY.v[0].ArgDat < 2)
				{
					*V_regs.ArgAddr.rga = (*V_regs.ArgAddr.rga & ~0xff) | ((srcvalue) & 0xff);
				}
				else
				{
					*V_regs.ArgAddr.rga = srcvalue;
				}
			}
		}
	}
}

#define ui5b_lo(x) ((x) & 0x0000FFFF)
#define ui5b_hi(x) (((x) >> 16) & 0x0000FFFF)

struct ui6r0
{
	uint32_t hi;
	uint32_t lo;
};

static void Ui6r_Negate(ui6r0 *v)
{
	v->hi = ~v->hi;
	v->lo = -v->lo;
	if (v->lo == 0)
	{
		v->hi++;
	}
}

static bool Ui6r_IsNeg(ui6r0 *v)
{
	return ((int32_t)v->hi) < 0;
}

static void mul_unsigned(uint32_t src1, uint32_t src2, ui6r0 *dst)
{
	uint32_t src1_lo = ui5b_lo(src1);
	uint32_t src2_lo = ui5b_lo(src2);
	uint32_t src1_hi = ui5b_hi(src1);
	uint32_t src2_hi = ui5b_hi(src2);

	uint32_t r0 = src1_lo * src2_lo;
	uint32_t r1 = src1_hi * src2_lo;
	uint32_t r2 = src1_lo * src2_hi;
	uint32_t r3 = src1_hi * src2_hi;

	uint32_t ra1 = ui5b_hi(r0) + ui5b_lo(r1) + ui5b_lo(r2);

	dst->lo = (ui5b_lo(ra1) << 16) | ui5b_lo(r0);
	dst->hi = ui5b_hi(ra1) + ui5b_hi(r1) + ui5b_hi(r2) + r3;
}

static bool div_unsigned(ui6r0 *src, uint32_t div, uint32_t *quot, uint32_t *rem)
{
	int i;
	uint32_t q = 0;
	uint32_t cbit = 0;
	uint32_t src_hi = src->hi;
	uint32_t src_lo = src->lo;

	if (div <= src_hi)
	{
		return true;
	}
	for (i = 0; i < 32; i++)
	{
		cbit = src_hi & 0x80000000ul;
		src_hi <<= 1;
		if (src_lo & 0x80000000ul)
		{
			src_hi++;
		}
		src_lo <<= 1;
		q = q << 1;
		if (cbit || div <= src_hi)
		{
			q |= 1;
			src_hi -= div;
		}
	}
	*quot = q;
	*rem = src_hi;
	return false;
}

/* N and Z are those of what is kept of the product. V is set later, if it doesn't fit. */
static void SetMulLFlags(const ui6r0 &product, bool keeps64Bits)
{
	VFLG = CFLG = 0;
	ZFLG = Bool2Bit(product.lo == 0 && (!keeps64Bits || product.hi == 0));
	NFLG = Bool2Bit(((keeps64Bits ? product.hi : product.lo) & 0x80000000) != 0);

	V_regs.LazyFlagKind = kLazyFlagsDefault;
}

static void DoCodeMulL()
{
	/* MULU 0100110000mmmrrr 0rrr0s0000000rrr */
	/* MULS 0100110000mmmrrr 0rrr1s0000000rrr */
	ui6r0 dst;
	uint16_t extra = nextiword();
	uint32_t r2 = (extra >> 12) & 7;
	uint32_t dstvalue = m68k_dreg(r2);
	uint32_t srcvalue = DecodeGetDstValue();

	if (extra & 0x800)
	{
		/* MULS.L - signed */

		int32_t src1 = (int32_t)srcvalue;
		int32_t src2 = (int32_t)dstvalue;
		bool s1 = src1 < 0;
		bool s2 = src2 < 0;
		bool sr = s1 != s2;

		/* ReportAbnormal("MULS.L"); */
		/* used by Sys 7.5.5 boot extensions */
		if (s1)
		{
			src1 = static_cast<int32_t>(0u - static_cast<uint32_t>(src1));
		}
		if (s2)
		{
			src2 = static_cast<int32_t>(0u - static_cast<uint32_t>(src2));
		}
		mul_unsigned((uint32_t)src1, (uint32_t)src2, &dst);
		if (sr)
		{
			Ui6r_Negate(&dst);
		}
		SetMulLFlags(dst, (extra & 0x400) != 0);

		if (extra & 0x400)
		{
			m68k_dreg(extra & 7) = dst.hi;
		}
		else
		{
			if ((dst.lo & 0x80000000) != 0)
			{
				if ((dst.hi & 0xffffffff) != 0xffffffff)
				{
					VFLG = 1;
				}
			}
			else
			{
				if (dst.hi != 0)
				{
					VFLG = 1;
				}
			}
		}
	}
	else
	{
		/* MULU.L - unsigned */

		/* ReportAbnormal("MULU.U"); */
		/* Used by various Apps */

		mul_unsigned(srcvalue, dstvalue, &dst);

		SetMulLFlags(dst, (extra & 0x400) != 0);

		if (extra & 0x400)
		{
			m68k_dreg(extra & 7) = dst.hi;
		}
		else
		{
			if (dst.hi != 0)
			{
				VFLG = 1;
			}
		}
	}
	m68k_dreg(r2) = dst.lo;
}

static void DoCodeDivL()
{
	/* DIVU 0100110001mmmrrr 0rrr0s0000000rrr */
	/* DIVS 0100110001mmmrrr 0rrr1s0000000rrr */
	/* ReportAbnormal("DIVS/DIVU long"); */
	ui6r0 v2;
	uint32_t quot;
	uint32_t rem;
	uint16_t extra = nextiword();
	uint32_t rDr = extra & 7;
	uint32_t rDq = (extra >> 12) & 7;
	uint32_t src = (uint32_t)(int32_t)DecodeGetDstValue();

	if (src == 0)
	{
		Exception(5);
#if m68k_logExceptions
		dbglog_WriteNote("*** zero devide exception");
#endif
		return;
	}
	if (0 != (extra & 0x0800))
	{
		/* signed variant */
		bool sr;
		bool s2;
		bool s1 = ((int32_t)src < 0);

		v2.lo = (int32_t)m68k_dreg(rDq);
		if (extra & 0x0400)
		{
			v2.hi = (int32_t)m68k_dreg(rDr);
		}
		else
		{
			v2.hi = ((int32_t)v2.lo) < 0 ? -1 : 0;
		}
		s2 = Ui6r_IsNeg(&v2);
		sr = (s1 != s2);
		if (s2)
		{
			Ui6r_Negate(&v2);
		}
		if (s1)
		{
			src = -src;
		}
		if (div_unsigned(&v2, src, &quot, &rem) || (sr ? quot > 0x80000000 : quot > 0x7fffffff))
		{
			NeedDefaultLazyAllFlags();

			VFLG = NFLG = 1;
			CFLG = 0;
		}
		else
		{
			if (sr)
			{
				quot = -quot;
			}
			if (((int32_t)rem < 0) != s2)
			{
				rem = -rem;
			}
			VFLG = CFLG = 0;
			ZFLG = Bool2Bit(((int32_t)quot) == 0);
			NFLG = Bool2Bit(((int32_t)quot) < 0);

			V_regs.LazyFlagKind = kLazyFlagsDefault;

			m68k_dreg(rDr) = rem;
			m68k_dreg(rDq) = quot;
		}
	}
	else
	{
		/* unsigned */

		v2.lo = (uint32_t)m68k_dreg(rDq);
		if (extra & 0x400)
		{
			v2.hi = (uint32_t)m68k_dreg(rDr);
		}
		else
		{
			v2.hi = 0;
		}
		if (div_unsigned(&v2, src, &quot, &rem))
		{
			NeedDefaultLazyAllFlags();

			VFLG = NFLG = 1;
			CFLG = 0;
		}
		else
		{
			VFLG = CFLG = 0;
			ZFLG = Bool2Bit(((int32_t)quot) == 0);
			NFLG = Bool2Bit(((int32_t)quot) < 0);

			V_regs.LazyFlagKind = kLazyFlagsDefault;

			m68k_dreg(rDr) = rem;
			m68k_dreg(rDq) = quot;
		}
	}
}

/* The bits of the CACR that can be read again.  The others clear the caches, which we don't
   have, or don't exist. */
static constexpr uint32_t kCacr68020 = 0x0003;
static constexpr uint32_t kCacr68030 = 0x3313;

static void DoMoveToControl()
{
	if (0 == V_regs.s)
	{
		DoPrivilegeViolation();
	}
	else
	{
		uint16_t src = nextiword_nm();
		int regno = (src >> 12) & 0x0F;
		uint32_t v = V_regs.regs[regno];

		switch (src & 0x0FFF)
		{
			case 0x0000:
				V_regs.sfc = v & 7;
				/* ReportAbnormal("DoMoveToControl: sfc"); */
				/* happens on entering macsbug */
				break;
			case 0x0001:
				V_regs.dfc = v & 7;
				/* ReportAbnormal("DoMoveToControl: dfc"); */
				break;
			case 0x0002:
				V_regs.cacr = v & (s_cpuConfig->has68030() ? kCacr68030 : kCacr68020);
				/* ReportAbnormal("DoMoveToControl: cacr"); */
				/* used by Sys 7.5.5 boot */
				break;
			case 0x0800:
				V_regs.usp = v;
				REPORT_ABNORMAL_ID(AbnormalID::kCPU_DoMoveToControl_usp, "DoMoveToControl: usp");
				break;
			case 0x0801:
				V_regs.vbr = v;
				/* ReportAbnormal("DoMoveToControl: vbr"); */
				/* happens on entering macsbug */
				break;
			case 0x0802:
				V_regs.caar = s_cpuConfig->has68030() ? v : v & 0xfc;
				/* ReportAbnormal("DoMoveToControl: caar"); */
				/* happens on entering macsbug */
				break;
			case 0x0803:
				V_regs.msp = v;
				if (V_regs.m == 1)
				{
					m68k_areg(7) = V_regs.msp;
				}
				/* ReportAbnormal("DoMoveToControl: msp"); */
				/* happens on entering macsbug */
				break;
			case 0x0804:
				V_regs.isp = v;
				if (V_regs.m == 0)
				{
					m68k_areg(7) = V_regs.isp;
				}
				REPORT_ABNORMAL_ID(AbnormalID::kCPU_DoMoveToControl_isp, "DoMoveToControl: isp");
				break;
			default:
				op_illg();
				REPORT_ABNORMAL_ID(AbnormalID::kCPU_DoMoveToControl_unknown_reg,
								   "DoMoveToControl: unknown reg");
				break;
		}
	}
}

static void DoMoveFromControl()
{
	if (0 == V_regs.s)
	{
		DoPrivilegeViolation();
	}
	else
	{
		uint32_t v;
		uint16_t src = nextiword_nm();
		int regno = (src >> 12) & 0x0F;

		switch (src & 0x0FFF)
		{
			case 0x0000:
				v = V_regs.sfc;
				/* ReportAbnormal("DoMoveFromControl: sfc"); */
				/* happens on entering macsbug */
				break;
			case 0x0001:
				v = V_regs.dfc;
				/* ReportAbnormal("DoMoveFromControl: dfc"); */
				/* happens on entering macsbug */
				break;
			case 0x0002:
				v = V_regs.cacr;
				/* ReportAbnormal("DoMoveFromControl: cacr"); */
				/* used by Sys 7.5.5 boot */
				break;
			case 0x0800:
				v = V_regs.usp;
				REPORT_ABNORMAL_ID(AbnormalID::kCPU_DoMoveFromControl_usp,
								   "DoMoveFromControl: usp");
				break;
			case 0x0801:
				v = V_regs.vbr;
				/* ReportAbnormal("DoMoveFromControl: vbr"); */
				/* happens on entering macsbug */
				break;
			case 0x0802:
				v = V_regs.caar;
				/* ReportAbnormal("DoMoveFromControl: caar"); */
				/* happens on entering macsbug */
				break;
			case 0x0803:
				v = (V_regs.m == 1) ? m68k_areg(7) : V_regs.msp;
				/* ReportAbnormal("DoMoveFromControl: msp"); */
				/* happens on entering macsbug */
				break;
			case 0x0804:
				v = (V_regs.m == 0) ? m68k_areg(7) : V_regs.isp;
				REPORT_ABNORMAL_ID(AbnormalID::kCPU_DoMoveFromControl_isp,
								   "DoMoveFromControl: isp");
				break;
			default:
				REPORT_ABNORMAL_ID(AbnormalID::kCPU_DoMoveFromControl_unknown_reg,
								   "DoMoveFromControl: unknown reg");
				op_illg();
				return;
		}
		V_regs.regs[regno] = v;
	}
}

static void DoCodeBkpt()
{
	/* BKPT 0100100001001rrr */
	REPORT_ABNORMAL_ID(AbnormalID::kCPU_BKPT_instruction, "BKPT instruction");
	op_illg();
}

static void DoCodeRtd()
{
	/* Rtd 0100111001110100 */
	uint32_t NewPC = get_long(m68k_areg(7));
	int32_t offs = nextiSWord();
	/* ReportAbnormal("RTD"); */
	/* used by Sys 7.5.5 boot */
	m68k_areg(7) += (4 + offs);
	m68k_setpc(NewPC);
}

static void DoCodeLinkL()
{
	/* Link.L 0100100000001rrr */

	uint32_t dstreg = V_regs.CurDecOpY.v[1].ArgDat;
	uint32_t *dstp = &V_regs.regs[dstreg];
	uint32_t stackp = m68k_areg(7);

	REPORT_ABNORMAL_ID(AbnormalID::kCPU_Link_L, "Link.L");

	stackp -= 4;
	m68k_areg(7) = stackp; /* only matters if dstreg == 7 + 8 */
	put_long(stackp, *dstp);
	*dstp = stackp;
	m68k_areg(7) += (int32_t)nextilong();
}

static void DoCodeTRAPcc_t()
{
	REPORT_ABNORMAL_ID(AbnormalID::kCPU_TRAPcc_trapping, "TRAPcc trapping");
	Exception(7);
}

static void DoCodeTRAPcc_f() {}

static void DoCodeTRAPcc()
{
	/* TRAPcc 0101cccc11111sss */
	/* ReportAbnormal("TRAPcc"); */
	switch (V_regs.CurDecOpY.v[1].ArgDat)
	{
		case 2:
			REPORT_ABNORMAL_ID(AbnormalID::kCPU_TRAPcc_word_data, "TRAPcc word data");
			SkipiWord();
			break;
		case 3:
			REPORT_ABNORMAL_ID(AbnormalID::kCPU_TRAPcc_long_data, "TRAPcc long data");
			SkipiLong();
			break;
		case 4:
			/* ReportAbnormal("TRAPcc no data"); */
			/* no optional data */
			break;
		default: /* the decoder refuses the others */
			break;
	}
	cctrue(DoCodeTRAPcc_t, DoCodeTRAPcc_f);
}

static void DoCodePack()
{
	uint32_t offs = nextiSWord();
	uint32_t val = DecodeGetSrcValue();

	REPORT_ABNORMAL_ID(AbnormalID::kCPU_PACK, "PACK");

	val += offs;
	val = ((val >> 4) & 0xf0) | (val & 0xf);

	DecodeSetDstValue(val);
}

static void DoCodeUnpk()
{
	uint32_t offs = nextiSWord();
	uint32_t val = DecodeGetSrcValue();

	REPORT_ABNORMAL_ID(AbnormalID::kCPU_UNPK, "UNPK");

	val = (((val & 0xF0) << 4) | (val & 0x0F)) + offs;

	DecodeSetDstValue(val);
}

static void PutBitField(uint32_t addr, const uint8_t *bytes, unsigned size);

static void DoBitField()
{
	uint32_t tmp;
	uint32_t newtmp;
	uint32_t dsta = 0;
	uint32_t bf0 = 0;
	uint8_t bf1;
	uint32_t dstreg = V_regs.CurDecOpY.v[1].ArgDat;
	uint16_t extra = nextiword();
	uint32_t offset = ((extra & 0x0800) != 0) ? m68k_dreg((extra >> 6) & 7) : ((extra >> 6) & 0x1f);
	const uint32_t fullOffset = offset; /* BFFFO's result starts from this, not from offset */
	uint32_t width = ((extra & 0x0020) != 0) ? m68k_dreg(extra & 7) : extra;
	uint8_t bfa[5] = {};
	uint32_t offwid = 0;

	/* ReportAbnormal("Bit Field operator"); */
	/* width = ((width - 1) & 0x1f) + 1; */ /* 0 -> 32 */
	width &= 0x001F;						/* except width == 0 really means 32 */
	if (V_regs.CurDecOpY.v[0].AMd == 0)
	{
		bf0 = m68k_dreg(dstreg);
		offset &= 0x1f;
		tmp = bf0;
		if (0 != offset)
		{
			tmp = (tmp << offset) | (tmp >> (32 - offset));
		}
	}
	else
	{
		/*
			V_regs.ArgKind == AKMemory,
			otherwise illegal and don't get here
		*/
		dsta = DecodeDst();
		dsta += Ui5rASR(offset, 3);
		offset &= 7;
		offwid = offset + ((width == 0) ? 32 : width);

		/* if (offwid > 0) */ {
			bf1 = get_byte(dsta);
			bfa[0] = bf1;
			tmp = ((uint32_t)bf1) << (24 + offset);
		}
		if (offwid > 8)
		{
			bf1 = get_byte(dsta + 1);
			bfa[1] = bf1;
			tmp |= ((uint32_t)bf1) << (16 + offset);
		}
		if (offwid > 16)
		{
			bf1 = get_byte(dsta + 2);
			bfa[2] = bf1;
			tmp |= ((uint32_t)bf1) << (8 + offset);
		}
		if (offwid > 24)
		{
			bf1 = get_byte(dsta + 3);
			bfa[3] = bf1;
			tmp |= ((uint32_t)bf1) << (offset);
		}
		if (offwid > 32)
		{
			bf1 = get_byte(dsta + 4);
			bfa[4] = bf1;
			tmp |= ((uint32_t)bf1) >> (8 - offset);
		}
	}

	NFLG = Bool2Bit(((int32_t)tmp) < 0);
	if (width != 0)
	{
		tmp >>= (32 - width);
	}
	ZFLG = (tmp == 0);
	VFLG = 0;
	CFLG = 0;

	V_regs.LazyFlagKind = kLazyFlagsDefault;

	newtmp = tmp;

	switch (V_regs.CurDecOpY.v[0].ArgDat)
	{
		case 0: /* BFTST */
			/* do nothing */
			break;
		case 1: /* BFEXTU */
			m68k_dreg((extra >> 12) & 7) = tmp;
			break;
		case 2: /* BFCHG */
			newtmp = ~newtmp;
			if (width != 0)
			{
				newtmp &= ((1 << width) - 1);
			}
			break;
		case 3: /* BFEXTS */
			if (NFLG != 0)
			{
				m68k_dreg((extra >> 12) & 7) = tmp | ((width == 0) ? 0 : (-1 << width));
			}
			else
			{
				m68k_dreg((extra >> 12) & 7) = tmp;
			}
			break;
		case 4: /* BFCLR */
			newtmp = 0;
			break;
		case 5: /* BFFFO */
		{
			uint32_t mask = 1 << ((width == 0) ? 31 : (width - 1));
			uint32_t i = fullOffset;

			while ((0 != mask) && (0 == (tmp & mask)))
			{
				mask >>= 1;
				i++;
			}
			m68k_dreg((extra >> 12) & 7) = i;
		}
		break;
		case 6: /* BFSET */
			newtmp = (width == 0) ? ~0 : ((1 << width) - 1);
			break;
		case 7: /* BFINS */
			newtmp = m68k_dreg((extra >> 12) & 7);
			if (width != 0)
			{
				newtmp &= ((1 << width) - 1);
			}

			/*
				flags set from new value
				unlike BFSET/BFCLR/BFCHG
			*/
			{
				uint32_t t = newtmp;

				if (width != 0)
				{
					t <<= (32 - width);
				}

				NFLG = Bool2Bit(((int32_t)t) < 0);
				ZFLG = (0 == t);
			}
			break;
	}

	/* BFCHG, BFCLR, BFSET and BFINS.  The same value again matters only to an MMU. */
	const uint32_t operation = V_regs.CurDecOpY.v[0].ArgDat;
	const bool isWritten = operation == 2 || operation == 4 || operation >= 6;

	if (newtmp != tmp || (s_is68030 && isWritten))
	{

		if (width != 0)
		{
			newtmp <<= (32 - width);
		}

		if (V_regs.CurDecOpY.v[0].AMd == 0)
		{
			uint32_t mask = ~0;

			if (width != 0)
			{
				mask <<= (32 - width);
			}

			if (0 != offset)
			{
				newtmp = (newtmp >> offset) | (newtmp << (32 - offset));
				mask = (mask >> offset) | (mask << (32 - offset));
			}

			bf0 = (bf0 & ~mask) | (newtmp);
			m68k_dreg(dstreg) = bf0;
		}
		else
		{

			/* if (offwid > 0) */ {
				uint8_t mask = ~(0xFF >> offset);

				bf1 = newtmp >> (24 + offset);
				if (offwid < 8)
				{
					mask |= (0xFF >> offwid);
				}
				if (mask != 0)
				{
					bf1 |= bfa[0] & mask;
				}
				bfa[0] = bf1;
			}
			if (offwid > 8)
			{
				bf1 = newtmp >> (16 + offset);
				if (offwid < 16)
				{
					bf1 |= (bfa[1] & (0xFF >> (offwid - 8)));
				}
				bfa[1] = bf1;
			}
			if (offwid > 16)
			{
				bf1 = newtmp >> (8 + offset);
				if (offwid < 24)
				{
					bf1 |= (bfa[2] & (0xFF >> (offwid - 16)));
				}
				bfa[2] = bf1;
			}
			if (offwid > 24)
			{
				bf1 = newtmp >> (offset);
				if (offwid < 32)
				{
					bf1 |= (bfa[3] & (0xFF >> (offwid - 24)));
				}
				bfa[3] = bf1;
			}
			if (offwid > 32)
			{
				bf1 = newtmp << (8 - offset);
				bf1 |= (bfa[4] & (0xFF >> (offwid - 32)));
				bfa[4] = bf1;
			}
			PutBitField(dsta, bfa, (offwid + 7) / 8);
		}
	}
}

static bool DecodeModeRegister(uint32_t sz)
{
	bool IsOk;
	uint16_t Dat = V_regs.CurDecOpY.v[0].ArgDat;
	uint16_t themode = (Dat >> 3) & 7;
	uint16_t thereg = Dat & 7;

	switch (themode)
	{
		case 0:
			V_regs.ArgKind = AKRegister;
			V_regs.ArgAddr.rga = &V_regs.regs[thereg];
			IsOk = true;
			break;
		case 1:
			V_regs.ArgKind = AKRegister;
			V_regs.ArgAddr.rga = &V_regs.regs[thereg + 8];
			IsOk = true;
			break;
		case 2:
			V_regs.ArgKind = AKMemory;
			V_regs.ArgAddr.mem = m68k_areg(thereg);
			IsOk = true;
			break;
		case 3:
			V_regs.ArgKind = AKMemory;
			V_regs.ArgAddr.mem = m68k_areg(thereg);
			if ((thereg == 7) && (sz == 1))
			{
				m68k_areg(thereg) += 2;
			}
			else
			{
				m68k_areg(thereg) += sz;
			}
			IsOk = true;
			break;
		case 4:
			V_regs.ArgKind = AKMemory;
			if ((thereg == 7) && (sz == 1))
			{
				m68k_areg(thereg) -= 2;
			}
			else
			{
				m68k_areg(thereg) -= sz;
			}
			V_regs.ArgAddr.mem = m68k_areg(thereg);
			IsOk = true;
			break;
		case 5:
			V_regs.ArgKind = AKMemory;
			V_regs.ArgAddr.mem = m68k_areg(thereg) + nextiSWord();
			IsOk = true;
			break;
		case 6:
			V_regs.ArgKind = AKMemory;
			V_regs.ArgAddr.mem = get_disp_ea(m68k_areg(thereg));
			IsOk = true;
			break;
		case 7:
			switch (thereg)
			{
				case 0:
					V_regs.ArgKind = AKMemory;
					V_regs.ArgAddr.mem = nextiSWord();
					IsOk = true;
					break;
				case 1:
					V_regs.ArgKind = AKMemory;
					V_regs.ArgAddr.mem = nextilong();
					IsOk = true;
					break;
				case 2:
					V_regs.ArgKind = AKMemory;
					V_regs.ArgAddr.mem = m68k_getpc();
					V_regs.ArgAddr.mem += nextiSWord();
					IsOk = true;
					break;
				case 3:
					V_regs.ArgKind = AKMemory;
					V_regs.ArgAddr.mem = get_disp_ea(m68k_getpc());
					IsOk = true;
					break;
				case 4:
					V_regs.ArgKind = AKMemory;
					V_regs.ArgAddr.mem = m68k_getpc();
					if (sz == 1)
					{
						++V_regs.ArgAddr.mem;
					}
					m68k_setpc(V_regs.ArgAddr.mem + sz);
					IsOk = true;
					break;
				default:
					IsOk = false;
					break;
			}
			break;
		default:
			IsOk = false;
			break;
	}

	return IsOk;
}

static uint32_t GetArgValueL()
{
	uint32_t v;

	if (AKMemory == V_regs.ArgKind)
	{
		v = get_long(V_regs.ArgAddr.mem);
	}
	else
	{
		/* must be AKRegister */
		v = static_cast<uint32_t>(*V_regs.ArgAddr.rga);
	}

	return v;
}

static uint32_t GetArgValueW()
{
	uint32_t v;

	if (AKMemory == V_regs.ArgKind)
	{
		v = get_word(V_regs.ArgAddr.mem);
	}
	else
	{
		/* must be AKRegister */
		v = static_cast<uint32_t>(static_cast<int16_t>(*V_regs.ArgAddr.rga));
	}

	return v;
}

static uint32_t GetArgValueB()
{
	uint32_t v;

	if (AKMemory == V_regs.ArgKind)
	{
		v = get_byte(V_regs.ArgAddr.mem);
	}
	else
	{
		/* must be AKRegister */
		v = static_cast<uint32_t>(static_cast<int8_t>(*V_regs.ArgAddr.rga));
	}

	return v;
}

static void SetArgValueL(uint32_t v)
{
	if (AKMemory == V_regs.ArgKind)
	{
		put_long(V_regs.ArgAddr.mem, v);
	}
	else
	{
		/* must be AKRegister */
		*V_regs.ArgAddr.rga = v;
	}
}

static void SetArgValueW(uint32_t v)
{
	if (AKMemory == V_regs.ArgKind)
	{
		put_word(V_regs.ArgAddr.mem, v);
	}
	else
	{
		/* must be AKRegister */
		*V_regs.ArgAddr.rga = (*V_regs.ArgAddr.rga & ~0xffff) | ((v) & 0xffff);
	}
}

static void SetArgValueB(uint32_t v)
{
	if (AKMemory == V_regs.ArgKind)
	{
		put_byte(V_regs.ArgAddr.mem, v);
	}
	else
	{
		/* must be AKRegister */
		*V_regs.ArgAddr.rga = (*V_regs.ArgAddr.rga & ~0xff) | ((v) & 0xff);
	}
}


#include "cpu/fpu_math.h"
#include "cpu/fpu_arith.h"
#include "cpu/fpu_emdev.h"


#define Em_Enter()

#define Em_Exit()

#define LocalMemAccessNtfy MemAccessNtfy

#define LocalMMDV_Access MMDV_Access

static void local_customreset()
{
	Em_Exit();
	CustomReset();
	Em_Enter();
}

static ATTEntryPtr LocalFindATTel(uint32_t addr)
{
	ATTEntryPtr prev;
	ATTEntryPtr p;

	p = V_regs.HeadATTel;
	if ((addr & p->cmpmask) != p->cmpvalu)
	{
		do
		{
			prev = p;
			p = p->Next;
		} while ((addr & p->cmpmask) != p->cmpvalu);

		{
			ATTEntryPtr next = p->Next;

			if (nullptr == next)
			{
				/* don't move the end guard */
			}
			else
			{
				/* move to first */
				prev->Next = next;
				p->Next = V_regs.HeadATTel;
				V_regs.HeadATTel = p;
			}
		}
	}

	return p;
}

static void SetUpMATC(MATCp CurMATC, ATTEntryPtr p)
{
	CurMATC->cmpmask = p->cmpmask;
	CurMATC->usemask = p->usemask;
	CurMATC->cmpvalu = p->cmpvalu;
	CurMATC->usebase = p->usebase;
}

static uint32_t Read030(uint32_t addr, unsigned size);
static void Write030(uint32_t addr, unsigned size, uint32_t v);
static void Recalc_PC_Block030();

static uint32_t get_byte_ext(uint32_t addr)
{
	if (s_is68030) return static_cast<uint32_t>(static_cast<int8_t>(Read030(addr, 1)));

	ATTEntryPtr p;
	uint8_t *m;
	uint32_t AccFlags;
	uint32_t Data;

Label_Retry:
	p = LocalFindATTel(addr);
	AccFlags = p->Access;

	if (0 != (AccFlags & kATTA_readreadymask))
	{
		if (!g_watchpointActive) SetUpMATC(&V_regs.MATCrdB, p);
		m = p->usebase + (addr & p->usemask);

		Data = *m;
	}
	else if (0 != (AccFlags & kATTA_mmdvmask))
	{
		Data = LocalMMDV_Access(p, 0, false, true, addr);
	}
	else if (0 != (AccFlags & kATTA_ntfymask))
	{
		if (LocalMemAccessNtfy(p))
		{
			goto Label_Retry;
		}
		else
		{
			Data = 0; /* fail */
		}
	}
	else
	{
		Data = 0; /* fail */
	}

	if (g_debuggerActive)
	{
		Debugger::instance()->memoryHook(addr, 1, 'R');
	}

	return static_cast<uint32_t>(static_cast<int8_t>(Data));
}

static void put_byte_ext(uint32_t addr, uint32_t b)
{
	if (s_is68030) return Write030(addr, 1, b & 0xFF);

	ATTEntryPtr p;
	uint8_t *m;
	uint32_t AccFlags;

Label_Retry:
	p = LocalFindATTel(addr);
	AccFlags = p->Access;

	if (0 != (AccFlags & kATTA_writereadymask))
	{
		if (!g_watchpointActive) SetUpMATC(&V_regs.MATCwrB, p);
		m = p->usebase + (addr & p->usemask);
		*m = b;
	}
	else if (0 != (AccFlags & kATTA_mmdvmask))
	{
		(void)LocalMMDV_Access(p, b & 0x00FF, true, true, addr);
	}
	else if (0 != (AccFlags & kATTA_ntfymask))
	{
		if (LocalMemAccessNtfy(p))
		{
			goto Label_Retry;
		}
		else
		{
			/* fail */
		}
	}
	else
	{
		/* fail */
	}

	if (g_debuggerActive)
	{
		Debugger::instance()->memoryHook(addr, 1, 'W');
	}
}

static uint32_t get_word_ext(uint32_t addr)
{
	if (s_is68030) return static_cast<uint32_t>(static_cast<int16_t>(Read030(addr, 2)));

	uint32_t Data;

	if (0 != (addr & 0x01))
	{
		CheckOddData(addr, AddressError::Read);
		uint32_t hi = get_byte(addr);
		uint32_t lo = get_byte(addr + 1);
		Data = ((hi << 8) & 0x0000FF00) | (lo & 0x000000FF);
	}
	else
	{
		ATTEntryPtr p;
		uint8_t *m;
		uint32_t AccFlags;

	Label_Retry:
		p = LocalFindATTel(addr);
		AccFlags = p->Access;

		if (0 != (AccFlags & kATTA_readreadymask))
		{
			if (!g_watchpointActive)
			{
				SetUpMATC(&V_regs.MATCrdW, p);
				V_regs.MATCrdW.cmpmask |= 0x01;
			}
			m = p->usebase + (addr & p->usemask);
			Data = do_get_mem_word(m);
		}
		else if (0 != (AccFlags & kATTA_mmdvmask))
		{
			Data = LocalMMDV_Access(p, 0, false, false, addr);
		}
		else if (0 != (AccFlags & kATTA_ntfymask))
		{
			if (LocalMemAccessNtfy(p))
			{
				goto Label_Retry;
			}
			else
			{
				Data = 0; /* fail */
			}
		}
		else
		{
			Data = 0; /* fail */
		}
	}

	if (g_debuggerActive)
	{
		Debugger::instance()->memoryHook(addr, 2, 'R');
	}

	return static_cast<uint32_t>(static_cast<int16_t>(Data));
}

static void put_word_ext(uint32_t addr, uint32_t w)
{
	if (s_is68030) return Write030(addr, 2, w & 0xFFFF);

	if (0 != (addr & 0x01))
	{
		CheckOddData(addr, AddressError::Write);
		put_byte(addr, w >> 8);
		put_byte(addr + 1, w);
	}
	else
	{
		ATTEntryPtr p;
		uint8_t *m;
		uint32_t AccFlags;

	Label_Retry:
		p = LocalFindATTel(addr);
		AccFlags = p->Access;

		if (0 != (AccFlags & kATTA_writereadymask))
		{
			if (!g_watchpointActive)
			{
				SetUpMATC(&V_regs.MATCwrW, p);
				V_regs.MATCwrW.cmpmask |= 0x01;
			}
			m = p->usebase + (addr & p->usemask);
			do_put_mem_word(m, w);
		}
		else if (0 != (AccFlags & kATTA_mmdvmask))
		{
			(void)LocalMMDV_Access(p, w & 0x0000FFFF, true, false, addr);
		}
		else if (0 != (AccFlags & kATTA_ntfymask))
		{
			if (LocalMemAccessNtfy(p))
			{
				goto Label_Retry;
			}
			else
			{
				/* fail */
			}
		}
		else
		{
			/* fail */
		}

		if (g_debuggerActive)
		{
			Debugger::instance()->memoryHook(addr, 2, 'W');
		}
	}
}

static uint32_t get_long_misaligned_ext(uint32_t addr)
{
	if (s_is68030) return Read030(addr, 4);

	uint32_t hi = get_word(addr);
	uint32_t lo = get_word(addr + 2);
	uint32_t Data = ((hi << 16) & 0xFFFF0000) | (lo & 0x0000FFFF);

	return static_cast<uint32_t>(Data);
}

static void put_long_misaligned_ext(uint32_t addr, uint32_t l)
{
	if (s_is68030) return Write030(addr, 4, l);

	put_word(addr, l >> 16);
	put_word(addr + 2, l);
}

static void Recalc_PC_Block()
{
	if (s_is68030) return Recalc_PC_Block030();

	ATTEntryPtr p;
	uint32_t curpc = m68k_getpc();

Label_Retry:
	p = LocalFindATTel(curpc);
	if (0 == (p->Access & kATTA_readreadymask)) [[unlikely]]
	{
		if (0 != (p->Access & kATTA_ntfymask))
		{
			if (LocalMemAccessNtfy(p))
			{
				goto Label_Retry;
			}
		}
		/* in trouble if get here */

		V_regs.pc_pLo = V_regs.fakeword;
		V_pc_p = V_regs.pc_pLo;
		V_pc_pHi = V_regs.pc_pLo + 2;
		V_regs.pc = curpc;
	}
	else
	{
		uint32_t m2 = p->usemask & ~p->cmpmask;
		m2 = m2 & ~(m2 + 1);

		V_pc_p = p->usebase + (curpc & p->usemask);
		V_regs.pc_pLo = V_pc_p - (curpc & m2);
		V_pc_pHi = V_regs.pc_pLo + m2 + 1;
		V_regs.pc = curpc - (V_pc_p - V_regs.pc_pLo);
	}
}

/* After a word was read, that was the last one of its block */
static void NextPCBlock()
{
	if (s_is68030) CheckFetched();
	Recalc_PC_Block();
}

static uint32_t NextPCBlockReturnUi5r(uint32_t v)
{
	/*
		Used to prevent compiler from saving
		register on the stack in calling
		functions, when NextPCBlock isn't being called.
	*/
	NextPCBlock();

	return v;
}

static uint32_t nextilong_ext()
{
	uint32_t r;

	V_pc_p -= 4;

	{
		uint32_t hi = nextiword();
		uint32_t lo = nextiword();
		r = ((hi << 16) & 0xFFFF0000) | (lo & 0x0000FFFF);
	}

	return r;
}

/*
	The 68000 adds four words to the usual frame.  The PC it saves is a little after
	the start of the instruction: how much depends on what was already fetched.
	Not exact: the real chip may have fetched one word more or less.
*/
static void EnterAddressError68000(const AddressError &e)
{
	const auto opcode = static_cast<uint16_t>(V_regs.CurDecOp - V_regs.disp_table);
	const uint16_t functionCode =
		(V_regs.s ? 4 : 0) | (e.kind == AddressError::Jump ? 2 : 1); /* program or data */
	/* The chip leaves the opcode in the upper bits */
	const uint16_t status = (opcode & 0xFFE0) | (e.kind == AddressError::Write ? 0 : 0x10) |
							(e.instruction ? 0 : 8) | functionCode;

	Exception(kAddressErrorVector);
	put_word(m68k_areg(7) -= 2, opcode);
	put_long(m68k_areg(7) -= 4, e.addr);
	put_word(m68k_areg(7) -= 2, status);
}

/* The 68020 saves the address of the instruction that jumped */
static void EnterAddressError68020(const AddressError &e)
{
	s_faultFrame = SimpleFaultFrame(e.addr);
	m68k_setpc(s_instructionPC);
	Exception(kAddressErrorVector);
}

static const char *Describe(AddressError::Kind kind)
{
	switch (kind)
	{
		case AddressError::Read:
			return "read at";
		case AddressError::Write:
			return "write at";
		case AddressError::Jump:
			break;
	}
	return "jump to";
}

static void Halt(const char *article, const char *what)
{
	V_regs.Halted = true;
	std::fprintf(stderr, "The CPU halted: double fault after %s %s, at $%08X\n", article, what,
				 s_instructionPC);
	if (g_debuggerActive)
	{
		const HostAccess host;
		Debugger::instance()->haltHook(what);
	}
}

static void TakeAddressError(const AddressError &e)
{
	char what[64];
	std::snprintf(what, sizeof(what), "address error: %s $%08X", Describe(e.kind), e.addr);

	if (g_debuggerActive)
	{
		const HostAccess host;
		Debugger::instance()->addressErrorHook(s_instructionPC, what);
	}

	V_MaxCyclesToGo -= (50 * kCycleScale + 4 * RD_AVG_XTRA_CYC + 7 * WR_AVG_XTRA_CYC);
	try
	{
		if (s_cpuConfig->has68020())
			EnterAddressError68020(e);
		else
			EnterAddressError68000(e);
	}
	/* Such as an odd stack pointer: there is nowhere to save the first error */
	catch (const AddressError &)
	{
		Halt("an", what);
	}
	catch (const AccessFault &)
	{
		Halt("an", what);
	}
}

static void DoCheckExternalInterruptPending()
{
	uint8_t level = *V_regs.fIPL;
	if ((level > V_regs.intmask) || (level == 7))
	{
		V_MaxCyclesToGo -= (44 * kCycleScale + 5 * RD_AVG_XTRA_CYC + 3 * WR_AVG_XTRA_CYC);
		Exception(24 + level);
		V_regs.intmask = level;
	}
}

static void do_trace()
{
	V_regs.TracePending = true;
	NeedToGetOut();
}

/* Time goes on: the debugger can stop, and a script's `wait` can end */
static void WaitHalted()
{
	if (!g_debuggerActive) return;
	Debugger::instance()->instructionHook(m68k_getpc());
	s_refetch = false;
}

/* False if the CPU is waiting */
static bool RunSome()
{
	if (V_regs.Halted) [[unlikely]]
	{
		WaitHalted();
		return false;
	}
	if (V_regs.TracePending)
	{
		V_MaxCyclesToGo -= (34 * kCycleScale + 4 * RD_AVG_XTRA_CYC + 3 * WR_AVG_XTRA_CYC);
		Exception(9);
	}
	if (V_regs.ExternalInterruptPending)
	{
		V_regs.ExternalInterruptPending = false;
		DoCheckExternalInterruptPending();
	}
	if (V_regs.Stopped) return false;
	const bool isFlowTraced = V_regs.t1 == 0 && V_regs.t0 != 0;
	if (V_regs.t1 != 0 || isFlowTraced)
	{
		s_flowChanged = false;
		do_trace(); /* after one instruction */
	}
	m68k_go_MaxCycles();
	if (isFlowTraced && !s_flowChanged) V_regs.TracePending = false;
	return true;
}

#include "cpu/m68k_030.h"

void m68k_go_nCycles(uint32_t n)
{
	Em_Enter();
	s_cpuAccess = true;
	V_MaxCyclesToGo += (n + V_regs.ResidualCycles);
	while (V_MaxCyclesToGo > 0)
	{
		try
		{
			if (!(s_is68030 ? RunSome030() : RunSome()))
			{
				/* Only an interrupt or a reset can end this, and none arrives before
				   we return */
				V_MaxCyclesToGo = 0;
				V_regs.MoreCyclesToGo = 0;
				break;
			}
		}
		catch (const AddressError &e)
		{
			TakeAddressError(e);
			if (s_is68030) AddressErrorTaken030();
		}
		catch (const AccessFault &e)
		{
			TakeAccessFault(e);
		}
		V_MaxCyclesToGo += V_regs.MoreCyclesToGo;
		V_regs.MoreCyclesToGo = 0;
	}
	s_cpuAccess = false;

	V_regs.ResidualCycles = V_MaxCyclesToGo;
	V_MaxCyclesToGo = 0;
	Em_Exit();
}

int32_t GetCyclesRemaining()
{
	int32_t v;

	Em_Enter();
	v = V_regs.MoreCyclesToGo + V_MaxCyclesToGo;
	Em_Exit();

	return v;
}

void SetCyclesRemaining(int32_t n)
{
	Em_Enter();

	if (V_MaxCyclesToGo >= n)
	{
		V_regs.MoreCyclesToGo = 0;
		V_MaxCyclesToGo = n;
	}
	else
	{
		V_regs.MoreCyclesToGo = n - V_MaxCyclesToGo;
	}

	Em_Exit();
}

ATTEntryPtr FindATTel(uint32_t addr)
{
	ATTEntryPtr v;

	Em_Enter();
	v = LocalFindATTel(addr);
	Em_Exit();

	return v;
}

uint8_t get_vm_byte(uint32_t addr)
{
	uint8_t v;

	const HostAccess host;
	Em_Enter();
	v = (uint8_t)get_byte(addr);
	Em_Exit();

	return v;
}

uint16_t get_vm_word(uint32_t addr)
{
	uint16_t v;

	const HostAccess host;
	Em_Enter();
	v = (uint16_t)get_word(addr);
	Em_Exit();

	return v;
}

uint32_t get_vm_long(uint32_t addr)
{
	uint32_t v;

	const HostAccess host;
	Em_Enter();
	v = (uint32_t)get_long(addr);
	Em_Exit();

	return v;
}

void put_vm_byte(uint32_t addr, uint8_t b)
{
	const HostAccess host;
	Em_Enter();
	put_byte(addr, static_cast<uint32_t>(static_cast<int8_t>(b)));
	Em_Exit();
}

void put_vm_word(uint32_t addr, uint16_t w)
{
	const HostAccess host;
	Em_Enter();
	put_word(addr, static_cast<uint32_t>(static_cast<int16_t>(w)));
	Em_Exit();
}

void put_vm_long(uint32_t addr, uint32_t l)
{
	const HostAccess host;
	Em_Enter();
	put_long(addr, static_cast<uint32_t>(l));
	Em_Exit();
}

void get_vm_block(uint32_t addr, std::span<uint8_t> to)
{
	size_t done = 0;
	const auto readRest = [&](auto &&keep)
	{
		for (; done < to.size(); done++)
			keep(get_vm_byte(addr + static_cast<uint32_t>(done)));
	};
	if (!s_is68030 || !s_isHostCommand)
	{
		readRest([&](uint8_t b) { to[done] = b; });
		return;
	}
	if (s_command.inputAddr != addr || s_command.inputSize != to.size())
	{
		s_command.input.clear();
		s_command.inputAddr = addr;
		s_command.inputSize = to.size();
	}
	done = s_command.input.size();
	readRest([](uint8_t b) { s_command.input.push_back(b); });
	std::ranges::copy(s_command.input, to.begin());
}

bool m68k_translate(uint32_t addr, bool isWrite, uint32_t &size, uint32_t &physical)
{
	physical = addr;
	if (!s_is68030) return true;
	const HostAccess host;
	const auto access = isWrite ? Mmu68030::Access::Write : Mmu68030::Access::Read;
	const auto t = Translate(addr, DataFunctionCode(), access);
	if (!t.isValid)
	{
		if (CanFault()) RaiseAccessFault(addr, 1, isWrite, 0);
		return false;
	}
	physical = t.physical;
	const uint32_t offset = addr & t.blockMask;
	if (size > t.blockMask - offset) size = t.blockMask - offset + 1;
	return true;
}

GuestCommandScope::GuestCommandScope()
{
	s_isHostCommand = true;
	/* Those of a first try that didn't end */
	s_command.lateWrites.clear();
}

GuestCommandScope::~GuestCommandScope()
{
	s_isHostCommand = false;
}

GuestLookScope::GuestLookScope() : wasHostCommand_(s_isHostCommand)
{
	s_isHostCommand = false;
}

GuestLookScope::~GuestLookScope()
{
	s_isHostCommand = wasHostCommand_;
}

UnwatchedScope::UnwatchedScope()
{
	s_isUnwatched = true;
}

UnwatchedScope::~UnwatchedScope()
{
	s_isUnwatched = false;
}

void SetHeadATTel(ATTEntryPtr p)
{
	Em_Enter();

	V_regs.MATCrdB.cmpmask = 0;
	V_regs.MATCrdB.cmpvalu = 0xFFFFFFFF;
	V_regs.MATCwrB.cmpmask = 0;
	V_regs.MATCwrB.cmpvalu = 0xFFFFFFFF;
	V_regs.MATCrdW.cmpmask = 0;
	V_regs.MATCrdW.cmpvalu = 0xFFFFFFFF;
	V_regs.MATCwrW.cmpmask = 0;
	V_regs.MATCwrW.cmpvalu = 0xFFFFFFFF;
	/* force Recalc_PC_Block soon */
	V_regs.pc = m68k_getpc();
	V_regs.pc_pLo = V_pc_p;
	V_pc_pHi = V_regs.pc_pLo + 2;
	V_regs.HeadATTel = p;
	if (s_is68030) Recalc_PC_Block();

	Em_Exit();
}

void m68k_InvalidateMATC()
{
	Em_Enter();

	V_regs.MATCrdB.cmpmask = 0;
	V_regs.MATCrdB.cmpvalu = 0xFFFFFFFF;
	V_regs.MATCwrB.cmpmask = 0;
	V_regs.MATCwrB.cmpvalu = 0xFFFFFFFF;
	V_regs.MATCrdW.cmpmask = 0;
	V_regs.MATCrdW.cmpvalu = 0xFFFFFFFF;
	V_regs.MATCwrW.cmpmask = 0;
	V_regs.MATCwrW.cmpvalu = 0xFFFFFFFF;

	Em_Exit();
}

void DiskInsertedPsuedoException(uint32_t newpc, uint32_t data)
{
	if (s_is68030)
	{
		s_diskEvents.push_back({newpc, data});
		return;
	}
	Em_Enter();
	ExceptionTo(newpc, 0);
	m68k_areg(7) -= 4;
	put_long(m68k_areg(7), data);
	Em_Exit();
}

void m68k_IPLchangeNtfy()
{
	Em_Enter();
	{
		uint8_t level = *V_regs.fIPL;

		if ((level > V_regs.intmask) || (level == 7))
		{
			SetExternalInterruptPending();
		}
	}
	Em_Exit();
}

#if WantDumpTable
static void InitDumpTable()
{
	int32_t i;

	for (i = 0; i < kNumIKinds; ++i)
	{
		DumpTable[i] = 0;
	}
}

static void DumpATable(uint32_t *p, uint32_t n)
{
	int32_t i;

	for (i = 0; i < n; ++i)
	{
		dbglog_writeNum(p[i]);
		dbglog_writeReturn();
	}
}

extern void DoDumpTable();
void DoDumpTable()
{
	DumpATable(DumpTable, kNumIKinds);
}
#endif

void m68k_reset()
{
	Em_Enter();

#if WantDumpTable
	InitDumpTable();
#endif
	V_MaxCyclesToGo = 0;
	V_regs.MoreCyclesToGo = 0;
	V_regs.ResidualCycles = 0;
	V_pc_p = nullptr;
	V_pc_pHi = nullptr;
	V_regs.pc_pLo = nullptr;

	do_put_mem_word(V_regs.fakeword, 0x4AFC);
	/* illegal instruction opcode */
	if (s_is68030) Reset030();

	/* Sets the MC68000 reset jump vector... */
	m68k_setpc(get_long(0x00000004));

	/* Sets the initial stack vector... */
	m68k_areg(7) = get_long(0x00000000);

	V_regs.s = 1;
	V_regs.m = 0;
	V_regs.t0 = 0;
	if (s_cpuConfig->emFPU) ResetFPU();
	V_regs.t1 = 0;
	ZFLG = CFLG = NFLG = VFLG = 0;

	V_regs.LazyFlagKind = kLazyFlagsDefault;
	V_regs.LazyXFlagKind = kLazyFlagsDefault;

	V_regs.ExternalInterruptPending = false;
	V_regs.TracePending = false;
	V_regs.Stopped = false;
	V_regs.Halted = false;
	V_regs.intmask = 7;

	if (s_cpuConfig->has68020())
	{
		V_regs.sfc = 0;
		V_regs.dfc = 0;
		V_regs.vbr = 0;
		V_regs.cacr = 0;
		V_regs.caar = 0;
	}

	Em_Exit();
}


void MINEM68K_Init(uint8_t *fIPL, const MachineConfig *config)
{
	s_cpuConfig = config;
	s_is68030 = config->has68030();
	regs.fIPL = fIPL;
#ifdef r_regs
	regs.save_regs = &regs;
#endif

	M68KITAB_setup(regs.disp_table, config);
}

/* ── Public register accessors for debug UI ─────────── */

void m68k_getRegs(uint32_t *d, uint32_t *a)
{
	for (int i = 0; i < 8; i++)
	{
		d[i] = V_regs.regs[i];
		a[i] = V_regs.regs[i + 8];
	}
}

uint32_t m68k_getPC_public()
{
	return m68k_getpc() - s_fetchedBytes;
}

uint16_t m68k_getSR_public()
{
	return m68k_getSR();
}

void m68k_waitForReset()
{
	V_regs.Halted = true;
	NeedToGetOut();
}

void m68k_setReg(int n, uint32_t value)
{
	V_regs.regs[n] = value;
}

void m68k_setPC_public(uint32_t pc)
{
	const HostAccess host;
	Em_Enter();
	m68k_setpc(pc);
	/* Between instructions, the opcode is already fetched: see m68k_go_MaxCycles */
	if (s_fetchedBytes != 0) (void)nextiword();
	Em_Exit();
	s_refetch = true;
}

void m68k_setSR_public(uint16_t sr)
{
	Em_Enter();
	m68k_setSR(sr);
	Em_Exit();
}

void m68k_refetch()
{
	s_refetch = true;
}

bool m68k_peekByte(uint32_t addr, uint8_t &out)
{
	Em_Enter();
	if (s_is68030)
	{
		const auto t = s_mmu.peek(addr, DataFunctionCode());
		if (!t.isValid) return false;
		addr = t.physical;
	}
	ATTEntryPtr p = V_regs.HeadATTel;
	while ((addr & p->cmpmask) != p->cmpvalu)
		p = p->Next;
	const bool ok = (p->Access & kATTA_readreadymask) != 0;
	if (ok) out = *(p->usebase + (addr & p->usemask));
	Em_Exit();
	return ok;
}

Mmu68030 *m68k_getMMU()
{
	return s_is68030 ? &s_mmu : nullptr;
}

unsigned m68k_getDataFunctionCode()
{
	return DataFunctionCode();
}

uint32_t m68k_getUSP()
{
	return V_regs.usp;
}
uint32_t m68k_getISP()
{
	return V_regs.isp;
}
uint32_t m68k_getMSP()
{
	return V_regs.msp;
}
uint32_t m68k_getVBR()
{
	return V_regs.vbr;
}
