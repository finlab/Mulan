// infer_common_type — recursive expression type inference: binary common numeric type,
// conditional/match common type, field/index chains, and nested generic arguments.
unit infer_common_type;

use cstd.stdio;
use std.math;

struct Point {
    double x;
    double y;
}

int main() {
    // Binary common numeric type; the old lhs-only guess inferred int for `1 + 2.0`.
    double root = sqrt(1 + 2.0);
    if abs(root - 1.7320508075688772) > 1e-12 { return 1; }
    int i = 1;
    double mixed = max(0.0, i + 2.0);
    if mixed != 3.0 { return 2; }

    // Conditional branches take their common type.
    double c = if i < 2 { 1.5 } else { 2 };
    if c != 1.5 { return 3; }
    double cond_value = if i < 2 { 1.5 } else { 2 };
    double cg = max(0.0, cond_value);
    if cg != 1.5 { return 4; }

    // Match-expression arms take their common type.
    double mv = max(0.0, match i { 1: 1.5; else: 2; });
    if mv != 1.5 { return 5; }

    // Field and index chains as generic arguments.
    double[2] arr = [1.5, 2.5];
    Point p = Point(x = 1.5, y = 2.5);
    double fld = max(0.0, p.x);
    double idx = max(0.0, arr[i]);
    if fld != 1.5 or idx != 2.5 { return 6; }

    // Nested float calls keep inferring through max/min/sqrt.
    float nf = sqrt(abs(max(0.0f, min(4.0f, 2.5f))));
    if abs(nf - 1.5811388f) > 1e-5f { return 7; }

    // A nested generic call inside a compound argument resolves its concrete return type
    // through the candidate bindings before the binary operator sees it.
    double inner = sqrt(abs(-1.5) + 1.0);
    if abs(inner - 1.5811388300841898) > 1e-12 { return 8; }

    // SAFETY: the regression driver writes to stdout through C stdio.
    unsafe { puts(c"infer common type ok"); }
    return 0;
}
