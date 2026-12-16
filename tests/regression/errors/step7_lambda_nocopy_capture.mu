unit step7_lambda_nocopy_capture;

nocopy nomove struct O { int v; }
type F = delegate () => int;

int main() {
    O o = {1};
    F f = lambda [o] () => o.v;
    return f();
}
