use std.string;

int main() {
    String s = "aé中";
    int r = 0;
    r = r + s.codepoint_at(0) - 97;
    r = r + s.codepoint_at(1) - 233;
    r = r + s.codepoint_at(2) - 20013;
    try {
        int missing = s.codepoint_at(3);
        r = 100;
    } catch (IndexException e) {
        r = r + 1;
    }
    return r - 1;
}
