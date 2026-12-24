int main() {
    String s = "abc";
    int ok = 0;
    try {
        byte b = s[1];
        ok = (b as int) - 98;
    } catch (IndexException e) {
        return 1;
    }
    try {
        byte c = s[5];
        ok = 99;
    } catch (IndexException e) {
        ok = ok + 2;
    }
    // SAFETY: index 0 is within the string, so the unchecked read cannot fail.
    unsafe {
        if s.at(0) != (97 as byte) { return 3; }
    }
    return ok - 2;
}
