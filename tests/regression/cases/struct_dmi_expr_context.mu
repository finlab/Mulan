unit struct_dmi_expr_context;

use cstd.stdio;

// Aggregate initializers with omitted const default member initializers must work outside
// declarations too: as call arguments, return values, and assignment sources. Default
// initializers may read earlier fields through `this`, so the literal's self pointer must
// be bound only after the destination slot is initialized.
struct Config {
    public const int base = 1;
    public const int next = base + 1;
    public const int twice_next = this.next * 2;
}

struct Options {
    public const bool readable = false;
    public const bool writable = false;
    public const isize buffer_size = 8192;
}

int config_sum(Config c) {
    return c.base + c.next + c.twice_next;
}

int options_code(Options o) {
    int readable = if o.readable { 1 } else { 0 };
    int writable = if o.writable { 1 } else { 0 };
    int bits = readable * 100000 + writable * 20000;
    return bits + (o.buffer_size as int);
}

Config make_config(int base) {
    return { base = base };
}

Options make_options() {
    return {};
}

int main() {
    int r1 = config_sum({});                    // 1 + 2 + 4
    int r2 = config_sum({ base = 5 });          // 5 + 6 + 12
    int r3 = config_sum(Config());              // default construction as an argument
    Config c = make_config(9);                  // 9 + 10 + 20
    int r4 = c.base + c.next + c.twice_next;
    int r5 = options_code(make_options());      // all defaults: 8192
    int r6 = options_code({ readable = true }); // 100000 + 8192
    Options o = { writable = true };
    o = { writable = true, buffer_size = 0 };   // assignment with omissions
    int r7 = options_code(o);                   // 20000
    // SAFETY: the test driver only writes stdout through C stdio.
    unsafe {
        printf(c"%d %d %d %d %d %d %d\n", r1, r2, r3, r4, r5, r6, r7);
    }
    return 0;
}
