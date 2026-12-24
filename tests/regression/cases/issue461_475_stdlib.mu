unit issue461_475_stdlib;

use cstd.stdio;
use std.string;
use std.vector;
use std.cursors;
use std.result;
use std.locale;
use std.locale.collate;
use std.unicode.collate;

int main() {
    // SAFETY: the test prints through C stdio.
    unsafe {
        {
            Vector<int> v = [1, 2, 3, 4, 5, 6];
            VectorItemsCursor<int> it = v.items();
            bool threw = false;
            try { int x = it.current(); } catch (IndexException e) { threw = true; }
            if not threw { return 1; }
        }
        {
            Vector<int> v = [1, 2, 3];
            VectorItemsMutCursor<int> m = v.items_mut();
            bool threw = false;
            try { v.push_back(9); } catch (BorrowConflictException e) { threw = true; }
            if not threw { return 2; }
            v[0] = 9;
            if v[0] != 9 { return 2; }
        }
        {
            Vector<int> v = [1, 2, 3, 4, 5];
            v.retain(lambda (const ref int x) => x == 2);
            if v.length() != 1 or v.capacity() != 1 { return 3; }
            v.push_back(7);
            if v.length() != 2 or v[1] != 7 { return 4; }
        }
        {
            StringBuilder b = StringBuilder();
            bool threw = false;
            try { b.append_char(233 as char); } catch (InvalidOperationException e) { threw = true; }
            if not threw { return 5; }
            b.append_char('A');
            if b.to_string() != "A" { return 6; }
        }
        {
            bool threw = false;
            try { String x = String.__format_int(5, 2, false, 0, false, false); }
            catch (InvalidOperationException e) { threw = true; }
            if not threw { return 7; }
            threw = false;
            try { String x = String.__pad("a", 4, ' ', 5); }
            catch (InvalidOperationException e) { threw = true; }
            if not threw { return 8; }
        }
        {
            Result<int, String> r = Err("bad");
            if r.unwrap_err() != "bad" { return 9; }
        }
        {
            Vector<String> v = Vector<String>();
            v.push_back("a");
            v.push_back("b");
            String joined = ",".join(v.items());
            if joined != "a,b" { return 10; }
        }
        {
            Locale sv = Locale.parse("sv-SE").unwrap();
            Locale und = Locale.invariant();
            if not sv.has_collation_tailoring() { return 11; }
            if und.has_collation_tailoring() { return 12; }
        }
        {
            int calls = 0;
            Vector<int> v = [1, 2, 3];
            SkipWhileRefCursor<int, VectorItemsCursor<int>> c = SkipWhileRefCursor<int, VectorItemsCursor<int>>(
                v.items(), lambda [ref calls] (const ref int x) => { calls += 1; return x < 10; });
            while c.next() { }
            int before = calls;
            if c.next() { return 13; }
            if calls != before { return 14; }
        }
        puts(c"issue 461-475 stdlib ok");
    }
    return 0;
}
