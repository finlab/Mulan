unit if_predicate_unknown_type;

#if is_pod(Unknown) {
    const int A = 1;
}
#else {
    const int A = 2;
}

int main() { return A; }
