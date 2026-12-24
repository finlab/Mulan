// std_math_core — std.math float/double API, IEEE results, result structs.
unit std_math_core;

use cstd.stdio;
use std.math;

bool close(double a, double b) {
    return abs(a - b) < 1e-12;
}

bool close32(float a, float b) {
    return abs(a - b) < 1e-5f;
}

int main() {
    // Constants.
    if PI != 3.141592653589793 or E != 2.718281828459045 { return 1; }
    if TAU != 6.283185307179586 or SQRT_2 != 1.4142135623730951 { return 2; }
    if not close(SQRT_2 * SQRT_2, 2.0) { return 3; }

    // Infinity / NaN / predicates.
    double inf = infinity();
    double qnan = nan();
    if not is_inf(inf) or is_finite(inf) or is_nan(inf) { return 4; }
    if not is_inf(-inf) or is_inf(0.0) { return 5; }
    if not is_nan(qnan) or is_finite(qnan) or is_inf(qnan) { return 6; }
    if not is_finite(1.0) or not is_finite(-0.0) { return 7; }
    if not is_nan(nan()) or is_nan(1.0) { return 8; }
    float finf = 1.0f / 0.0f;
    float fnan = 0.0f / 0.0f;
    if not is_inf(finf) or not is_nan(fnan) or not is_finite(1.5f) { return 9; }
    if is_nan(finf) or is_inf(fnan) or is_finite(fnan) { return 10; }

    // abs: signs, -0.0 normalization, NaN passthrough.
    if abs(-3.5) != 3.5 or abs(3.5) != 3.5 { return 11; }
    if abs(-0.0) != 0.0 or copysign(1.0, abs(-0.0)) < 0.0 { return 12; }
    if not is_nan(abs(qnan)) { return 13; }
    if abs(-2.5f) != 2.5f or copysign(1.0f, abs(-0.0f)) < 0.0f { return 14; }

    // min / max: minNum NaN handling; equal values return the first argument.
    if min(2.0, 3.0) != 2.0 or max(2.0, 3.0) != 3.0 { return 15; }
    if min(qnan, 2.0) != 2.0 or min(2.0, qnan) != 2.0 { return 16; }
    if max(qnan, 2.0) != 2.0 or max(2.0, qnan) != 2.0 { return 17; }
    if not is_nan(min(qnan, qnan)) or not is_nan(max(qnan, qnan)) { return 18; }
    if copysign(1.0, min(-0.0, 0.0)) > 0.0 or copysign(1.0, max(0.0, -0.0)) < 0.0 {
        return 19;
    }
    if min(2.0f, 3.0f) != 2.0f or max(fnan, 2.0f) != 2.0f { return 20; }

    // clamp.
    if clamp(5.0, 0.0, 3.0) != 3.0 or clamp(-1.0, 0.0, 3.0) != 0.0 { return 21; }
    if clamp(1.5, 0.0, 3.0) != 1.5 { return 22; }
    if not is_nan(clamp(qnan, 0.0, 3.0)) { return 23; }
    if clamp(2.0f, 0.0f, 1.0f) != 1.0f { return 24; }
    int rejected = 0;
    try { clamp(1.0, 2.0, 0.0); } catch (InvalidOperationException e) { rejected += 1; }
    try { clamp(1.0, qnan, 0.0); } catch (InvalidOperationException e) { rejected += 1; }
    try { clamp(1.0f, 2.0f, 0.0f); } catch (InvalidOperationException e) { rejected += 1; }
    if rejected != 3 { return 25; }

    // Roots and powers.
    if sqrt(16.0) != 4.0 or sqrt(16.0f) != 4.0f { return 26; }
    if not is_nan(sqrt(-1.0)) { return 27; }
    if not close(cbrt(27.0), 3.0) or not close(cbrt(-8.0), -2.0) or not close32(cbrt(27.0f), 3.0f) {
        return 28;
    }
    if pow(2.0, 10.0) != 1024.0 or pow(2.0f, 5.0f) != 32.0f { return 29; }
    if hypot(3.0, 4.0) != 5.0 or hypot(3.0f, 4.0f) != 5.0f { return 30; }

    // exp / log families.
    if exp(0.0) != 1.0 or not close(exp(1.0), E) { return 31; }
    if exp2(10.0) != 1024.0 or expm1(0.0) != 0.0 { return 32; }
    if not close(log(E), 1.0) or log(1.0) != 0.0 { return 33; }
    if not is_inf(log(0.0)) or not is_nan(log(-1.0)) { return 34; }
    if log2(8.0) != 3.0 or log10(1000.0) != 3.0 or log1p(0.0) != 0.0 { return 35; }
    if log2(8.0f) != 3.0f or not close32(exp(0.0f), 1.0f) { return 36; }

    // Trig / hyperbolic (sampled, tolerance-based).
    if sin(0.0) != 0.0 or cos(0.0) != 1.0 or tan(0.0) != 0.0 { return 37; }
    if not close(sin(PI / 2.0), 1.0) or not close(cos(PI), -1.0) { return 38; }
    if not close(asin(1.0), PI / 2.0) or acos(1.0) != 0.0 { return 39; }
    if not close(atan(1.0), PI / 4.0) or not close(atan2(1.0, 1.0), PI / 4.0) { return 40; }
    if sinh(0.0) != 0.0 or cosh(0.0) != 1.0 or tanh(0.0) != 0.0 { return 41; }
    if asinh(0.0) != 0.0 or acosh(1.0) != 0.0 or atanh(0.0) != 0.0 { return 42; }
    if sin(0.0f) != 0.0f or not close32(cos(0.0f), 1.0f) { return 43; }
    if not close32(atan2(1.0f, 1.0f), PI as float / 4.0f) { return 44; }
    if not is_nan(asin(2.0)) or not is_nan(acosh(0.5)) { return 45; }

    // Rounding.
    if floor(2.7) != 2.0 or floor(-2.7) != -3.0 { return 46; }
    if ceil(2.3) != 3.0 or ceil(-2.3) != -2.0 { return 47; }
    if trunc(2.7) != 2.0 or trunc(-2.7) != -2.0 { return 48; }
    if round(2.5) != 3.0 or round(-2.5) != -3.0 or round(2.4) != 2.0 { return 49; }
    if floor(2.7f) != 2.0f or round(2.5f) != 3.0f { return 50; }

    // Combining.
    if fmod(7.5, 2.0) != 1.5 or fmod(-7.5, 2.0) != -1.5 { return 51; }
    if remainder(17.0, 5.0) != 2.0 or remainder(7.5, 2.0) != -0.5 { return 52; }
    if fmod(7.5f, 2.0f) != 1.5f or remainder(17.0f, 5.0f) != 2.0f { return 53; }
    if copysign(1.0, -0.0) != -1.0 or copysign(-1.0, 2.0) != 1.0 { return 54; }
    if not (nextafter(1.0, 2.0) > 1.0) or not (nextafter(1.0, 0.0) < 1.0) { return 55; }
    if not (nextafter(1.0f, 2.0f) > 1.0f) { return 56; }
    if fma(2.0, 3.0, 4.0) != 10.0 or fma(2.0f, 3.0f, 4.0f) != 10.0f { return 57; }
    if ldexp(0.5, 4) != 8.0 or ldexp(1.0, -1) != 0.5 { return 58; }
    if ldexp(0.5f, 4) != 8.0f { return 59; }

    // Multi-value results.
    FrexpResult<double> fr = frexp(8.0);
    if fr.fraction != 0.5 or fr.exponent != 4 { return 60; }
    FrexpResult<double> fz = frexp(0.0);
    if fz.fraction != 0.0 or fz.exponent != 0 { return 61; }
    FrexpResult<float> frf = frexp(8.0f);
    if frf.fraction != 0.5f or frf.exponent != 4 { return 62; }

    ModfResult<double> mf = modf(-3.75);
    if mf.fraction != -0.75 or mf.integral != -3.0 { return 63; }
    ModfResult<float> mff = modf(3.5f);
    if mff.fraction != 0.5f or mff.integral != 3.0f { return 64; }

    RemquoResult<double> rq = remquo(17.0, 5.0);
    if rq.remainder != 2.0 or rq.quotient != 3 { return 65; }
    RemquoResult<double> rqn = remquo(-17.0, 5.0);
    if rqn.remainder != -2.0 or rqn.quotient != -3 { return 66; }
    RemquoResult<float> rqf = remquo(17.0f, 5.0f);
    if rqf.remainder != 2.0f or rqf.quotient != 3 { return 67; }

    // SAFETY: the regression driver writes to stdout through C stdio.
    unsafe { puts(c"std math core ok"); }
    return 0;
}
