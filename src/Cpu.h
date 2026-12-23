#ifndef _CPU_H_
#define _CPU_H_

#include <cstdint>

#include "BitField.h"
#include "Reset.h"


namespace nes::cpu {

// -----------------------------------------------------------------------------
// DMA types
// -----------------------------------------------------------------------------

using dma_handler_t = void (*)(uint8_t);

// DMC load and reload requests have different initial DMA timing.
enum class dmc_dma_type {
	load,
	reload
};


// -----------------------------------------------------------------------------
// Interrupt sources
// -----------------------------------------------------------------------------

enum irq_source : uint8_t {
	MAPPER_IRQ = 0x01,
	APU_IRQ    = 0x02,
	FDS_IRQ    = 0x04,
	ALL_IRQ    = 0xff
};


// -----------------------------------------------------------------------------
// Processor status flags
// -----------------------------------------------------------------------------

enum : uint8_t {
	C_MASK = 0x01,
	Z_MASK = 0x02,
	I_MASK = 0x04,
	D_MASK = 0x08,
	B_MASK = 0x10,
	R_MASK = 0x20, // Reserved status bit.
	V_MASK = 0x40,
	N_MASK = 0x80
};


// -----------------------------------------------------------------------------
// CPU register types
// -----------------------------------------------------------------------------

union register16 {
	uint_least16_t raw;
	BitField<uint_least16_t, 0, 8> lo;
	BitField<uint_least16_t, 8, 8> hi;
};


// -----------------------------------------------------------------------------
// CPU execution and interrupt interface
// -----------------------------------------------------------------------------

uint64_t cycle_count();

void clear_irq (irq_source source);
void clear_nmi();
void irq (irq_source source);

void reset (reset_type type);
void reset();
void stop();
void nmi();
void tick();

// Capture the current IRQ input at the CPU interrupt polling phase.
void sample_irq();


// -----------------------------------------------------------------------------
// DMA scheduling
// -----------------------------------------------------------------------------

void schedule_spr_dma (dma_handler_t dma_handler, uint_least16_t source_address,
					  uint_least16_t count);

void schedule_dmc_dma (dma_handler_t dma_handler, uint_least16_t source_address,
					  uint_least16_t count, dmc_dma_type type);


// -----------------------------------------------------------------------------
// Public CPU registers
// -----------------------------------------------------------------------------

extern register16 PC;
extern uint8_t A;
extern uint8_t X;
extern uint8_t Y;
extern uint8_t S;
extern uint8_t P;


// -----------------------------------------------------------------------------
// Fixed-cycle CPU execution helper
// -----------------------------------------------------------------------------

template <int Cycles>
void exec()
{
	for (int i = 0; i < Cycles; ++i) {
		tick();
	}
}


// -----------------------------------------------------------------------------
// CPU debugger state
//
// pc contains the actual CPU program counter, which may point to an operand
// or another intermediate address while an instruction is executing.
//
// instruction_address identifies the starting address of the instruction
// currently executing, or the upcoming instruction when positioned at an
// instruction boundary.
//
// instruction_boundary identifies both ordinary cycle-zero boundaries and
// pipelined opcode-fetch boundaries performed by relative branches.
//
// instruction contains the currently selected internal CPU opcode, including
// internal interrupt and reset pseudo-opcodes.
// -----------------------------------------------------------------------------

struct cpu_state_t {
	uint16_t pc;
	uint8_t a;
	uint8_t x;
	uint8_t y;
	uint8_t s;
	uint8_t p;
	uint16_t instruction;
	int cycle;
	uint64_t executed_cycles;

	uint16_t instruction_address;
	bool instruction_boundary;
};


// -----------------------------------------------------------------------------
// CPU execution trace
// -----------------------------------------------------------------------------

enum cpu_trace_interrupt {
	CPU_TRACE_INTERRUPT_NONE = 0,
	CPU_TRACE_INTERRUPT_IRQ,
	CPU_TRACE_INTERRUPT_NMI,
	CPU_TRACE_INTERRUPT_RESET
};


struct trace_entry_t {
	uint64_t cycle = 0;
	uint16_t pc = 0;
	uint8_t bytes[3] = {0, 0, 0};
	uint8_t length = 1;

	uint8_t a = 0;
	uint8_t x = 0;
	uint8_t y = 0;
	uint8_t s = 0;
	uint8_t p = 0;

	cpu_trace_interrupt interrupt = CPU_TRACE_INTERRUPT_NONE;
};


enum : uint32_t {
	CPU_TRACE_CAPACITY = 2048
};


// -----------------------------------------------------------------------------
// Debugger breakpoint reasons
// -----------------------------------------------------------------------------

enum break_reason : uint8_t {
	DEBUG_BREAK_NONE = 0,
	DEBUG_BREAK_EXECUTE,
	DEBUG_BREAK_MEMORY_READ,
	DEBUG_BREAK_MEMORY_WRITE,
	DEBUG_BREAK_STACK_SP,
	DEBUG_BREAK_STACK_WRAP
};


// -----------------------------------------------------------------------------
// CPU state and instruction history
// -----------------------------------------------------------------------------

cpu_state_t debug_state();

uint8_t debug_s();
bool debug_instruction_boundary();
bool debug_instruction_was_executed (uint16_t address);
void debug_clear_instruction_trace();


// -----------------------------------------------------------------------------
// CPU trace interface
// -----------------------------------------------------------------------------

uint32_t debug_trace_count();
uint32_t debug_trace_capacity();
bool debug_trace_entry (uint32_t index, trace_entry_t &entry);
uint32_t debug_copy_trace (trace_entry_t *entries, uint32_t capacity);
void debug_clear_trace();


// -----------------------------------------------------------------------------
// Global debugger-stop control
// -----------------------------------------------------------------------------

void debug_set_breaks_enabled (bool enabled);
bool debug_breaks_enabled();


// -----------------------------------------------------------------------------
// Execute breakpoints
// -----------------------------------------------------------------------------

void debug_add_execute_breakpoint (uint16_t address);
void debug_remove_execute_breakpoint (uint16_t address);
void debug_clear_execute_breakpoints();
bool debug_has_execute_breakpoint (uint16_t address);

bool debug_breakpoint_hit();
uint16_t debug_breakpoint_hit_address();
void debug_clear_breakpoint_hit();
void debug_skip_breakpoint_once();
void debug_resume_past_breakpoint();
void debug_prepare_instruction_step();

uint32_t debug_breakpoint_hit_count (uint16_t address);
void debug_clear_breakpoint_hit_counts();


// -----------------------------------------------------------------------------
// Memory read watchpoints
// -----------------------------------------------------------------------------

void debug_add_read_watchpoint (uint16_t address);
void debug_remove_read_watchpoint (uint16_t address);
void debug_clear_read_watchpoints();
bool debug_has_read_watchpoint (uint16_t address);


// -----------------------------------------------------------------------------
// Memory write watchpoints
// -----------------------------------------------------------------------------

void debug_add_write_watchpoint (uint16_t address);
void debug_remove_write_watchpoint (uint16_t address);
void debug_clear_write_watchpoints();
bool debug_has_write_watchpoint (uint16_t address);


// -----------------------------------------------------------------------------
// Memory watchpoint hit counters
// -----------------------------------------------------------------------------

uint32_t debug_read_watchpoint_hit_count (uint16_t address);
uint32_t debug_write_watchpoint_hit_count (uint16_t address);

void debug_clear_read_watchpoint_hit_count (uint16_t address);
void debug_clear_write_watchpoint_hit_count (uint16_t address);

void debug_clear_all_read_watchpoint_hit_counts();
void debug_clear_all_write_watchpoint_hit_counts();


// -----------------------------------------------------------------------------
// Memory access breakpoint checks
// -----------------------------------------------------------------------------

void debug_check_memory_read (uint16_t address);
void debug_check_memory_write (uint16_t address);

uint16_t debug_memory_break_address();


// -----------------------------------------------------------------------------
// Reset state inspection
// -----------------------------------------------------------------------------

bool debug_reset_in_progress();


// -----------------------------------------------------------------------------
// Stack breakpoints
// -----------------------------------------------------------------------------

break_reason debug_break_reason();

void debug_set_stack_sp_break (bool enabled, uint8_t threshold);
bool debug_stack_sp_break_enabled();
uint8_t debug_stack_sp_break_threshold();

void debug_set_stack_wrap_break (bool enabled);
bool debug_stack_wrap_break_enabled();

bool debug_stack_sp_break_armed();

uint8_t debug_stack_break_old_s();
uint8_t debug_stack_break_new_s();


}

#endif  // _CPU_H_

