unit issue261_addr_of_moved;

int main() {
    int[2] a = {1, 2};
    int[2] b = move a;
    int* p = &a[0];
    return b[0];
}
