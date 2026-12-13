unit empty_struct_export;

struct Empty { }

export Empty make() noexcept {
    return {};
}

int main() {
    return 0;
}
