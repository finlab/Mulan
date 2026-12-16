unit step7_for_move_variant;
use cstd.stdio;

variant O { None; Some int[]; }

int main() {
    // SAFETY: test driver writes only its own array.
    unsafe {
        O[] arr = new O[2];
        arr[0] = Some(new int[2]);
        arr[1] = None;
        int seen = 0;
        for move o in arr { seen += 1; }
        if seen != 2 { return 1; }
        match arr[0] {
            Some(_): { return 2; }
            None: { }
        }
        match arr[1] {
            Some(_): { return 3; }
            None: { }
        }
    }
    return 0;
}
