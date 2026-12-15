// A `const T[N]` array has read-only elements (S11.1.R02): writing a member through an element is an error.
unit const_arr_member_write;

struct P { public int x; }

int main() {
    const P[2] arr = [ P(1), P(2) ];
    arr[0].x = 99;
    return 0;
}
