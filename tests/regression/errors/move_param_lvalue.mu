unit move_param_lvalue;

class R { int v; R(int x) { v = x; } }

R take(move R a) { return move a; }

int main() {
    R s = new R(1);
    R r = take(s);
    return r.v - 1;
}
