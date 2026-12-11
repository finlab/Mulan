// A union member must be a POD that needs no lifecycle; a dynamic array is not.
unit union_slice_field;

union U {
    int i;
    int[] xs;
}

int main() { return 0; }
