use std.string;

int main() {
    String a = "ab";
    String b = "cd";
    String c = a.concat(b);
    return (c.length() as int) - 4
         + (c[0] as int) - 97
         + (c[3] as int) - 100;
}
