unit std_concurrent_types;

use std.concurrent;

unsafe int live_items;

void item_up() {
    // SAFETY: test counter.
    unsafe { live_items += 1; }
}

int item_count() {
    // SAFETY: test counter.
    unsafe { return live_items; }
}

struct Item {
    public int value;
    public Item(int v) {
        value = v;
        item_up();
    }
    public Item(const ref Item other) {
        value = other.value;
        item_up();
    }
    public Item(move Item other) {
        value = other.value;
        other.value = -1;
        item_up();
    }
    public void operator=(const ref Item other) { value = other.value; }
    public void operator=(move Item other) { value = other.value; other.value = -1; }
    public ~Item() {
        // SAFETY: test counter.
        unsafe { live_items -= 1; }
    }
}

nocopy struct MoveValue {
    public int value;
    public MoveValue(int v) { value = v; }
    public MoveValue(move MoveValue other) { value = other.value; other.value = -1; }
    public void operator=(move MoveValue other) { value = other.value; other.value = -1; }
    public ~MoveValue() { }
}

int main() {
    // ConcurrentStack destroys queued elements when dropped.
    {
        ConcurrentStack<Item> stack = new ConcurrentStack<Item>();
        stack.push(Item(1));
        stack.push(Item(2));
        if item_count() != 2 { return 1; }
        Option<Item> top = stack.pop();
        if top.is_none() { return 2; }
        Item got = (move top).unwrap();
        if got.value != 2 or item_count() != 2 { return 3; }
    }
    if item_count() != 0 { return 4; }

    // ConcurrentMap destroys remaining values when dropped.
    {
        ConcurrentMap<int, Item> map = new ConcurrentMap<int, Item>();
        if not map.insert_new(1, Item(10)) { return 5; }
        if not map.insert_new(2, Item(20)) { return 6; }
        if map.length() != 2 or item_count() != 2 { return 7; }
        Option<Item> removed = map.remove(1);
        if removed.is_none() { return 8; }
        Item r = (move removed).unwrap();
        if r.value != 10 or item_count() != 2 { return 9; }
    }
    if item_count() != 0 { return 10; }

    // Move-only map values work through insert_new / remove / with.
    {
        ConcurrentMap<int, MoveValue> map = new ConcurrentMap<int, MoveValue>();
        if not map.insert_new(5, MoveValue(55)) { return 11; }
        int seen = map.with(5, lambda (const ref MoveValue v) => v.value).unwrap_or(0);
        if seen != 55 { return 12; }
        if map.insert_new(5, MoveValue(66)) { return 13; }
        Option<MoveValue> removed = map.remove(5);
        if removed.is_none() { return 14; }
        MoveValue mv = (move removed).unwrap();
        if mv.value != 55 { return 15; }
    }

    // Move-only stack element supports push/pop/with_top.
    {
        ConcurrentStack<MoveValue> stack = new ConcurrentStack<MoveValue>();
        stack.push(MoveValue(7));
        int top = stack.with_top(lambda (const ref MoveValue v) => v.value).unwrap_or(0);
        if top != 7 { return 16; }
        Option<MoveValue> popped = stack.pop();
        if popped.is_none() { return 17; }
        MoveValue mv = (move popped).unwrap();
        if mv.value != 7 { return 18; }
    }

    // Remove and reinsert across many keys exercises backward-shift deletion.
    {
        ConcurrentMap<int, int> map = ConcurrentMap<int, int>.with_seed(99ul);
        int i = 0;
        while i < 300 {
            if not map.insert_new(i, i * 3) { return 19; }
            i += 1;
        }
        i = 0;
        while i < 150 {
            if map.remove(i * 2).unwrap_or(-1) != i * 6 { return 20; }
            i += 1;
        }
        if map.length() != 150 { return 21; }
        i = 0;
        while i < 150 {
            if map.get(i * 2).is_some() { return 22; }
            if map.get(i * 2 + 1).unwrap_or(-1) != i * 6 + 3 { return 23; }
            i += 1;
        }
    }
    return 0;
}
