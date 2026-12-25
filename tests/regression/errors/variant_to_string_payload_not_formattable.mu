unit variant_to_string_payload_not_formattable;

struct Plain {
    int value;
}

variant Box<T> {
    None;
    Some T;
}

int main() {
    Box<Plain> value = Box<Plain>.Some(Plain(1));
    String text = f"{value}";
    return 0;
}
