unit callable_ref_mutconst;

type Bumper = (ref int) => void;

int main() {
    Bumper f = lambda (ref int x) => { x += 1; };
    const int value = 3;
    f(value);
    return 0;
}
