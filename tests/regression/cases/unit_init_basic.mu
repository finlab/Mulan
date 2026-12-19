unit unit_init_basic;

use cstd.stdio;

const int LIMIT = 3;

enum Color { Red, Green }

const Color PICK = Color.Green;
const String TEXT = "hello";
const byte* NIL = null;

type Op = (int, int) => int;

int add(int a, int b) { return a + b; }

const Op ADD = add;

unsafe int counter = 4;
unsafe String label = String.from_bytes([111 as byte, 107 as byte]).unwrap();

int main() {
    // SAFETY: the test driver only writes to stdout and owns these globals.
    unsafe {
        if LIMIT != 3 { return 1; }
        if PICK != Color.Green { return 2; }
        if TEXT.length() != 5 { return 3; }
        if TEXT[0] != 104 as byte { return 4; }
        if NIL != null { return 5; }
        if ADD(2, 5) != 7 { return 6; }
        counter += 2;
        counter++;
        if counter != 7 { return 7; }
        if label.length() != 2 or label[0] != 111 as byte { return 8; }
        ref int r = counter;
        r += 1;
        if counter != 8 { return 9; }
        puts(c"unit init basic ok");
    }
    return 0;
}
