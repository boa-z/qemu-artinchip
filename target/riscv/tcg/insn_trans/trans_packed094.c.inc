/* SPDX-License-Identifier: GPL-2.0-or-later */

static bool gen_p094_pair_arith(DisasContext *ctx, arg_r *args,
                               void (*op)(TCGv_i64, TCGv_i64, TCGv_i64))
{
    if (get_ol(ctx) != MXL_RV32 || ((args->rd | args->rs1 | args->rs2) & 1)) {
        return false;
    }

    TCGv_i64 result = tcg_temp_new_i64();
    TCGv_i64 src1 = get_gpr_pair(ctx, args->rs1);
    TCGv_i64 src2 = get_gpr_pair(ctx, args->rs2);

    op(result, src1, src2);
    gen_set_gpr_pair(ctx, args->rd, result);
    return true;
}

static bool trans_p094_add64(DisasContext *ctx, arg_p094_add64 *args)
{
    return gen_p094_pair_arith(ctx, args, tcg_gen_add_i64);
}

static bool trans_p094_sub64(DisasContext *ctx, arg_p094_sub64 *args)
{
    return gen_p094_pair_arith(ctx, args, tcg_gen_sub_i64);
}

static bool gen_p094_multiply(DisasContext *ctx, arg_r *args,
                              bool is_signed, bool accumulate)
{
    if (get_ol(ctx) != MXL_RV32 || (args->rd & 1)) {
        return false;
    }

    DisasExtend ext = is_signed ? EXT_SIGN : EXT_ZERO;
    TCGv src1 = get_gpr(ctx, args->rs1, ext);
    TCGv src2 = get_gpr(ctx, args->rs2, ext);
    TCGv_i64 wide1 = tcg_temp_new_i64();
    TCGv_i64 wide2 = tcg_temp_new_i64();
    TCGv_i64 result = tcg_temp_new_i64();

    if (is_signed) {
        tcg_gen_ext_tl_i64(wide1, src1);
        tcg_gen_ext_tl_i64(wide2, src2);
    } else {
        tcg_gen_extu_tl_i64(wide1, src1);
        tcg_gen_extu_tl_i64(wide2, src2);
    }
    tcg_gen_mul_i64(result, wide1, wide2);
    if (accumulate) {
        tcg_gen_add_i64(result, result, get_gpr_pair(ctx, args->rd));
    }
    gen_set_gpr_pair(ctx, args->rd, result);
    return true;
}

static bool trans_p094_mulr64(DisasContext *ctx, arg_p094_mulr64 *args)
{
    return gen_p094_multiply(ctx, args, false, false);
}

static bool trans_p094_mulsr64(DisasContext *ctx, arg_p094_mulsr64 *args)
{
    return gen_p094_multiply(ctx, args, true, false);
}

static bool trans_p094_umar64(DisasContext *ctx, arg_p094_umar64 *args)
{
    return gen_p094_multiply(ctx, args, false, true);
}

static bool trans_p094_smar64(DisasContext *ctx, arg_p094_smar64 *args)
{
    return gen_p094_multiply(ctx, args, true, true);
}

static bool trans_p094_wexti(DisasContext *ctx, arg_p094_wexti *args)
{
    if (get_ol(ctx) != MXL_RV32 || (args->rs1 & 1)) {
        return false;
    }

    TCGv_i64 value = get_gpr_pair(ctx, args->rs1);
    TCGv_i64 shifted = tcg_temp_new_i64();
    TCGv dest = dest_gpr(ctx, args->rd);

    tcg_gen_shri_i64(shifted, value, args->shamt);
    tcg_gen_trunc_i64_tl(dest, shifted);
    gen_set_gpr(ctx, args->rd, dest);
    return true;
}

static bool trans_p094_insb(DisasContext *ctx, arg_p094_insb *args)
{
    TCGv source = get_gpr(ctx, args->rs1, EXT_NONE);
    TCGv previous = get_gpr(ctx, args->rd, EXT_NONE);
    TCGv dest = dest_gpr(ctx, args->rd);

    tcg_gen_deposit_tl(dest, previous, source, args->shamt * 8, 8);
    gen_set_gpr(ctx, args->rd, dest);
    return true;
}

static bool trans_p094_swap8(DisasContext *ctx, arg_p094_swap8 *args)
{
    TCGv src = get_gpr(ctx, args->rs1, EXT_NONE);
    TCGv low = tcg_temp_new();
    TCGv high = tcg_temp_new();
    TCGv dest = dest_gpr(ctx, args->rd);

    tcg_gen_andi_tl(low, src, 0x00ff00ff);
    tcg_gen_shli_tl(low, low, 8);
    tcg_gen_shri_tl(high, src, 8);
    tcg_gen_andi_tl(high, high, 0x00ff00ff);
    tcg_gen_or_tl(dest, low, high);
    gen_set_gpr(ctx, args->rd, dest);
    return true;
}

static bool trans_p094_minw(DisasContext *ctx, arg_p094_minw *args)
{
    return gen_arith(ctx, args, EXT_SIGN, tcg_gen_smin_tl, NULL);
}

static bool trans_p094_maxw(DisasContext *ctx, arg_p094_maxw *args)
{
    return gen_arith(ctx, args, EXT_SIGN, tcg_gen_smax_tl, NULL);
}

static bool gen_p094_pack(DisasContext *ctx, arg_r *args, bool top)
{
    TCGv src1 = get_gpr(ctx, args->rs1, EXT_NONE);
    TCGv src2 = get_gpr(ctx, args->rs2, EXT_NONE);
    TCGv dest = dest_gpr(ctx, args->rd);
    TCGv upper = tcg_temp_new();

    tcg_gen_extract_tl(upper, src1, top ? 16 : 0, 16);
    tcg_gen_deposit_tl(dest, src2, upper, 16, 16);
    gen_set_gpr(ctx, args->rd, dest);
    return true;
}

static bool trans_p094_pkbb16(DisasContext *ctx, arg_p094_pkbb16 *args)
{
    return gen_p094_pack(ctx, args, false);
}

static bool trans_p094_pktb16(DisasContext *ctx, arg_p094_pktb16 *args)
{
    return gen_p094_pack(ctx, args, true);
}
