unit issue260_int_range_no_else;

int classify(int v) {
    return match v {
        0..=10: 1;
    };
}

int main() {
    return classify(5);
}
