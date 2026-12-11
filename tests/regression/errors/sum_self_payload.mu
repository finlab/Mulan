// A variant payload stored by value cannot be the variant itself.
unit sum_self_payload;

variant Holder {
    Holds Holder;
    None;
}

int main() { return 0; }
