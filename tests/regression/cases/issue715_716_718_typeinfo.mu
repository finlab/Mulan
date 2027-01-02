unit issue715_716_718_typeinfo;
use cstd.stdio;
interface I { int g() const; }
interface IG<T> { T g() const; }
#if is_pod(type_info) { const int P = 1; }
#if union_member_safe(type_info) { const int U = 1; }
#if packed_safe(type_info) { const int K = 1; }
packed struct Pk { byte b; type_info t; }
union Un { type_info t; long l; }
int main() {
    if sizeof(I) != 3 * sizeof(int*) { return 1; }
    if sizeof(IG<int>) != 3 * sizeof(int*) { return 2; }
    type_info t = typeof(null);
    type_info d = type_info();
    if t != d { return 3; }
    if t.id() != 0 { return 4; }
    if P + U + K != 3 { return 5; }
    // SAFETY: print.
    unsafe { puts(c"issue715-718 ok"); }
    return 0;
}
