unit empty_struct_mem;

use std.mem;

struct Empty { }

int main() {
    Empty* one = new_object<Empty>();
    if one == null { return 1; }
    delete_object<Empty>(one);

    Empty* many = new_object_array<Empty>(3);
    if many == null { return 2; }
    delete_object_array<Empty>(many, 3);

    if new_object_array<Empty>(0) != null { return 3; }
    delete_object_array<Empty>(null, 0);

    // SAFETY: raw storage calls are paired below and never dereferenced as a buffer.
    unsafe {
        Empty* raw = alloc_object<Empty>();
        if raw == null { return 4; }
        construct_at<Empty>(raw);
        destroy_at<Empty>(raw);
        free_object<Empty>(raw);

        Empty* raw_array = alloc_object_array<Empty>(2);
        if raw_array == null { return 5; }
        free_object_array<Empty>(raw_array, 2);
        free_object_array<Empty>(null, 0);
    }
    return 0;
}
