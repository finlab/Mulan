unit match_move;

use cstd.stdio;

variant Option {
    Some int[];
    None;
}

isize payload(Option o) {
    return match move o {
        Option.Some(x): x.length();
        Option.None: 0;
    };
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        isize n = 3;
        Option first = Option.Some(new int[n]);
        if payload(first) != 3 {
            puts(c"payload");
            return 1;
        }

        Option second = Option.None;
        if payload(second) != 0 {
            puts(c"none");
            return 2;
        }

        Option third = Option.Some(new int[n]);
        isize seen = 0;
        match move third {
            Option.Some(x): { seen = x.length(); }
            Option.None: { }
        }
        if seen != 3 {
            puts(c"statement");
            return 3;
        }

        puts(c"match move ok");
    }
    return 0;
}
