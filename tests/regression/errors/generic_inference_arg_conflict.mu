// generic_inference_arg_conflict — two arguments bind the same type parameter to
// different types.
unit generic_inference_arg_conflict;

T choose<T>(T a, T b) {
    return a;
}

int main() {
    choose(1, 2.5);
    return 0;
}
