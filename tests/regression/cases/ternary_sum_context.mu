unit ternary_sum_context;

use cstd.stdio;

// A target-typed expression propagates its expected type to the branches: the bare alternative
// of a sum resolves there (`Option<int> v = if c { Some(7) } else { None };`).
variant Option {
    Some int;
    None;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        bool yes = true;
        Option a = if yes { Option.Some(7) } else { Option.None };
        Option b = if yes { Option.None } else { Option.Some(9) };
        int sum = 0;
        match a {
            Option.Some(v): { sum += v; }
            Option.None: { sum += 100; }
        }
        match b {
            Option.Some(w): { sum += w; }
            Option.None: { sum += 1; }
        }
        printf(c"sum=%d\n", sum);
    }
    return 0;
}
