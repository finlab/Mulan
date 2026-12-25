unit pointer_nonvoid_to_string;

int main() {
    int value = 1;
    int* pointer = &value;
    String text = f"{pointer}";
    return 0;
}
