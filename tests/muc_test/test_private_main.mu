private unit test_private_main;

// A private unit that also carries a user `main`; `muc test` must still run its tests.
int main() { return 0; }

public void test_priv_void() { }

public int test_priv_int() { return 0; }
