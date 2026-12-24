unit promote_pointer_safe;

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
}

int main() {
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

    WP null_method = {};
    try {
        int value = null_method.get();
        if value >= 0 { return 6; }
    } catch (NullReferenceException e) {
    }
    WPA null_field = {};
    try {
        int value = null_field.v;
        if value >= 0 { return 7; }
    } catch (NullReferenceException e) {
    }

    // SAFETY: the driver only writes its status line through C stdio.
    unsafe {
        puts(c"promote pointer safe ok");
    }
    return 0;
}
