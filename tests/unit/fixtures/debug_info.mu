unit debug_info;

struct Point { int x; int y; }

variant Pick { Some int; None; }

int apply((int) => int f, int x) {
    return f(x);
}


int muc_dbg_pick(Point muc_dbg_p, int* muc_dbg_q) {
    int muc_dbg_total = muc_dbg_p.x + muc_dbg_p.y;
    // SAFETY: muc_dbg_q points at a live int owned by the caller.
    unsafe { muc_dbg_total = muc_dbg_total + *muc_dbg_q; }
    return muc_dbg_total;
}

int main() {
    int v = 3;
    Point pt = {1, 2};
    Pick pick = Pick.Some(3);
    int selected = match pick { Pick.Some(n): n; Pick.None: 0; };
    return muc_dbg_pick(pt, &v) - 6 + selected - 3;
}