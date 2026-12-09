int main() {
    int base = 1;
    int[2] results = para {
        { base + 1 }
        { base + 2 }
    };
    return results[0] + results[1] - 5;
}
