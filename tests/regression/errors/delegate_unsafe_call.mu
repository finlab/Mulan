unit delegate_unsafe_call;

type F = unsafe delegate (int) => int;

int call(F f) {
    return f(1);
}

int main() {
    return 0;
}
