unit iface_nested_self;

use std.option;
use std.result;

// `Error` is no longer an exception root; users may name a Result error type `Error`.
struct Error {}

interface INested {
    Option<Self> maybe();
    Result<Self, Error> result();
    Self* ptr();
    Self[] list();
    (Self) => int fn();
    Self clone();
    Option<Self> default_maybe() { return Some(this.clone()); }
}

class C : INested {
    int v;
    C(int x) { v = x; }
    public Option<C> maybe() { return Some(this); }
    public Result<C, Error> result() { return Ok(this); }
    public C* ptr() { return null; }
    public C[] list() { return null; }
    public (C) => int fn() { return null; }
    public C clone() { return new C(v); }
}

int main() {
    C c = new C(11);
    Option<C> m = c.maybe();
    if m.unwrap().v != 11 { return 1; }
    Result<C, Error> r = c.result();
    if r.unwrap().v != 11 { return 2; }
    if c.ptr() != null { return 3; }
    C[] xs = c.list();
    if xs != null { return 4; }
    if c.fn() != null { return 5; }
    if c.clone().v != 11 { return 6; }
    Option<C> d = c.default_maybe();
    if d.unwrap().v != 11 { return 7; }
    return 0;
}
