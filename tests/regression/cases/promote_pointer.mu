unit promote_pointer;

use cstd.stdio;

struct Inner {
    int v;
    int get() const { return v; }
    void set(int x) { v = x; }
}

struct WP {
    Inner* p;
    /// # Safety
    /// p points to a live Inner for the duration of every promoted access.
    unsafe promote *p;
}

struct WPA {
    Inner* p;
    /// # Safety
    /// p points to a live Inner for the duration of every promoted access.
    unsafe promote all *p;
    // Inside the wrapper the promoted names are not members; use the field path.
    int via_field() const {
        // SAFETY: the declaration asserts p is live for every access.
        unsafe { return p->get(); }
    }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio and owns its locals.
    unsafe {
        Inner inner = {};
        inner.v = 5;
        WP wp = { &inner };
        if wp.get() != 5 { return 1; }
        wp.set(6);
        if inner.v != 6 { return 2; }
        WPA wpa = { &inner };
        if wpa.v != 6 { return 3; }
        wpa.v = 7;
        if inner.v != 7 { return 4; }
        if wpa.get() != 7 { return 5; }
        if wpa.via_field() != 7 { return 8; }

        WP nullp = {};
        try {
            int value = nullp.get();
            if value >= 0 { return 6; }
        } catch (NullReferenceException e) {
        }
        WPA nullpa = {};
        try {
            int value = nullpa.v;
            if value >= 0 { return 7; }
        } catch (NullReferenceException e) {
        }
        puts(c"promote pointer ok");
    }
    return 0;
}