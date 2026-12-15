unit readonly_ref_loop;
int main() {
    int[3] a = [1, 2, 3];
    const int[] rs = a;
    int sum = 0;
    for ref v in rs { sum += v; }
    return sum;
}
