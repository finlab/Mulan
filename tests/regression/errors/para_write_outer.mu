unit para_write_outer;

// S16.1.R06.2: `para` captures are by value, so a section cannot assign to an enclosing
// local (that would be an implicit borrow of the caller's frame).
int main() {
    int x = 0;
    para { { x = 1; } }
    return x;
}
