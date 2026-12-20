
#ifdef _MSC_VER
#pragma warning(disable : 4127)
#endif

#include <algorithm>
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <iostream>

#include "Bus.h"
#include "Compiler.h"
#include "Cpu.h"
#include "Input.h"
#include "Nes.h"


// -----------------------------------------------------------------------------
// LAST_CYCLE
//
// Finalizes the current instruction and selects any pending interrupt or
// reset to begin at the next instruction boundary.
//
// Uses the IRQ input sampled at the CPU polling phase and preserves
// reset, NMI, and IRQ priority.
// -----------------------------------------------------------------------------
#define LAST_CYCLE                                                          \
	do {                                                                    \
		rst_executing_ = false;                                             \
		nmi_executing_ = false;                                             \
		irq_executing_ = false;                                             \
                                                                            \
		/* Use the IRQ input sampled at the CPU polling phase. */           \
		const bool irq_input = irq_sampled_;                                \
                                                                            \
		/* Preserve reset, NMI, and IRQ priority. */                        \
		if (rst_asserted_) {                                                \
			rst_executing_ = true;                                          \
		} else if (nmi_asserted_) {                                         \
			nmi_executing_ = true;                                          \
		} else if (irq_input && ((P & I_MASK) == 0)) {                      \
			irq_executing_ = true;                                          \
		}                                                                   \
                                                                            \
		nmi_asserted_ = false;                                              \
		rst_asserted_ = false;                                              \
	} while (0)



// Mark the current opcode as complete and return to the instruction dispatcher.
#define OPCODE_COMPLETE \
	do {                \
		cycle_ = -1;    \
		return;         \
	} while (0)


namespace nes::cpu {

// public registers
register16 PC = {};
uint8_t A     = 0;
uint8_t X     = 0;
uint8_t Y     = 0;
uint8_t S     = 0;
uint8_t P     = I_MASK | R_MASK;

namespace {

// Identifies the direction of an individual CPU bus cycle.
//
// DMC DMA needs this information because RDY can halt the CPU on a read
// cycle, but not on a write cycle.
enum class bus_cycle_type {
	read,
	write
};


// vector address table
constexpr uint16_t kNMIVectorAddress = 0xfffa;
constexpr uint16_t kRSTVectorAddress = 0xfffc;
constexpr uint16_t kIRQVectorAddress = 0xfffe;
constexpr uint16_t kStackAddress     = 0x0100;


// Precomputed 6502 negative/zero flag results for all possible 8-bit values.
constexpr uint8_t flag_table_[256] = {
	0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
	0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
	0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
	0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
	0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
	0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
	0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
	0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
	0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
	0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
	0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
	0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
	0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
	0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
	0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
	0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80
};

uint8_t irq_sources_ = 0x00;

// internal registers
uint16_t instruction_ = 0;
int cycle_            = 0;


// CPU execution history and execute-breakpoint state.
bool sExecutedInstructionAddress[0x10000] = {};
bool sExecuteBreakpointAddress[0x10000] = {};

// Global debugger-stop enable state, independent of breakpoint definitions.
bool sDebugBreaksEnabled = true;

bool sDebugBreakpointHit = false;
uint16_t sDebugBreakpointHitAddress = 0x0000;
uint16_t sDebugCurrentInstructionAddress = 0x0000;
break_reason sDebugBreakReason = DEBUG_BREAK_NONE;

// One-shot breakpoint suppression and per-address hit counters.
bool sDebugSkipBreakpointOnce = false;
uint32_t sExecuteBreakpointHitCount[0x10000] = {};


// Stack-breakpoint configuration and boundary-tracking state.
bool sDebugStackSPBreakEnabled = false;
uint8_t sDebugStackSPBreakThreshold = 0x20;
bool sDebugStackSPBreakArmed = true;
bool sDebugStackSPBreakReady = false;

bool sDebugStackWrapBreakEnabled = false;
bool sDebugHavePreviousBoundaryS = false;
uint8_t sDebugPreviousBoundaryS = 0xff;
uint8_t sDebugPreviousBoundaryOpcode = 0x00;
bool sDebugPreviousBoundaryWasInterrupt = false;

// Stack pointer values captured when the most recent stack breakpoint fired.
uint8_t sDebugStackBreakOldS = 0xff;
uint8_t sDebugStackBreakNewS = 0xff;


// Circular CPU execution trace used by the debugger.
trace_entry_t sCPUTraceEntries[CPU_TRACE_CAPACITY] = {};
uint32_t sCPUTraceNext = 0;
uint32_t sCPUTraceCount = 0;
static void record_cpu_trace_entry (uint16_t address);


// Memory read/write watchpoint state and hit counters.
static bool sDebugReadWatchpointAddress[0x10000] = {};
static bool sDebugWriteWatchpointAddress[0x10000] = {};

static uint32_t sDebugReadWatchpointHitCount[0x10000] = {};
static uint32_t sDebugWriteWatchpointHitCount[0x10000] = {};


// Address responsible for the most recent memory-watchpoint break.
static uint16_t sDebugMemoryBreakAddress = 0x0000;


// internal registers (which get trashed by instructions)
register16 effective_address_ = {};
register16 data16_            = {};
register16 old_pc_            = {};
register16 new_pc_            = {};
uint8_t data8_                = {};


bool irq_asserted_  = false;
bool nmi_asserted_  = false;
bool rst_asserted_  = false;
bool irq_executing_ = false;
bool nmi_executing_ = false;
bool rst_executing_ = true;
// IRQ input sampled at the CPU's interrupt polling phase.
bool irq_sampled_ = false;


dma_handler_t spr_dma_handler_         = nullptr;
uint_least16_t spr_dma_source_address_ = 0;
uint_least16_t spr_dma_count_          = 0;
uint8_t spr_dma_byte_                  = 0;
uint8_t spr_dma_delay_                 = 0;


enum class dmc_dma_state {
	idle,
	pending,
	dummy,
	align,
	get
};


dma_handler_t dmc_dma_handler_ = nullptr;
uint_least16_t dmc_dma_source_address_ = 0;
uint_least16_t dmc_dma_cpu_address_ = 0;

dmc_dma_state dmc_dma_state_ = dmc_dma_state::idle;
dmc_dma_type dmc_dma_type_ = dmc_dma_type::reload;

/*
 * Number of ordinary CPU cycles which must pass before the first halt
 * attempt is permitted.
 *
 * Load DMAs require a startup delay after the $4015 write. Reload DMAs
 * are eligible immediately on their requested DMA phase.
 */
uint8_t dmc_dma_delay_ = 0;

/*
 * false until the DMA reaches its initially scheduled get/put phase.
 *
 * Once the first halt attempt has occurred, a CPU write delays the halt
 * and the DMC retries on every following CPU cycle regardless of parity.
 */
bool dmc_dma_halt_attempted_ = false;

// CPU cycle counter.
//
// The initial value of 1 preserves the CPU cycle parity required by
// the interrupt and DMA timing implementation.
//
// NOTE(eteran): Starting at 1 instead of 0 allows 4.irq_and_dma.nes
// to pass.
uint64_t executed_cycles_ = 1;


// -----------------------------------------------------------------------------
// jam_handler
//
// Reports the CPU execution state when a JAM opcode is encountered,
// then terminates execution.
//
// The diagnostic output includes the program counter, current instruction,
// instruction cycle, CPU registers, and total executed cycle count.
//
// Parameters:
//   None.
//
// Returns:
//   Does not return.
// -----------------------------------------------------------------------------
[[noreturn]] void
jam_handler()
{
	std::cerr
		<< "CPU JAM abort"
		<< " PC=$" << std::hex << static_cast<unsigned>(PC.raw)
		<< " instruction=$" << static_cast<unsigned>(instruction_)
		<< " cycle=" << std::dec << cycle_
		<< " A=$" << std::hex << static_cast<unsigned>(A)
		<< " X=$" << static_cast<unsigned>(X)
		<< " Y=$" << static_cast<unsigned>(Y)
		<< " S=$" << static_cast<unsigned>(S)
		<< " P=$" << static_cast<unsigned>(P)
		<< " cycles=" << std::dec << executed_cycles_
		<< std::endl;

	abort();
}


// -----------------------------------------------------------------------------
// record_cpu_trace_entry
//
// Records the CPU state at the start of an instruction or interrupt boundary.
//
// The entry stores the instruction address, opcode bytes, current registers,
// cycle count, and the actual hardware interrupt source selected for this CPU
// boundary. Recording IRQ/NMI identity here avoids later debugger code having
// to reconstruct historical interrupt events from the current memory mapping.
//
// Parameters:
//   address - CPU address associated with the boundary about to execute.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
static void
record_cpu_trace_entry (uint16_t address)
{
        trace_entry_t &entry = sCPUTraceEntries[sCPUTraceNext];

        entry.cycle = executed_cycles_;
        entry.pc = address;
        entry.bytes[0] = nes::bus::debug_read_memory(address);
        entry.bytes[1] = nes::bus::debug_read_memory(static_cast<uint16_t>(address + 1));
        entry.bytes[2] = nes::bus::debug_read_memory(static_cast<uint16_t>(address + 2));
        entry.length = 1;
        entry.a = A;
        entry.x = X;
        entry.y = Y;
        entry.s = S;
        entry.p = P;

        /*
         * nmi_executing_ / irq_executing_ have already been resolved for this
         * CPU boundary before record_cpu_trace_entry() is called.
         *
         * NMI has priority in the CPU's interrupt-selection logic, so test it
         * first here as well.
         */
        if (nmi_executing_) {
                entry.interrupt = CPU_TRACE_INTERRUPT_NMI;
        } else if (irq_executing_) {
                entry.interrupt = CPU_TRACE_INTERRUPT_IRQ;
        } else {
                entry.interrupt = CPU_TRACE_INTERRUPT_NONE;
        }

        sCPUTraceNext = (sCPUTraceNext + 1) % CPU_TRACE_CAPACITY;

        if (sCPUTraceCount < CPU_TRACE_CAPACITY) {
                sCPUTraceCount++;
        }
}


// -----------------------------------------------------------------------------
// check_debug_stack_break
//
// Checks debugger stack break conditions at a CPU instruction boundary.
//
// Stack-wrap detection compares S at consecutive instruction boundaries.
// A large transition normally indicates modulo-256 stack wrapping.
//
// Direct assignments to S, such as TXS, are excluded from wrap detection
// because they can legitimately move S by a large amount without performing
// stack push/pop activity.
//
// Interrupt entry is not excluded because it legitimately modifies the stack
// and may itself cause the hardware stack pointer to wrap.
//
// The SP-threshold breakpoint remains a one-shot downward-crossing condition.
//
// Global debugger-stop suppression prevents stack break conditions from
// triggering without changing their configuration or consuming the armed
// state of the SP-threshold breakpoint.
//
// SP-threshold readiness tracking continues while debugger stops are
// globally suppressed.
//
// Parameters:
//   None.
//
// Returns:
//   true if a stack break condition was triggered.
// -----------------------------------------------------------------------------
static bool
check_debug_stack_break()
{
	if (sDebugBreaksEnabled && sDebugStackWrapBreakEnabled
			&& sDebugHavePreviousBoundaryS) {
		const int32_t delta = static_cast<int32_t>(S) - static_cast<int32_t>(sDebugPreviousBoundaryS);
		const bool largeTransition = (delta < -128) || (delta > 128);

		/*
		 * TXS ($9A) directly loads S from X.  Such a change is not a
		 * stack wrap even if the numerical SP difference is large.
		 *
		 * $9B (XAS/TAS) can also directly alter S on unofficial-opcode
		 * code paths, so exclude it as well.
		 *
		 * Do not apply these opcode exclusions when the previous CPU
		 * operation was actually interrupt entry.
		 */
		const bool directSPAssignment = !sDebugPreviousBoundaryWasInterrupt
				&& (sDebugPreviousBoundaryOpcode == 0x9a || sDebugPreviousBoundaryOpcode == 0x9b);

		if (largeTransition && !directSPAssignment) {
			sDebugStackBreakOldS = sDebugPreviousBoundaryS;
			sDebugStackBreakNewS = S;

			sDebugBreakpointHit = true;
			sDebugBreakpointHitAddress = PC.raw;
			sDebugBreakReason = DEBUG_BREAK_STACK_WRAP;

			return true;
		}
	}

	/*
	 * Wait until S has first moved above the SP-break threshold.
	 *
	 * Continue readiness tracking even while debugger stops are
	 * globally suppressed.
	 */
	if (sDebugStackSPBreakEnabled && sDebugStackSPBreakArmed && !sDebugStackSPBreakReady) {
		if (S > sDebugStackSPBreakThreshold) {
			sDebugStackSPBreakReady = true;
		}

		return false;
	}

	/*
	 * Once ready, trigger only on a downward crossing through the
	 * configured SP-break threshold while debugger stops are enabled.
	 */
	if (sDebugBreaksEnabled && sDebugStackSPBreakEnabled
			&& sDebugStackSPBreakArmed && sDebugStackSPBreakReady
			&& sDebugHavePreviousBoundaryS && sDebugPreviousBoundaryS > sDebugStackSPBreakThreshold
			&& S <= sDebugStackSPBreakThreshold) {
		sDebugStackBreakOldS = sDebugPreviousBoundaryS;
		sDebugStackBreakNewS = S;

		sDebugBreakpointHit = true;
		sDebugBreakpointHitAddress = PC.raw;
		sDebugBreakReason = DEBUG_BREAK_STACK_SP;

		sDebugStackSPBreakArmed = false;
		sDebugStackSPBreakReady = false;

		return true;
	}

	return false;
}


// -----------------------------------------------------------------------------
// sync_handler
//
// Synchronizes the CPU with the active cartridge mapper.
//
// Parameters:
//   None.
//
// Returns:
//   Whatever value is returned by the mapper's cpu_sync() implementation.
// -----------------------------------------------------------------------------
void
sync_handler()
{
	return nes::cart.mapper()->cpu_sync();
}


// -----------------------------------------------------------------------------
// set_flag
//
// Sets the processor-status flag represented by template mask M.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
template <uint8_t M>
void
set_flag()
{
	P |= M;
}


// -----------------------------------------------------------------------------
// clear_flag
//
// Clears the processor-status flag represented by template mask M.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
template <uint8_t M>
void
clear_flag()
{
	P &= ~M;
}


// -----------------------------------------------------------------------------
// set_flag_condition
//
// Sets or clears the processor-status flag represented by template mask M
// according to the supplied condition.
//
// Parameters:
//   cond - true to set the flag, false to clear it.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
template <uint8_t M>
void set_flag_condition (bool cond)
{
	if (cond) {
		set_flag<M>();
	} else {
		clear_flag<M>();
	}
}


// -----------------------------------------------------------------------------
// update_nz_flags
//
// Updates the processor Negative and Zero flags from the supplied value using
// the precomputed flag lookup table.
//
// Parameters:
//   value - Value used to determine the Negative and Zero flag states.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
update_nz_flags (uint8_t value)
{
	// basically no bits set = 0x02
	// high bit set = 0x80
	// else = 0x00

	P &= ~(N_MASK | Z_MASK);
	P |= flag_table_[value];
}


// opcode implementation
#include "memory.h"
#include "opcodes.h"


// -----------------------------------------------------------------------------
// cycle_0
//
// Handles the first CPU cycle of an instruction.
//
// Selects reset, NMI, or IRQ processing when one of those conditions is active.
// Otherwise, the fetched opcode becomes the current instruction and the program
// counter advances past the opcode byte.
//
// Parameters:
//   next_op - Opcode byte fetched from the current program-counter address.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
cycle_0 (uint8_t next_op)
{
	if (rst_executing_) {
		instruction_ = 0x100;
	} else if (nmi_executing_) {
		instruction_ = 0x101;
	} else if (irq_executing_) {
		instruction_ = 0x102;
	} else {
		instruction_ = next_op;
		++PC.raw;
	}
}


#include "address_modes.h"

// -----------------------------------------------------------------------------
// branch_opcode_will_be_taken
//
// Evaluates the condition associated with a conditional branch instruction.
//
// Reuses the existing branch opcode implementations rather than duplicating
// their processor-status flag tests.
//
// All eight branch condition implementations are side-effect-free.
//
// Parameters:
//   opcode - Currently selected CPU opcode.
//
// Returns:
//   true if the specified branch condition is satisfied;
//   false otherwise.
// -----------------------------------------------------------------------------
static bool
branch_opcode_will_be_taken (uint16_t opcode)
{
	switch (opcode) {
		case 0x10:
			return opcode_bpl::execute();

		case 0x30:
			return opcode_bmi::execute();

		case 0x50:
			return opcode_bvc::execute();

		case 0x70:
			return opcode_bvs::execute();

		case 0x90:
			return opcode_bcc::execute();

		case 0xb0:
			return opcode_bcs::execute();

		case 0xd0:
			return opcode_bne::execute();

		case 0xf0:
			return opcode_beq::execute();

		default:
			return false;
	}
}


// -----------------------------------------------------------------------------
// is_instruction_boundary
//
// Reports whether the CPU is positioned at the beginning of an instruction
// or hardware interrupt sequence.
//
// Ordinary instructions expose their next opcode-fetch boundary through
// cycle zero.
//
// Relative branches can pipeline the next opcode fetch without exposing
// cycle zero to the outer CPU tick function:
//
//   Cycle 2 - Non-taken branch fall-through opcode fetch.
//   Cycle 3 - Taken same-page branch target opcode fetch.
//
// Page-crossing branches complete normally and expose their subsequent
// opcode-fetch boundary through cycle zero.
//
// This function only examines CPU execution state. It performs no bus
// accesses and does not modify CPU registers, interrupt selection, DMA
// arbitration, or instruction timing.
//
// Parameters:
//   None.
//
// Returns:
//   true if the upcoming CPU operation represents an instruction boundary;
//   false otherwise.
// -----------------------------------------------------------------------------
static bool
is_instruction_boundary()
{
	if (cycle_ == 0) {
		return true;
	}

	if (cycle_ != 2 && cycle_ != 3) {
		return false;
	}

	/*
	 * All eight conditional branch opcodes have the same low
	 * five opcode bits ($10).
	 *
	 * Exclude internal reset, NMI, and IRQ pseudo-opcodes.
	 */
	if (instruction_ > 0xff || (instruction_ & 0x1f) != 0x10) {
		return false;
	}

	/*
	 * A non-taken branch pipelines the following instruction
	 * during relative addressing cycle 2.
	 */
	if (cycle_ == 2) {
		return !branch_opcode_will_be_taken(instruction_);
	}

	/*
	 * A taken branch pipelines its target instruction during
	 * relative addressing cycle 3 only when no page crossing
	 * is required.
	 */
	return new_pc_.hi == old_pc_.hi;
}


struct opcode_dispatch_entry_t {
	void (*execute)();
	bus_cycle_type (*bus_cycle)();
	uint_least16_t (*bus_address)();
};


// -----------------------------------------------------------------------------
// make_opcode_dispatch_entry
//
// Builds one dispatch-table entry for an opcode/address-mode implementation.
// -----------------------------------------------------------------------------
template <class T>
opcode_dispatch_entry_t
make_opcode_dispatch_entry()
{
	return {
		&T::execute,
		&T::bus_cycle,
		&T::bus_address
	};
}


// -----------------------------------------------------------------------------
// opcode_dispatch_table
//
// Returns the single CPU dispatch table used both for instruction execution and
// for querying the bus direction of the upcoming micro-cycle.
//
// The table contains all 256 6502 opcode values plus the internal reset, NMI,
// and IRQ pseudo-instructions.
// -----------------------------------------------------------------------------
const opcode_dispatch_entry_t*
opcode_dispatch_table()
{
	static const opcode_dispatch_entry_t table[] = {
		make_opcode_dispatch_entry<opcode_brk>(),
		make_opcode_dispatch_entry<indexed_indirect<opcode_ora>>(),
		make_opcode_dispatch_entry<opcode_jam>(),
		make_opcode_dispatch_entry<indexed_indirect<opcode_slo>>(),
		make_opcode_dispatch_entry<zero_page<opcode_nop>>(),
		make_opcode_dispatch_entry<zero_page<opcode_ora>>(),
		make_opcode_dispatch_entry<zero_page<opcode_asl>>(),
		make_opcode_dispatch_entry<zero_page<opcode_slo>>(),
		make_opcode_dispatch_entry<stack<opcode_php>>(),
		make_opcode_dispatch_entry<immediate<opcode_ora>>(),
		make_opcode_dispatch_entry<accumulator<opcode_asl>>(),
		make_opcode_dispatch_entry<immediate<opcode_aac>>(),
		make_opcode_dispatch_entry<absolute<opcode_nop>>(),
		make_opcode_dispatch_entry<absolute<opcode_ora>>(),
		make_opcode_dispatch_entry<absolute<opcode_asl>>(),
		make_opcode_dispatch_entry<absolute<opcode_slo>>(),
		make_opcode_dispatch_entry<relative<opcode_bpl>>(),
		make_opcode_dispatch_entry<indirect_indexed<opcode_ora>>(),
		make_opcode_dispatch_entry<opcode_jam>(),
		make_opcode_dispatch_entry<indirect_indexed<opcode_slo>>(),
		make_opcode_dispatch_entry<zero_page_x<opcode_nop>>(),
		make_opcode_dispatch_entry<zero_page_x<opcode_ora>>(),
		make_opcode_dispatch_entry<zero_page_x<opcode_asl>>(),
		make_opcode_dispatch_entry<zero_page_x<opcode_slo>>(),
		make_opcode_dispatch_entry<implied<opcode_clc>>(),
		make_opcode_dispatch_entry<absolute_y<opcode_ora>>(),
		make_opcode_dispatch_entry<implied<opcode_nop>>(),
		make_opcode_dispatch_entry<absolute_y<opcode_slo>>(),
		make_opcode_dispatch_entry<absolute_x<opcode_nop>>(),
		make_opcode_dispatch_entry<absolute_x<opcode_ora>>(),
		make_opcode_dispatch_entry<absolute_x<opcode_asl>>(),
		make_opcode_dispatch_entry<absolute_x<opcode_slo>>(),
		make_opcode_dispatch_entry<opcode_jsr>(),
		make_opcode_dispatch_entry<indexed_indirect<opcode_and>>(),
		make_opcode_dispatch_entry<opcode_jam>(),
		make_opcode_dispatch_entry<indexed_indirect<opcode_rla>>(),
		make_opcode_dispatch_entry<zero_page<opcode_bit>>(),
		make_opcode_dispatch_entry<zero_page<opcode_and>>(),
		make_opcode_dispatch_entry<zero_page<opcode_rol>>(),
		make_opcode_dispatch_entry<zero_page<opcode_rla>>(),
		make_opcode_dispatch_entry<stack<opcode_plp>>(),
		make_opcode_dispatch_entry<immediate<opcode_and>>(),
		make_opcode_dispatch_entry<accumulator<opcode_rol>>(),
		make_opcode_dispatch_entry<immediate<opcode_aac>>(),
		make_opcode_dispatch_entry<absolute<opcode_bit>>(),
		make_opcode_dispatch_entry<absolute<opcode_and>>(),
		make_opcode_dispatch_entry<absolute<opcode_rol>>(),
		make_opcode_dispatch_entry<absolute<opcode_rla>>(),
		make_opcode_dispatch_entry<relative<opcode_bmi>>(),
		make_opcode_dispatch_entry<indirect_indexed<opcode_and>>(),
		make_opcode_dispatch_entry<opcode_jam>(),
		make_opcode_dispatch_entry<indirect_indexed<opcode_rla>>(),
		make_opcode_dispatch_entry<zero_page_x<opcode_nop>>(),
		make_opcode_dispatch_entry<zero_page_x<opcode_and>>(),
		make_opcode_dispatch_entry<zero_page_x<opcode_rol>>(),
		make_opcode_dispatch_entry<zero_page_x<opcode_rla>>(),
		make_opcode_dispatch_entry<implied<opcode_sec>>(),
		make_opcode_dispatch_entry<absolute_y<opcode_and>>(),
		make_opcode_dispatch_entry<implied<opcode_nop>>(),
		make_opcode_dispatch_entry<absolute_y<opcode_rla>>(),
		make_opcode_dispatch_entry<absolute_x<opcode_nop>>(),
		make_opcode_dispatch_entry<absolute_x<opcode_and>>(),
		make_opcode_dispatch_entry<absolute_x<opcode_rol>>(),
		make_opcode_dispatch_entry<absolute_x<opcode_rla>>(),
		make_opcode_dispatch_entry<opcode_rti>(),
		make_opcode_dispatch_entry<indexed_indirect<opcode_eor>>(),
		make_opcode_dispatch_entry<opcode_jam>(),
		make_opcode_dispatch_entry<indexed_indirect<opcode_sre>>(),
		make_opcode_dispatch_entry<zero_page<opcode_nop>>(),
		make_opcode_dispatch_entry<zero_page<opcode_eor>>(),
		make_opcode_dispatch_entry<zero_page<opcode_lsr>>(),
		make_opcode_dispatch_entry<zero_page<opcode_sre>>(),
		make_opcode_dispatch_entry<stack<opcode_pha>>(),
		make_opcode_dispatch_entry<immediate<opcode_eor>>(),
		make_opcode_dispatch_entry<accumulator<opcode_lsr>>(),
		make_opcode_dispatch_entry<immediate<opcode_asr>>(),
		make_opcode_dispatch_entry<absolute<opcode_jmp>>(),
		make_opcode_dispatch_entry<absolute<opcode_eor>>(),
		make_opcode_dispatch_entry<absolute<opcode_lsr>>(),
		make_opcode_dispatch_entry<absolute<opcode_sre>>(),
		make_opcode_dispatch_entry<relative<opcode_bvc>>(),
		make_opcode_dispatch_entry<indirect_indexed<opcode_eor>>(),
		make_opcode_dispatch_entry<opcode_jam>(),
		make_opcode_dispatch_entry<indirect_indexed<opcode_sre>>(),
		make_opcode_dispatch_entry<zero_page_x<opcode_nop>>(),
		make_opcode_dispatch_entry<zero_page_x<opcode_eor>>(),
		make_opcode_dispatch_entry<zero_page_x<opcode_lsr>>(),
		make_opcode_dispatch_entry<zero_page_x<opcode_sre>>(),
		make_opcode_dispatch_entry<implied<opcode_cli>>(),
		make_opcode_dispatch_entry<absolute_y<opcode_eor>>(),
		make_opcode_dispatch_entry<implied<opcode_nop>>(),
		make_opcode_dispatch_entry<absolute_y<opcode_sre>>(),
		make_opcode_dispatch_entry<absolute_x<opcode_nop>>(),
		make_opcode_dispatch_entry<absolute_x<opcode_eor>>(),
		make_opcode_dispatch_entry<absolute_x<opcode_lsr>>(),
		make_opcode_dispatch_entry<absolute_x<opcode_sre>>(),
		make_opcode_dispatch_entry<opcode_rts>(),
		make_opcode_dispatch_entry<indexed_indirect<opcode_adc>>(),
		make_opcode_dispatch_entry<opcode_jam>(),
		make_opcode_dispatch_entry<indexed_indirect<opcode_rra>>(),
		make_opcode_dispatch_entry<zero_page<opcode_nop>>(),
		make_opcode_dispatch_entry<zero_page<opcode_adc>>(),
		make_opcode_dispatch_entry<zero_page<opcode_ror>>(),
		make_opcode_dispatch_entry<zero_page<opcode_rra>>(),
		make_opcode_dispatch_entry<stack<opcode_pla>>(),
		make_opcode_dispatch_entry<immediate<opcode_adc>>(),
		make_opcode_dispatch_entry<accumulator<opcode_ror>>(),
		make_opcode_dispatch_entry<immediate<opcode_arr>>(),
		make_opcode_dispatch_entry<indirect<opcode_jmp>>(),
		make_opcode_dispatch_entry<absolute<opcode_adc>>(),
		make_opcode_dispatch_entry<absolute<opcode_ror>>(),
		make_opcode_dispatch_entry<absolute<opcode_rra>>(),
		make_opcode_dispatch_entry<relative<opcode_bvs>>(),
		make_opcode_dispatch_entry<indirect_indexed<opcode_adc>>(),
		make_opcode_dispatch_entry<opcode_jam>(),
		make_opcode_dispatch_entry<indirect_indexed<opcode_rra>>(),
		make_opcode_dispatch_entry<zero_page_x<opcode_nop>>(),
		make_opcode_dispatch_entry<zero_page_x<opcode_adc>>(),
		make_opcode_dispatch_entry<zero_page_x<opcode_ror>>(),
		make_opcode_dispatch_entry<zero_page_x<opcode_rra>>(),
		make_opcode_dispatch_entry<implied<opcode_sei>>(),
		make_opcode_dispatch_entry<absolute_y<opcode_adc>>(),
		make_opcode_dispatch_entry<implied<opcode_nop>>(),
		make_opcode_dispatch_entry<absolute_y<opcode_rra>>(),
		make_opcode_dispatch_entry<absolute_x<opcode_nop>>(),
		make_opcode_dispatch_entry<absolute_x<opcode_adc>>(),
		make_opcode_dispatch_entry<absolute_x<opcode_ror>>(),
		make_opcode_dispatch_entry<absolute_x<opcode_rra>>(),
		make_opcode_dispatch_entry<immediate<opcode_nop>>(),
		make_opcode_dispatch_entry<indexed_indirect<opcode_sta>>(),
		make_opcode_dispatch_entry<immediate<opcode_nop>>(),
		make_opcode_dispatch_entry<indexed_indirect<opcode_aax>>(),
		make_opcode_dispatch_entry<zero_page<opcode_sty>>(),
		make_opcode_dispatch_entry<zero_page<opcode_sta>>(),
		make_opcode_dispatch_entry<zero_page<opcode_stx>>(),
		make_opcode_dispatch_entry<zero_page<opcode_aax>>(),
		make_opcode_dispatch_entry<implied<opcode_dey>>(),
		make_opcode_dispatch_entry<immediate<opcode_nop>>(),
		make_opcode_dispatch_entry<implied<opcode_txa>>(),
		make_opcode_dispatch_entry<immediate<opcode_xaa>>(),
		make_opcode_dispatch_entry<absolute<opcode_sty>>(),
		make_opcode_dispatch_entry<absolute<opcode_sta>>(),
		make_opcode_dispatch_entry<absolute<opcode_stx>>(),
		make_opcode_dispatch_entry<absolute<opcode_aax>>(),
		make_opcode_dispatch_entry<relative<opcode_bcc>>(),
		make_opcode_dispatch_entry<indirect_indexed<opcode_sta>>(),
		make_opcode_dispatch_entry<opcode_jam>(),
		make_opcode_dispatch_entry<indirect_indexed<opcode_axa>>(),
		make_opcode_dispatch_entry<zero_page_x<opcode_sty>>(),
		make_opcode_dispatch_entry<zero_page_x<opcode_sta>>(),
		make_opcode_dispatch_entry<zero_page_y<opcode_stx>>(),
		make_opcode_dispatch_entry<zero_page_y<opcode_aax>>(),
		make_opcode_dispatch_entry<implied<opcode_tya>>(),
		make_opcode_dispatch_entry<absolute_y<opcode_sta>>(),
		make_opcode_dispatch_entry<implied<opcode_txs>>(),
		make_opcode_dispatch_entry<absolute_y<opcode_xas>>(),
		make_opcode_dispatch_entry<absolute_x<opcode_sya>>(),
		make_opcode_dispatch_entry<absolute_x<opcode_sta>>(),
		make_opcode_dispatch_entry<absolute_y<opcode_sxa>>(),
		make_opcode_dispatch_entry<absolute_y<opcode_axa>>(),
		make_opcode_dispatch_entry<immediate<opcode_ldy>>(),
		make_opcode_dispatch_entry<indexed_indirect<opcode_lda>>(),
		make_opcode_dispatch_entry<immediate<opcode_ldx>>(),
		make_opcode_dispatch_entry<indexed_indirect<opcode_lax>>(),
		make_opcode_dispatch_entry<zero_page<opcode_ldy>>(),
		make_opcode_dispatch_entry<zero_page<opcode_lda>>(),
		make_opcode_dispatch_entry<zero_page<opcode_ldx>>(),
		make_opcode_dispatch_entry<zero_page<opcode_lax>>(),
		make_opcode_dispatch_entry<implied<opcode_tay>>(),
		make_opcode_dispatch_entry<immediate<opcode_lda>>(),
		make_opcode_dispatch_entry<implied<opcode_tax>>(),
		make_opcode_dispatch_entry<immediate<opcode_lax>>(),
		make_opcode_dispatch_entry<absolute<opcode_ldy>>(),
		make_opcode_dispatch_entry<absolute<opcode_lda>>(),
		make_opcode_dispatch_entry<absolute<opcode_ldx>>(),
		make_opcode_dispatch_entry<absolute<opcode_lax>>(),
		make_opcode_dispatch_entry<relative<opcode_bcs>>(),
		make_opcode_dispatch_entry<indirect_indexed<opcode_lda>>(),
		make_opcode_dispatch_entry<opcode_jam>(),
		make_opcode_dispatch_entry<indirect_indexed<opcode_lax>>(),
		make_opcode_dispatch_entry<zero_page_x<opcode_ldy>>(),
		make_opcode_dispatch_entry<zero_page_x<opcode_lda>>(),
		make_opcode_dispatch_entry<zero_page_y<opcode_ldx>>(),
		make_opcode_dispatch_entry<zero_page_y<opcode_lax>>(),
		make_opcode_dispatch_entry<implied<opcode_clv>>(),
		make_opcode_dispatch_entry<absolute_y<opcode_lda>>(),
		make_opcode_dispatch_entry<implied<opcode_tsx>>(),
		make_opcode_dispatch_entry<absolute_y<opcode_lar>>(),
		make_opcode_dispatch_entry<absolute_x<opcode_ldy>>(),
		make_opcode_dispatch_entry<absolute_x<opcode_lda>>(),
		make_opcode_dispatch_entry<absolute_y<opcode_ldx>>(),
		make_opcode_dispatch_entry<absolute_y<opcode_lax>>(),
		make_opcode_dispatch_entry<immediate<opcode_cpy>>(),
		make_opcode_dispatch_entry<indexed_indirect<opcode_cmp>>(),
		make_opcode_dispatch_entry<immediate<opcode_nop>>(),
		make_opcode_dispatch_entry<indexed_indirect<opcode_dcp>>(),
		make_opcode_dispatch_entry<zero_page<opcode_cpy>>(),
		make_opcode_dispatch_entry<zero_page<opcode_cmp>>(),
		make_opcode_dispatch_entry<zero_page<opcode_dec>>(),
		make_opcode_dispatch_entry<zero_page<opcode_dcp>>(),
		make_opcode_dispatch_entry<implied<opcode_iny>>(),
		make_opcode_dispatch_entry<immediate<opcode_cmp>>(),
		make_opcode_dispatch_entry<implied<opcode_dex>>(),
		make_opcode_dispatch_entry<immediate<opcode_axs>>(),
		make_opcode_dispatch_entry<absolute<opcode_cpy>>(),
		make_opcode_dispatch_entry<absolute<opcode_cmp>>(),
		make_opcode_dispatch_entry<absolute<opcode_dec>>(),
		make_opcode_dispatch_entry<absolute<opcode_dcp>>(),
		make_opcode_dispatch_entry<relative<opcode_bne>>(),
		make_opcode_dispatch_entry<indirect_indexed<opcode_cmp>>(),
		make_opcode_dispatch_entry<opcode_jam>(),
		make_opcode_dispatch_entry<indirect_indexed<opcode_dcp>>(),
		make_opcode_dispatch_entry<zero_page_x<opcode_nop>>(),
		make_opcode_dispatch_entry<zero_page_x<opcode_cmp>>(),
		make_opcode_dispatch_entry<zero_page_x<opcode_dec>>(),
		make_opcode_dispatch_entry<zero_page_x<opcode_dcp>>(),
		make_opcode_dispatch_entry<implied<opcode_cld>>(),
		make_opcode_dispatch_entry<absolute_y<opcode_cmp>>(),
		make_opcode_dispatch_entry<implied<opcode_nop>>(),
		make_opcode_dispatch_entry<absolute_y<opcode_dcp>>(),
		make_opcode_dispatch_entry<absolute_x<opcode_nop>>(),
		make_opcode_dispatch_entry<absolute_x<opcode_cmp>>(),
		make_opcode_dispatch_entry<absolute_x<opcode_dec>>(),
		make_opcode_dispatch_entry<absolute_x<opcode_dcp>>(),
		make_opcode_dispatch_entry<immediate<opcode_cpx>>(),
		make_opcode_dispatch_entry<indexed_indirect<opcode_sbc>>(),
		make_opcode_dispatch_entry<immediate<opcode_nop>>(),
		make_opcode_dispatch_entry<indexed_indirect<opcode_isc>>(),
		make_opcode_dispatch_entry<zero_page<opcode_cpx>>(),
		make_opcode_dispatch_entry<zero_page<opcode_sbc>>(),
		make_opcode_dispatch_entry<zero_page<opcode_inc>>(),
		make_opcode_dispatch_entry<zero_page<opcode_isc>>(),
		make_opcode_dispatch_entry<implied<opcode_inx>>(),
		make_opcode_dispatch_entry<immediate<opcode_sbc>>(),
		make_opcode_dispatch_entry<implied<opcode_nop>>(),
		make_opcode_dispatch_entry<immediate<opcode_sbc>>(),
		make_opcode_dispatch_entry<absolute<opcode_cpx>>(),
		make_opcode_dispatch_entry<absolute<opcode_sbc>>(),
		make_opcode_dispatch_entry<absolute<opcode_inc>>(),
		make_opcode_dispatch_entry<absolute<opcode_isc>>(),
		make_opcode_dispatch_entry<relative<opcode_beq>>(),
		make_opcode_dispatch_entry<indirect_indexed<opcode_sbc>>(),
		make_opcode_dispatch_entry<opcode_jam>(),
		make_opcode_dispatch_entry<indirect_indexed<opcode_isc>>(),
		make_opcode_dispatch_entry<zero_page_x<opcode_nop>>(),
		make_opcode_dispatch_entry<zero_page_x<opcode_sbc>>(),
		make_opcode_dispatch_entry<zero_page_x<opcode_inc>>(),
		make_opcode_dispatch_entry<zero_page_x<opcode_isc>>(),
		make_opcode_dispatch_entry<implied<opcode_sed>>(),
		make_opcode_dispatch_entry<absolute_y<opcode_sbc>>(),
		make_opcode_dispatch_entry<implied<opcode_nop>>(),
		make_opcode_dispatch_entry<absolute_y<opcode_isc>>(),
		make_opcode_dispatch_entry<absolute_x<opcode_nop>>(),
		make_opcode_dispatch_entry<absolute_x<opcode_sbc>>(),
		make_opcode_dispatch_entry<absolute_x<opcode_inc>>(),
		make_opcode_dispatch_entry<absolute_x<opcode_isc>>(),

		// special instructions
		make_opcode_dispatch_entry<opcode_rst>(),
		make_opcode_dispatch_entry<opcode_nmi>(),
		make_opcode_dispatch_entry<opcode_irq>(),
	};

	return table;
}


// -----------------------------------------------------------------------------
// execute_opcode
//
// Executes the current CPU instruction cycle through the opcode dispatch table.
// -----------------------------------------------------------------------------
void
execute_opcode()
{
	assert(instruction_ <= 0x102);

	const opcode_dispatch_entry_t *table = opcode_dispatch_table();

	table[instruction_].execute();
}


// -----------------------------------------------------------------------------
// current_bus_cycle
//
// Reports whether the CPU micro-cycle that is about to execute is a read or a
// write.
//
// Cycle zero is always the opcode fetch, so its bus direction is known before
// the opcode itself has been decoded.
// -----------------------------------------------------------------------------
bus_cycle_type
current_bus_cycle()
{
	if (cycle_ == 0) {
		return bus_cycle_type::read;
	}

	assert(instruction_ <= 0x102);

	const opcode_dispatch_entry_t *table = opcode_dispatch_table();

	return table[instruction_].bus_cycle();
}


// -----------------------------------------------------------------------------
// current_bus_address
//
// Reports the CPU bus address for the micro-cycle that is about to execute.
//
// Cycle zero is always the opcode fetch from the current PC.  Later cycles
// delegate to the active opcode/addressing-mode dispatch entry.
// -----------------------------------------------------------------------------
uint_least16_t
current_bus_address()
{
	/*
	 * Cycle zero is always an opcode fetch from the current PC.
	 */
	if (cycle_ == 0) {
		return PC.raw;
	}

	assert(instruction_ <= 0x102);

	const opcode_dispatch_entry_t *table = opcode_dispatch_table();

	return table[instruction_].bus_address();
}


// -----------------------------------------------------------------------------
// dma_is_get_cycle
//
// Reports whether the current CPU cycle is a DMA GET phase.
//
// DMC and sprite DMA use this shared phase calculation so their
// memory-access timing remains synchronized.
//
// Returns:
//   True during a DMA GET phase.
// -----------------------------------------------------------------------------
static inline bool
dma_is_get_cycle()
{
	return (executed_cycles_ & 1) != 0;
}

// -----------------------------------------------------------------------------
// dmc_dma_get_cycle
//
// Reports whether the current CPU cycle is a DMC DMA get cycle.
//
// DMC DMA alternates between get and put phases according to CPU cycle parity.
// -----------------------------------------------------------------------------
bool
dmc_dma_get_cycle()
{
	return dma_is_get_cycle();
}


// -----------------------------------------------------------------------------
// dmc_dma_initial_phase
//
// Reports whether the current CPU cycle is on the phase required for the
// initial DMC DMA halt attempt.
//
// Load DMA initially targets a get cycle, while reload DMA initially targets
// a put cycle.
// -----------------------------------------------------------------------------
bool
dmc_dma_initial_phase()
{
	switch (dmc_dma_type_) {
	case dmc_dma_type::load:
		/*
		 * Load DMA initially targets a get cycle.
		 */
		return dmc_dma_get_cycle();

	case dmc_dma_type::reload:
		/*
		 * Reload DMA initially targets a put cycle.
		 */
		return !dmc_dma_get_cycle();
	}

	abort();
}


// -----------------------------------------------------------------------------
// cpu_cycle_stalled_by_dma
//
// Reports whether DMA arbitration will prevent the CPU instruction
// micro-cycle from executing during the upcoming clock cycle.
//
// Active sprite DMA always prevents normal CPU instruction execution.
//
// Pending DMC DMA permits CPU execution while waiting for its startup
// delay, initial bus phase, or a haltable CPU read cycle. Once the CPU
// has been halted, the remaining DMC DMA phases prevent normal CPU
// instruction execution.
//
// This function mirrors the CPU-stall decisions in clock() without
// modifying DMA state, performing bus accesses, advancing CPU timing,
// or servicing either DMA mechanism.
//
// Used by instruction-boundary debugger processing so trace recording,
// BreakPoint evaluation, and one-shot BreakPoint suppression occur only
// when the CPU is permitted to execute.
//
// Parameters:
//   None.
//
// Returns:
//   true if DMA prevents CPU instruction execution during this cycle;
//   false otherwise.
// -----------------------------------------------------------------------------
static bool
cpu_cycle_stalled_by_dma()
{
        if (spr_dma_count_ != 0) {
                return true;
        }

        switch (dmc_dma_state_) {
                case dmc_dma_state::idle:
                        return false;

                case dmc_dma_state::pending:
                        if (dmc_dma_delay_ != 0) {
                                return false;
                        }

                        if (!dmc_dma_halt_attempted_
                                        && !dmc_dma_initial_phase()) {
                                return false;
                        }

                        return current_bus_cycle() != bus_cycle_type::write;

                case dmc_dma_state::dummy:
                case dmc_dma_state::align:
                case dmc_dma_state::get:
                        return true;
        }

        abort();
}


// -----------------------------------------------------------------------------
// nes::cpu::clock
//
// Advances the CPU emulation by one clock cycle.
//
// DMA activity has priority over normal instruction execution. DMC DMA and
// sprite DMA perform their required delay, alignment, read, and write cycles
// before normal CPU execution resumes.
//
// During DMC DMA, the halted CPU bus address is repeatedly accessed on
// dummy and optional alignment cycles.
//
// When these consecutive accesses target a controller port ($4016/$4017),
// the bus reads are preserved, but additional controller shift-register
// clocks are suppressed. This models the controller's behavior during
// an uninterrupted read-clock assertion.
//
// All other bus accesses and DMA timing remain unchanged.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
clock()
{
	// ---------------------------------------------------------------------
	// DMC DMA handling.
	//
	// DMC DMA may overlap sprite DMA during its halt, dummy,
	// and alignment phases.
	//
	// Both DMA mechanisms use the shared GET/PUT bus phase
	// to coordinate memory accesses.
	// ---------------------------------------------------------------------

	if (UNLIKELY(dmc_dma_state_ != dmc_dma_state::idle)) {

		switch (dmc_dma_state_) {

			case dmc_dma_state::pending:
			{
				if (dmc_dma_delay_ != 0) {
					--dmc_dma_delay_;
					break;
				}

				if (!dmc_dma_halt_attempted_) {

					if (!dmc_dma_initial_phase()) {
						break;
					}

					dmc_dma_halt_attempted_ = true;
				}

				// A CPU write cycle cannot be halted.
				if (current_bus_cycle() == bus_cycle_type::write) {
					break;
				}

				dmc_dma_cpu_address_ = current_bus_address();

				read_byte(dmc_dma_cpu_address_);

				dmc_dma_state_ = dmc_dma_state::dummy;

				// Sprite DMA may advance during the DMC halt cycle.

				if (spr_dma_count_ == 0) {
					return;
				}

				break;
			}

			case dmc_dma_state::dummy:
			{
				nes::input::set_dma_controller_read_repeat(true);

				read_byte(dmc_dma_cpu_address_);

				nes::input::set_dma_controller_read_repeat(false);

				dmc_dma_state_ = dmc_dma_get_cycle() ? dmc_dma_state::align : dmc_dma_state::get;

				// Sprite DMA may advance during the DMC dummy cycle.
				if (spr_dma_count_ == 0) {
					return;
				}

				break;
			}

			case dmc_dma_state::align:
			{
				nes::input::set_dma_controller_read_repeat(true);

				read_byte(dmc_dma_cpu_address_);

				nes::input::set_dma_controller_read_repeat(false);

				dmc_dma_state_ = dmc_dma_state::get;

				// Sprite DMA may advance during the DMC alignment cycle.
				if (spr_dma_count_ == 0) {
					return;
				}

				break;
			}

			case dmc_dma_state::get:
			{
				assert(dmc_dma_get_cycle());

				const uint8_t value = read_byte(dmc_dma_source_address_);

				(*dmc_dma_handler_)(value);

				dmc_dma_handler_ = nullptr;
				dmc_dma_state_ = dmc_dma_state::idle;
				dmc_dma_halt_attempted_ = false;

				// The DMC sample fetch is exclusive.

				return;
			}

			case dmc_dma_state::idle:
				break;
		}
	}

	// ---------------------------------------------------------------------
	// Sprite DMA handling.
	//
	// Transfers alternate between GET and PUT bus phases.
	//
	// GET = sprite source read
	// PUT = sprite OAM write
	// ---------------------------------------------------------------------

	if (UNLIKELY(spr_dma_count_)) {
		// -----------------------------------------------------------------
		// Sprite DMA startup delay.
		// -----------------------------------------------------------------

		if (spr_dma_delay_ != 0) {
			read_byte(spr_dma_source_address_);
			--spr_dma_delay_;

			return;
		}

		// -----------------------------------------------------------------
		// Sprite DMA alignment using the shared GET/PUT phase.
		//
		// Wait until the current DMA bus phase matches the next
		// sprite DMA transfer operation.
		//
		// Even remaining counts require a GET phase.
		// Odd remaining counts require a PUT phase.
		// -----------------------------------------------------------------
		const unsigned dma_phase = dma_is_get_cycle() ? 0u : 1u;

		if ((spr_dma_count_ & 0x1) != dma_phase) {
			read_byte(spr_dma_source_address_);

			return;
		}

		// -----------------------------------------------------------------
		// Sprite DMA transfer.
		//
		// GET: read sprite source byte.
		// PUT: write the previously read byte to OAM.
		// -----------------------------------------------------------------
		if (dma_is_get_cycle()) {
			spr_dma_byte_ = read_byte(spr_dma_source_address_++);
		} else {
			(*spr_dma_handler_)(spr_dma_byte_);
		}

		--spr_dma_count_;
	} else {
		// -----------------------------------------------------------------
		// Normal CPU instruction execution.
		// -----------------------------------------------------------------

		assert(cycle_ < 10);

		if (cycle_ == 0) {
			const uint8_t next_op = read_byte(PC.raw);

			cycle_0(next_op);
		} else {
			execute_opcode();
		}

		++cycle_;
	}
}

}


// -----------------------------------------------------------------------------
// nes::cpu::tick
//
// Advances the CPU by one emulated cycle.
//
// Performs instruction-boundary debugger checks and records instruction
// traces before executing the next CPU instruction cycle.
//
// Instruction boundaries include ordinary cycle-zero opcode fetches and
// pipelined opcode fetches performed by relative branch instructions.
//
// DMA may prevent CPU execution while the CPU remains positioned at an
// instruction boundary. Defer boundary BreakPoint evaluation, one-shot
// BreakPoint suppression, stack-boundary history, and instruction trace
// recording until DMA permits the CPU instruction cycle to execute.
//
// Preserve the existing instruction-address context for memory
// watchpoints generated by DMA accesses at an instruction boundary.
//
// Execute BreakPoints are evaluated only when global debugger stops are
// enabled. Instruction execution history, instruction-address tracking,
// stack boundary history, and CPU trace recording remain independent of
// the global debugger-stop enable state.
//
// Synchronizes the CPU with the APU and mapper after clocking, then
// advances the CPU cycle counter.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
tick()
{
        // ---------------------------------------------------------------------
        // Instruction-boundary debugging and breakpoint logic.
        //
        // Recognize both ordinary cycle-zero boundaries and pipelined
        // opcode-fetch boundaries belonging to relative branches.
        // ---------------------------------------------------------------------

        const bool instructionBoundary = is_instruction_boundary();

        /*
         * Preserve an existing debugger stop even when DMA owns the
         * upcoming CPU cycle.
         */
        if (instructionBoundary && sDebugBreakpointHit) {
                return;
        }

        const bool stalledBoundary = instructionBoundary
                        && cpu_cycle_stalled_by_dma();

        if (stalledBoundary) {
                /*
                 * Preserve the existing instruction-address context
                 * for memory watchpoints generated by DMA bus accesses.
                 *
                 * Do not record an instruction or consume breakpoint
                 * suppression because the CPU will not execute its
                 * instruction cycle yet.
                 */
                sDebugCurrentInstructionAddress = PC.raw;
        } else if (instructionBoundary) {
                bool skipBreakChecks = false;

                if (sDebugSkipBreakpointOnce) {
                        sDebugSkipBreakpointOnce = false;
                        skipBreakChecks = true;
                }

                if (!skipBreakChecks) {
                        if (check_debug_stack_break()) {
                                return;
                        }

                        /*
                         * Allow pending and executing CPU reset sequences to
                         * progress without interruption by execute breakpoints.
                         *
                         * PC may still identify the pre-reset instruction until
                         * the reset sequence loads the reset vector.
                         *
                         * Resume normal execute-breakpoint detection once the
                         * reset sequence has completed.
                         */
                        if (sDebugBreaksEnabled && !rst_asserted_ && !rst_executing_
                                        && sExecuteBreakpointAddress[PC.raw]) {
                                sDebugBreakpointHit = true;
                                sDebugBreakpointHitAddress = PC.raw;
                                sDebugBreakReason = DEBUG_BREAK_EXECUTE;

                                sExecuteBreakpointHitCount[PC.raw]++;

                                return;
                        }
                }

                /*
                 * Preserve the starting address of the instruction that
                 * is about to execute.
                 *
                 * PC may advance during opcode/address processing, but
                 * memory watchpoints need the original instruction address.
                 */

                sDebugCurrentInstructionAddress = PC.raw;
                sDebugPreviousBoundaryS = S;
                sDebugPreviousBoundaryWasInterrupt = nmi_executing_ || irq_executing_;
                sDebugPreviousBoundaryOpcode = nes::bus::debug_read_memory(PC.raw);

                /*
                 * Do not establish a valid stack-boundary baseline during CPU
                 * reset execution. The reset sequence adjusts S without
                 * performing ordinary stack operations.
                 *
                 * Excluding this boundary prevents reset-related SP transitions
                 * from triggering stack-wrap or SP-threshold breakpoints.
                 *
                 * IRQ and NMI entry remain eligible for stack-break detection.
                 */
                sDebugHavePreviousBoundaryS = !rst_executing_;

                sExecutedInstructionAddress[PC.raw] = true;

                record_cpu_trace_entry(PC.raw);
        }

        // ---------------------------------------------------------------------
        // Execute one CPU cycle.
        // ---------------------------------------------------------------------

        clock();

        // ---------------------------------------------------------------------
        // Preserve the existing CPU/APU/mapper synchronization.
        // ---------------------------------------------------------------------

        sync_handler();

        // ---------------------------------------------------------------------
        // Advance the CPU cycle counter.
        // ---------------------------------------------------------------------

        ++executed_cycles_;
}


// -----------------------------------------------------------------------------
// nmi
//
// Asserts the CPU's non-maskable interrupt input.
//
// The interrupt is recorded here and serviced by the CPU at the appropriate
// instruction boundary.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
nmi()
{
	nmi_asserted_ = true;
}


// -----------------------------------------------------------------------------
// nes::cpu::reset
//
// Requests a CPU reset and resets debugger state that depends on observing
// consecutive instruction boundaries.
//
// Discards any latched breakpoint hit and pending one-shot breakpoint
// suppression so pre-reset execution state cannot affect post-reset execution.
//
// Stack-break configuration itself is preserved across reset.  Boundary-history
// state used by SP-threshold and stack-wrap detection is cleared so stale
// pre-reset CPU state cannot participate in a later breakpoint decision.
//
// If the SP-threshold breakpoint is enabled, it is rearmed but starts in the
// not-ready state.  The CPU must subsequently observe S above the threshold
// before a later downward crossing may trigger it.
//
// Configured breakpoints, watchpoints, accumulated hit counters, and the
// global debugger-stop enable state are preserved.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
reset()
{
	if (!rst_executing_) {
		rst_asserted_ = true;
		irq_asserted_ = false;
		nmi_asserted_ = false;
		executed_cycles_ = 1;
	}

	// Discard the previously sampled IRQ input on reset.
	irq_sampled_ = false;

	/*
	 * Discard any debugger stop and pending one-shot suppression
	 * associated with pre-reset execution.
	 */
	debug_clear_breakpoint_hit();
	sDebugSkipBreakpointOnce = false;

	/*
	 * Discard instruction-boundary history used by stack break detection.
	 */
	sDebugHavePreviousBoundaryS = false;
	sDebugPreviousBoundaryS = 0xff;
	sDebugPreviousBoundaryOpcode = 0x00;
	sDebugPreviousBoundaryWasInterrupt = false;

	/*
	 * Preserve the user's configured SP breakpoint, but begin a fresh
	 * one-shot detection cycle after reset.
	 */
	if (sDebugStackSPBreakEnabled) {
		sDebugStackSPBreakArmed = true;
		sDebugStackSPBreakReady = false;
	} else {
		sDebugStackSPBreakArmed = false;
		sDebugStackSPBreakReady = false;
	}

	debug_clear_instruction_trace();
}


// -----------------------------------------------------------------------------
// clear_nmi
//
// Clears the CPU's non-maskable interrupt input.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
clear_nmi()
{
	nmi_asserted_ = false;
}


// -----------------------------------------------------------------------------
// nes::cpu::stop
//
// Stops CPU execution and resets the processor's runtime state.
//
// CPU registers, interrupt state, DMA state, instruction-cycle state, and the
// debugger's current-instruction address are returned to their initial values.
//
// The current debugger breakpoint-hit latch is also cleared so stale break
// state cannot survive into a later CPU session.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
stop()
{
	A = 0;
	X = 0;
	Y = 0;
	S = 0;
	P = I_MASK | R_MASK;

	// Begin a fresh CPU session without interrupt requests retained
	// from the previously loaded cartridge or APU state.
	executed_cycles_ = 1;
	irq_sources_     = 0;
	irq_asserted_    = false;
	irq_sampled_     = false;
	nmi_asserted_    = false;
	rst_asserted_    = false;
	irq_executing_   = false;
	nmi_executing_   = false;
	rst_executing_   = true;
	cycle_           = 0;

	spr_dma_handler_        = nullptr;
	spr_dma_source_address_ = 0;
	spr_dma_count_          = 0;
	spr_dma_delay_          = 0;

	dmc_dma_handler_ = nullptr;
	dmc_dma_source_address_ = 0;
	dmc_dma_cpu_address_ = 0;
	dmc_dma_state_ = dmc_dma_state::idle;
	dmc_dma_type_ = dmc_dma_type::reload;
	dmc_dma_delay_ = 0;
	dmc_dma_halt_attempted_ = false;

	sDebugCurrentInstructionAddress = 0x0000;

	debug_clear_breakpoint_hit();
}


// -----------------------------------------------------------------------------
// reset
//
// Resets the CPU.
//
// A hard reset stops the CPU and trashes system RAM before performing the common
// CPU reset sequence.
//
// Parameters:
//   reset_type - Type of reset to perform.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
reset (reset_type type)
{
	if (type == reset_type::hard) {
		stop();
		nes::bus::trash_ram();
	}

	reset();

	std::cerr << "CPU Reset" << std::endl;
}


void
sample_irq()
{
	// Sample the external IRQ input at the CPU polling phase.
	//
	// This does not assert, acknowledge, or clear an IRQ source.
	// LAST_CYCLE consumes the sampled state.

	irq_sampled_ = irq_asserted_;
}



// -----------------------------------------------------------------------------
// irq
//
// Asserts one CPU IRQ source.
//
// The supplied source is added to the active IRQ-source mask.  The CPU IRQ line
// remains asserted while at least one IRQ source is active.
//
// Parameters:
//   source - IRQ source to assert.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
irq (irq_source source)
{
	irq_sources_ |= source;

	if (irq_sources_) {
		irq_asserted_ = true;
	}
}


// -----------------------------------------------------------------------------
// clear_irq
//
// Clears one CPU IRQ source.
//
// The CPU IRQ line is deasserted only when no IRQ sources remain active.
//
// Parameters:
//   source - IRQ source to clear.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
clear_irq (irq_source source)
{
	irq_sources_ &= ~source;

	if (!irq_sources_) {
		irq_asserted_ = false;
	}
}


// -----------------------------------------------------------------------------
// schedule_spr_dma
//
// Schedules a sprite DMA transfer.
//
// The requested transfer count is converted into alternating DMA read/write
// cycles, and an initial one-cycle delay is inserted before the transfer begins.
//
// Parameters:
//   dma_handler    - Callback that receives each transferred byte.
//   source_address - Initial CPU source address.
//   count          - Number of bytes to transfer.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
schedule_spr_dma (dma_handler_t dma_handler, uint_least16_t source_address, uint_least16_t count)
{
	spr_dma_handler_        = dma_handler;
	spr_dma_source_address_ = source_address;
	spr_dma_count_          = count * 2;
	spr_dma_delay_          = 1;
}


// -----------------------------------------------------------------------------
// schedule_dmc_dma
//
// Schedules a single-byte DMC DMA transfer from the requested source address.
//
// The transfer is recorded as pending and is later advanced by the CPU's DMC
// DMA state machine.  Load DMA begins after its initial two-cycle delay, while
// reload DMA may begin immediately.
// -----------------------------------------------------------------------------
void
schedule_dmc_dma (dma_handler_t dma_handler, uint_least16_t source_address, uint_least16_t count,
				  dmc_dma_type type)
{
	assert(count == 1);

	dmc_dma_handler_ = dma_handler;
	dmc_dma_source_address_ = source_address;
	dmc_dma_type_ = type;
	dmc_dma_halt_attempted_ = false;
	dmc_dma_delay_ = type == dmc_dma_type::load ? 2 : 0;
	dmc_dma_state_ = dmc_dma_state::pending;
}


// -----------------------------------------------------------------------------
// cycle_count
//
// Returns the total number of CPU cycles that have been executed.
//
// Parameters:
//   None.
//
// Returns:
//   Total executed CPU cycle count.
// -----------------------------------------------------------------------------
uint64_t
cycle_count()
{
	return executed_cycles_;
}


// -----------------------------------------------------------------------------
// debug_state
//
// Captures the current CPU register, instruction, cycle, and execution-count
// state for debugger inspection.
//
// The raw program counter is preserved independently of the effective
// instruction address used by debugger disassembly and instruction context
// presentation.
//
// At an instruction boundary, the upcoming instruction address is the
// current program counter. During instruction execution, the instruction
// starting address is obtained from the existing debugger instruction-address
// tracking state.
//
// The unified instruction-boundary predicate recognizes both ordinary
// cycle-zero boundaries and pipelined relative branch boundaries.
//
// Parameters:
//   None.
//
// Returns:
//   Snapshot of the current CPU state.
// -----------------------------------------------------------------------------
cpu_state_t
debug_state()
{
	cpu_state_t state{};

	state.pc = PC.raw;
	state.a = A;
	state.x = X;
	state.y = Y;
	state.s = S;
	state.p = P;
	state.instruction = instruction_;
	state.cycle = cycle_;
	state.executed_cycles = executed_cycles_;

	state.instruction_boundary = is_instruction_boundary();

	state.instruction_address = state.instruction_boundary
			? state.pc
			: sDebugCurrentInstructionAddress;

	return state;
}


// -----------------------------------------------------------------------------
// debug_instruction_boundary
//
// Reports whether the CPU is currently positioned at an instruction boundary.
//
// Recognizes both ordinary cycle-zero opcode-fetch boundaries and pipelined
// opcode-fetch boundaries performed by relative branch instructions.
//
// Uses the same boundary predicate as the CPU instruction-boundary debugger
// processing in tick(), ensuring consistent boundary recognition for
// instruction stepping, breakpoint handling, and CPU status presentation.
//
// This function does not modify CPU execution state or perform bus accesses.
//
// Parameters:
//   None.
//
// Returns:
//   true if the upcoming CPU operation represents an instruction boundary;
//   false otherwise.
// -----------------------------------------------------------------------------
bool
debug_instruction_boundary()
{
	return is_instruction_boundary();
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_instruction_was_executed
//
// Returns whether the supplied CPU address has been observed as the start of an
// executed instruction since the trace was last cleared.
//
// Parameters:
//   address - CPU address to query.
//
// Returns:
//   true if the address has been executed as an instruction start.
// -----------------------------------------------------------------------------
bool
debug_instruction_was_executed (uint16_t address)
{
	return sExecutedInstructionAddress[address];
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_clear_instruction_trace
//
// Clears the executed-instruction address trace.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
debug_clear_instruction_trace()
{
	std::fill(sExecutedInstructionAddress, (sExecutedInstructionAddress + 0x10000), false);
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_add_execute_breakpoint
//
// Enables an execute breakpoint at a CPU address.  The breakpoint is checked
// when the CPU is about to fetch an opcode at instruction cycle 0.
//
// Parameters:
//   address - CPU address to break on when used as an instruction start.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
debug_add_execute_breakpoint (uint16_t address)
{
	sExecuteBreakpointAddress[address] = true;
}


// -----------------------------------------------------------------------------
// debug_remove_execute_breakpoint
//
// Removes an execute breakpoint from the specified CPU address and clears its
// accumulated hit count.
//
// If the removed breakpoint is also the breakpoint that currently has the CPU
// stopped, the active debugger breakpoint-hit state is cleared.
//
// Parameters:
//   address - CPU address whose execute breakpoint should be removed.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
debug_remove_execute_breakpoint (uint16_t address)
{
	sExecuteBreakpointAddress[address] = false;
	sExecuteBreakpointHitCount[address] = 0;

	if (sDebugBreakpointHit && sDebugBreakReason == DEBUG_BREAK_EXECUTE &&
		sDebugBreakpointHitAddress == address) {
    	debug_clear_breakpoint_hit();
	}
}


// -----------------------------------------------------------------------------
// debug_clear_execute_breakpoints
//
// Removes all CPU execute breakpoints and clears their accumulated hit counts.
//
// Any currently active debugger breakpoint-hit state is also cleared.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
debug_clear_execute_breakpoints()
{
	std::fill(sExecuteBreakpointAddress, (sExecuteBreakpointAddress + 0x10000), false);

	debug_clear_breakpoint_hit();
	debug_clear_breakpoint_hit_counts();
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_has_execute_breakpoint
//
// Returns whether an execute breakpoint is enabled at a CPU address.
//
// Parameters:
//   address - CPU address to query.
//
// Returns:
//   true if an execute breakpoint exists at address.
// -----------------------------------------------------------------------------
bool
debug_has_execute_breakpoint (uint16_t address)
{
	return sExecuteBreakpointAddress[address];
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_breakpoint_hit
//
// Returns whether the CPU has reached an enabled execute breakpoint since the
// hit state was last cleared.
//
// Parameters:
//   None.
//
// Returns:
//   true if an execute breakpoint has been hit.
// -----------------------------------------------------------------------------
bool
debug_breakpoint_hit()
{
	return sDebugBreakpointHit;
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_breakpoint_hit_address
//
// Returns the CPU address of the most recent execute breakpoint hit.
//
// Parameters:
//   None.
//
// Returns:
//   CPU address for the most recent breakpoint hit.
// -----------------------------------------------------------------------------
uint16_t
debug_breakpoint_hit_address()
{
	return sDebugBreakpointHitAddress;
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_break_reason
//
// Returns the reason associated with the currently latched debugger breakpoint.
//
// Parameters:
//   None.
//
// Returns:
//   DebugBreakReason describing why execution stopped.
// -----------------------------------------------------------------------------
break_reason
debug_break_reason()
{
	return sDebugBreakReason;
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_clear_breakpoint_hit
//
// Clears the current debugger breakpoint-hit latch and its associated state.
//
// This does not remove execute BreakPoints, memory watchpoints, or configured
// stack BreakPoint conditions.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
debug_clear_breakpoint_hit()
{
	sDebugBreakpointHit = false;
	sDebugBreakpointHitAddress = 0x0000;
	sDebugMemoryBreakAddress = 0x0000;
	sDebugBreakReason = DEBUG_BREAK_NONE;
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_set_breaks_enabled
//
// Controls whether configured debugger break conditions may suspend CPU
// execution.
//
// Disabling debugger stops clears any currently latched breakpoint hit and
// pending one-shot breakpoint suppression. Configured execute BreakPoints,
// memory watchpoints, stack BreakPoints, and accumulated hit counters are
// preserved.
//
// Instruction tracing and debugger execution history remain independent of
// the global debugger-stop enable state.
//
// The caller must synchronize changes to this state with CPU execution.
//
// Parameters:
//   enabled - true to allow debugger stops; false to suppress them.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
debug_set_breaks_enabled (bool enabled)
{
	sDebugBreaksEnabled = enabled;

	if (!enabled) {
		debug_clear_breakpoint_hit();
		sDebugSkipBreakpointOnce = false;
	}
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_breaks_enabled
//
// Returns whether configured debugger break conditions are currently allowed
// to suspend CPU execution.
//
// The caller must synchronize access to this state with CPU execution.
//
// Parameters:
//   None.
//
// Returns:
//   true if debugger stops are enabled.
// -----------------------------------------------------------------------------
bool
debug_breaks_enabled()
{
	return sDebugBreaksEnabled;
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_skip_breakpoint_once
//
// Skips execute-breakpoint checking for the next instruction boundary.  This is
// used when resuming from a breakpoint so execution can advance past the
// breakpoint instruction instead of immediately re-triggering the same hit.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
debug_skip_breakpoint_once()
{
	sDebugSkipBreakpointOnce = true;
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_resume_past_breakpoint
//
// Clears the currently latched debugger stop and prepares CPU execution to
// continue.
//
// Execute and stack BreakPoints occur at an instruction boundary.  Resuming from
// those conditions skips debugger break checks once so execution can move past
// the condition without immediately re-triggering it.
//
// Memory READ/WRITE watchpoints occur during an instruction after execution has
// already begun.  Their instruction has therefore already advanced far enough
// to perform the watched access, so the following instruction boundary must not
// be skipped.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
debug_resume_past_breakpoint()
{
	if (!sDebugBreakpointHit) {
		return;
	}

	switch (sDebugBreakReason) {
		case DEBUG_BREAK_EXECUTE:
		case DEBUG_BREAK_STACK_SP:
		case DEBUG_BREAK_STACK_WRAP:
			/*
			 * These conditions stop at an instruction boundary.  Skip the
			 * debugger checks once so execution can move beyond the condition
			 * that caused the stop.
			 */
			sDebugSkipBreakpointOnce = true;
			break;

		case DEBUG_BREAK_MEMORY_READ:
		case DEBUG_BREAK_MEMORY_WRITE:
			/*
			 * A memory watchpoint fired during an instruction.  Do not skip
			 * the next instruction boundary; debugger instruction tracking
			 * must immediately resume there.
			 */
			sDebugSkipBreakpointOnce = false;
			break;

		case DEBUG_BREAK_NONE:
		default:
			sDebugSkipBreakpointOnce = false;
			break;
	}

	debug_clear_breakpoint_hit();
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_prepare_instruction_step
//
// Prepares the CPU for debugger-controlled single-instruction stepping.
//
// An explicit instruction-step request must be able to execute the instruction
// at the current boundary even when an execute BreakPoint is configured at
// that address but has not yet been latched.
//
// Existing latched debugger stops are released using the reason-aware resume
// mechanism. If no debugger stop is latched, suppress boundary BreakPoint
// checks once when the CPU is positioned at an instruction boundary.
//
// When stepping from the middle of an instruction, do not suppress checks at
// the following instruction boundary.
//
// Memory READ/WRITE watchpoints remain active during instruction execution.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
debug_prepare_instruction_step()
{
	if (sDebugBreakpointHit) {
		debug_resume_past_breakpoint();
		return;
	}

	if (is_instruction_boundary()) {
		debug_skip_breakpoint_once();
	}
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_breakpoint_hit_count
//
// Returns the number of times an execute breakpoint has been hit at the supplied
// CPU address since the count was last cleared.
//
// Parameters:
//   address - CPU address to query.
//
// Returns:
//   Number of breakpoint hits recorded for address.
// -----------------------------------------------------------------------------
uint32_t
debug_breakpoint_hit_count (uint16_t address)
{
	return sExecuteBreakpointHitCount[address];
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_clear_breakpoint_hit_counts
//
// Clears all execute-breakpoint hit counters.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
debug_clear_breakpoint_hit_counts()
{
	std::fill(sExecuteBreakpointHitCount, (sExecuteBreakpointHitCount + 0x10000), 0);
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_trace_count
//
// Returns the number of valid entries currently stored in the CPU execution
// trace buffer.
//
// Parameters:
//   None.
//
// Returns:
//   Number of valid trace entries.
// -----------------------------------------------------------------------------
uint32_t
debug_trace_count()
{
	return sCPUTraceCount;
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_trace_capacity
//
// Returns the maximum number of entries the CPU execution trace buffer can hold.
//
// Parameters:
//   None.
//
// Returns:
//   Trace buffer capacity.
// -----------------------------------------------------------------------------
uint32_t
debug_trace_capacity()
{
	return CPU_TRACE_CAPACITY;
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_trace_entry
//
// Reads one CPU execution trace entry by chronological index.  Index 0 is the
// oldest valid entry currently retained.  The newest entry is at
// debug_cpu_trace_count() - 1.
//
// Parameters:
//   index - Chronological trace index to read.
//   entry - Receives the trace entry.
//
// Returns:
//   true if the entry was read.
// -----------------------------------------------------------------------------
bool
debug_trace_entry (uint32_t index, trace_entry_t &entry)
{
	if (index >= sCPUTraceCount) {
		return false;
	}

	uint32_t physicalIndex = 0;

	if (sCPUTraceCount < CPU_TRACE_CAPACITY) {
		physicalIndex = index;
	} else {
		physicalIndex = (sCPUTraceNext + index) % CPU_TRACE_CAPACITY;
	}

	entry = sCPUTraceEntries[physicalIndex];
	return true;
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_copy_trace
//
// Copies retained CPU execution trace entries into a caller-supplied buffer
// in chronological order, from oldest to newest.
//
// If the destination capacity is smaller than the number of retained entries,
// only the most recent entries that fit in the destination are copied.
//
// The chronological starting position is calculated once before copying,
// avoiding repeated resolution of the circular buffer's physical indices.
//
// The caller must prevent concurrent CPU trace recording and clearing
// throughout this operation. This function does not acquire a mutex or
// otherwise synchronize access to the emulation core.
//
// No memory allocation, instruction decoding, or modification of the CPU
// execution trace is performed.
//
// Parameters:
//   entries  - Destination buffer receiving chronological trace entries.
//   capacity - Maximum number of entries that the destination can hold.
//
// Returns:
//   Number of trace entries copied into the destination buffer.
// -----------------------------------------------------------------------------
uint32_t
debug_copy_trace (trace_entry_t *entries, uint32_t capacity)
{
	if (!entries || capacity == 0) {
		return 0;
	}

	const uint32_t count = sCPUTraceCount;

	if (count == 0) {
		return 0;
	}

	const uint32_t copyCount = (count < capacity) ? count : capacity;

	/*
	 * Before the circular buffer becomes full, the oldest retained
	 * entry is at physical index zero.
	 *
	 * Once the buffer is full, sCPUTraceNext identifies both the next
	 * overwrite position and the oldest retained trace entry.
	 */
	const uint32_t oldestIndex = (count < CPU_TRACE_CAPACITY)
								? 0 : sCPUTraceNext;

	/*
	 * When the destination cannot hold the complete retained trace,
	 * skip the oldest entries and preserve the newest history.
	 */
	const uint32_t skipCount = count - copyCount;

	uint32_t physicalIndex = (oldestIndex + skipCount) % CPU_TRACE_CAPACITY;

	/*
	 * Copy the selected entries in chronological order, wrapping at
	 * the end of the circular trace buffer as necessary.
	 */
	for (uint32_t i = 0; i < copyCount; i++) {
		entries[i] = sCPUTraceEntries[physicalIndex];

		physicalIndex++;

		if (physicalIndex == CPU_TRACE_CAPACITY) {
			physicalIndex = 0;
		}
	}

	return copyCount;
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_clear_trace
//
// Clears the CPU execution trace buffer.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
debug_clear_trace()
{
	sCPUTraceNext = 0;
	sCPUTraceCount = 0;

	for (uint32_t i = 0; i < CPU_TRACE_CAPACITY; i++) {
		sCPUTraceEntries[i] = trace_entry_t();
	}
}


// -----------------------------------------------------------------------------
// debug_s
//
// Returns the CPU stack-pointer register value for debugger inspection.
//
// Parameters:
//   None.
//
// Returns:
//   Current 8-bit stack-pointer value.
// -----------------------------------------------------------------------------
uint8_t
debug_s()
{
	return S;
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_stack_break_old_s
//
// Returns the stack-pointer value immediately before the most recent stack
// breakpoint transition.
//
// Parameters:
//   None.
//
// Returns:
//   Previous stack-pointer value.
// -----------------------------------------------------------------------------
uint8_t
debug_stack_break_old_s()
{
	return sDebugStackBreakOldS;
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_stack_break_new_s
//
// Returns the stack-pointer value at the instruction boundary where the most
// recent stack breakpoint fired.
//
// Parameters:
//   None.
//
// Returns:
//   Stack-pointer value that caused the breakpoint.
// -----------------------------------------------------------------------------
uint8_t
debug_stack_break_new_s()
{
	return sDebugStackBreakNewS;
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_set_stack_sp_break
//
// Enables or disables the stack-pointer threshold breakpoint and configures its
// threshold.
//
// Enabling the breakpoint always starts a fresh armed cycle.  It is initially
// not ready to fire; the CPU must subsequently observe S above the threshold
// before a later downward crossing can trigger the breakpoint.
//
// Parameters:
//   enabled   - true to enable SP-threshold breaking.
//   threshold - Stack-pointer threshold to watch.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
debug_set_stack_sp_break (bool enabled, uint8_t threshold)
{
	sDebugStackSPBreakEnabled = enabled;
	sDebugStackSPBreakThreshold = threshold;
	sDebugStackSPBreakArmed = enabled;

	/*
	 * A newly enabled or reconfigured breakpoint must first observe
	 * the stack above the threshold before it can trigger.
	 */
	sDebugStackSPBreakReady = false;

	/*
	 * Discard the previous SP boundary sample so stack state observed
	 * before this configuration change cannot participate in the next
	 * threshold-crossing test.
	 */
	sDebugHavePreviousBoundaryS = false;
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_stack_sp_break_enabled
//
// Returns whether stack-pointer threshold breaking is currently enabled.
//
// Parameters:
//   None.
//
// Returns:
//   true if the SP-threshold break condition is enabled.
// -----------------------------------------------------------------------------
bool
debug_stack_sp_break_enabled()
{
	return sDebugStackSPBreakEnabled;
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_stack_sp_break_threshold
//
// Returns the currently configured stack-pointer break threshold.
//
// Parameters:
//   None.
//
// Returns:
//   Current SP threshold.
// -----------------------------------------------------------------------------
uint8_t
debug_stack_sp_break_threshold()
{
	return sDebugStackSPBreakThreshold;
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_set_stack_wrap_break
//
// Enables or disables debugger breaking when a large stack-pointer transition
// indicates a possible stack wrap.
//
// Parameters:
//   enabled - true to enable stack-wrap breaking.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
debug_set_stack_wrap_break (bool enabled)
{
	sDebugStackWrapBreakEnabled = enabled;
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_stack_wrap_break_enabled
//
// Returns whether stack-wrap debugger breaking is currently enabled.
//
// Parameters:
//   None.
//
// Returns:
//   true if stack-wrap breaking is enabled.
// -----------------------------------------------------------------------------
bool
debug_stack_wrap_break_enabled()
{
	return sDebugStackWrapBreakEnabled;
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_stack_sp_break_armed
//
// Returns whether the one-shot stack-pointer threshold breakpoint is currently
// armed and waiting to fire.
//
// Parameters:
//   None.
//
// Returns:
//   true if the SP-threshold breakpoint is armed.
// -----------------------------------------------------------------------------
bool
debug_stack_sp_break_armed()
{
	return sDebugStackSPBreakArmed;
}

// -----------------------------------------------------------------------------
// nes::cpu::debug_add_read_watchpoint
//
// Enables a CPU-memory read watchpoint at an address.
//
// Parameters:
//   address - CPU address whose reads should stop execution.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
debug_add_read_watchpoint (uint16_t address)
{
	sDebugReadWatchpointAddress[address] = true;
	sDebugReadWatchpointHitCount[address] = 0;
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_remove_read_watchpoint
//
// Removes a CPU-memory read watchpoint.
//
// Parameters:
//   address - CPU address whose read watchpoint should be removed.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
debug_remove_read_watchpoint (uint16_t address)
{
	sDebugReadWatchpointAddress[address] = false;
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_clear_read_watchpoints
//
// Removes all CPU-memory read watchpoints.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
debug_clear_read_watchpoints()
{
	std::fill(sDebugReadWatchpointAddress, (sDebugReadWatchpointAddress + 0x10000), false);
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_has_read_watchpoint
//
// Returns whether a CPU-memory read watchpoint exists at an address.
//
// Parameters:
//   address - CPU address to query.
//
// Returns:
//   true if reads from the address should break execution.
// -----------------------------------------------------------------------------
bool
debug_has_read_watchpoint (uint16_t address)
{
	return sDebugReadWatchpointAddress[address];
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_add_write_watchpoint
//
// Enables a CPU-memory write watchpoint at an address.
//
// Parameters:
//   address - CPU address whose writes should stop execution.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
debug_add_write_watchpoint (uint16_t address)
{
	sDebugWriteWatchpointAddress[address] = true;
	sDebugWriteWatchpointHitCount[address] = 0;
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_remove_write_watchpoint
//
// Removes a CPU-memory write watchpoint.
//
// Parameters:
//   address - CPU address whose write watchpoint should be removed.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
debug_remove_write_watchpoint (uint16_t address)
{
	sDebugWriteWatchpointAddress[address] = false;
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_clear_write_watchpoints
//
// Removes all CPU-memory write watchpoints.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
debug_clear_write_watchpoints()
{
	std::fill(sDebugWriteWatchpointAddress, (sDebugWriteWatchpointAddress + 0x10000), false);
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_has_write_watchpoint
//
// Returns whether a CPU-memory write watchpoint exists at an address.
//
// Parameters:
//   address - CPU address to query.
//
// Returns:
//   true if writes to the address should break execution.
// -----------------------------------------------------------------------------
bool
debug_has_write_watchpoint (uint16_t address)
{
	return sDebugWriteWatchpointAddress[address];
}


// -----------------------------------------------------------------------------
// debug_read_watchpoint_hit_count
//
// Returns the number of times the specified READ watchpoint has been hit.
//
// Parameters:
//   address - CPU memory address to query.
//
// Returns:
//   Number of recorded READ-watchpoint hits for the address.
// -----------------------------------------------------------------------------
uint32_t
debug_read_watchpoint_hit_count (uint16_t address)
{
	return sDebugReadWatchpointHitCount[address];
}


// -----------------------------------------------------------------------------
// debug_write_watchpoint_hit_count
//
// Returns the number of times the specified WRITE watchpoint has been hit.
//
// Parameters:
//   address - CPU memory address to query.
//
// Returns:
//   Number of recorded WRITE-watchpoint hits for the address.
// -----------------------------------------------------------------------------
uint32_t
debug_write_watchpoint_hit_count (uint16_t address)
{
	return sDebugWriteWatchpointHitCount[address];
}


// -----------------------------------------------------------------------------
// debug_clear_read_watchpoint_hit_count
//
// Clears the accumulated READ-watchpoint hit count for one address.
//
// Parameters:
//   address - CPU memory address whose counter should be cleared.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
debug_clear_read_watchpoint_hit_count (uint16_t address)
{
	sDebugReadWatchpointHitCount[address] = 0;
}


// -----------------------------------------------------------------------------
// debug_clear_write_watchpoint_hit_count
//
// Clears the accumulated WRITE-watchpoint hit count for one address.
//
// Parameters:
//   address - CPU memory address whose counter should be cleared.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
debug_clear_write_watchpoint_hit_count (uint16_t address)
{
	sDebugWriteWatchpointHitCount[address] = 0;
}


// -----------------------------------------------------------------------------
// debug_clear_all_read_watchpoint_hit_counts
//
// Clears the accumulated hit counts for all CPU READ watchpoint addresses.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
debug_clear_all_read_watchpoint_hit_counts()
{
	for (uint32_t address = 0x0000; address <= 0xffff; address++) {
		sDebugReadWatchpointHitCount[address] = 0;
	}
}


// -----------------------------------------------------------------------------
// debug_clear_all_write_watchpoint_hit_counts
//
// Clears the accumulated hit counts for all CPU WRITE watchpoint addresses.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
debug_clear_all_write_watchpoint_hit_counts()
{
	for (uint32_t address = 0x0000; address <= 0xffff; address++) {
		sDebugWriteWatchpointHitCount[address] = 0;
	}
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_check_memory_read
//
// Checks whether a CPU memory READ should trigger a debugger watchpoint.
//
// When global debugger stops are disabled, return without modifying the
// watchpoint hit counter or debugger break state.
//
// If a READ watchpoint exists for the supplied address, its hit counter is
// incremented and the debugger break state is updated.
//
// The breakpoint hit address records the starting PC of the instruction that
// performed the memory access rather than the CPU's already-advanced PC.
//
// Parameters:
//   address - CPU memory address being read.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
debug_check_memory_read (uint16_t address)
{
	if (!sDebugBreaksEnabled || !sDebugReadWatchpointAddress[address]) {
		return;
	}

	sDebugReadWatchpointHitCount[address]++;

	sDebugBreakpointHit = true;
	sDebugBreakpointHitAddress = sDebugCurrentInstructionAddress;
	sDebugMemoryBreakAddress = address;
	sDebugBreakReason = DEBUG_BREAK_MEMORY_READ;
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_check_memory_write
//
// Checks whether a CPU memory WRITE should trigger a debugger watchpoint.
//
// When global debugger stops are disabled, return without modifying the
// watchpoint hit counter or debugger break state.
//
// If a WRITE watchpoint exists for the supplied address, its hit counter is
// incremented and the debugger break state is updated.
//
// The breakpoint hit address records the starting PC of the instruction that
// performed the memory access rather than the CPU's already-advanced PC.
//
// Parameters:
//   address - CPU memory address being written.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
debug_check_memory_write (uint16_t address)
{
	if (!sDebugBreaksEnabled || !sDebugWriteWatchpointAddress[address]) {
		return;
	}

	sDebugWriteWatchpointHitCount[address]++;

	sDebugBreakpointHit = true;
	sDebugBreakpointHitAddress = sDebugCurrentInstructionAddress;
	sDebugMemoryBreakAddress = address;
	sDebugBreakReason = DEBUG_BREAK_MEMORY_WRITE;
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_memory_break_address
//
// Returns the CPU-memory address responsible for the current memory
// read/write debugger break.
//
// Parameters:
//   None.
//
// Returns:
//   CPU address associated with the most recent memory watchpoint hit.
// -----------------------------------------------------------------------------
uint16_t
debug_memory_break_address()
{
	return sDebugMemoryBreakAddress;
}


// -----------------------------------------------------------------------------
// nes::cpu::debug_reset_in_progress
//
// Returns whether the CPU is currently processing or waiting to process a
// reset sequence.
//
// This allows debugger views to distinguish a valid runtime PC from the
// temporary PC value present before the reset vector has been loaded.
//
// Parameters:
//   None.
//
// Returns:
//   true if reset is asserted or currently executing.
// -----------------------------------------------------------------------------
bool
debug_reset_in_progress()
{
	return rst_asserted_ || rst_executing_;
}



}

