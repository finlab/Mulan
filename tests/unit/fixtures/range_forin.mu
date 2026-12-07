int main() {
    int sum = 0;
    for x in 1..4 { sum = sum + x; }
    if sum != 6 { return 1; }

    int closed = 0;
    for x in 1..=3 { closed = closed + x; }
    if closed != 6 { return 2; }

    int indexed = 0;
    for i, x in 1..4 { indexed = indexed + (i as int); }
    if indexed != 3 { return 4; }

    int moved = 0;
    for move x in 1..4 { moved = moved + x; }
    if moved != 6 { return 5; }

    int stepped = 0;
    for x in 0..6 step 2 { stepped = stepped + x; }
    if stepped != 6 { return 3; }

    // A range ending at the signed maximum must stop at the bound instead of
    // wrapping the induction variable after the last iteration.
    long last = 0;
    for x in 9223372036854775805L ..= 9223372036854775807L { last = x; }
    if last != 9223372036854775807L { return 6; }

    // A step that would cross the maximum stops before the overflowing update.
    long stepped_last = 0;
    for x in 9223372036854775805L ..= 9223372036854775807L step 2 {
        stepped_last = x;
    }
    if stepped_last != 9223372036854775807L { return 7; }

    // `continue` reaches the guarded step block too, so the loop must still end.
    long continued = 0;
    for i, x in 9223372036854775806L ..= 9223372036854775807L {
        continued = continued + (i as long);
        continue;
    }
    if continued != 1 { return 8; }
    return 0;
}