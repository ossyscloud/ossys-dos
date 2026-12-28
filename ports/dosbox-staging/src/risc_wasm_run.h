// SPDX-FileCopyrightText:  2026 Nick Brown
// SPDX-License-Identifier: GPL-2.0-or-later

/* The WebAssembly back end's run-time half (risc_wasm.h writes the blocks' bodies): which blocks are compiled,
   when, and into what; written for OSSys.

   A block is made the first time its address is run, as in every dynamic core, but a WebAssembly function exists
   only inside a module, and making a module costs far more than a block (about 0.2 ms, against a few
   microseconds a function when many go in one). So a new block is not compiled: the interpreting core runs its
   instructions, and the block counts its runs. At WASM_HOT runs it joins a queue, and the queue is compiled as
   one module when it holds WASM_BATCH blocks or when one of them has run four times WASM_HOT. The module is
   loaded into the program by OSSys's ossys_code_load (ossys/code.h): it imports the program's memory and function
   table and nothing else, and its functions take the table indices that CacheBlock::cache.fn then holds.

   A block that is cleared (its code was written to, its page was dropped, the cache came round to its bytes) is
   no longer reachable: the generic code takes it out of its page's map and points the links to it back at the
   link blocks. Its module is unloaded when its last block is cleared. Past WASM_MAX_MODULES modules or
   WASM_MAX_BYTES of them every block is cleared and the count starts again, so what is compiled is bounded
   whatever the program does.

   The helpers' types come from the compiler: wasm_helpers.inc, made by the recipe from the decoder's sources,
   names each function the decoder calls, and wasm_register takes its type apart.

   DOSBOX_JIT_STATS=1 in the environment prints what was done to standard error at the end; DOSBOX_JIT_HOT=<n>
   sets WASM_HOT's value (1 compiles every block as it is first run, for tests) and DOSBOX_JIT_MAX=<n> the most
   modules there may be at once (a small number, for tests of what happens past it). */

#undef mem_readb
#undef mem_readw
#undef mem_readd
#undef mem_writeb
#undef mem_writew
#undef mem_writed

extern "C" {
#include <ossys/code.h>
}
#include <chrono>
#include <unordered_map>

#define WASM_BATCH       48
#define WASM_MAX_MODULES 4096
#define WASM_MAX_BYTES   (48u << 20)
#define WASM_RUN_ON      16

enum : uint8_t { WASM_NEW, WASM_QUEUED, WASM_COMPILED, WASM_NEVER };

static BlockReturn wasm_not_compiled() { return BR_Normal; }
static BlockReturn wasm_link1() { return BR_Link1; }
static BlockReturn wasm_link2() { return BR_Link2; }
#define WASM_FN(f) static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&f))

static struct {
	bool ready = false;
	bool off   = false; // a module would not load: the interpreting core from then on
	bool run_on = false; // the normal core's last run here ended in a callback: it has what follows too
	unsigned hot = 50;
	unsigned max_modules = WASM_MAX_MODULES;
	bool stats = false;
	CacheBlock* queue[WASM_BATCH];
	unsigned queued = 0;
	struct Module {
		int first     = 0; // the table index of its first function
		uint32_t live = 0; // its blocks not yet cleared
		uint32_t size = 0;
		int next_free = -1;
	};
	std::vector<Module> modules;
	int free_module = -1;
	unsigned live_modules = 0;
	uint32_t live_bytes   = 0;
	std::vector<uint8_t> types;
	std::vector<uint8_t> module, code;
	std::unordered_map<uint32_t, WasmHelper> helpers;
	// what was done
	unsigned long made = 0, compiled = 0, loads = 0, unloads = 0, flushes = 0, bytes = 0, peak_modules = 0,
	              peak_bytes = 0, cold_runs = 0, left = 0, data_pages = 0, lent = 0;
	double seconds = 0, first_at = -1;
	std::chrono::steady_clock::time_point start;
} wasm;

// ---- the helpers' types ----

template <class T>
static constexpr uint8_t wasm_kind_of()
{
	if constexpr (std::is_void_v<T>) {
		return WK_I32;
	} else {
	using U = std::remove_cv_t<std::remove_reference_t<T>>;
	if (std::is_reference_v<T> || std::is_pointer_v<U>) return WK_I32;
	if (std::is_enum_v<U>) return sizeof(U) == 4 ? WK_I32 : sizeof(U) == 2 ? WK_U16 : sizeof(U) == 1 ? WK_U8 : WK_BAD;
	if (!std::is_integral_v<U>) return WK_BAD;
	if (sizeof(U) == 1) return std::is_signed_v<U> ? WK_S8 : WK_U8;
	if (sizeof(U) == 2) return std::is_signed_v<U> ? WK_S16 : WK_U16;
	return sizeof(U) == 4 ? WK_I32 : WK_BAD;
	}
}

template <class R, class... A>
static void wasm_register(const char* name, R (*f)(A...))
{
	WasmHelper h;
	h.name    = name;
	h.nparams = sizeof...(A);
	h.ret     = std::is_void_v<R> ? 0 : 1;
	h.bad     = sizeof...(A) > WASM_MAX_PARAMS || wasm_kind_of<R>() == WK_BAD;
	const uint8_t kinds[] = {wasm_kind_of<A>()..., 0};
	for (size_t i = 0; i < sizeof...(A); ++i) {
		if (kinds[i] == WK_BAD) h.bad = true;
		if (i < WASM_MAX_PARAMS) h.kind[i] = kinds[i];
	}
	wasm.helpers[WASM_FN(*f)] = h;
}
template <class R, class... A>
static void wasm_register(const char* name, R (*f)(A...) noexcept)
{
	wasm_register(name, reinterpret_cast<R (*)(A...)>(f));
}

static void wasm_register_inline();

// (The list names whatever the decoder casts to a void pointer: some are not functions.)
template <class T>
static void wasm_register(const char*, T*) {}

static void wasm_register_helpers()
{
#define WASM_HELPER(f) wasm_register(#f, &f);
#include "wasm_helpers.inc"
#undef WASM_HELPER
	wasm_register_inline();
}

static const WasmHelper& wasm_helper(void* func)
{
	if (wasm.helpers.empty()) wasm_register_helpers();
	const auto it = wasm.helpers.find(w_addr(func));
	if (it == wasm.helpers.end()) {
		E_Exit("DYNREC: a helper the WebAssembly back end does not know (function %u)", w_addr(func));
	}
	if (it->second.bad) {
		E_Exit("DYNREC: %s cannot be called from WebAssembly (a 64-bit or floating parameter)", it->second.name);
	}
	return it->second;
}

// ---- code in place of calls ----

/* Three kinds of helper are so frequent, and so short on their usual path, that their work is written into the
   block in place of the call (DOSBOX_JIT_INLINE=0 keeps the calls, for comparison):

   - the checked memory accesses: the page's entry in the paging TLB is looked up in line, and where it gives a
     host address (ordinary memory, not crossing a page) the access is a load or a store; anything else is the
     helper's call as before, so page handlers, faults and the detection of writes to code are the helper's.
   - the instructions that make the flags from two operands or one (add, or, and, sub, xor, cmp, test, inc,
     dec): the lazy flags' operands, result and type are stored as the helper stores them. If the decoder then
     finds the flags unwanted (gen_fill_function_ptr), the stores are overwritten with nops.
   - a condition, when the flags were last made by code written here in the same block with nothing between
     that could change them: it is computed from the lazy flags' operands as flags.cpp computes it for that
     type (a signed or unsigned comparison of the operands after cmp and sub, of the result with zero after the
     logic instructions). Parity and overflow, and conditions after anything else, are the helper's call. */
struct WasmFlagOp {
	uint8_t type; // the lazy-flags type
	uint8_t size; // 1, 2 or 4 bytes
	uint8_t op;   // the instruction for the result
	uint8_t kind; // 0 two operands and a result, 1 two operands and no result, 2 inc or dec
};
static std::unordered_map<uint32_t, WasmFlagOp> wasm_flag_ops;
enum : uint8_t { WC_NONE, WC_O, WC_NO, WC_B, WC_NB, WC_Z, WC_NZ, WC_BE, WC_NBE, WC_S, WC_NS, WC_P, WC_NP, WC_L, WC_NL, WC_LE, WC_NLE };
static std::unordered_map<uint32_t, uint8_t> wasm_conditions;
enum : uint8_t { WM_NONE, WM_READ, WM_WRITE };
static std::unordered_map<uint32_t, std::pair<uint8_t, uint8_t>> wasm_mem_ops;
static bool wasm_inline_on = true;
static std::unordered_map<uint32_t, void*> wasm_string_ops; // the decoder's helper: ours, called in its place

/* The string instructions. The decoder's helpers (operators.h) keep SI and DI in the registers' memory through
   their loops, a load and a store of each for every element, where the normal core's DoString keeps them in
   variables: REP MOVSW ran at 0.9 to 0.96 of the interpreter's rate with them. These are called in their place
   (DOSBOX_JIT_STRINGS=0 keeps the decoder's): the same counts, the same cycles, the indices written back at the
   end as DoString writes them. */
#define WASM_STRING_COUNT(C) \
	C count_left; \
	if (count < static_cast<Bitu>(CPU_Cycles)) { \
		count_left = 0; \
	} else { \
		count_left = static_cast<C>(count - CPU_Cycles); \
		count      = static_cast<C>(CPU_Cycles); \
		CPU_Cycles = 0; \
	}
#define WASM_MOVS(name, C, S, SI, DI, shift, rd, wr) \
	static C wasm_##name(C count, S add_index, PhysPt si_base, PhysPt di_base) \
	{ \
		WASM_STRING_COUNT(C) \
		add_index <<= shift; \
		auto si = SI; \
		auto di = DI; \
		for (; count > 0; count--) { \
			wr(di_base + di, rd(si_base + si)); \
			si += add_index; \
			di += add_index; \
		} \
		SI = si; \
		DI = di; \
		return count_left; \
	}
#define WASM_STOS(name, C, S, DI, shift, value, wr) \
	static C wasm_##name(C count, S add_index, PhysPt di_base) \
	{ \
		WASM_STRING_COUNT(C) \
		add_index <<= shift; \
		auto di      = DI; \
		const auto v = value; \
		for (; count > 0; count--) { \
			wr(di_base + di, v); \
			di += add_index; \
		} \
		DI = di; \
		return count_left; \
	}
#define WASM_LODS(name, C, S, SI, shift, value, rd) \
	static C wasm_##name(C count, S add_index, PhysPt si_base) \
	{ \
		WASM_STRING_COUNT(C) \
		add_index <<= shift; \
		auto si = SI; \
		for (; count > 0; count--) { \
			value = rd(si_base + si); \
			si += add_index; \
		} \
		SI = si; \
		return count_left; \
	}
WASM_MOVS(movsb_word, uint16_t, int16_t, reg_si, reg_di, 0, mem_readb_inline, mem_writeb_inline)
WASM_MOVS(movsw_word, uint16_t, int16_t, reg_si, reg_di, 1, mem_readw_inline, mem_writew_inline)
WASM_MOVS(movsd_word, uint16_t, int16_t, reg_si, reg_di, 2, mem_readd_inline, mem_writed_inline)
WASM_MOVS(movsb_dword, uint32_t, int32_t, reg_esi, reg_edi, 0, mem_readb_inline, mem_writeb_inline)
WASM_MOVS(movsw_dword, uint32_t, int32_t, reg_esi, reg_edi, 1, mem_readw_inline, mem_writew_inline)
WASM_MOVS(movsd_dword, uint32_t, int32_t, reg_esi, reg_edi, 2, mem_readd_inline, mem_writed_inline)
WASM_STOS(stosb_word, uint16_t, int16_t, reg_di, 0, reg_al, mem_writeb_inline)
WASM_STOS(stosw_word, uint16_t, int16_t, reg_di, 1, reg_ax, mem_writew_inline)
WASM_STOS(stosd_word, uint16_t, int16_t, reg_di, 2, reg_eax, mem_writed_inline)
WASM_STOS(stosb_dword, uint32_t, int32_t, reg_edi, 0, reg_al, mem_writeb_inline)
WASM_STOS(stosw_dword, uint32_t, int32_t, reg_edi, 1, reg_ax, mem_writew_inline)
WASM_STOS(stosd_dword, uint32_t, int32_t, reg_edi, 2, reg_eax, mem_writed_inline)
WASM_LODS(lodsb_word, uint16_t, int16_t, reg_si, 0, reg_al, mem_readb_inline)
WASM_LODS(lodsw_word, uint16_t, int16_t, reg_si, 1, reg_ax, mem_readw_inline)
WASM_LODS(lodsd_word, uint16_t, int16_t, reg_si, 2, reg_eax, mem_readd_inline)
WASM_LODS(lodsb_dword, uint32_t, int32_t, reg_esi, 0, reg_al, mem_readb_inline)
WASM_LODS(lodsw_dword, uint32_t, int32_t, reg_esi, 1, reg_ax, mem_readw_inline)
WASM_LODS(lodsd_dword, uint32_t, int32_t, reg_esi, 2, reg_eax, mem_readd_inline)
#undef WASM_MOVS
#undef WASM_STOS
#undef WASM_LODS
#undef WASM_STRING_COUNT
static bool wasm_strings_on = true;
static bool wasm_leave_on   = true;

static void* wasm_replace(void* func)
{
	if (wasm.helpers.empty()) wasm_register_helpers();
	if (!wasm_strings_on) return func;
	const auto it = wasm_string_ops.find(w_addr(func));
	return it == wasm_string_ops.end() ? func : it->second;
}

static void wasm_register_inline()
{
	wasm_inline_on = !(getenv("DOSBOX_JIT_INLINE") && atoi(getenv("DOSBOX_JIT_INLINE")) == 0);
#define FLAG_OPS(name, T, op, kind) \
	wasm_flag_ops[WASM_FN(dynrec_##name##_byte)]  = {T##b, 1, op, kind}; \
	wasm_flag_ops[WASM_FN(dynrec_##name##_word)]  = {T##w, 2, op, kind}; \
	wasm_flag_ops[WASM_FN(dynrec_##name##_dword)] = {T##d, 4, op, kind};
	FLAG_OPS(add, t_ADD, W_ADD, 0)
	FLAG_OPS(or, t_OR, W_OR, 0)
	FLAG_OPS(and, t_AND, W_AND, 0)
	FLAG_OPS(sub, t_SUB, W_SUB, 0)
	FLAG_OPS(xor, t_XOR, W_XOR, 0)
	FLAG_OPS(cmp, t_CMP, W_SUB, 1)
	FLAG_OPS(test, t_TEST, W_AND, 1)
	FLAG_OPS(inc, t_INC, W_ADD, 2)
	FLAG_OPS(dec, t_DEC, W_SUB, 2)
#undef FLAG_OPS
	wasm_conditions[WASM_FN(dynrec_get_of)]  = WC_O;
	wasm_conditions[WASM_FN(dynrec_get_nof)] = WC_NO;
	wasm_conditions[WASM_FN(dynrec_get_cf)]  = WC_B;
	wasm_conditions[WASM_FN(dynrec_get_ncf)] = WC_NB;
	wasm_conditions[WASM_FN(dynrec_get_zf)]  = WC_Z;
	wasm_conditions[WASM_FN(dynrec_get_nzf)] = WC_NZ;
	wasm_conditions[WASM_FN(dynrec_get_cf_or_zf)]     = WC_BE;
	wasm_conditions[WASM_FN(dynrec_get_ncf_and_nzf)]  = WC_NBE;
	wasm_conditions[WASM_FN(dynrec_get_sf)]  = WC_S;
	wasm_conditions[WASM_FN(dynrec_get_nsf)] = WC_NS;
	wasm_conditions[WASM_FN(dynrec_get_pf)]  = WC_P;
	wasm_conditions[WASM_FN(dynrec_get_npf)] = WC_NP;
	wasm_conditions[WASM_FN(dynrec_get_sf_neq_of)]         = WC_L;
	wasm_conditions[WASM_FN(dynrec_get_sf_eq_of)]          = WC_NL;
	wasm_conditions[WASM_FN(dynrec_get_zf_or_sf_neq_of)]   = WC_LE;
	wasm_conditions[WASM_FN(dynrec_get_nzf_and_sf_eq_of)]  = WC_NLE;
	wasm_strings_on = !(getenv("DOSBOX_JIT_STRINGS") && atoi(getenv("DOSBOX_JIT_STRINGS")) == 0);
	wasm_leave_on   = !(getenv("DOSBOX_JIT_LEAVE") && atoi(getenv("DOSBOX_JIT_LEAVE")) == 0);
#define STRING_OP(name) \
	wasm_string_ops[WASM_FN(dynrec_##name)] = reinterpret_cast<void*>(&wasm_##name); \
	wasm_register("wasm_" #name, &wasm_##name);
#define STRING_OPS(name) \
	STRING_OP(name##b_word) STRING_OP(name##b_dword) STRING_OP(name##w_word) STRING_OP(name##w_dword) \
	STRING_OP(name##d_word) STRING_OP(name##d_dword)
	STRING_OPS(movs)
	STRING_OPS(stos)
	STRING_OPS(lods)
#undef STRING_OPS
#undef STRING_OP
	wasm_mem_ops[WASM_FN(mem_readb_checked_drc)]  = {WM_READ, 1};
	wasm_mem_ops[WASM_FN(mem_readw_checked_drc)]  = {WM_READ, 2};
	wasm_mem_ops[WASM_FN(mem_readd_checked_drc)]  = {WM_READ, 4};
	wasm_mem_ops[WASM_FN(mem_writeb_checked_drc)] = {WM_WRITE, 1};
	wasm_mem_ops[WASM_FN(mem_writew_checked_drc)] = {WM_WRITE, 2};
	wasm_mem_ops[WASM_FN(mem_writed_checked_drc)] = {WM_WRITE, 4};
}

// the class of a lazy-flags type written here: 'a' add, 's' sub and cmp, 'l' the logic ones, 'i' inc and dec
static char wasm_flags_class(uint8_t type, uint8_t& size)
{
	static const uint8_t first[] = {t_ADDb, t_ORb, t_ANDb, t_SUBb, t_XORb, t_CMPb, t_INCb, t_DECb, t_TESTb};
	static const char cls[]      = {'a', 'l', 'l', 's', 'l', 's', 'i', 'i', 'l'};
	for (size_t i = 0; i < sizeof first; ++i) {
		if (type >= first[i] && type < first[i] + 3) {
			size = static_cast<uint8_t>(1 << (type - first[i]));
			return cls[i];
		}
	}
	return 0;
}

static inline uint8_t w_load_op(uint8_t size, bool sign)
{
	return size == 4 ? W_LOAD : size == 2 ? (sign ? W_LOAD16S : W_LOAD16U) : (sign ? W_LOAD8S : W_LOAD8U);
}
static inline uint8_t w_store_op(uint8_t size) { return size == 4 ? W_STORE : size == 2 ? W_STORE16 : W_STORE8; }
static void w_lf(const void* field, uint8_t size, bool sign = false)
{
	w_const(w_addr(field));
	w_mem(w_load_op(size, sign));
}
static void w_call_plain(void* func, uint8_t type)
{
	w_const(w_addr(func));
	w_op(W_CALL_INDIRECT);
	w_op(type);
	w_op(0);
}

// The carry flag as 0 or 1 on the stack, from the flags last made (class c): false if that needs the helper.
static bool wasm_carry(char c, uint8_t size)
{
	switch (c) {
	case 'a': w_lf(&lflags.res, size); w_lf(&lflags.var1, size); w_op(W_LTU); return true;
	case 's': w_lf(&lflags.var1, size); w_lf(&lflags.var2, size); w_op(W_LTU); return true;
	case 'l': w_const(0); return true;
	default: return false;
	}
}

// A condition as 0 or 1 into FC_RETOP, from the flags last made: false if it is the helper's to work out.
static bool wasm_condition(uint8_t cond)
{
	uint8_t size = 0;
	const char c = wasm_flags_class(wasm_gen.flags, size);
	if (!c) return false;
	const bool negate = !(cond & 1); // (the enum pairs a condition with its opposite after it)
	const uint8_t base = negate ? cond - 1 : cond;
	auto res_s = [&] { w_lf(&lflags.res, size, true); };
	switch (base) {
	case WC_Z:
		w_lf(&lflags.res, size);
		if (negate) { w_const(0); w_op(W_NE); } else w_op(W_EQZ);
		break;
	case WC_S:
		res_s(); w_const(0); w_op(negate ? W_GES : W_LTS);
		break;
	case WC_B:
		if (c == 'i') return false;
		wasm_carry(c, size);
		if (negate) w_op(W_EQZ);
		break;
	case WC_BE:
		if (c == 's') {
			w_lf(&lflags.var1, size); w_lf(&lflags.var2, size); w_op(negate ? W_GTU : W_LEU);
		} else if (c == 'l') {
			w_lf(&lflags.res, size);
			if (negate) { w_const(0); w_op(W_NE); } else w_op(W_EQZ);
		} else if (c == 'a') {
			wasm_carry(c, size); w_lf(&lflags.res, size); w_op(W_EQZ); w_op(W_OR);
			if (negate) w_op(W_EQZ);
		} else return false;
		break;
	case WC_L:
		if (c == 's') {
			w_lf(&lflags.var1, size, true); w_lf(&lflags.var2, size, true); w_op(negate ? W_GES : W_LTS);
		} else if (c == 'l') {
			res_s(); w_const(0); w_op(negate ? W_GES : W_LTS);
		} else return false;
		break;
	case WC_LE:
		if (c == 's') {
			w_lf(&lflags.var1, size, true); w_lf(&lflags.var2, size, true); w_op(negate ? W_GTS : W_LES);
		} else if (c == 'l') {
			res_s(); w_const(0); w_op(negate ? W_GTS : W_LES);
		} else return false;
		break;
	default: return false; // overflow and parity
	}
	w_set(FC_RETOP);
	return true;
}

/* A repeated MOVS, STOS or LODS costs the normal core a cycle a repetition; the decoder's helpers charge
   nothing unless the cycles run out, so that a long REP MOVSW is one cycle. With "cycles = max" that makes the
   time a cycle takes vary a thousandfold, and the cycles are then cut again and again for being late. Here the
   block charges as the normal core does: the repetitions less the instruction's own cycle, when the helper did
   them all (it returns the repetitions left, having set the cycles to none, when it could not). */
static void wasm_gen_after(void* func)
{
	if (func == reinterpret_cast<void*>(&CPU_Interrupt)) wasm_gen.leave = true;
	// POPF may set the trap flag, which the decoder does not look for after it (only after IRET), where the
	// normal core steps the next instruction: a block with a POPF is always the normal core's.
	if (func == reinterpret_cast<void*>(&CPU_POPF)) wasm_gen.never = true;
	if (!wasm_string_ops.count(w_addr(func))) return;
	w_get(FC_RETOP);
	w_op(W_EQZ);
	w_get(FC_OP1);
	w_const(0);
	w_op(W_NE);
	w_op(W_AND);
	w_op(W_IF);
	w_op(W_VOID);
	w_const(w_addr(&CPU_Cycles));
	w_const(w_addr(&CPU_Cycles));
	w_mem(W_LOAD);
	w_get(FC_OP1);
	w_op(W_SUB);
	w_const(1);
	w_op(W_ADD);
	w_mem(W_STORE);
	w_op(W_END);
}

static bool wasm_gen_inline(void* func)
{
	if (wasm.helpers.empty()) wasm_register_helpers();
	if (!wasm_inline_on) return false;
	const uint32_t fn = w_addr(func);
	if (const auto m = wasm_mem_ops.find(fn); m != wasm_mem_ops.end()) {
		const bool write   = m->second.first == WM_WRITE;
		const uint8_t size = m->second.second;
		// the TLB's host address for the page, or 0
		w_get(FC_OP1);
		w_const(12);
		w_op(W_SHRU);
		w_const(2);
		w_op(W_SHL);
		w_mem(W_LOAD, w_addr(write ? &paging.tlb.write[0] : &paging.tlb.read[0]));
		w_tee(WASM_T0);
		if (size > 1) {
			// and not across the page's end
			w_op(W_EQZ);
			w_op(W_EQZ);
			w_get(FC_OP1);
			w_const(0xfff);
			w_op(W_AND);
			w_const(0x1000 - size + 1);
			w_op(W_LTU);
			w_op(W_AND);
		}
		w_op(W_IF);
		w_op(W_VOID);
		if (write) {
			w_get(WASM_T0);
			w_get(FC_OP1);
			w_op(W_ADD);
			w_get(FC_OP2);
			w_mem(w_store_op(size));
		} else {
			w_const(w_addr(&core_dynrec.readdata));
			w_get(WASM_T0);
			w_get(FC_OP1);
			w_op(W_ADD);
			w_mem(w_load_op(size, false));
			w_mem(w_store_op(size));
		}
		w_const(0);
		w_set(FC_RETOP);
		w_op(W_ELSE);
		w_get(FC_OP1);
		if (write) {
			w_get(FC_OP2);
			if (size < 4) {
				w_const(size == 1 ? 0xff : 0xffff);
				w_op(W_AND);
			}
		}
		w_call_plain(func, static_cast<uint8_t>(1 + 2 * (write ? 2 : 1) + 1));
		w_set(FC_RETOP);
		w_op(W_END);
		return true;
	}
	if (const auto f = wasm_flag_ops.find(fn); f != wasm_flag_ops.end()) {
		const WasmFlagOp o = f->second;
		const uint8_t store = w_store_op(o.size);
		const uint32_t mask = o.size == 1 ? 0xff : 0xffff;
		uint8_t last_size   = 0;
		const char last     = wasm_flags_class(wasm_gen.flags, last_size);
		const uint8_t* start = cache.pos;
		if (o.kind != 1) {
			w_get(FC_OP1);
			if (o.kind == 2) w_const(1); else w_get(FC_OP2);
			w_op(o.op);
			if (o.size < 4) { w_const(mask); w_op(W_AND); }
			w_set(FC_RETOP);
		}
		const uint8_t* flags_from = cache.pos;
		if (o.kind == 2 && last != 'i') {
			// LoadCF: the carry these leave alone goes into the flags register
			w_const(w_addr(&reg_flags));
			w_const(w_addr(&reg_flags));
			w_mem(W_LOAD);
			w_const(~static_cast<uint32_t>(FLAG_CF));
			w_op(W_AND);
			if (!wasm_carry(last, last_size)) {
				w_call_plain(reinterpret_cast<void*>(&get_CF), 2);
				w_const(0);
				w_op(W_NE);
			}
			w_op(W_OR);
			w_mem(W_STORE);
		}
		w_const(w_addr(&lflags.var1)); w_get(FC_OP1); w_mem(store);
		if (o.kind != 2) { w_const(w_addr(&lflags.var2)); w_get(FC_OP2); w_mem(store); }
		w_const(w_addr(&lflags.res));
		if (o.kind == 1) { w_get(FC_OP1); w_get(FC_OP2); w_op(o.op); } else w_get(FC_RETOP);
		w_mem(store);
		w_const(w_addr(&lflags.type)); w_const(o.type); w_mem(w_store_op(sizeof lflags.type));
		if (wasm_gen.ncalls < 256) {
			auto& site  = wasm_gen.call[wasm_gen.ncalls++];
			site.start  = start;
			site.call   = flags_from;
			site.end    = cache.pos;
			site.helper = nullptr;
		}
		wasm_gen.flags = o.type;
		return true;
	}
	if (const auto c = wasm_conditions.find(fn); c != wasm_conditions.end()) {
		return wasm_condition(c->second);
	}
	return false;
}

// ---- blocks and modules ----

static void wasm_init()
{
	if (wasm.ready) return;
	wasm.ready = true;
	wasm.start = std::chrono::steady_clock::now();
	link_blocks[0].cache.fn = WASM_FN(wasm_link1);
	link_blocks[1].cache.fn = WASM_FN(wasm_link2);
	if (const char* hot = getenv("DOSBOX_JIT_HOT")) wasm.hot = std::max(1, atoi(hot));
	if (const char* most = getenv("DOSBOX_JIT_MAX")) wasm.max_modules = std::max(1, atoi(most));
	wasm.stats = getenv("DOSBOX_JIT_STATS") != nullptr;
	// The types: a block's, then for 0 to WASM_MAX_PARAMS parameters a helper's without and with a value.
	auto& t = wasm.types;
	t.push_back(1 + 2 * (WASM_MAX_PARAMS + 1));
	t.insert(t.end(), {0x60, 0, 1, 0x7f});
	for (int n = 0; n <= WASM_MAX_PARAMS; ++n) {
		for (int ret = 0; ret < 2; ++ret) {
			t.push_back(0x60);
			t.push_back(static_cast<uint8_t>(n));
			t.insert(t.end(), n, 0x7f);
			t.push_back(static_cast<uint8_t>(ret));
			if (ret) t.push_back(0x7f);
		}
	}
}

// A block has just been made: it is run by the interpreting core until it is compiled.
static void wasm_block_made(CacheBlock* block)
{
	block->cache.fn     = WASM_FN(wasm_not_compiled);
	block->cache.wstate = WASM_NEW;
	block->cache.whits  = 0;
	block->cache.wops   = static_cast<uint8_t>(wasm_gen.cycles ? std::min<uint32_t>(wasm_gen.cycles, 255) : 1);
	if (wasm_gen.never || (wasm_gen.leave && wasm_leave_on)) {
		// A block that ends in a callback, a software interrupt or an IRET is never compiled, and the normal
		// core runs on past its end for WASM_RUN_ON instructions: a DOS or BIOS call is four or five blocks of
		// one or two instructions each (the INT, the callback, the IRET, what follows), and a block costs a
		// look-up and a call where the interpreter just goes on (a loop of INT 21h ran at 0.85 of its rate).
		block->cache.wstate = WASM_NEVER;
		block->cache.wops   = static_cast<uint8_t>(std::min<uint32_t>(block->cache.wops + WASM_RUN_ON, 255));
		++wasm.left;
	}
	++wasm.made;
}

// A block is cleared (CacheBlock::Clear): nothing calls its function again; its module goes with its last block.
static void wasm_block_cleared(CacheBlock* block)
{
	if (block->cache.wstate == WASM_COMPILED) {
		auto& m = wasm.modules[block->cache.wmod];
		if (!--m.live) {
			ossys_code_unload(m.first);
			++wasm.unloads;
			--wasm.live_modules;
			wasm.live_bytes -= m.size;
			m.next_free      = wasm.free_module;
			wasm.free_module = static_cast<int>(block->cache.wmod);
		}
	}
	block->cache.wstate = WASM_NEW;
	block->cache.whits  = 0;
	block->cache.fn     = WASM_FN(wasm_not_compiled);
}

// Every block cleared, so every module unloaded: the bound on what is compiled.
static void wasm_flush()
{
	++wasm.flushes;
	while (cache.used_pages) {
		cache.used_pages->ClearRelease();
	}
	wasm.queued = 0;
}

static void w_put_uleb(std::vector<uint8_t>& out, uint32_t v)
{
	do {
		const uint8_t b = v & 127;
		v >>= 7;
		out.push_back(b | (v ? 128 : 0));
	} while (v);
}
static void w_put_name(std::vector<uint8_t>& out, const char* s)
{
	w_put_uleb(out, static_cast<uint32_t>(strlen(s)));
	out.insert(out.end(), s, s + strlen(s));
}
static void w_put_section(std::vector<uint8_t>& out, uint8_t id, const std::vector<uint8_t>& body)
{
	out.push_back(id);
	w_put_uleb(out, static_cast<uint32_t>(body.size()));
	out.insert(out.end(), body.begin(), body.end());
}

// Compiles the queued blocks as one module.
static void wasm_compile()
{
	CacheBlock* blocks[WASM_BATCH];
	unsigned n = 0;
	for (unsigned i = 0; i < wasm.queued; ++i) {
		CacheBlock* b = wasm.queue[i];
		if (b->cache.wstate != WASM_QUEUED) continue; // cleared since, or twice in the queue
		bool twice = false;
		for (unsigned k = 0; k < n; ++k) twice |= blocks[k] == b;
		if (!twice) blocks[n++] = b;
	}
	wasm.queued = 0;
	if (!n) return;
	if (wasm.live_modules >= wasm.max_modules || wasm.live_bytes >= WASM_MAX_BYTES) {
		wasm_flush();
		return;
	}
	const auto t0 = std::chrono::steady_clock::now();
	auto& mod  = wasm.module;
	auto& sec  = wasm.code;
	mod.assign({0, 'a', 's', 'm', 1, 0, 0, 0});
	w_put_section(mod, 1, wasm.types);
	// the program's memory (shared, as a program with threads has it) and its function table
	sec.assign({2});
	w_put_name(sec, "env"); w_put_name(sec, "memory"); sec.insert(sec.end(), {2, 3, 0}); w_put_uleb(sec, 65536);
	w_put_name(sec, "env"); w_put_name(sec, "table"); sec.insert(sec.end(), {1, 0x70, 0, 0});
	w_put_section(mod, 2, sec);
	sec.clear();
	w_put_uleb(sec, n);
	sec.insert(sec.end(), n, 0);
	w_put_section(mod, 3, sec);
	sec.clear();
	w_put_uleb(sec, n);
	for (unsigned i = 0; i < n; ++i) {
		char name[12];
		snprintf(name, sizeof name, "%u", i);
		w_put_name(sec, name);
		sec.push_back(0);
		w_put_uleb(sec, i);
	}
	w_put_section(mod, 7, sec);
	sec.clear();
	w_put_uleb(sec, n);
	for (unsigned i = 0; i < n; ++i) {
		WasmBlockHeader h;
		memcpy(&h, blocks[i]->cache.start, sizeof h);
		// its locals, the blocks its labels end, its body, and an end that is never reached
		w_put_uleb(sec, 3 + 2 * h.labels + h.body + 2);
		sec.insert(sec.end(), {1, WASM_LOCALS, 0x7f});
		for (unsigned k = 0; k < h.labels; ++k) sec.insert(sec.end(), {W_BLOCK, W_VOID});
		const uint8_t* body = blocks[i]->cache.start + sizeof h;
		sec.insert(sec.end(), body, body + h.body);
		sec.insert(sec.end(), {W_UNREACHABLE, W_END});
	}
	w_put_section(mod, 10, sec);

	const int first = ossys_code_load(mod.data(), mod.size(), nullptr, 0);
	if (first < 0) {
		char why[200] = "";
		ossys_code_error(why, sizeof why);
		LOG_WARNING("CPU: The dynamic core is off (the interpreting core runs instead): %s", why);
		wasm.off = true;
		for (unsigned i = 0; i < n; ++i) blocks[i]->cache.wstate = WASM_NEVER;
		return;
	}
	int index = wasm.free_module;
	if (index >= 0) {
		wasm.free_module = wasm.modules[index].next_free;
	} else {
		index = static_cast<int>(wasm.modules.size());
		wasm.modules.emplace_back();
	}
	auto& m = wasm.modules[index];
	m.first = first;
	m.live  = n;
	m.size  = static_cast<uint32_t>(mod.size());
	for (unsigned i = 0; i < n; ++i) {
		blocks[i]->cache.wmod   = static_cast<uint16_t>(index);
		blocks[i]->cache.wstate = WASM_COMPILED;
		blocks[i]->cache.fn     = static_cast<uint32_t>(first) + i;
	}
	++wasm.live_modules;
	wasm.live_bytes += m.size;
	++wasm.loads;
	wasm.compiled += n;
	wasm.bytes += mod.size();
	wasm.peak_modules = std::max<unsigned long>(wasm.peak_modules, wasm.live_modules);
	wasm.peak_bytes   = std::max<unsigned long>(wasm.peak_bytes, wasm.live_bytes);
	const auto t1 = std::chrono::steady_clock::now();
	wasm.seconds += std::chrono::duration<double>(t1 - t0).count();
	if (wasm.first_at < 0) wasm.first_at = std::chrono::duration<double>(t1 - wasm.start).count();
}

// A block that is not compiled is about to run: true if it is compiled now.
static bool wasm_warm(CacheBlock* block)
{
	if (block->cache.wstate == WASM_NEVER) return false;
	if (block->cache.whits < 0xffff) ++block->cache.whits;
	if (block->cache.wstate == WASM_NEW) {
		if (block->cache.whits < wasm.hot) return false;
		if (wasm.queued == WASM_BATCH) {
			const auto flushes = wasm.flushes;
			wasm_compile();
			if (flushes != wasm.flushes) return false; // every block was cleared, this one too
		}
		block->cache.wstate       = WASM_QUEUED;
		wasm.queue[wasm.queued++] = block;
	}
	if (wasm.queued == WASM_BATCH || block->cache.whits >= 4 * wasm.hot || wasm.hot <= 1) {
		wasm_compile();
	}
	return block->cache.wstate == WASM_COMPILED;
}

/* A program that is in DOS or the BIOS call after call, or waiting at a prompt. Each callback goes out to the
   emulator's loop and comes back through this core's entry to the normal core, where at `core = normal` it
   comes back to the normal core itself: 2% of a loop of INT 21h, and 3% to 6% of what an idle prompt takes. So
   when WASM_LEND_AFTER callbacks have come and translated blocks have run fewer than WASM_LEND_CYCLES cycles for
   each of them meanwhile, the normal core is made the machine's core outright, for WASM_LEND_MS of the machine's
   time; an event then makes this one the core again (when the normal core is still it: a HLT's or a page
   fault's core puts back what it found, so the event waits for that). If the next callbacks say the same, the
   time is doubled, up to WASM_LEND_MOST. What is lent is never slower than `core = normal`, being it; a program
   that computes between its calls is not lent. */
#define WASM_LEND_AFTER  16
#define WASM_LEND_CYCLES 64
#define WASM_LEND_MS     4.0
#define WASM_LEND_MOST   256.0
static unsigned wasm_callbacks = 0; // since the count began
static uint32_t wasm_cycles    = 0; // run by translated blocks, as the core's loop counts them
static uint32_t wasm_cycles_at = 0; // when the count began
static bool wasm_again         = false; // the machine was taken back and no count has ended otherwise since
static double wasm_lend_ms     = WASM_LEND_MS;
static bool wasm_lent          = false;

static void wasm_take_back(uint32_t /*val*/)
{
	if (!wasm_lent) {
		return;
	}
	if (cpudecoder == &CPU_Core_Normal_Run) {
		cpudecoder     = &CPU_Core_Dynrec_Run;
		wasm_lent      = false;
		wasm_again     = true;
		wasm_callbacks = 0;
		wasm_cycles_at = wasm_cycles;
	} else {
		PIC_AddEvent(wasm_take_back, WASM_LEND_MS);
	}
}

// The trap flag is set. The normal core's stepping function steps (the PIC holds interrupts back while it is the
// machine's core, by its name, and it hands over to the normal core), and the machine is lent as above:
// dynrec's own stepping function was let interrupts in between the steps.
static void wasm_step()
{
	cpudecoder = &CPU_Core_Normal_Trap_Run;
	if (!wasm_lent) {
		wasm_lent = true;
		PIC_AddEvent(wasm_take_back, WASM_LEND_MS);
	}
}

// The normal core runs `count` instructions (CPU_Cycles is more than 0). True if it ran them all and nothing else
// happened (its loop ended with CPU_Cycles at -1, and was not left): the dynamic core goes on from where it
// stopped. False if the core's caller must have `ret` (a callback's number, or the cycles ran out).
static bool wasm_interpret(Bits count, Bits& ret)
{
	// The cycles it is not to use wait in CPU_CycleLeft meanwhile, so that the time within the tick, which
	// devices ask for, is right while it runs; and an event that wants the core left (PIC_AddEvent moves
	// CPU_Cycles there too) is seen by the sum's having changed.
	const auto rest = CPU_Cycles - std::min<decltype(CPU_Cycles)>(count, CPU_Cycles);
	CPU_Cycles -= rest;
	CPU_CycleLeft += rest;
	const auto left     = CPU_CycleLeft;
	cache.block.running = nullptr; // (no translated block runs now: wasm_data_page asks)
	ret                 = CPU_Core_Normal_Run();
	if (cpudecoder == &CPU_Core_Normal_Trap_Run) {
		wasm_step();
	}
	if (!ret && rest && CPU_Cycles == -1 && CPU_CycleLeft == left && cpudecoder == &CPU_Core_Dynrec_Run) {
		CPU_CycleLeft -= rest;
		CPU_Cycles = rest;
		return true;
	}
	wasm.run_on = wasm_leave_on && ret > 0;
	return false;
}

// At the core's entry after a callback: true if the normal core has been made the machine's core.
static bool wasm_lend()
{
	if (++wasm_callbacks < WASM_LEND_AFTER || cpudecoder != &CPU_Core_Dynrec_Run) {
		return false;
	}
	const bool few = wasm_cycles - wasm_cycles_at < WASM_LEND_AFTER * WASM_LEND_CYCLES;
	wasm_callbacks = 0;
	wasm_cycles_at = wasm_cycles;
	if (!few) {
		wasm_again = false;
		return false;
	}
	wasm_lend_ms = wasm_again ? std::min(2 * wasm_lend_ms, WASM_LEND_MOST) : WASM_LEND_MS;
	wasm_lent    = true;
	++wasm.lent;
	cpudecoder = &CPU_Core_Normal_Run;
	PIC_AddEvent(wasm_take_back, wasm_lend_ms);
	return true;
}

/* Pages of data with code in them. While a page holds a block every write to it comes through its
   CodePageHandler, where plain memory is written directly; and the PSP, which DOS writes to at every call, is in
   the page a program's code starts in. A page that the normal core and the emulator's own code write to (not
   where its code is, and not while a translated block runs) WASM_DATA_WRITES times within WASM_DATA_RATE
   instructions a write is given back, and what runs there is the normal core's for the next WASM_DATA_VISITS
   times the dynamic core comes to it; then it is tried again. (With the blocks that end in a call left to the
   normal core, this takes a loop of INT 21h calls from 0.85 of the interpreter's rate to level.) */
#define WASM_DATA_WRITES 4096
#define WASM_DATA_RATE   16
#define WASM_DATA_VISITS 65536
#define WASM_DATA_RUN    64
static struct {
	uint32_t page;
	uint32_t visits;
} wasm_data[16];
static unsigned wasm_data_pages = 0;

static bool wasm_data_page(Bitu phys_page, uint32_t& writes, double& since)
{
	if (cache.block.running || !wasm_leave_on) return false;
	if (!writes++) {
		since = PIC_FullIndex();
		return false;
	}
	if (writes < WASM_DATA_WRITES) return false;
	writes = 0;
	if ((PIC_FullIndex() - since) * CPU_CycleMax >= static_cast<double>(WASM_DATA_WRITES) * WASM_DATA_RATE) return false;
	auto* slot = &wasm_data[phys_page % 16];
	for (auto& d : wasm_data) {
		if (!d.visits) slot = &d;
	}
	if (!slot->visits) ++wasm_data_pages;
	slot->page   = static_cast<uint32_t>(phys_page);
	slot->visits = WASM_DATA_VISITS;
	++wasm.data_pages;
	return true;
}

// Whether the code at a linear address is in such a page (asked only while there is one): a visit.
static bool wasm_in_data_page(PhysPt lin_addr)
{
	const uint32_t page = PAGING_GetPhysicalPage(lin_addr) >> 12;
	for (auto& d : wasm_data) {
		if (d.visits && d.page == page) {
			if (!--d.visits) --wasm_data_pages;
			return true;
		}
	}
	return false;
}

static void wasm_report()
{
	if (!wasm.stats) return;
	fprintf(stderr,
	        "dosbox: dynamic core: %lu blocks made, %lu compiled in %lu modules (%lu bytes, %.1f ms; the first after "
	        "%.0f ms), %lu modules unloaded, %lu flushes; at most %lu modules and %lu bytes at once; %u modules and "
	        "%u bytes now; %lu runs of blocks by the interpreting core; %lu blocks left to it; %lu times a page "
	        "of data given back; %lu times the machine lent to it\n",
	        wasm.made, wasm.compiled, wasm.loads, wasm.bytes, wasm.seconds * 1000, wasm.first_at * 1000,
	        wasm.unloads, wasm.flushes, wasm.peak_modules, wasm.peak_bytes, wasm.live_modules, wasm.live_bytes,
	        wasm.cold_runs, wasm.left, wasm.data_pages, wasm.lent);
}
