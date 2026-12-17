unit extern_safe_fnptr;
type Cb = (int) => int;
struct Holder { Cb cb; }
extern Cb get_cb();
extern void take_cb(Cb cb);
extern void take_holder(Holder h);
export Cb export_cb() noexcept { return null; }
int main() { return 0; }
