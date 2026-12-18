private unit test_private_embed;

const byte[4] DATA = embed("private_blob.bin");

public void test_private_embed_bytes() {
    if DATA.length() != 4 or DATA[0] != 1 { return; }
}
