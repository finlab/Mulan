unit issue260_guarded_int_no_else;

int main() {
    int v = 100;
    bool cond = true;
    int r = match v {
        0 if cond: 1;
    };
    return r;
}
