unit range_type_mismatch;

int main() {
    for i in 0..(3 as uint) {
        return i as int;
    }
    return 0;
}
