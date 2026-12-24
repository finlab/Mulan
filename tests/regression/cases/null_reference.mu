unit null_reference;

use cstd.stdio;

// Calling a method, reading a field, or writing a field through a null class
// handle throws `NullReferenceException`; a null interface value throws on the
// dynamic call too. A non-null handle takes the normal path.

class Dog {
    int age;
    Dog() { age = 0; }

    void bark() {
        // SAFETY: the test driver only writes to stdout through C stdio.
        unsafe { puts(c"bark"); }
    }

    int get_age() {
        return age;
    }
}

interface Speaker {
    void speak();
}

class Cat : Speaker {
    int lives;
    Cat() { lives = 9; }

    void speak() {
        // SAFETY: the test driver only writes to stdout through C stdio.
        unsafe { puts(c"meow"); }
    }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Dog d = null;
        if d == null { puts(c"handle is null"); } else { puts(c"handle is not null"); }

        int caught = 0;
        try {
            d.bark();
        } catch (NullReferenceException e) {
            caught += 1;
            puts(c"call caught");
        }
        try {
            int a = d.get_age();
            printf(c"no throw %d\n", a);
            return 1;
        } catch (NullReferenceException e) {
            caught += 1;
            puts(c"read caught");
        }
        try {
            d.age = 3;
        } catch (NullReferenceException e) {
            caught += 1;
            puts(c"write caught");
        }

        Speaker s = null;
        try {
            s.speak();
        } catch (NullReferenceException e) {
            caught += 1;
            puts(c"interface caught");
        }

        Dog real = new Dog();
        real.age = 4;
        real.bark();
        int age = real.get_age();
        Speaker cat = new Cat();
        cat.speak();
        puts(c"normal path ok");

        if caught != 4 { puts(c"wrong catch count"); return 2; }
        if age != 4 { puts(c"wrong age"); return 3; }
    }
    return 0;
}

