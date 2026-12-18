unit para_ref_capture;

// S16.1.R06.2 / R06.6: a `para` section cannot capture a ref binding.
void work(ref int x) {
    para { { int y = x; } }
}

int main() {
    int v = 1;
    work(v);
    return v;
}
