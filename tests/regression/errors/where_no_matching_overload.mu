unit where_no_matching_overload;

interface IA { int a(); }
struct S { int x; }

int pick<T>(T value) where T: IA { return 1; }

int main() {
    S s = {1};
    return pick(s);
}
