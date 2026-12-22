use std.datetime;

int main() {
    DateTime d = DateTime.from_ymd_hms(2026, 12, 22, 10, 30, 0);
    return (d.year() - 2026) as int;
}
