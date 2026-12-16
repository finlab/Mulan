unit fstring_width_overflow;

int main() {
    String s = f"{1:9999999999}";
    return 0;
}
