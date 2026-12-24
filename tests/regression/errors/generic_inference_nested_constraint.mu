// generic_inference_nested_constraint — a nested generic call's constraint is checked
// against the final substituted type argument, not the tentative target binding.
unit generic_inference_nested_constraint;

interface IShow {
    int show();
}

T make_show<T>() where T: IShow {
    throw InvalidOperationException();
}

U choose<U>(U a, U b) {
    return b;
}

int main() {
    int r = choose(make_show(), 1);
    return r;
}
