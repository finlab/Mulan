unit extern_call_safe_rejected;
extern int puts(const char* text);
int main() {
    puts(c"hi");
    return 0;
}
