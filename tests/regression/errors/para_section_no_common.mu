unit para_section_no_common;

int main() {
    auto inferred = para {
        { 1 }
        { true }
    };
    int[2] targeted = para {
        { 1 }
        { true }
    };
    return 0;
}
