unit value_blocks_dtor;

nocopy struct Resource {
    int v;
    int* drops;
    Resource(int x, int* d) { v = x; drops = d; }
    Resource(move Resource other) { v = other.v; drops = other.drops; other.v = -1; other.drops = null; }
    void operator=(move Resource other) { v = other.v; drops = other.drops; other.v = -1; other.drops = null; }
    ~Resource() {
        // SAFETY: drops points at a live caller local when non-null.
        unsafe {
            if drops != null {
                *drops = *drops + 1;
            }
        }
    }
}

int main() {
    int drops = 0;
    {
        // SAFETY: no unsafe operation; value-form destructor test only.
        Resource out = unsafe {
            Resource tmp = Resource(3, &drops);
            move tmp;
        };
        if out.v != 3 { return 1; }
        if drops != 0 { return 2; }
    }
    if drops != 1 { return 10 + drops; }
    return 0;
}
