unit if_enum_member;

use cstd.stdio;

enum Color { Red, Green, Blue }
#if Color.Red == Color.Red {
const int R = 1;
}
#else {
const int R = 0;
}
#if Red != Color.Green {
const int G = 1;
}
#else {
const int G = 0;
}
#if Color.Red == Color.Blue {
const int B = 1;
}
#else {
const int B = 0;
}
int main() {
    // SAFETY: stdout only.
    unsafe { printf(c"R=%d G=%d B=%d\n", R, G, B); }
    return 0;
}
