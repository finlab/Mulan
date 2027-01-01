unit type_info_basic;

use cstd.stdio;

interface I { int get() const; }
interface J : I { int tag() const; }
class C : I, J {
    public int v;
    C(int x) { v = x; }
    int get() const { return v; }
    int tag() const { return v + 1; }
}
struct S { public int a; public long b; }
struct Wrap<T> { public T v; }

const type_info INT_INFO = typeof(int);

int check_generic<T>(T x) {
    if typeof(T) != typeof(int) { return 1; }
    if typeof(x) != typeof(int) { return 2; }
    return 0;
}

int main() {
    type_info si = typeof(S);
    if si.name() != "S" { return 1; }
    if si.size() != sizeof(S) or si.align() != alignof(S) { return 2; }
    if si.id() == 0 { return 3; }
    if si != typeof(S) or si == typeof(C) { return 4; }
    if INT_INFO.name() != "int" or INT_INFO.size() != 4 or INT_INFO.align() != 4 {
        return 5;
    }
    type_info pi = typeof(int*);
    if pi.name() != "int*" or pi.size() != sizeof(void*) { return 6; }
    J j = new C(7);
    I i = j;
    if j.type_info() != typeof(C) or i.type_info() != typeof(C) { return 7; }
    if typeof(i).name() != "I" or typeof(j).name() != "J" { return 8; }
    I none = null;
    type_info nt = none.type_info();
    if nt.name() != "null" or nt.id() != 0 or nt.size() != 0 or nt.align() != 1 {
        return 9;
    }
    Wrap<int> w = Wrap<int>(v = 9);
    if typeof(w).name() != "Wrap<int>" { return 10; }
    if check_generic(1) != 0 { return 11; }
    type_info* tp = &si;
    I* ip = &i;
    // SAFETY: test local pointers are valid for their stack values.
    unsafe {
        if tp->name() != "S" or tp->id() != si.id() { return 12; }
        if ip->type_info() != typeof(C) { return 13; }
    }
    // SAFETY: test driver writes to stdout through C stdio.
    unsafe { puts(c"type info ok"); }
    return 0;
}
