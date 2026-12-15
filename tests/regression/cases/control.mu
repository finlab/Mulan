unit control;

use cstd.stdio;

void print_int(int v) {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        if v == 0 {
            putchar('0');
            return;
        }
        if v < 0 {
            putchar('-');
            v = -v;
        }
        int[20] digits = [];
        int i = 0;
        while v > 0 {
            digits[i] = v % 10;
            v /= 10;
            i += 1;
        }
        while i > 0 {
            i -= 1;
            putchar('0' + digits[i]);
        }
    }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        int score = 72;
        if score >= 90 {
            puts(c"grade A");
        } else if score >= 80 {
            puts(c"grade B");
        } else if score >= 70 {
            puts(c"grade C");
        } else {
            puts(c"grade F");
        }

        if score != 100 {
            puts(c"not perfect");
        }

        int n = 0;
        int sum = 0;
        while true {
            n += 1;
            if n % 2 == 0 {
                continue;
            }
            if n > 10 {
                break;
            }
            sum += n;
        }
        print_int(sum);
        putchar('\n');
        print_int(n);
        putchar('\n');

        int m = 100;
        int steps = 0;
        while m > 1 {
            m /= 2;
            steps += 1;
        }
        print_int(steps);
        putchar('\n');
        print_int(m);
        putchar('\n');

        for i in 0..5 {
            print_int(i);
            putchar(' ');
        }
        putchar('\n');

        for i in 0..3 {
            for j in 0..10 {
                if j == 2 {
                    break;
                }
                print_int(i * 10 + j);
                putchar(' ');
            }
        }
        putchar('\n');

        for i in 0..(3 * 3) {
            if i % 3 == 0 {
                continue;
            }
            print_int(i);
            putchar(' ');
        }
        putchar('\n');
    }
    return 0;
}