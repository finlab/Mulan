// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use cstd.math as cm;

// std.math — scalar math and constants with IEEE result semantics.
// See spec/lib_spec/math-api.md.
//
// `abs`/`min`/`max`/`clamp` and the predicates are Mulan implementations; the rest wraps
// libm (`cstd.math`) with C details removed: no errno, no out pointers (frexp/modf/remquo
// return named result structs). Each function has two same-named generic forms,
// `where T: double` and `where T: float`, so call sites read as float/double overloads
// while inference works through nested calls. Domain errors and poles return IEEE NaN /
// +-inf and never throw.

public const double PI = 3.141592653589793;
public const double E = 2.718281828459045;
public const double TAU = 6.283185307179586;
public const double SQRT_2 = 1.4142135623730951;

// +inf and quiet NaN are runtime values: constant expressions reject division by zero.
public double infinity() { return 1.0 / 0.0; }
public double nan() { return 0.0 / 0.0; }

public bool is_nan<T>(T x) where T: double { return x != x; }
public bool is_nan<T>(T x) where T: float { return x != x; }

public bool is_finite<T>(T x) where T: double { return x - x == 0.0; }
public bool is_finite<T>(T x) where T: float { return x - x == 0.0f; }

public bool is_inf<T>(T x) where T: double { return x == x and not is_finite(x); }
public bool is_inf<T>(T x) where T: float { return x == x and not is_finite(x); }

// Exact |x|; -0.0 normalizes to +0.0 via +0.0; NaN passes through unchanged.
public T abs<T>(T x) where T: double {
    if x < 0.0 { return -x; }
    return x + 0.0;
}

public T abs<T>(T x) where T: float {
    if x < 0.0f { return -x; }
    return x + 0.0f;
}

// minNum semantics: a NaN operand yields the other operand; equal values (including
// -0.0 / +0.0) return the first argument.
public T min<T>(T a, T b) where T: double {
    if a != a { return b; }
    if b != b { return a; }
    if b < a { return b; }
    return a;
}

public T min<T>(T a, T b) where T: float {
    if a != a { return b; }
    if b != b { return a; }
    if b < a { return b; }
    return a;
}

public T max<T>(T a, T b) where T: double {
    if a != a { return b; }
    if b != b { return a; }
    if b > a { return b; }
    return a;
}

public T max<T>(T a, T b) where T: float {
    if a != a { return b; }
    if b != b { return a; }
    if b > a { return b; }
    return a;
}

public T clamp<T>(T x, T lo, T hi) where T: double {
    if lo != lo or hi != hi or lo > hi { throw InvalidOperationException(); }
    if x < lo { return lo; }
    if x > hi { return hi; }
    return x;
}

public T clamp<T>(T x, T lo, T hi) where T: float {
    if lo != lo or hi != hi or lo > hi { throw InvalidOperationException(); }
    if x < lo { return lo; }
    if x > hi { return hi; }
    return x;
}

// --- sqrt / cbrt / pow / hypot ------------------------------------------------

public T sqrt<T>(T x) where T: double {
    // SAFETY: libm sqrt on a scalar argument has no memory hazards.
    unsafe { return cm.sqrt(x); }
}
public T sqrt<T>(T x) where T: float {
    // SAFETY: libm sqrtf on a scalar argument has no memory hazards.
    unsafe { return cm.sqrtf(x); }
}

public T cbrt<T>(T x) where T: double {
    // SAFETY: libm cbrt on a scalar argument has no memory hazards.
    unsafe { return cm.cbrt(x); }
}
public T cbrt<T>(T x) where T: float {
    // SAFETY: libm cbrtf on a scalar argument has no memory hazards.
    unsafe { return cm.cbrtf(x); }
}

public T pow<T>(T x, T y) where T: double {
    // SAFETY: libm pow on scalar arguments has no memory hazards.
    unsafe { return cm.pow(x, y); }
}
public T pow<T>(T x, T y) where T: float {
    // SAFETY: libm powf on scalar arguments has no memory hazards.
    unsafe { return cm.powf(x, y); }
}

public T hypot<T>(T x, T y) where T: double {
    // SAFETY: libm hypot on scalar arguments has no memory hazards.
    unsafe { return cm.hypot(x, y); }
}
public T hypot<T>(T x, T y) where T: float {
    // SAFETY: libm hypotf on scalar arguments has no memory hazards.
    unsafe { return cm.hypotf(x, y); }
}

// --- exp / log ----------------------------------------------------------------

public T exp<T>(T x) where T: double {
    // SAFETY: libm exp on a scalar argument has no memory hazards.
    unsafe { return cm.exp(x); }
}
public T exp<T>(T x) where T: float {
    // SAFETY: libm expf on a scalar argument has no memory hazards.
    unsafe { return cm.expf(x); }
}

public T exp2<T>(T x) where T: double {
    // SAFETY: libm exp2 on a scalar argument has no memory hazards.
    unsafe { return cm.exp2(x); }
}
public T exp2<T>(T x) where T: float {
    // SAFETY: libm exp2f on a scalar argument has no memory hazards.
    unsafe { return cm.exp2f(x); }
}

public T expm1<T>(T x) where T: double {
    // SAFETY: libm expm1 on a scalar argument has no memory hazards.
    unsafe { return cm.expm1(x); }
}
public T expm1<T>(T x) where T: float {
    // SAFETY: libm expm1f on a scalar argument has no memory hazards.
    unsafe { return cm.expm1f(x); }
}

public T log<T>(T x) where T: double {
    // SAFETY: libm log on a scalar argument has no memory hazards.
    unsafe { return cm.log(x); }
}
public T log<T>(T x) where T: float {
    // SAFETY: libm logf on a scalar argument has no memory hazards.
    unsafe { return cm.logf(x); }
}

public T log2<T>(T x) where T: double {
    // SAFETY: libm log2 on a scalar argument has no memory hazards.
    unsafe { return cm.log2(x); }
}
public T log2<T>(T x) where T: float {
    // SAFETY: libm log2f on a scalar argument has no memory hazards.
    unsafe { return cm.log2f(x); }
}

public T log10<T>(T x) where T: double {
    // SAFETY: libm log10 on a scalar argument has no memory hazards.
    unsafe { return cm.log10(x); }
}
public T log10<T>(T x) where T: float {
    // SAFETY: libm log10f on a scalar argument has no memory hazards.
    unsafe { return cm.log10f(x); }
}

public T log1p<T>(T x) where T: double {
    // SAFETY: libm log1p on a scalar argument has no memory hazards.
    unsafe { return cm.log1p(x); }
}
public T log1p<T>(T x) where T: float {
    // SAFETY: libm log1pf on a scalar argument has no memory hazards.
    unsafe { return cm.log1pf(x); }
}

// --- trigonometric / hyperbolic -----------------------------------------------

public T sin<T>(T x) where T: double {
    // SAFETY: libm sin on a scalar argument has no memory hazards.
    unsafe { return cm.sin(x); }
}
public T sin<T>(T x) where T: float {
    // SAFETY: libm sinf on a scalar argument has no memory hazards.
    unsafe { return cm.sinf(x); }
}

public T cos<T>(T x) where T: double {
    // SAFETY: libm cos on a scalar argument has no memory hazards.
    unsafe { return cm.cos(x); }
}
public T cos<T>(T x) where T: float {
    // SAFETY: libm cosf on a scalar argument has no memory hazards.
    unsafe { return cm.cosf(x); }
}

public T tan<T>(T x) where T: double {
    // SAFETY: libm tan on a scalar argument has no memory hazards.
    unsafe { return cm.tan(x); }
}
public T tan<T>(T x) where T: float {
    // SAFETY: libm tanf on a scalar argument has no memory hazards.
    unsafe { return cm.tanf(x); }
}

public T asin<T>(T x) where T: double {
    // SAFETY: libm asin on a scalar argument has no memory hazards.
    unsafe { return cm.asin(x); }
}
public T asin<T>(T x) where T: float {
    // SAFETY: libm asinf on a scalar argument has no memory hazards.
    unsafe { return cm.asinf(x); }
}

public T acos<T>(T x) where T: double {
    // SAFETY: libm acos on a scalar argument has no memory hazards.
    unsafe { return cm.acos(x); }
}
public T acos<T>(T x) where T: float {
    // SAFETY: libm acosf on a scalar argument has no memory hazards.
    unsafe { return cm.acosf(x); }
}

public T atan<T>(T x) where T: double {
    // SAFETY: libm atan on a scalar argument has no memory hazards.
    unsafe { return cm.atan(x); }
}
public T atan<T>(T x) where T: float {
    // SAFETY: libm atanf on a scalar argument has no memory hazards.
    unsafe { return cm.atanf(x); }
}

public T atan2<T>(T y, T x) where T: double {
    // SAFETY: libm atan2 on scalar arguments has no memory hazards.
    unsafe { return cm.atan2(y, x); }
}
public T atan2<T>(T y, T x) where T: float {
    // SAFETY: libm atan2f on scalar arguments has no memory hazards.
    unsafe { return cm.atan2f(y, x); }
}

public T sinh<T>(T x) where T: double {
    // SAFETY: libm sinh on a scalar argument has no memory hazards.
    unsafe { return cm.sinh(x); }
}
public T sinh<T>(T x) where T: float {
    // SAFETY: libm sinhf on a scalar argument has no memory hazards.
    unsafe { return cm.sinhf(x); }
}

public T cosh<T>(T x) where T: double {
    // SAFETY: libm cosh on a scalar argument has no memory hazards.
    unsafe { return cm.cosh(x); }
}
public T cosh<T>(T x) where T: float {
    // SAFETY: libm coshf on a scalar argument has no memory hazards.
    unsafe { return cm.coshf(x); }
}

public T tanh<T>(T x) where T: double {
    // SAFETY: libm tanh on a scalar argument has no memory hazards.
    unsafe { return cm.tanh(x); }
}
public T tanh<T>(T x) where T: float {
    // SAFETY: libm tanhf on a scalar argument has no memory hazards.
    unsafe { return cm.tanhf(x); }
}

public T asinh<T>(T x) where T: double {
    // SAFETY: libm asinh on a scalar argument has no memory hazards.
    unsafe { return cm.asinh(x); }
}
public T asinh<T>(T x) where T: float {
    // SAFETY: libm asinhf on a scalar argument has no memory hazards.
    unsafe { return cm.asinhf(x); }
}

public T acosh<T>(T x) where T: double {
    // SAFETY: libm acosh on a scalar argument has no memory hazards.
    unsafe { return cm.acosh(x); }
}
public T acosh<T>(T x) where T: float {
    // SAFETY: libm acoshf on a scalar argument has no memory hazards.
    unsafe { return cm.acoshf(x); }
}

public T atanh<T>(T x) where T: double {
    // SAFETY: libm atanh on a scalar argument has no memory hazards.
    unsafe { return cm.atanh(x); }
}
public T atanh<T>(T x) where T: float {
    // SAFETY: libm atanhf on a scalar argument has no memory hazards.
    unsafe { return cm.atanhf(x); }
}

// --- rounding -----------------------------------------------------------------

public T floor<T>(T x) where T: double {
    // SAFETY: libm floor on a scalar argument has no memory hazards.
    unsafe { return cm.floor(x); }
}
public T floor<T>(T x) where T: float {
    // SAFETY: libm floorf on a scalar argument has no memory hazards.
    unsafe { return cm.floorf(x); }
}

public T ceil<T>(T x) where T: double {
    // SAFETY: libm ceil on a scalar argument has no memory hazards.
    unsafe { return cm.ceil(x); }
}
public T ceil<T>(T x) where T: float {
    // SAFETY: libm ceilf on a scalar argument has no memory hazards.
    unsafe { return cm.ceilf(x); }
}

public T trunc<T>(T x) where T: double {
    // SAFETY: libm trunc on a scalar argument has no memory hazards.
    unsafe { return cm.trunc(x); }
}
public T trunc<T>(T x) where T: float {
    // SAFETY: libm truncf on a scalar argument has no memory hazards.
    unsafe { return cm.truncf(x); }
}

// round is half away from zero.
public T round<T>(T x) where T: double {
    // SAFETY: libm round on a scalar argument has no memory hazards.
    unsafe { return cm.round(x); }
}
public T round<T>(T x) where T: float {
    // SAFETY: libm roundf on a scalar argument has no memory hazards.
    unsafe { return cm.roundf(x); }
}

// --- combining / decomposition ------------------------------------------------

public T fmod<T>(T x, T y) where T: double {
    // SAFETY: libm fmod on scalar arguments has no memory hazards.
    unsafe { return cm.fmod(x, y); }
}
public T fmod<T>(T x, T y) where T: float {
    // SAFETY: libm fmodf on scalar arguments has no memory hazards.
    unsafe { return cm.fmodf(x, y); }
}

public T remainder<T>(T x, T y) where T: double {
    // SAFETY: libm remainder on scalar arguments has no memory hazards.
    unsafe { return cm.remainder(x, y); }
}
public T remainder<T>(T x, T y) where T: float {
    // SAFETY: libm remainderf on scalar arguments has no memory hazards.
    unsafe { return cm.remainderf(x, y); }
}

public T copysign<T>(T x, T y) where T: double {
    // SAFETY: libm copysign on scalar arguments has no memory hazards.
    unsafe { return cm.copysign(x, y); }
}
public T copysign<T>(T x, T y) where T: float {
    // SAFETY: libm copysignf on scalar arguments has no memory hazards.
    unsafe { return cm.copysignf(x, y); }
}

public T nextafter<T>(T x, T y) where T: double {
    // SAFETY: libm nextafter on scalar arguments has no memory hazards.
    unsafe { return cm.nextafter(x, y); }
}
public T nextafter<T>(T x, T y) where T: float {
    // SAFETY: libm nextafterf on scalar arguments has no memory hazards.
    unsafe { return cm.nextafterf(x, y); }
}

public T fma<T>(T a, T b, T c) where T: double {
    // SAFETY: libm fma on scalar arguments has no memory hazards.
    unsafe { return cm.fma(a, b, c); }
}
public T fma<T>(T a, T b, T c) where T: float {
    // SAFETY: libm fmaf on scalar arguments has no memory hazards.
    unsafe { return cm.fmaf(a, b, c); }
}

public T ldexp<T>(T x, int exponent) where T: double {
    // SAFETY: libm ldexp on scalar arguments has no memory hazards.
    unsafe { return cm.ldexp(x, exponent); }
}
public T ldexp<T>(T x, int exponent) where T: float {
    // SAFETY: libm ldexpf on scalar arguments has no memory hazards.
    unsafe { return cm.ldexpf(x, exponent); }
}

// --- multi-value results (out pointers become named result structs) ------------

public struct FrexpResult<T> {
    public T fraction;
    public int exponent;
}

public struct ModfResult<T> {
    public T fraction;
    public T integral;
}

public struct RemquoResult<T> {
    public T remainder;
    public int quotient;
}

public FrexpResult<T> frexp<T>(T x) where T: double {
    int exponent = 0;
    T fraction = 0.0;
    // SAFETY: frexp writes one int through the valid local pointer.
    unsafe { fraction = cm.frexp(x, &exponent); }
    FrexpResult<T> result = { fraction, exponent };
    return result;
}

public FrexpResult<T> frexp<T>(T x) where T: float {
    int exponent = 0;
    T fraction = 0.0f;
    // SAFETY: frexpf writes one int through the valid local pointer.
    unsafe { fraction = cm.frexpf(x, &exponent); }
    FrexpResult<T> result = { fraction, exponent };
    return result;
}

public ModfResult<T> modf<T>(T x) where T: double {
    T integral = 0.0;
    T fraction = 0.0;
    // SAFETY: modf writes one double through the valid local pointer.
    unsafe { fraction = cm.modf(x, &integral); }
    ModfResult<T> result = { fraction, integral };
    return result;
}

public ModfResult<T> modf<T>(T x) where T: float {
    T integral = 0.0f;
    T fraction = 0.0f;
    // SAFETY: modff writes one float through the valid local pointer.
    unsafe { fraction = cm.modff(x, &integral); }
    ModfResult<T> result = { fraction, integral };
    return result;
}

public RemquoResult<T> remquo<T>(T x, T y) where T: double {
    int quotient = 0;
    T rem = 0.0;
    // SAFETY: remquo writes one int through the valid local pointer.
    unsafe { rem = cm.remquo(x, y, &quotient); }
    RemquoResult<T> result = { rem, quotient };
    return result;
}

public RemquoResult<T> remquo<T>(T x, T y) where T: float {
    int quotient = 0;
    T rem = 0.0f;
    // SAFETY: remquof writes one int through the valid local pointer.
    unsafe { rem = cm.remquof(x, y, &quotient); }
    RemquoResult<T> result = { rem, quotient };
    return result;
}
