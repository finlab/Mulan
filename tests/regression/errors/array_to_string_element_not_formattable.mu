unit array_to_string_element_not_formattable;

struct Plain {
    int value;
}

int main() {
    Plain[2] values = [Plain(1), Plain(2)];
    String text = f"{values}";
    return 0;
}
