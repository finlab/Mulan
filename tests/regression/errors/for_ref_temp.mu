// for_ref_temp — a borrowed for-in requires an addressable sequence; a function result is
// a hidden temporary and would silently discard writes (S05.2.R04.8).
unit for_ref_temp;

int[] make() {
    return new int[2];
}

int main() {
    for ref x in make() {
        x = 1;
    }
    return 0;
}
