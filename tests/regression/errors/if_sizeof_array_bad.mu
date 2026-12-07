unit if_sizeof_array_bad;

// Invalid array extents and arrays of incomplete aggregates are directive errors.
#if sizeof(int[0]) == 0 {
    int zero;
}

#if sizeof(int[2][]) == 0 {
    int bad_dynamic_position;
}

struct A { B x; }
struct B { int y; }

#if sizeof(A[2]) == 0 {
    int forward_by_value;
}

int main() { return 0; }