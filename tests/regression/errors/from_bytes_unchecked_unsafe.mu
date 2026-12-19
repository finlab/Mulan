unit from_bytes_unchecked_unsafe;

int main() {
    byte[] bytes = [65 as byte];
    String s = String.from_bytes_unchecked(bytes);
    return s.length() as int;
}
