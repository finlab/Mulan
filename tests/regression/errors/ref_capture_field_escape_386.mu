unit ref_capture_field_escape_386;
type Fn = delegate () => int;
struct Holder { Fn f; }
int main() {
    Holder h = { f = null };
    { int x = 42; h.f = lambda [ref x] () => x; }
    return h.f();
}
