unit box_copy_rejected;

// Box<T> is move-only (13 S13.2.R01.6): copying a Box is rejected.
int main() {
    Box<int> a = Box<int>(1);
    Box<int> b = a;
    return 0;
}
