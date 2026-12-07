unit arrow_basic;

use cstd.stdio;

struct Node {
    Node* next;
    int v;
    int[3] arr;
}

struct Pair {
    int a;
    int b;
}

int sum_pair(Pair* p) {
    // SAFETY: callers pass a valid pointer to a live Pair.
    unsafe { return p->a + p->b; }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Pair p = Pair(a = 1, b = 2);
        Pair* q = &p;
        q->a = 10;
        q->b += 5;
        printf(c"%d %d\n", p.a, p.b);

        Node n2 = Node(next = null, v = 7, arr = {4, 5, 6});
        Node n1 = Node(next = &n2, v = 3, arr = {1, 2, 3});
        printf(c"%d %d %d\n", n1.next->v, n1.next->arr[1], (*n1.next).arr[2]);

        Node* np = &n1;
        np->v = np->v + 100;
        printf(c"%d %d\n", n1.v, sum_pair(q));
    }
    return 0;
}
