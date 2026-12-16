unit block_missing_semicolon_mid;

int main() {
    int a = 0;
    {
        a = 3 b = 4
    }
    return a;
}
