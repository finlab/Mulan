unit delegate_weak_struct_this; type Get = delegate () => int; struct S { int v; void f() { Get g = lambda [weak this] () => v; } } int main() { return 0; }
