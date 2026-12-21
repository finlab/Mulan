// generic_inference_target_contradiction — one type parameter occurs twice in the return
// pattern, but the target type supplies two different concrete types.
unit generic_inference_target_contradiction;

struct Pair<A, B> {
    A a;
    B b;
    Pair() { }
}

Pair<U, U> same_both<U>() {
    return Pair<U, U>();
}

int main() {
    Pair<long, String> p = same_both();
    return 0;
}
