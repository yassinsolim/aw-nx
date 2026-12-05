// Hand-written for the checks (tests/guest_form_test.cpp, tests/guest_form_passes_test.py), in the form
// the recompiler writes its code: what switch/mark_stores.sh is run on, and
// the result is ../tree/ppc_recomp.0.cpp. None of it is from a game.
#include "ppc_recomp_shared.h"

__attribute__((alias("__imp__sub_82000000"))) PPC_WEAK_FUNC(sub_82000000);
PPC_FUNC_IMPL(__imp__sub_82000000) {
	PPC_FUNC_PROLOGUE();
	PPC_GUEST_ENTRY();
	PPCRegister r11{};
	PPCRegister r12{};
	PPCRegister r31{};
	uint32_t ea{};
	// mflr r12
	r12.u64 = ctx.lr;
	// stw r12,-8(r1)
	PPC_SP_STORE_U32(ctx.r1.u32 + -8, r12.u32);
	// std r31,-16(r1)
	PPC_SP_STORE_U64(ctx.r1.u32 + -16, r31.u64);
	// stwu r1,-112(r1)
	ea = -112 + ctx.r1.u32;
	PPC_SP_STORE_U32(ea, ctx.r1.u32);
	ctx.r1.u32 = ea;
	// mr r31,r3
	r31.u64 = ctx.r3.u64;
	// stw r4,80(r1)
	PPC_SP_STORE_U32(ctx.r1.u32 + 80, ctx.r4.u32);
	// stw r5,84(r1)
	PPC_SP_STORE_U32(ctx.r1.u32 + 84, ctx.r5.u32);
	// lwz r11,80(r1)
	r11.u64 = PPC_SP_LOAD_U32(ctx.r1.u32 + 80);
	// lwz r10,84(r1)
	ctx.r10.u64 = PPC_SP_LOAD_U32(ctx.r1.u32 + 84);
	// add r11,r11,r10
	r11.u64 = r11.u64 + ctx.r10.u64;
	// stw r11,88(r1)
	PPC_SP_STORE_U32(ctx.r1.u32 + 88, r11.u32);
	// sth r11,92(r1)
	PPC_SP_STORE_U16(ctx.r1.u32 + 92, r11.u16);
	// stb r11,95(r1)
	PPC_SP_STORE_U8(ctx.r1.u32 + 95, r11.u8);
	// addi r4,r1,80
	ctx.r4.s64 = ctx.r1.s64 + 80;
	// mr r3,r31
	ctx.r3.u64 = r31.u64;
	// bl 0x82000100
	ctx.lr = 0x82000050;
	sub_82000100(ctx, base);
	// lwz r11,88(r1)
	r11.u64 = PPC_SP_LOAD_U32(ctx.r1.u32 + 88);
	// lhz r10,92(r1)
	ctx.r10.u64 = PPC_SP_LOAD_U16(ctx.r1.u32 + 92);
	// lbz r9,95(r1)
	ctx.r9.u64 = PPC_SP_LOAD_U8(ctx.r1.u32 + 95);
	// add r11,r11,r10
	r11.u64 = r11.u64 + ctx.r10.u64;
	// add r3,r11,r9
	ctx.r3.u64 = r11.u64 + ctx.r9.u64;
	// addi r1,r1,112
	ctx.r1.s64 = ctx.r1.s64 + 112;
	// lwz r12,-8(r1)
	r12.u64 = PPC_SP_LOAD_U32(ctx.r1.u32 + -8);
	// mtlr r12
	ctx.lr = r12.u64;
	// ld r31,-16(r1)
	r31.u64 = PPC_SP_LOAD_U64(ctx.r1.u32 + -16);
	// blr 
	return;
}

__attribute__((alias("__imp__sub_82000100"))) PPC_WEAK_FUNC(sub_82000100);
PPC_FUNC_IMPL(__imp__sub_82000100) {
	PPC_FUNC_PROLOGUE();
	PPC_GUEST_ENTRY();
	PPCRegister r11{};
	// lwz r11,0(r4)
	r11.u64 = PPC_LOAD_U32(ctx.r4.u32 + 0);
	// lwz r10,4(r4)
	ctx.r10.u64 = PPC_LOAD_U32(ctx.r4.u32 + 4);
	// lwz r9,8(r4)
	ctx.r9.u64 = PPC_LOAD_U32(ctx.r4.u32 + 8);
	// add r11,r11,r10
	r11.u64 = r11.u64 + ctx.r10.u64;
	// add r11,r11,r9
	r11.u64 = r11.u64 + ctx.r9.u64;
	// stw r11,0(r3)
	PPC_STORE_U32(ctx.r3.u32 + 0, r11.u32);
	// blr 
	return;
}

__attribute__((alias("__imp__sub_82000200"))) PPC_WEAK_FUNC(sub_82000200);
PPC_FUNC_IMPL(__imp__sub_82000200) {
	PPC_FUNC_PROLOGUE();
	PPC_GUEST_ENTRY();
	PPCRegister r11{};
	// lwz r11,0(r3)
	r11.u64 = PPC_LOAD_U32(ctx.r3.u32 + 0);
	// addi r11,r11,1
	r11.s64 = r11.s64 + 1;
	// stw r11,0(r3)
	PPC_STORE_U32(ctx.r3.u32 + 0, r11.u32);
	// lhz r10,2(r3)
	ctx.r10.u64 = PPC_LOAD_U16(ctx.r3.u32 + 2);
	// sth r10,6(r3)
	PPC_STORE_U16(ctx.r3.u32 + 6, ctx.r10.u16);
	// lbz r9,1(r3)
	ctx.r9.u64 = PPC_LOAD_U8(ctx.r3.u32 + 1);
	// stb r9,9(r3)
	PPC_STORE_U8(ctx.r3.u32 + 9, ctx.r9.u8);
	// ld r8,0(r3)
	ctx.r8.u64 = PPC_LOAD_U64(ctx.r3.u32 + 0);
	// std r8,16(r3)
	PPC_STORE_U64(ctx.r3.u32 + 16, ctx.r8.u64);
	// lha r7,6(r3)
	ctx.r7.s64 = int16_t(PPC_LOAD_U16(ctx.r3.u32 + 6));
	// stw r7,12(r3)
	PPC_STORE_U32(ctx.r3.u32 + 12, ctx.r7.u32);
	// lwz r6,1(r3)
	ctx.r6.u64 = PPC_LOAD_U32(ctx.r3.u32 + 1);
	// stw r6,25(r3)
	PPC_STORE_U32(ctx.r3.u32 + 25, ctx.r6.u32);
	// lwz r5,22(r3)
	ctx.r5.u64 = PPC_LOAD_U32(ctx.r3.u32 + 22);
	// stwx r5,r3,r4
	PPC_STORE_U32(ctx.r3.u32 + ctx.r4.u32, ctx.r5.u32);
	// lhzx r11,r3,r4
	r11.u64 = PPC_LOAD_U16(ctx.r3.u32 + ctx.r4.u32);
	// stbx r11,r3,r4
	PPC_STORE_U8(ctx.r3.u32 + ctx.r4.u32, r11.u8);
	// lwzx r3,r3,r4
	ctx.r3.u64 = PPC_LOAD_U32(ctx.r3.u32 + ctx.r4.u32);
	// blr 
	return;
}

__attribute__((alias("__imp__sub_82000300"))) PPC_WEAK_FUNC(sub_82000300);
PPC_FUNC_IMPL(__imp__sub_82000300) {
	PPC_FUNC_PROLOGUE();
	PPC_GUEST_ENTRY();
	PPCRegister ctr{};
	PPCCRRegister cr6{};
	PPCRegister r11{};
	uint32_t ea{};
	// cmplwi cr6,r5,0
	cr6.compare<uint32_t>(ctx.r5.u32, 0, ctx.xer);
	// beqlr cr6
	if (cr6.eq) return;
	// mtctr r5
	ctr.u64 = ctx.r5.u64;
loc_8200030C:
	PPC_GUEST_BARRIER();
	// lwz r11,0(r4)
	r11.u64 = PPC_LOAD_U32(ctx.r4.u32 + 0);
	// addi r4,r4,4
	ctx.r4.s64 = ctx.r4.s64 + 4;
	// stw r11,0(r3)
	PPC_STORE_U32(ctx.r3.u32 + 0, r11.u32);
	// addi r3,r3,4
	ctx.r3.s64 = ctx.r3.s64 + 4;
	// bdnz 0x8200030c
	--ctr.u64;
	if (ctr.u32 != 0) goto loc_8200030C;
	// mtctr r6
	ctr.u64 = ctx.r6.u64;
	// cmplwi cr6,r6,0
	cr6.compare<uint32_t>(ctx.r6.u32, 0, ctx.xer);
	// beqlr cr6
	if (cr6.eq) return;
loc_82000330:
	PPC_GUEST_BARRIER();
	// lwzu r11,4(r7)
	ea = 4 + ctx.r7.u32;
	r11.u64 = PPC_LOAD_U32(ea);
	ctx.r7.u32 = ea;
	// stwu r11,4(r8)
	ea = 4 + ctx.r8.u32;
	PPC_STORE_U32(ea, r11.u32);
	ctx.r8.u32 = ea;
	// bdnz 0x82000330
	--ctr.u64;
	if (ctr.u32 != 0) goto loc_82000330;
	// blr 
	return;
}

__attribute__((alias("__imp__sub_82000400"))) PPC_WEAK_FUNC(sub_82000400);
PPC_FUNC_IMPL(__imp__sub_82000400) {
	PPC_FUNC_PROLOGUE();
	PPC_GUEST_ENTRY();
	PPCRegister temp{};
	// stfs f1,-16(r1)
	ctx.fpscr.disableFlushMode();
	temp.f32 = float(ctx.f1.f64);
	PPC_SP_STORE_U32(ctx.r1.u32 + -16, temp.u32);
	// lwz r3,-16(r1)
	ctx.r3.u64 = PPC_SP_LOAD_U32(ctx.r1.u32 + -16);
	// stw r4,-12(r1)
	PPC_SP_STORE_U32(ctx.r1.u32 + -12, ctx.r4.u32);
	// lfs f1,-12(r1)
	temp.u32 = PPC_SP_LOAD_U32(ctx.r1.u32 + -12);
	ctx.f1.f64 = double(temp.f32);
	// stfd f1,-8(r1)
	PPC_SP_STORE_U64(ctx.r1.u32 + -8, ctx.f1.u64);
	// ld r5,-8(r1)
	ctx.r5.u64 = PPC_SP_LOAD_U64(ctx.r1.u32 + -8);
	// stfs f1,0(r6)
	temp.f32 = float(ctx.f1.f64);
	PPC_STORE_U32(ctx.r6.u32 + 0, temp.u32);
	// lbz r7,0(r6)
	ctx.r7.u64 = PPC_LOAD_U8(ctx.r6.u32 + 0);
	// blr 
	return;
}

__attribute__((alias("__imp__sub_82000500"))) PPC_WEAK_FUNC(sub_82000500);
PPC_FUNC_IMPL(__imp__sub_82000500) {
	PPC_FUNC_PROLOGUE();
	PPC_GUEST_ENTRY();
	PPCRegister reserved{};
	PPCCRRegister cr0{};
	PPCRegister r11{};
loc_82000500:
	PPC_GUEST_BARRIER();
	// lwarx r10,0,r3
	reserved.u32 = *(uint32_t*)(PPC_GB + ctx.r3.u32);
	ctx.r10.u64 = __builtin_bswap32(reserved.u32);
	// addi r10,r10,1
	ctx.r10.s64 = ctx.r10.s64 + 1;
	// stwcx. r10,0,r3
	cr0.lt = 0;
	cr0.gt = 0;
	cr0.eq = PPC_CAS_U32(reinterpret_cast<uint32_t*>(PPC_GB + ctx.r3.u32), reserved.s32, __builtin_bswap32(ctx.r10.s32));
	cr0.so = ctx.xer.so;
	// bne 0x82000500
	if (!cr0.eq) goto loc_82000500;
	// lwsync 
	PPC_GUEST_BARRIER();
	PPC_LWSYNC();
	// lwz r11,4(r3)
	r11.u64 = PPC_LOAD_U32(ctx.r3.u32 + 4);
loc_8200051C:
	PPC_GUEST_BARRIER();
	// ldarx r9,r3,r4
	reserved.u64 = *(uint64_t*)(PPC_GB + ctx.r3.u32 + ctx.r4.u32);
	ctx.r9.u64 = __builtin_bswap64(reserved.u64);
	// add r9,r9,r11
	ctx.r9.u64 = ctx.r9.u64 + r11.u64;
	// stdcx. r9,r3,r4
	cr0.lt = 0;
	cr0.gt = 0;
	cr0.eq = PPC_CAS_U64(reinterpret_cast<uint64_t*>(PPC_GB + ctx.r3.u32 + ctx.r4.u32), reserved.s64, __builtin_bswap64(ctx.r9.s64));
	cr0.so = ctx.xer.so;
	// bne 0x8200051c
	if (!cr0.eq) goto loc_8200051C;
	// add r3,r10,r11
	ctx.r3.u64 = ctx.r10.u64 + r11.u64;
	// blr 
	return;
}

__attribute__((alias("__imp__sub_82000600"))) PPC_WEAK_FUNC(sub_82000600);
PPC_FUNC_IMPL(__imp__sub_82000600) {
	PPC_FUNC_PROLOGUE();
	PPC_GUEST_ENTRY();
	PPCCRRegister cr6{};
	PPCRegister r11{};
	// b 0x8200060c
	goto loc_8200060C;
loc_82000608:
	PPC_GUEST_BARRIER();
	// db16cyc 
	PPC_GUEST_BARRIER();
loc_8200060C:
	PPC_GUEST_BARRIER();
	// lwz r11,0(r3)
	r11.u64 = PPC_LOAD_U32(ctx.r3.u32 + 0);
	// cmpwi cr6,r11,0
	cr6.compare<int32_t>(r11.s32, 0, ctx.xer);
	// beq cr6,0x82000608
	if (cr6.eq) goto loc_82000608;
	// lwz r3,4(r3)
	ctx.r3.u64 = PPC_LOAD_U32(ctx.r3.u32 + 4);
	// blr 
	return;
}

__attribute__((alias("__imp__sub_82000700"))) PPC_WEAK_FUNC(sub_82000700);
PPC_FUNC_IMPL(__imp__sub_82000700) {
	PPC_FUNC_PROLOGUE();
	PPC_GUEST_ENTRY();
	PPCRegister r11{};
	// stw r4,4(r3)
	PPC_STORE_U32(ctx.r3.u32 + 4, ctx.r4.u32);
	// lwsync 
	PPC_GUEST_BARRIER();
	PPC_LWSYNC();
	// stw r5,0(r3)
	PPC_STORE_U32(ctx.r3.u32 + 0, ctx.r5.u32);
	// sync 
	PPC_GUEST_BARRIER();
	PPC_SYNC();
	// lis r11,32746
	r11.s64 = 2146041856;
	// stw r6,24(r11)
	PPC_MM_STORE_U32(r11.u32 + 24, ctx.r6.u32);
	// eieio 
	PPC_GUEST_BARRIER();
	PPC_EIEIO();
	// stw r7,8(r3)
	PPC_MM_STORE_U32(ctx.r3.u32 + 8, ctx.r7.u32);
	// eieio 
	PPC_GUEST_BARRIER();
	PPC_EIEIO();
	// lwz r3,8(r3)
	ctx.r3.u64 = PPC_LOAD_U32(ctx.r3.u32 + 8);
	// blr 
	return;
}

__attribute__((alias("__imp__sub_82000800"))) PPC_WEAK_FUNC(sub_82000800);
PPC_FUNC_IMPL(__imp__sub_82000800) {
	PPC_FUNC_PROLOGUE();
	PPC_GUEST_ENTRY();
	uint32_t ea{};
	// stvx v1,r3,r4
	PPC_STORE_V128((simde__m128i*)(PPC_GB + ((ctx.r3.u32 + ctx.r4.u32) & ~0xF)), simde_mm_shuffle_epi8(simde_mm_load_si128((simde__m128i*)ctx.v1.u8), simde_mm_load_si128((simde__m128i*)VectorMaskL)));
	// lvx v2,r3,r4
	simde_mm_store_si128((simde__m128i*)ctx.v2.u8, simde_mm_shuffle_epi8(simde_mm_load_si128((simde__m128i*)(PPC_GB + ((ctx.r3.u32 + ctx.r4.u32) & ~0xF))), simde_mm_load_si128((simde__m128i*)VectorMaskL)));
	// dcbz r0,r5
	PPC_ZERO(PPC_GB + ((ctx.r5.u32) & ~31), 0, 32);
	// stvlx v1,r0,r6
	ea = ctx.r6.u32;
	for (size_t i = 0; i < (16 - (ea & 0xF)); i++)
		PPC_STORE_U8(ea + i, ctx.v1.u8[15 - i]);
	// stvrx v1,r6,r7
	ea = ctx.r6.u32 + ctx.r7.u32;
	for (size_t i = 0; i < (ea & 0xF); i++)
		PPC_STORE_U8(ea - i - 1, ctx.v1.u8[i]);
	// stvx v2,r1,r8
	PPC_STORE_V128((simde__m128i*)(PPC_GB + ((ctx.r1.u32 + ctx.r8.u32) & ~0xF)), simde_mm_shuffle_epi8(simde_mm_load_si128((simde__m128i*)ctx.v2.u8), simde_mm_load_si128((simde__m128i*)VectorMaskL)));
	// blr 
	return;
}

__attribute__((alias("__imp__sub_82000900"))) PPC_WEAK_FUNC(sub_82000900);
PPC_FUNC_IMPL(__imp__sub_82000900) {
	PPC_FUNC_PROLOGUE();
	PPC_GUEST_ENTRY();
	PPCContext env{};
	PPCRegister temp{};
	uint32_t ea{};
	// mflr r12
	ctx.r12.u64 = ctx.lr;
	// stw r12,-8(r1)
	PPC_SP_STORE_U32(ctx.r1.u32 + -8, ctx.r12.u32);
	// stwu r1,-96(r1)
	ea = -96 + ctx.r1.u32;
	PPC_SP_STORE_U32(ea, ctx.r1.u32);
	ctx.r1.u32 = ea;
	// mr r31,r3
	ctx.r31.u64 = ctx.r3.u64;
	// mr r30,r4
	ctx.r30.u64 = ctx.r4.u64;
	// stw r5,0(r30)
	PPC_STORE_U32(ctx.r30.u32 + 0, ctx.r5.u32);
	// bl 0x82000f00
	ctx.lr = 0x82000924;
	PPC_GUEST_SETJMP();
	env = ctx;
	temp.s64 = setjmp(*reinterpret_cast<jmp_buf*>(PPC_GB + ctx.r3.u32));
	if (temp.s64 != 0) ctx = env;
	ctx.r3 = temp;
	// cmpwi cr6,r3,0
	ctx.cr6.compare<int32_t>(ctx.r3.s32, 0, ctx.xer);
	// bne cr6,0x82000948
	if (!ctx.cr6.eq) goto loc_82000948;
	// lwz r11,0(r30)
	ctx.r11.u64 = PPC_LOAD_U32(ctx.r30.u32 + 0);
	// addi r11,r11,1
	ctx.r11.s64 = ctx.r11.s64 + 1;
	// stw r11,0(r30)
	PPC_STORE_U32(ctx.r30.u32 + 0, ctx.r11.u32);
	// mr r3,r31
	ctx.r3.u64 = ctx.r31.u64;
	// li r4,7
	ctx.r4.s64 = 7;
	// bl 0x82000a00
	ctx.lr = 0x82000948;
	sub_82000A00(ctx, base);
loc_82000948:
	PPC_GUEST_BARRIER();
	// lwz r11,0(r30)
	ctx.r11.u64 = PPC_LOAD_U32(ctx.r30.u32 + 0);
	// add r3,r3,r11
	ctx.r3.u64 = ctx.r3.u64 + ctx.r11.u64;
	// stw r3,4(r30)
	PPC_STORE_U32(ctx.r30.u32 + 4, ctx.r3.u32);
	// addi r1,r1,96
	ctx.r1.s64 = ctx.r1.s64 + 96;
	// lwz r12,-8(r1)
	ctx.r12.u64 = PPC_SP_LOAD_U32(ctx.r1.u32 + -8);
	// mtlr r12
	ctx.lr = ctx.r12.u64;
	// blr 
	return;
}

__attribute__((alias("__imp__sub_82000A00"))) PPC_WEAK_FUNC(sub_82000A00);
PPC_FUNC_IMPL(__imp__sub_82000A00) {
	PPC_FUNC_PROLOGUE();
	PPC_GUEST_ENTRY();
	// stw r4,8(r30)
	PPC_STORE_U32(ctx.r30.u32 + 8, ctx.r4.u32);
	// b 0x82000f80
	longjmp(*reinterpret_cast<jmp_buf*>(PPC_GB + ctx.r3.u32), ctx.r4.s32);
	return;
}

__attribute__((alias("__imp__sub_82000B00"))) PPC_WEAK_FUNC(sub_82000B00);
PPC_FUNC_IMPL(__imp__sub_82000B00) {
	PPC_FUNC_PROLOGUE();
	PPC_GUEST_ENTRY();
	PPCCRRegister cr6{};
	PPCRegister r11{};
	PPCRegister r30{};
	PPCRegister r31{};
	// lwz r10,68(r3)
	ctx.r10.u64 = PPC_LOAD_U32(ctx.r3.u32 + 68);
	// lwz r8,68(r3)
	ctx.r8.u64 = PPC_LOAD_U32(ctx.r3.u32 + 68);
	// add r11,r10,r8
	r11.u64 = ctx.r10.u64 + ctx.r8.u64;
	// stw r11,72(r3)
	PPC_STORE_U32(ctx.r3.u32 + 72, r11.u32);
	// li r9,1
	ctx.r9.s64 = 1;
	// stw r9,76(r3)
	PPC_STORE_U32(ctx.r3.u32 + 76, ctx.r9.u32);
	// li r9,0
	ctx.r9.s64 = 0;
	// stw r9,76(r3)
	PPC_STORE_U32(ctx.r3.u32 + 76, ctx.r9.u32);
	// mr r31,r3
	r31.u64 = ctx.r3.u64;
	// lwz r11,0(r31)
	r11.u64 = PPC_LOAD_U32(r31.u32 + 0);
	// cmpwi cr6,r11,0
	cr6.compare<int32_t>(r11.s32, 0, ctx.xer);
	// beq cr6,0x82000b48
	if (cr6.eq) goto loc_82000B48;
	// addi r30,r31,4
	r30.s64 = r31.s64 + 4;
	// lwz r11,-4(r30)
	r11.u64 = PPC_LOAD_U32(r30.u32 + -4);
	// stw r11,80(r31)
	PPC_STORE_U32(r31.u32 + 80, r11.u32);
loc_82000B48:
	PPC_GUEST_BARRIER();
	// lwz r3,72(r31)
	ctx.r3.u64 = PPC_LOAD_U32(r31.u32 + 72);
	// blr 
	return;
}

__attribute__((alias("__imp__sub_82000C00"))) PPC_WEAK_FUNC(sub_82000C00);
PPC_FUNC_IMPL(__imp__sub_82000C00) {
	PPC_FUNC_PROLOGUE();
	PPC_GUEST_ENTRY();
	PPCRegister ctr{};
	PPCCRRegister cr6{};
	PPCRegister r11{};
	PPCRegister r12{};
	// cmplwi cr6,r4,2
	cr6.compare<uint32_t>(ctx.r4.u32, 2, ctx.xer);
	// bgt cr6,0x82000c54
	if (cr6.gt) goto loc_82000C54;
	// lis r12,-32256
	r12.s64 = -2113929216;
	// addi r12,r12,3104
	r12.s64 = r12.s64 + 3104;
	// mtctr r12
	ctr.u64 = r12.u64;
	// bctr 
	switch (ctx.r4.u32) {
	case 0:
		goto loc_82000C2C;
	case 1:
		goto loc_82000C38;
	case 2:
		goto loc_82000C44;
	default:
		__builtin_unreachable();
	}
loc_82000C2C:
	PPC_GUEST_BARRIER();
	// lwz r11,0(r3)
	r11.u64 = PPC_LOAD_U32(ctx.r3.u32 + 0);
	// stw r11,16(r3)
	PPC_STORE_U32(ctx.r3.u32 + 16, r11.u32);
	// b 0x82000c54
	goto loc_82000C54;
loc_82000C38:
	PPC_GUEST_BARRIER();
	// lhz r11,4(r3)
	r11.u64 = PPC_LOAD_U16(ctx.r3.u32 + 4);
	// sth r11,20(r3)
	PPC_STORE_U16(ctx.r3.u32 + 20, r11.u16);
	// b 0x82000c54
	goto loc_82000C54;
loc_82000C44:
	PPC_GUEST_BARRIER();
	// lbz r11,8(r3)
	r11.u64 = PPC_LOAD_U8(ctx.r3.u32 + 8);
	// stb r11,24(r3)
	PPC_STORE_U8(ctx.r3.u32 + 24, r11.u8);
	// lbz r11,24(r3)
	r11.u64 = PPC_LOAD_U8(ctx.r3.u32 + 24);
	// stb r11,25(r3)
	PPC_STORE_U8(ctx.r3.u32 + 25, r11.u8);
loc_82000C54:
	PPC_GUEST_BARRIER();
	// lwz r3,16(r3)
	ctx.r3.u64 = PPC_LOAD_U32(ctx.r3.u32 + 16);
	// blr 
	return;
}

__attribute__((alias("__imp__sub_82000D00"))) PPC_WEAK_FUNC(sub_82000D00);
PPC_FUNC_IMPL(__imp__sub_82000D00) {
	PPC_FUNC_PROLOGUE();
	PPC_GUEST_ENTRY();
	PPCRegister r11{};
	PPCRegister r12{};
	PPCRegister r31{};
	uint32_t ea{};
	// mflr r12
	r12.u64 = ctx.lr;
	// stw r12,-8(r1)
	PPC_SP_STORE_U32(ctx.r1.u32 + -8, r12.u32);
	// std r31,-16(r1)
	PPC_SP_STORE_U64(ctx.r1.u32 + -16, r31.u64);
	// addi r31,r1,-112
	r31.s64 = ctx.r1.s64 + -112;
	// stwu r1,-112(r1)
	ea = -112 + ctx.r1.u32;
	PPC_SP_STORE_U32(ea, ctx.r1.u32);
	ctx.r1.u32 = ea;
	// stw r3,80(r31)
	PPC_STORE_U32(r31.u32 + 80, ctx.r3.u32);
	// lwz r11,0(r1)
	r11.u64 = PPC_SP_LOAD_U32(ctx.r1.u32 + 0);
	// neg r12,r4
	r12.s64 = -ctx.r4.s64;
	// stwux r11,r1,r12
	ea = ctx.r1.u32 + r12.u32;
	PPC_STORE_U32(ea, r11.u32);
	ctx.r1.u32 = ea;
	// stwux r1,r1,r12
	ea = ctx.r1.u32 + r12.u32;
	PPC_SP_STORE_U32(ea, ctx.r1.u32);
	ctx.r1.u32 = ea;
	// addi r10,r1,80
	ctx.r10.s64 = ctx.r1.s64 + 80;
	// stw r5,0(r10)
	PPC_STORE_U32(ctx.r10.u32 + 0, ctx.r5.u32);
	// lwz r3,0(r10)
	ctx.r3.u64 = PPC_LOAD_U32(ctx.r10.u32 + 0);
	// lwz r9,80(r31)
	ctx.r9.u64 = PPC_LOAD_U32(r31.u32 + 80);
	// add r3,r3,r9
	ctx.r3.u64 = ctx.r3.u64 + ctx.r9.u64;
	// addi r1,r31,112
	ctx.r1.s64 = r31.s64 + 112;
	// lwz r12,-8(r1)
	r12.u64 = PPC_SP_LOAD_U32(ctx.r1.u32 + -8);
	// mtlr r12
	ctx.lr = r12.u64;
	// ld r31,-16(r1)
	r31.u64 = PPC_SP_LOAD_U64(ctx.r1.u32 + -16);
	// blr 
	return;
}

__attribute__((alias("__imp__sub_82000E00"))) PPC_WEAK_FUNC(sub_82000E00);
PPC_FUNC_IMPL(__imp__sub_82000E00) {
	PPC_FUNC_PROLOGUE();
	PPC_GUEST_ENTRY();
	uint32_t ea{};
	// stwu r1,4(r3)
	ea = 4 + ctx.r3.u32;
	PPC_STORE_U32(ea, ctx.r1.u32);
	ctx.r3.u32 = ea;
	// stw r4,8(r1)
	PPC_SP_STORE_U32(ctx.r1.u32 + 8, ctx.r4.u32);
	// lwz r5,8(r1)
	ctx.r5.u64 = PPC_SP_LOAD_U32(ctx.r1.u32 + 8);
	// stwx r5,r1,r6
	PPC_SP_STORE_U32(ctx.r1.u32 + ctx.r6.u32, ctx.r5.u32);
	// stwx r5,r7,r1
	PPC_STORE_U32(ctx.r7.u32 + ctx.r1.u32, ctx.r5.u32);
	// lwzx r3,r1,r6
	ctx.r3.u64 = PPC_SP_LOAD_U32(ctx.r1.u32 + ctx.r6.u32);
	// blr 
	return;
}

__attribute__((alias("__imp__sub_82000F00"))) PPC_WEAK_FUNC(sub_82000F00);
PPC_FUNC_IMPL(__imp__sub_82000F00) {
	PPC_FUNC_PROLOGUE();
	PPC_GUEST_ENTRY();
	uint32_t ea{};
	// mflr r12
	ctx.r12.u64 = ctx.lr;
	// stw r12,-8(r1)
	PPC_SP_STORE_U32(ctx.r1.u32 + -8, ctx.r12.u32);
	// stwu r1,-144(r1)
	ea = -144 + ctx.r1.u32;
	PPC_SP_STORE_U32(ea, ctx.r1.u32);
	ctx.r1.u32 = ea;
	// mr r31,r3
	ctx.r31.u64 = ctx.r3.u64;
	// mr r30,r4
	ctx.r30.u64 = ctx.r4.u64;
	// mr r29,r5
	ctx.r29.u64 = ctx.r5.u64;
	// li r28,0
	ctx.r28.s64 = 0;
	// li r27,0
	ctx.r27.s64 = 0;
	// li r26,1
	ctx.r26.s64 = 1;
	// mr r25,r5
	ctx.r25.u64 = ctx.r5.u64;
	// li r24,0
	ctx.r24.s64 = 0;
	// li r23,3
	ctx.r23.s64 = 3;
	// li r22,5
	ctx.r22.s64 = 5;
	// li r21,7
	ctx.r21.s64 = 7;
	// li r20,11
	ctx.r20.s64 = 11;
	// li r19,13
	ctx.r19.s64 = 13;
	// li r18,17
	ctx.r18.s64 = 17;
	// li r17,19
	ctx.r17.s64 = 19;
	// li r16,23
	ctx.r16.s64 = 23;
	// li r15,29
	ctx.r15.s64 = 29;
	// li r14,31
	ctx.r14.s64 = 31;
loc_82000F58:
	PPC_GUEST_BARRIER();
	// cmplw cr6,r28,r30
	ctx.cr6.compare<uint32_t>(ctx.r28.u32, ctx.r30.u32, ctx.xer);
	// bge cr6,0x82001040
	if (!ctx.cr6.lt) goto loc_82001040;
	// slwi r11,r28,2
	ctx.r11.u64 = uint64_t(uint32_t(ctx.r28.u32 << 2));
	// lwzx r10,r31,r11
	ctx.r10.u64 = PPC_LOAD_U32(ctx.r31.u32 + ctx.r11.u32);
	// add r29,r29,r10
	ctx.r29.u64 = ctx.r29.u64 + ctx.r10.u64;
	// xor r27,r27,r29
	ctx.r27.u64 = ctx.r27.u64 ^ ctx.r29.u64;
	// add r26,r26,r27
	ctx.r26.u64 = ctx.r26.u64 + ctx.r27.u64;
	// slwi r9,r29,3
	ctx.r9.u64 = uint64_t(uint32_t(ctx.r29.u32 << 3));
	// xor r25,r25,r9
	ctx.r25.u64 = ctx.r25.u64 ^ ctx.r9.u64;
	// stwx r27,r31,r11
	PPC_STORE_U32(ctx.r31.u32 + ctx.r11.u32, ctx.r27.u32);
	// lwz r8,0(r31)
	ctx.r8.u64 = PPC_LOAD_U32(ctx.r31.u32 + 0);
	// add r24,r24,r8
	ctx.r24.u64 = ctx.r24.u64 + ctx.r8.u64;
	// add r23,r23,r29
	ctx.r23.u64 = ctx.r23.u64 + ctx.r29.u64;
	// xor r22,r22,r23
	ctx.r22.u64 = ctx.r22.u64 ^ ctx.r23.u64;
	// add r21,r21,r22
	ctx.r21.u64 = ctx.r21.u64 + ctx.r22.u64;
	// xor r20,r20,r21
	ctx.r20.u64 = ctx.r20.u64 ^ ctx.r21.u64;
	// add r19,r19,r20
	ctx.r19.u64 = ctx.r19.u64 + ctx.r20.u64;
	// xor r18,r18,r19
	ctx.r18.u64 = ctx.r18.u64 ^ ctx.r19.u64;
	// add r17,r17,r18
	ctx.r17.u64 = ctx.r17.u64 + ctx.r18.u64;
	// xor r16,r16,r17
	ctx.r16.u64 = ctx.r16.u64 ^ ctx.r17.u64;
	// add r15,r15,r16
	ctx.r15.u64 = ctx.r15.u64 + ctx.r16.u64;
	// xor r14,r14,r15
	ctx.r14.u64 = ctx.r14.u64 ^ ctx.r15.u64;
	// clrlwi r7,r28,30
	ctx.r7.u64 = ctx.r28.u32 & 0x3;
	// cmplwi cr6,r7,3
	ctx.cr6.compare<uint32_t>(ctx.r7.u32, 3, ctx.xer);
	// bne cr6,0x82001000
	if (!ctx.cr6.eq) goto loc_82001000;
	// stw r29,80(r1)
	PPC_SP_STORE_U32(ctx.r1.u32 + 80, ctx.r29.u32);
	// stw r27,84(r1)
	PPC_SP_STORE_U32(ctx.r1.u32 + 84, ctx.r27.u32);
	// stw r26,88(r1)
	PPC_SP_STORE_U32(ctx.r1.u32 + 88, ctx.r26.u32);
	// addi r4,r1,80
	ctx.r4.s64 = ctx.r1.s64 + 80;
	// addi r3,r31,256
	ctx.r3.s64 = ctx.r31.s64 + 256;
	// bl 0x82000100
	ctx.lr = 0x82000FE8;
	sub_82000100(ctx, base);
	// lwz r6,256(r31)
	ctx.r6.u64 = PPC_LOAD_U32(ctx.r31.u32 + 256);
	// add r29,r29,r6
	ctx.r29.u64 = ctx.r29.u64 + ctx.r6.u64;
	// add r25,r25,r10
	ctx.r25.u64 = ctx.r25.u64 + ctx.r10.u64;
	// xor r24,r24,r9
	ctx.r24.u64 = ctx.r24.u64 ^ ctx.r9.u64;
	// add r14,r14,r6
	ctx.r14.u64 = ctx.r14.u64 + ctx.r6.u64;
loc_82001000:
	PPC_GUEST_BARRIER();
	// lwz r5,4(r31)
	ctx.r5.u64 = PPC_LOAD_U32(ctx.r31.u32 + 4);
	// add r26,r26,r5
	ctx.r26.u64 = ctx.r26.u64 + ctx.r5.u64;
	// stw r26,4(r31)
	PPC_STORE_U32(ctx.r31.u32 + 4, ctx.r26.u32);
	// lwz r5,4(r31)
	ctx.r5.u64 = PPC_LOAD_U32(ctx.r31.u32 + 4);
	// xor r25,r25,r5
	ctx.r25.u64 = ctx.r25.u64 ^ ctx.r5.u64;
	// cmplwi cr6,r28,5
	ctx.cr6.compare<uint32_t>(ctx.r28.u32, 5, ctx.xer);
	// blt cr6,0x82001030
	if (ctx.cr6.lt) goto loc_82001030;
	// add r23,r23,r14
	ctx.r23.u64 = ctx.r23.u64 + ctx.r14.u64;
	// stw r23,8(r31)
	PPC_STORE_U32(ctx.r31.u32 + 8, ctx.r23.u32);
loc_82001030:
	PPC_GUEST_BARRIER();
	// addi r28,r28,1
	ctx.r28.s64 = ctx.r28.s64 + 1;
	// b 0x82000f58
	goto loc_82000F58;
loc_82001040:
	PPC_GUEST_BARRIER();
	// stw r29,512(r31)
	PPC_STORE_U32(ctx.r31.u32 + 512, ctx.r29.u32);
	// stw r27,516(r31)
	PPC_STORE_U32(ctx.r31.u32 + 516, ctx.r27.u32);
	// stw r26,520(r31)
	PPC_STORE_U32(ctx.r31.u32 + 520, ctx.r26.u32);
	// stw r25,524(r31)
	PPC_STORE_U32(ctx.r31.u32 + 524, ctx.r25.u32);
	// stw r24,528(r31)
	PPC_STORE_U32(ctx.r31.u32 + 528, ctx.r24.u32);
	// stw r23,532(r31)
	PPC_STORE_U32(ctx.r31.u32 + 532, ctx.r23.u32);
	// stw r22,536(r31)
	PPC_STORE_U32(ctx.r31.u32 + 536, ctx.r22.u32);
	// stw r21,540(r31)
	PPC_STORE_U32(ctx.r31.u32 + 540, ctx.r21.u32);
	// stw r20,544(r31)
	PPC_STORE_U32(ctx.r31.u32 + 544, ctx.r20.u32);
	// stw r19,548(r31)
	PPC_STORE_U32(ctx.r31.u32 + 548, ctx.r19.u32);
	// stw r18,552(r31)
	PPC_STORE_U32(ctx.r31.u32 + 552, ctx.r18.u32);
	// stw r17,556(r31)
	PPC_STORE_U32(ctx.r31.u32 + 556, ctx.r17.u32);
	// stw r16,560(r31)
	PPC_STORE_U32(ctx.r31.u32 + 560, ctx.r16.u32);
	// stw r15,564(r31)
	PPC_STORE_U32(ctx.r31.u32 + 564, ctx.r15.u32);
	// stw r14,568(r31)
	PPC_STORE_U32(ctx.r31.u32 + 568, ctx.r14.u32);
	// add r3,r29,r27
	ctx.r3.u64 = ctx.r29.u64 + ctx.r27.u64;
	// add r3,r3,r26
	ctx.r3.u64 = ctx.r3.u64 + ctx.r26.u64;
	// add r3,r3,r25
	ctx.r3.u64 = ctx.r3.u64 + ctx.r25.u64;
	// add r3,r3,r24
	ctx.r3.u64 = ctx.r3.u64 + ctx.r24.u64;
	// add r3,r3,r14
	ctx.r3.u64 = ctx.r3.u64 + ctx.r14.u64;
	// addi r1,r1,144
	ctx.r1.s64 = ctx.r1.s64 + 144;
	// lwz r12,-8(r1)
	ctx.r12.u64 = PPC_SP_LOAD_U32(ctx.r1.u32 + -8);
	// mtlr r12
	ctx.lr = ctx.r12.u64;
	// blr 
	return;
}

__attribute__((alias("__imp__sub_82001100"))) PPC_WEAK_FUNC(sub_82001100);
PPC_FUNC_IMPL(__imp__sub_82001100) {
	PPC_FUNC_PROLOGUE();
	PPC_GUEST_ENTRY();
	PPCContext env{};
	PPCRegister temp{};
	uint32_t ea{};
	// mflr r12
	ctx.r12.u64 = ctx.lr;
	// stw r12,-8(r1)
	PPC_SP_STORE_U32(ctx.r1.u32 + -8, ctx.r12.u32);
	// stwu r1,-160(r1)
	ea = -160 + ctx.r1.u32;
	PPC_SP_STORE_U32(ea, ctx.r1.u32);
	ctx.r1.u32 = ea;
	// mr r31,r3
	ctx.r31.u64 = ctx.r3.u64;
	// mr r30,r4
	ctx.r30.u64 = ctx.r4.u64;
	// mr r14,r5
	ctx.r14.u64 = ctx.r5.u64;
	// addi r15,r14,1
	ctx.r15.s64 = ctx.r14.s64 + 1;
	// add r16,r15,r14
	ctx.r16.u64 = ctx.r15.u64 + ctx.r14.u64;
	// xor r17,r16,r15
	ctx.r17.u64 = ctx.r16.u64 ^ ctx.r15.u64;
	// add r18,r17,r16
	ctx.r18.u64 = ctx.r17.u64 + ctx.r16.u64;
	// xor r19,r18,r17
	ctx.r19.u64 = ctx.r18.u64 ^ ctx.r17.u64;
	// add r20,r19,r18
	ctx.r20.u64 = ctx.r19.u64 + ctx.r18.u64;
	// xor r21,r20,r19
	ctx.r21.u64 = ctx.r20.u64 ^ ctx.r19.u64;
	// add r22,r21,r20
	ctx.r22.u64 = ctx.r21.u64 + ctx.r20.u64;
	// xor r23,r22,r21
	ctx.r23.u64 = ctx.r22.u64 ^ ctx.r21.u64;
	// add r24,r23,r22
	ctx.r24.u64 = ctx.r23.u64 + ctx.r22.u64;
	// xor r25,r24,r23
	ctx.r25.u64 = ctx.r24.u64 ^ ctx.r23.u64;
	// add r26,r25,r24
	ctx.r26.u64 = ctx.r25.u64 + ctx.r24.u64;
	// xor r27,r26,r25
	ctx.r27.u64 = ctx.r26.u64 ^ ctx.r25.u64;
	// add r28,r27,r26
	ctx.r28.u64 = ctx.r27.u64 + ctx.r26.u64;
	// xor r29,r28,r27
	ctx.r29.u64 = ctx.r28.u64 ^ ctx.r27.u64;
	// stw r5,0(r30)
	PPC_STORE_U32(ctx.r30.u32 + 0, ctx.r5.u32);
	// bl 0x82001f00
	ctx.lr = 0x82001168;
	PPC_GUEST_SETJMP();
	env = ctx;
	temp.s64 = setjmp(*reinterpret_cast<jmp_buf*>(PPC_GB + ctx.r3.u32));
	if (temp.s64 != 0) ctx = env;
	ctx.r3 = temp;
	// cmpwi cr6,r3,0
	ctx.cr6.compare<int32_t>(ctx.r3.s32, 0, ctx.xer);
	// bne cr6,0x820011e0
	if (!ctx.cr6.eq) goto loc_820011E0;
	// addi r14,r14,100
	ctx.r14.s64 = ctx.r14.s64 + 100;
	// xor r15,r15,r14
	ctx.r15.u64 = ctx.r15.u64 ^ ctx.r14.u64;
	// add r16,r16,r15
	ctx.r16.u64 = ctx.r16.u64 + ctx.r15.u64;
	// xor r17,r17,r16
	ctx.r17.u64 = ctx.r17.u64 ^ ctx.r16.u64;
	// add r18,r18,r17
	ctx.r18.u64 = ctx.r18.u64 + ctx.r17.u64;
	// xor r19,r19,r18
	ctx.r19.u64 = ctx.r19.u64 ^ ctx.r18.u64;
	// add r20,r20,r19
	ctx.r20.u64 = ctx.r20.u64 + ctx.r19.u64;
	// xor r21,r21,r20
	ctx.r21.u64 = ctx.r21.u64 ^ ctx.r20.u64;
	// add r22,r22,r21
	ctx.r22.u64 = ctx.r22.u64 + ctx.r21.u64;
	// xor r23,r23,r22
	ctx.r23.u64 = ctx.r23.u64 ^ ctx.r22.u64;
	// add r24,r24,r23
	ctx.r24.u64 = ctx.r24.u64 + ctx.r23.u64;
	// xor r25,r25,r24
	ctx.r25.u64 = ctx.r25.u64 ^ ctx.r24.u64;
	// add r26,r26,r25
	ctx.r26.u64 = ctx.r26.u64 + ctx.r25.u64;
	// xor r27,r27,r26
	ctx.r27.u64 = ctx.r27.u64 ^ ctx.r26.u64;
	// add r28,r28,r27
	ctx.r28.u64 = ctx.r28.u64 + ctx.r27.u64;
	// xor r29,r29,r28
	ctx.r29.u64 = ctx.r29.u64 ^ ctx.r28.u64;
	// stw r29,12(r30)
	PPC_STORE_U32(ctx.r30.u32 + 12, ctx.r29.u32);
	// lwz r11,0(r30)
	ctx.r11.u64 = PPC_LOAD_U32(ctx.r30.u32 + 0);
	// addi r11,r11,1
	ctx.r11.s64 = ctx.r11.s64 + 1;
	// stw r11,0(r30)
	PPC_STORE_U32(ctx.r30.u32 + 0, ctx.r11.u32);
	// mr r3,r31
	ctx.r3.u64 = ctx.r31.u64;
	// li r4,7
	ctx.r4.s64 = 7;
	// bl 0x82000a00
	ctx.lr = 0x820011E0;
	sub_82000A00(ctx, base);
loc_820011E0:
	PPC_GUEST_BARRIER();
	// add r3,r3,r14
	ctx.r3.u64 = ctx.r3.u64 + ctx.r14.u64;
	// add r3,r3,r15
	ctx.r3.u64 = ctx.r3.u64 + ctx.r15.u64;
	// add r3,r3,r16
	ctx.r3.u64 = ctx.r3.u64 + ctx.r16.u64;
	// add r3,r3,r17
	ctx.r3.u64 = ctx.r3.u64 + ctx.r17.u64;
	// add r3,r3,r18
	ctx.r3.u64 = ctx.r3.u64 + ctx.r18.u64;
	// add r3,r3,r19
	ctx.r3.u64 = ctx.r3.u64 + ctx.r19.u64;
	// add r3,r3,r20
	ctx.r3.u64 = ctx.r3.u64 + ctx.r20.u64;
	// add r3,r3,r21
	ctx.r3.u64 = ctx.r3.u64 + ctx.r21.u64;
	// add r3,r3,r22
	ctx.r3.u64 = ctx.r3.u64 + ctx.r22.u64;
	// add r3,r3,r23
	ctx.r3.u64 = ctx.r3.u64 + ctx.r23.u64;
	// add r3,r3,r24
	ctx.r3.u64 = ctx.r3.u64 + ctx.r24.u64;
	// add r3,r3,r25
	ctx.r3.u64 = ctx.r3.u64 + ctx.r25.u64;
	// add r3,r3,r26
	ctx.r3.u64 = ctx.r3.u64 + ctx.r26.u64;
	// add r3,r3,r27
	ctx.r3.u64 = ctx.r3.u64 + ctx.r27.u64;
	// add r3,r3,r28
	ctx.r3.u64 = ctx.r3.u64 + ctx.r28.u64;
	// add r3,r3,r29
	ctx.r3.u64 = ctx.r3.u64 + ctx.r29.u64;
	// stw r14,16(r30)
	PPC_STORE_U32(ctx.r30.u32 + 16, ctx.r14.u32);
	// stw r21,20(r30)
	PPC_STORE_U32(ctx.r30.u32 + 20, ctx.r21.u32);
	// stw r29,24(r30)
	PPC_STORE_U32(ctx.r30.u32 + 24, ctx.r29.u32);
	// lwz r11,0(r30)
	ctx.r11.u64 = PPC_LOAD_U32(ctx.r30.u32 + 0);
	// add r3,r3,r11
	ctx.r3.u64 = ctx.r3.u64 + ctx.r11.u64;
	// stw r3,4(r30)
	PPC_STORE_U32(ctx.r30.u32 + 4, ctx.r3.u32);
	// addi r1,r1,160
	ctx.r1.s64 = ctx.r1.s64 + 160;
	// lwz r12,-8(r1)
	ctx.r12.u64 = PPC_SP_LOAD_U32(ctx.r1.u32 + -8);
	// mtlr r12
	ctx.lr = ctx.r12.u64;
	// blr 
	return;
}

