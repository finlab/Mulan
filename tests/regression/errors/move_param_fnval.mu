unit move_param_fnval;

class R { int v; R(int x) { v = x; } }

R take(move R a) { return move a; }

int main() {
    auto callback = take;
    return 0;
}
