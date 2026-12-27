unit unsafe_unit_null_init;

use cstd.stdio;

class Node {
private:
    int value;
public:
    public Node(int v) {
        value = v;
    }
    public int get() const {
        return value;
    }
}

unsafe byte* g_ptr = null;
unsafe Node g_obj = null;
unsafe int[] g_arr = null;
unsafe int[] g_empty = [];
unsafe int[] g_values = [1, 2, 3];
unsafe byte* g_paren = (null);

int main() {
    bool ok = false;
    // SAFETY: test globals are read only in their initialized empty state.
    unsafe {
        ok = g_ptr == null and g_obj == null and g_arr == null and
             g_empty.length() == 0 and g_paren == null;
        if g_values.length() != 3 { return 2; }
        if g_values[2] != 3 { return 3; }
    }
    if not ok {
        // SAFETY: stdout only.
        unsafe { puts(c"null init mismatch"); }
        return 1;
    }
    // SAFETY: stdout only.
    unsafe { puts(c"unsafe null init ok"); }
    return 0;
}
