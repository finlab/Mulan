int size_of(String s) {
    return s.length() as int;
}

int main() {
    String a = "hello";
    String b = "";
    int empty = if b.is_empty() { 1 } else { 0 };
    int not_empty = if not a.is_empty() { 1 } else { 0 };
    return size_of(a) - 5 + empty + not_empty - 2;
}
