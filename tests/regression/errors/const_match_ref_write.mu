unit const_match_ref_write;
variant W { A int; B; }
int main() {
    const W w = W.A(1);
    match w {
        W.A(ref x): { x += 1; }
        W.B: { }
    }
    return 0;
}
