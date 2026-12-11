// A directive sees only declarations written before it.
unit if_user_const_later;

#if LATER == 1 {
    const int A = 1;
}

const int LATER = 1;

int main() { return 0; }
