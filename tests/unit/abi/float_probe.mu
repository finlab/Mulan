unit float_probe;

struct F2 {
    float a;
    float b;
}

struct D2 {
    double a;
    double b;
}

struct DI {
    double d;
    long i;
}

struct ID {
    long i;
    double d;
}

struct F3 {
    float a;
    float b;
    float c;
}

struct S3 {
    long a;
    long b;
    long c;
}

extern float f2_sum(F2 v);
extern F2 f2_make(float a, float b);
extern double d2_sum(D2 v);
extern D2 d2_make(double a, double b);
extern double di_sum(DI v);
extern DI di_make(double d, long i);
extern double id_sum(ID v);
extern ID id_make(long i, double d);
extern float f3_sum(F3 v);
extern F3 f3_make(float a, float b, float c);
extern long s3_sum(S3 v);
extern S3 s3_make(long a, long b, long c);

int main() {
    // SAFETY: every call follows the C helper's contract.
    unsafe {
        F2 f = F2(1.5f, 2.5f);
        if f2_sum(f) != 4.0f { return 1; }
        F2 g = f2_make(3.0f, 4.0f);
        if g.a != 3.0f or g.b != 4.0f { return 2; }

        D2 d = D2(1.25, 2.75);
        if d2_sum(d) != 4.0 { return 3; }
        D2 e = d2_make(5.0, 6.0);
        if e.a != 5.0 or e.b != 6.0 { return 4; }

        DI di = DI(1.5, 7);
        if di_sum(di) != 8.5 { return 5; }
        DI dj = di_make(2.5, 9);
        if dj.d != 2.5 or dj.i != 9 { return 6; }

        ID id = ID(11, 3.5);
        if id_sum(id) != 14.5 { return 7; }
        ID ie = id_make(13, 4.5);
        if ie.i != 13 or ie.d != 4.5 { return 8; }

        F3 h = F3(1.0f, 2.0f, 3.0f);
        if f3_sum(h) != 6.0f { return 9; }
        F3 i = f3_make(4.0f, 5.0f, 6.0f);
        if i.a != 4.0f or i.b != 5.0f or i.c != 6.0f { return 10; }

        S3 s = S3(1, 2, 3);
        if s3_sum(s) != 6 { return 11; }
        S3 t = s3_make(4, 5, 6);
        if t.a != 4 or t.b != 5 or t.c != 6 { return 12; }
    }
    return 0;
}