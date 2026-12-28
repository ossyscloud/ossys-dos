// SPDX-FileCopyrightText:  2026 Nick Brown
// SPDX-License-Identifier: GPL-2.0-or-later

/* WebAssembly (wasm32) back end for the dynamic recompiler, written for OSSys.

   A translated block cannot be machine code written into memory and jumped to: it is the body of a WebAssembly
   function, () -> BlockReturn, kept in the code cache as bytes and compiled later, with other blocks, as one
   module that is loaded into the program itself (risc_wasm_run.h). What the generic recompiler asks of a back
   end maps as follows.

   - Host registers are the function's locals (i32), numbered as the x86-64 back end numbers its registers, with
     the System V parameter registers, so that the decoder's assumptions are the ones its most used back end
     meets. Calls keep every local, where machine code would lose the caller-saved registers: a superset.
   - The emulated registers, segments and flags stay in memory, at their absolute addresses, which in WebAssembly
     are constants: a load or a store of a constant address.
   - A call of one of the recompiler's helpers is call_indirect through the program's own function table at the
     constant index that a function pointer is here. The exact type has to be known, where machine code needs
     only the address: every helper is registered with its C++ type (wasm_helper, the list made from the
     decoder's sources by the recipe), parameters narrower than 32 bits are extended as the callee expects, and a
     helper with a 64-bit or floating parameter is not callable (none is used so).
   - Branches are forward only. Every label is the end of a `block` opened at the function's start, in the order
     the labels are placed, so a branch's depth is the number of labels placed between it and its target: ranges
     may overlap freely, which a nest of ifs could not express. The function's opening `block`s are written when
     the module is assembled (the header before the body says how many).
   - A link to the next block is return_call_indirect through CacheBlock::cache.fn of the block linked to: the
     table index of its function once compiled, and until then a function of the program's that returns to the
     core, which interprets it. Unlinking is the generic code's change of a pointer.
   - Replacing a flag-making helper by a simpler one, or by code, patches the call in the body bytes: the call is
     of fixed length for that.

   In the cache a block is: WasmBlockHeader, then the body (statements, each leaving the stack empty). */

// some configuring defines that specify the capabilities of this architecture
// or aspects of the recompiling

// try to use non-flags generating functions if possible
#define DRC_FLAGS_INVALIDATION
// try to replace _simple functions by code
#define DRC_FLAGS_INVALIDATION_DCODE

// calling convention modifier
#define DRC_CALL_CONV /* nothing */
#define DRC_FC        /* nothing */

// register mapping: locals of the function
typedef uint8_t HostReg;

#define HOST_EAX 0
#define HOST_ECX 1
#define HOST_EDX 2
#define HOST_EBX 3
#define HOST_ESI 6
#define HOST_EDI 7
// locals beyond the registers: scratch for the code written here
#define WASM_T0 8
#define WASM_T1 9
#define WASM_LOCALS 10

// register that holds function return values
#define FC_RETOP HOST_EAX
// register used for address calculations
#define FC_ADDR HOST_EBX
// register that holds the first parameter
#define FC_OP1 HOST_EDI
// register that holds the second parameter
#define FC_OP2 HOST_ESI
// special register that holds the third parameter for _R3 calls
#define FC_OP3 HOST_EAX
// registers that hold byte-accessible temporary values
#define FC_TMP_BA1 HOST_ECX
#define FC_TMP_BA2 HOST_EDX
// temporary register for LEA
#define TEMP_REG_DRC HOST_ESI

// the parameter registers, in order
static const HostReg wasm_param_reg[4] = {HOST_EDI, HOST_ESI, HOST_EDX, HOST_ECX};

struct WasmBlockHeader {
	uint32_t body;   // the body's length in bytes
	uint16_t labels; // the `block`s to open before it
	uint16_t pad;
};

// A helper the generated code may call: its table index and its WebAssembly type.
enum : uint8_t { WK_I32, WK_U8, WK_S8, WK_U16, WK_S16, WK_BAD };
struct WasmHelper {
	uint8_t nparams = 0;
	uint8_t ret     = 0; // 0 nothing, 1 an i32
	bool bad        = false;
	uint8_t kind[4] = {};
	const char* name = "";
};
static const WasmHelper& wasm_helper(void* func);

// the type of a block is type 0; a helper of n parameters is type 1 + 2n, + 1 if it returns a value
#define WASM_MAX_PARAMS 4
static inline uint8_t wasm_type_of(const WasmHelper& h)
{
	return static_cast<uint8_t>(1 + 2 * h.nparams + h.ret);
}

// state of the block being written
static struct {
	bool open = false;
	uint16_t labels = 0;
	uint16_t nbranches = 0;
	uint16_t ncalls = 0;
	uint32_t cycles = 0; // the most instructions an exit counts: the block's length
	struct {
		const uint8_t* at;
		uint16_t labels;
	} branch[1024];
	struct {
		const uint8_t* start; // where the call's statement starts
		const uint8_t* call;  // its `i32.const index; call_indirect type 0`
		const WasmHelper* helper; // null: code written in place of a call, of which call to end (the
		const uint8_t* end;       // making of the flags) is dropped if the flags turn out not to be wanted
	} call[256];
	// The last instruction that made the flags, if its code was written here (a lazy-flags type), while
	// nothing since can have changed them: a condition is then computed in line. 0 if not known.
	uint8_t flags = 0;
	// The block ends in a callback, a software interrupt or an IRET (risc_wasm_run.h leaves such blocks to the
	// normal core); and the last constant given to the register of return values, with where its code ended.
	bool leave            = false;
	bool never            = false; // it has an instruction that only the normal core does in full (POPF)
	uint32_t ret_imm      = 0;
	const uint8_t* ret_at = nullptr;
} wasm_gen;

enum : uint8_t {
	W_UNREACHABLE = 0x00, W_NOP = 0x01, W_BLOCK = 0x02, W_IF = 0x04, W_ELSE = 0x05, W_END = 0x0b, W_BR = 0x0c,
	W_BR_IF = 0x0d, W_RETURN = 0x0f, W_CALL_INDIRECT = 0x11, W_RETURN_CALL_INDIRECT = 0x13, W_DROP = 0x1a,
	W_GET = 0x20, W_SET = 0x21, W_TEE = 0x22, W_LOAD = 0x28, W_LOAD8U = 0x2d, W_LOAD16U = 0x2f, W_STORE = 0x36,
	W_LOAD8S = 0x2c, W_LOAD16S = 0x2e,
	W_STORE8 = 0x3a, W_STORE16 = 0x3b, W_CONST = 0x41, W_EQZ = 0x45, W_EQ = 0x46, W_NE = 0x47, W_LTS = 0x48,
	W_LTU = 0x49, W_GTS = 0x4a, W_GTU = 0x4b, W_LES = 0x4c, W_LEU = 0x4d, W_GES = 0x4e, W_GEU = 0x4f, W_ADD = 0x6a, W_SUB = 0x6b, W_MUL = 0x6c, W_AND = 0x71, W_OR = 0x72, W_XOR = 0x73, W_SHL = 0x74,
	W_SHRU = 0x76, W_EXT8S = 0xc0, W_EXT16S = 0xc1, W_VOID = 0x40,
};

static inline void w_op(uint8_t op) { cache_addb(op); }
static inline void w_uleb(uint32_t v)
{
	do {
		const uint8_t b = v & 127;
		v >>= 7;
		cache_addb(b | (v ? 128 : 0));
	} while (v);
}
static inline void w_const(uint32_t value)
{
	cache_addb(W_CONST);
	int32_t v = static_cast<int32_t>(value);
	for (;;) {
		const uint8_t b = v & 127;
		v >>= 7; // arithmetic
		if ((v == 0 && !(b & 64)) || (v == -1 && (b & 64))) {
			cache_addb(b);
			return;
		}
		cache_addb(b | 128);
	}
}
// a constant in five bytes whatever its value, at pos: for a value that is patched (a table index, never negative)
static inline void w_const5_at(uint32_t v, const uint8_t* pos)
{
	cache_addb(W_CONST, pos);
	cache_addb(static_cast<uint8_t>((v & 127) | 128), pos + 1);
	cache_addb(static_cast<uint8_t>(((v >> 7) & 127) | 128), pos + 2);
	cache_addb(static_cast<uint8_t>(((v >> 14) & 127) | 128), pos + 3);
	cache_addb(static_cast<uint8_t>(((v >> 21) & 127) | 128), pos + 4);
	cache_addb(static_cast<uint8_t>((v >> 28) & 7), pos + 5);
}
static inline void w_get(HostReg reg) { cache_addb(W_GET); cache_addb(reg); }
static inline void w_set(HostReg reg) { cache_addb(W_SET); cache_addb(reg); }
static inline void w_tee(HostReg reg) { cache_addb(W_TEE); cache_addb(reg); }
// a load or a store at the address on the stack (alignment 1: the hint costs nothing)
static inline void w_mem(uint8_t op, uint32_t offset = 0) { cache_addb(op); cache_addb(0); w_uleb(offset); }
static inline uint32_t w_addr(const void* p) { return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p)); }

// move a full register from reg_src to reg_dst
static void gen_mov_regs(HostReg reg_dst, HostReg reg_src)
{
	if (reg_dst == reg_src) return;
	w_get(reg_src);
	w_set(reg_dst);
}

// move a 32bit (dword==true) or 16bit (dword==false) value from memory into dest_reg
// 16bit moves zero the upper 16bit of the destination register
static void gen_mov_word_to_reg(HostReg dest_reg, void* data, bool dword)
{
	w_const(w_addr(data));
	w_mem(dword ? W_LOAD : W_LOAD16U);
	w_set(dest_reg);
}

// move a 16bit constant value into dest_reg
static void gen_mov_word_to_reg_imm(HostReg dest_reg, uint16_t imm)
{
	w_const(imm);
	w_set(dest_reg);
}

// move a 32bit constant value into dest_reg
static void gen_mov_dword_to_reg_imm(HostReg dest_reg, uint32_t imm)
{
	w_const(imm);
	w_set(dest_reg);
	if (dest_reg == FC_RETOP) {
		wasm_gen.ret_imm = imm;
		wasm_gen.ret_at  = cache.pos;
	}
}

// move 32bit (dword==true) or 16bit (dword==false) of a register into memory
static void gen_mov_word_from_reg(HostReg src_reg, void* dest, bool dword)
{
	w_const(w_addr(dest));
	w_get(src_reg);
	w_mem(dword ? W_STORE : W_STORE16);
}

// move an 8bit value from memory into dest_reg (the upper 24bit are zeroed)
static void gen_mov_byte_to_reg_low(HostReg dest_reg, void* data)
{
	w_const(w_addr(data));
	w_mem(W_LOAD8U);
	w_set(dest_reg);
}
static void gen_mov_byte_to_reg_low_canuseword(HostReg dest_reg, void* data)
{
	gen_mov_byte_to_reg_low(dest_reg, data);
}

// move an 8bit constant value into dest_reg
static void gen_mov_byte_to_reg_low_imm(HostReg dest_reg, uint8_t imm)
{
	w_const(imm);
	w_set(dest_reg);
}
static void gen_mov_byte_to_reg_low_imm_canuseword(HostReg dest_reg, uint8_t imm)
{
	gen_mov_byte_to_reg_low_imm(dest_reg, imm);
}

// move the lowest 8bit of a register into memory
static void gen_mov_byte_from_reg_low(HostReg src_reg, void* dest)
{
	w_const(w_addr(dest));
	w_get(src_reg);
	w_mem(W_STORE8);
}

// convert an 8bit word to a 32bit dword
// the register is zero-extended (sign==false) or sign-extended (sign==true)
static void gen_extend_byte(bool sign, HostReg reg)
{
	w_get(reg);
	if (sign) {
		w_op(W_EXT8S);
	} else {
		w_const(0xff);
		w_op(W_AND);
	}
	w_set(reg);
}

// convert a 16bit word to a 32bit dword
// the register is zero-extended (sign==false) or sign-extended (sign==true)
static void gen_extend_word(bool sign, HostReg reg)
{
	w_get(reg);
	if (sign) {
		w_op(W_EXT16S);
	} else {
		w_const(0xffff);
		w_op(W_AND);
	}
	w_set(reg);
}

// add a 32bit value from memory to a full register
static void gen_add(HostReg reg, void* op)
{
	w_get(reg);
	w_const(w_addr(op));
	w_mem(W_LOAD);
	w_op(W_ADD);
	w_set(reg);
}

// add a 32bit constant value to a full register
static void gen_add_imm(HostReg reg, uint32_t imm)
{
	if (!imm) return;
	w_get(reg);
	w_const(imm);
	w_op(W_ADD);
	w_set(reg);
}

// and a 32bit constant value with a full register
static void gen_and_imm(HostReg reg, uint32_t imm)
{
	w_get(reg);
	w_const(imm);
	w_op(W_AND);
	w_set(reg);
}

// move a 32bit constant value into memory
static void gen_mov_direct_dword(void* dest, uint32_t imm)
{
	w_const(w_addr(dest));
	w_const(imm);
	w_mem(W_STORE);
}

// move an address into memory
static void inline gen_mov_direct_ptr(void* dest, Bitu imm)
{
	gen_mov_direct_dword(dest, static_cast<uint32_t>(imm));
}

// add a 32bit (dword==true) or 16bit (dword==false) constant value to a memory value
static void gen_add_direct_word(void* dest, uint32_t imm, bool dword)
{
	if (!imm) return;
	w_const(w_addr(dest));
	w_const(w_addr(dest));
	w_mem(dword ? W_LOAD : W_LOAD16U);
	w_const(imm);
	w_op(W_ADD);
	w_mem(dword ? W_STORE : W_STORE16);
}

// subtract a 32bit (dword==true) or 16bit (dword==false) constant value from a memory value
static void gen_sub_direct_word(void* dest, uint32_t imm, bool dword)
{
	if (!imm) return;
	if (dest == &CPU_Cycles && imm > wasm_gen.cycles) wasm_gen.cycles = imm;
	w_const(w_addr(dest));
	w_const(w_addr(dest));
	w_mem(dword ? W_LOAD : W_LOAD16U);
	w_const(imm);
	w_op(W_SUB);
	w_mem(dword ? W_STORE : W_STORE16);
}

// effective address calculation, destination is dest_reg
// scale_reg is scaled by scale (scale_reg*(2^scale)) and
// added to dest_reg, then the immediate value is added
static inline void gen_lea(HostReg dest_reg, HostReg scale_reg, Bitu scale, Bits imm)
{
	w_get(dest_reg);
	w_get(scale_reg);
	if (scale) {
		w_const(static_cast<uint32_t>(scale));
		w_op(W_SHL);
	}
	w_op(W_ADD);
	if (imm) {
		w_const(static_cast<uint32_t>(imm));
		w_op(W_ADD);
	}
	w_set(dest_reg);
}

// effective address calculation, destination is dest_reg
// dest_reg is scaled by scale (dest_reg*(2^scale)),
// then the immediate value is added
static inline void gen_lea(HostReg dest_reg, Bitu scale, Bits imm)
{
	w_get(dest_reg);
	if (scale) {
		w_const(static_cast<uint32_t>(scale));
		w_op(W_SHL);
	}
	if (imm) {
		w_const(static_cast<uint32_t>(imm));
		w_op(W_ADD);
	}
	w_set(dest_reg);
}

// Code written in place of a call of some helpers (risc_wasm_run.h): true if it wrote the call's work itself.
static bool wasm_gen_inline(void* func);
// Code written after a call of some helpers.
static void wasm_gen_after(void* func);
static void* wasm_replace(void* func);

// generate a call to a function: its parameters are in the parameter registers, as many as its type has;
// its value, if it has one, goes to FC_RETOP
static inline const uint8_t* gen_call_function_raw(void* func)
{
	const uint8_t* start = cache.pos;
	void* const asked    = func;
	func                 = wasm_replace(func);
	if (wasm_gen_inline(func)) {
		return start;
	}
	const WasmHelper& h = wasm_helper(func);
	wasm_gen.flags = 0; // (any helper may change the flags)
	for (uint8_t i = 0; i < h.nparams; ++i) {
		w_get(wasm_param_reg[i]);
		switch (h.kind[i]) {
		case WK_U8: w_const(0xff); w_op(W_AND); break;
		case WK_U16: w_const(0xffff); w_op(W_AND); break;
		case WK_S8: w_op(W_EXT8S); break;
		case WK_S16: w_op(W_EXT16S); break;
		default: break;
		}
	}
	if (wasm_gen.ncalls < 256) {
		auto& site = wasm_gen.call[wasm_gen.ncalls++];
		site.start  = start;
		site.call   = cache.pos;
		site.helper = &h;
	}
	w_const5_at(w_addr(func), cache.pos);
	cache.pos += 6;
	w_op(W_CALL_INDIRECT);
	w_op(wasm_type_of(h));
	w_op(0);
	if (h.ret) {
		w_set(FC_RETOP);
	}
	wasm_gen_after(asked);
	return start;
}
#define WASM_CALL_BYTES 9

// generate a call to a function with paramcount parameters
// note: the parameters are loaded in the architecture specific way
// using the gen_load_param_ functions below
static inline const uint8_t* gen_call_function_setup(void* func, [[maybe_unused]] Bitu paramcount,
                                                     [[maybe_unused]] bool fastcall = false)
{
	return gen_call_function_raw(func);
}

// load an immediate value as param'th function parameter
static void inline gen_load_param_imm(Bitu imm, Bitu param)
{
	if (param >= 4) E_Exit("I(mm) >4 params unsupported");
	gen_mov_dword_to_reg_imm(wasm_param_reg[param], static_cast<uint32_t>(imm));
}

// load an address as param'th function parameter
static void inline gen_load_param_addr(Bitu addr, Bitu param)
{
	if (param >= 4) E_Exit("A(ddr) >4 params unsupported");
	gen_mov_dword_to_reg_imm(wasm_param_reg[param], static_cast<uint32_t>(addr));
}

// load a host-register as param'th function parameter
static void inline gen_load_param_reg(Bitu reg, Bitu param)
{
	if (param >= 4) E_Exit("R(eg) >4 params unsupported");
	gen_mov_regs(wasm_param_reg[param], static_cast<HostReg>(reg & 7));
}

// load a value from memory as param'th function parameter
static void inline gen_load_param_mem(Bitu mem, Bitu param)
{
	if (param >= 4) E_Exit("R(eg) >4 params unsupported");
	gen_mov_word_to_reg(wasm_param_reg[param], reinterpret_cast<void*>(mem), true);
}

// jump to the block a link leads to: ptr is the address of the link's CacheBlock pointer (imm, the offset of
// that block's code, is the generic code's: here it is the block's function that is wanted)
static void gen_jmp_ptr(void* ptr, [[maybe_unused]] Bits imm = 0)
{
	w_const(w_addr(ptr));
	w_mem(W_LOAD);
	w_mem(W_LOAD, offsetof(CacheBlock, cache.fn));
	w_op(W_RETURN_CALL_INDIRECT);
	w_op(0);
	w_op(0);
}

static const uint8_t* wasm_branch()
{
	w_op(W_BR_IF);
	const uint8_t* at = cache.pos;
	cache_addw(0x0080); // the depth, in two bytes: filled by gen_fill_branch
	if (wasm_gen.nbranches >= 1024) E_Exit("DYNREC: too many branches in a block");
	wasm_gen.branch[wasm_gen.nbranches].at     = at;
	wasm_gen.branch[wasm_gen.nbranches].labels = wasm_gen.labels;
	++wasm_gen.nbranches;
	return at;
}

// short conditional jump if register is zero
// the destination is set by gen_fill_branch() later
static const uint8_t* gen_create_branch_on_zero(HostReg reg, bool dword)
{
	w_get(reg);
	if (!dword) {
		w_const(0xffff);
		w_op(W_AND);
	}
	w_op(W_EQZ);
	return wasm_branch();
}

// short conditional jump if register is nonzero
// the destination is set by gen_fill_branch() later
static const uint8_t* gen_create_branch_on_nonzero(HostReg reg, bool dword)
{
	w_get(reg);
	if (!dword) {
		w_const(0xffff);
		w_op(W_AND);
	}
	return wasm_branch();
}

// the branch at data comes here: a label, the end of the next of the function's opening blocks
static void gen_fill_branch(const uint8_t* data)
{
	for (int i = wasm_gen.nbranches - 1; i >= 0; --i) {
		if (wasm_gen.branch[i].at == data) {
			const uint16_t depth = wasm_gen.labels - wasm_gen.branch[i].labels;
			cache_addb(static_cast<uint8_t>((depth & 127) | 128), data);
			cache_addb(static_cast<uint8_t>(depth >> 7), data + 1);
			w_op(W_END);
			++wasm_gen.labels;
			wasm_gen.flags = 0; // (code that was jumped over may have made them)
			return;
		}
	}
	E_Exit("DYNREC: a branch that was not created");
}

// conditional jump if register is nonzero
// for isdword==true the 32bit of the register are tested
// for isdword==false the lowest 8bit of the register are tested
static const uint8_t* gen_create_branch_long_nonzero(HostReg reg, bool isdword)
{
	w_get(reg);
	if (!isdword) {
		w_const(0xff);
		w_op(W_AND);
	}
	return wasm_branch();
}

// compare 32bit-register against zero and jump if value less/equal than zero
static const uint8_t* gen_create_branch_long_leqzero(HostReg reg)
{
	w_get(reg);
	w_const(0);
	w_op(W_LES);
	return wasm_branch();
}

// calculate long relative offset and fill it into the location pointed to by data
static void gen_fill_branch_long(const uint8_t* data)
{
	gen_fill_branch(data);
}

// blocks are entered by a call of their function: nothing to write
static void gen_run_code() {}

// return from a function
static void gen_return_function()
{
	if (wasm_gen.ret_at == cache.pos && (wasm_gen.ret_imm == BR_Iret || wasm_gen.ret_imm == BR_Callback)) {
		wasm_gen.leave = true;
	}
	w_get(FC_RETOP);
	w_op(W_RETURN);
}

#ifdef DRC_FLAGS_INVALIDATION
// called when a call to a function can be replaced by a
// call to a simpler function
static void gen_fill_function_ptr(const uint8_t* pos, void* fct_ptr, Bitu flags_type)
{
	int i = wasm_gen.ncalls - 1;
	while (i >= 0 && wasm_gen.call[i].start != pos) --i;
	if (i < 0) return; // not known: left as it is, which is right, only slower
	const auto& site     = wasm_gen.call[i];
	const uint8_t* at    = site.call;
	if (!site.helper) {
		// code written in line: its making of the flags goes, its result stays
		while (at < site.end) cache_addb(W_NOP, at++);
		return;
	}
	const WasmHelper& h  = *site.helper;
	auto fill = [&](std::initializer_list<uint8_t> code) {
		size_t n = 0;
		for (const auto b : code) cache_addb(b, at + n++);
		while (n < WASM_CALL_BYTES) cache_addb(W_NOP, at + n++);
	};
#ifdef DRC_FLAGS_INVALIDATION_DCODE
	// try to avoid function calls but rather directly fill in code: the parameters are on the stack
	const bool two = h.nparams == 2 && h.ret, one = h.nparams == 1 && h.ret;
	switch (flags_type) {
	case t_ADDb: case t_ADDw: case t_ADDd: if (two) { fill({W_ADD}); return; } break;
	case t_ORb: case t_ORw: case t_ORd: if (two) { fill({W_OR}); return; } break;
	case t_ANDb: case t_ANDw: case t_ANDd: if (two) { fill({W_AND}); return; } break;
	case t_SUBb: case t_SUBw: case t_SUBd: if (two) { fill({W_SUB}); return; } break;
	case t_XORb: case t_XORw: case t_XORd: if (two) { fill({W_XOR}); return; } break;
	case t_CMPb: case t_CMPw: case t_CMPd: case t_TESTb: case t_TESTw: case t_TESTd:
		if (h.nparams == 2 && !h.ret) { fill({W_DROP, W_DROP}); return; }
		break;
	case t_INCb: case t_INCw: case t_INCd: if (one) { fill({W_CONST, 1, W_ADD}); return; } break;
	case t_DECb: case t_DECw: case t_DECd: if (one) { fill({W_CONST, 1, W_SUB}); return; } break;
	case t_NEGb: case t_NEGw: case t_NEGd: if (one) { fill({W_CONST, 0x7f, W_MUL}); return; } break;
	}
#endif
	const WasmHelper& simple = wasm_helper(fct_ptr);
	if (simple.nparams == h.nparams && simple.ret == h.ret && !simple.bad &&
	    !memcmp(simple.kind, h.kind, sizeof h.kind)) {
		w_const5_at(w_addr(fct_ptr), at); // fill function pointer
	}
}
#endif

// A block is begun (CreateCacheBlock): its header's place is kept.
static void wasm_begin_block()
{
	wasm_gen.open      = true;
	wasm_gen.labels    = 0;
	wasm_gen.nbranches = 0;
	wasm_gen.ncalls    = 0;
	wasm_gen.cycles    = 0;
	wasm_gen.flags     = 0;
	wasm_gen.leave     = false;
	wasm_gen.never     = false;
	wasm_gen.ret_at    = nullptr;
	cache.pos += sizeof(WasmBlockHeader);
}

static void wasm_block_made(CacheBlock* block);

// The block's last byte is written: its header, and its state as a block not yet compiled.
static void cache_block_before_close()
{
	if (!wasm_gen.open) return; // the link blocks' code, which is never run: links call functions
	wasm_gen.open = false;
	CacheBlock* block = cache.block.active;
	WasmBlockHeader header;
	header.body   = static_cast<uint32_t>(cache.pos - block->cache.start - sizeof header);
	header.labels = wasm_gen.labels;
	header.pad    = 0;
	memcpy(const_cast<uint8_t*>(block->cache.start), &header, sizeof header);
	wasm_block_made(block);
}

static void cache_block_closing([[maybe_unused]] const uint8_t* block_start, [[maybe_unused]] Bitu block_size) {}

// The decoder's helpers for the string instructions (operators.h) loop over calls of the memory functions,
// where the normal core's loops have them in line: three times slower for REP MOVSW here. Until
// risc_wasm_run.h, which follows the decoder, the names are the in-line ones.
#define mem_readb  mem_readb_inline
#define mem_readw  mem_readw_inline
#define mem_readd  mem_readd_inline
#define mem_writeb mem_writeb_inline
#define mem_writew mem_writew_inline
#define mem_writed mem_writed_inline
