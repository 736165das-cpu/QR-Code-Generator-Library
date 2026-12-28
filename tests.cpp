// g++ -std=c++17 -O2 tests.cpp -o tests && ./tests
#include "qr.hpp"
using namespace hiranqrlib;
using std::string;

static int failed = 0;
static void check(bool ok, const char* what) {
    if (!ok) { failed++; std::printf("FAIL: %s\n", what); }
}
template <class F> static bool throws(F f) {
    try { f(); } catch (const std::exception&) { return true; }
    return false;
}

int main() {
    const string bn = "\xE0\xA6\xAC\xE0\xA6\xBE\xE0\xA6\x82\xE0\xA6\xB2\xE0\xA6\xBE";
    check(detail::needsUtf8Eci(bn), "ECI for Bengali");
    check(!detail::needsUtf8Eci("hello"), "no ECI for ASCII");
    check(!detail::needsUtf8Eci("\xFF\xFE"), "no ECI for binary");
    check(QrCode(bn, MEDIUM).size >= 21, "Bengali QR");
    check(makeRmqr(bn).width > 0, "Bengali rMQR");
    check(makeMicroQr("12345").width > 0, "Micro QR");

    Options o;
    o.name = bn;
    check(throws([&] { qrPngBytes("x", o); }), "unsupported name rejected");
    o.name = string(200, 'W');
    check(throws([&] { qrPngBytes("x", o); }), "long name rejected");
    o.name = "Hiran Das";
    check(!throws([&] { qrPngBytes("x", o); }), "normal name accepted");
    check(saveQr("x", "test_label.png").ok, "write label");
    Options p;
    p.nameFile = "test_label.png";
    check(!throws([&] { qrPngBytes("x", p); }), "picture name without logo");
    std::remove("test_label.png");
    FrameOptions f;
    f.text = bn;
    check(throws([&] { frameQrPngBytes("x", f); }), "unsupported canvas text rejected");

    check(emailText("a#b@example.com") == "mailto:a%23b@example.com", "email encoding");
    for (const char* e : {"abc", "@x.com", "a@", "a@@x.com", "a b@x.com", "a@x", "a@x..com"})
        check(throws([&] { emailText(e); }), e);
    check(phoneText("*123#") == "tel:*123%23", "# in phone");
    check(throws([] { phoneText("12+3"); }), "+ only at start");

    std::printf(failed ? "%d test(s) failed\n" : "All tests passed\n", failed);
    return failed != 0;
}
