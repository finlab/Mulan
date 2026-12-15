unit move_param_lambda;

class R { int v; R(int x) { v = x; } }

int main() {
    auto callback = lambda (move R a) => 0;
    return callback(new R(1));
}
