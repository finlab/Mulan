// index_uint — an unsigned index still needs an explicit conversion to isize even when the
// widths match (S02.2.R04.2).
unit index_uint;

int main() {
    int[2] a = {1, 2};
    uint i = 0;
    return a[i];
}
