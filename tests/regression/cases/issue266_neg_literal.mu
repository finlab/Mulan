unit issue266_neg_literal;

int main() {
    char a = -1;
    char b = -127;
    char c = -128;
    short s = -32768;
    if a != -1 { return 1; }
    if b != -127 { return 2; }
    if c != -128 { return 3; }
    if s != -32768 { return 4; }
    return 0;
}
