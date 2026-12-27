unit parallel_map_body_capture_not_sendable;

use std.fiber;

int main() {
    int[] data = new int[4];
    int[] items = [1, 2, 3];
    Result<int[], JoinError> res =
        parallel_map<int, int>(items, lambda [data] (int x) => data[0] + x);
    return 0;
}
