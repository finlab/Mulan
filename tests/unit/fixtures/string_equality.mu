int main() {
    String a = "hi";
    String b = "hi";
    String c = "ho";
    if (a == b) == false { return 1; }
    if a != b { return 2; }
    if a == c { return 3; }
    if (a != c) == false { return 4; }
    String d = "x";
    d += "y";
    if d != "xy" { return 5; }
    if ("apple" < "banana") == false { return 6; }
    if ("banana" > "apple") == false { return 7; }
    if ("apple" <= "apple") == false { return 8; }
    if "banana" < "apple" { return 9; }
    return 0;
}