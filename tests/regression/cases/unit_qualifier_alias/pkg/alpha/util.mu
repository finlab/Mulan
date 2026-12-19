public unit;

public const int LIMIT = 7;

public struct Point {
    public int x;
    public int y;
}

public struct Box<T> {
    public T value;
}

public int add(int a, int b) { return a + b; }

internal int secret() { return 42; }
