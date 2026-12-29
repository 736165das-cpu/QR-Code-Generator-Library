# Hiran's QR Code Generator Library

A single-header C++17 library for QR Code, Micro QR, rMQR and Frame style QR. It writes PNG and SVG and needs no external libraries.

## Features

- QR Code versions 1-40, error correction L / M / Q / H
- Micro QR (M1-M4) and Rectangular Micro QR (rMQR)
- Frame style QR with a picture or word in the middle
- Custom foreground and background colors
- Center logo: a letter or your own PNG
- "Created by" name under the QR
- Ready-made text for WiFi, contact, phone, SMS, email and location
- Long data split into up to 16 linked QR codes
- PNG, SVG, in-memory PNG and console output
- UTF-8 text (ECI) in QR and rMQR

## Quick start

Copy `qr.hpp` into your project.

```cpp
#include "qr.hpp"
using namespace hiranqrlib;

int main() {
    Result r = saveQr("https://example.com", "qr.png");
    if (!r) std::puts(r.error.c_str());
}
```

Compile:

    g++ -std=c++17 -O2 app.cpp -o app

The examples below go inside `main()`.

## Colors

The foreground must be clearly darker than the background, otherwise an error is returned.

```cpp
Options o;
o.fg = {0, 51, 153};     // dark blue
o.bg = {255, 250, 230};  // cream
saveQr("Hello", "color.png", o);
```

## Logo and name

A center logo automatically uses error correction HIGH.

```cpp
Options o;
o.name = "Hiran Das";  // shown under the QR
o.logo = true;         // letter logo: "H"
saveQr("https://example.com", "letter_logo.png", o);

o.logoFile = "logo.png";  // your own PNG as the logo
saveQr("https://example.com", "image_logo.png", o);
```

`name` accepts A-Z, 0-9, space, `.`, `-` and `/`. For other scripts, use a PNG picture of the label:

```cpp
Options o;
o.nameFile = "name.png";  // leave o.name empty
saveQr("Hello", "picture_name.png", o);
```

## Error correction

```cpp
Options o;
o.ecc = QUARTILE;  // LOW, MEDIUM (default), QUARTILE, HIGH
o.boost = false;   // true (default) raises ECC if the size stays the same
saveQr("Hello", "ecc.png", o);
```

## SVG

SVG supports colors, but not a logo or name.

```cpp
saveQr("Hello", "qr.svg");
```

## Content helpers

```cpp
saveQr(wifiText("MyWiFi", "password123"), "wifi.png");
saveQr(contactText("Hiran Das", "+910000000000", "me@example.com"), "contact.png");
saveQr(phoneText("+91 00000-00000"), "phone.png");
saveQr(smsText("+910000000000", "Hello"), "sms.png");
saveQr(emailText("me@example.com", "Subject", "Message"), "email.png");
saveQr(locationText(22.5726, 88.3639), "location.png");
```

The helpers throw `std::runtime_error` on invalid input, so use `try` / `catch` for user input.

## Micro QR and rMQR

For short text. Not every phone scanner reads these formats.

```cpp
saveSymbol(makeMicroQr("12345"), "micro.png");
saveSymbol(makeRmqr("HELLO WORLD"), "rmqr.png");
saveSymbol(makeRmqr("HELLO", HIGH, 11), "rmqr_h11.png");  // ECC, height
```

## Frame style QR

This is a standard QR with an empty area in the middle. It is not Denso Wave's FrameQR.

```cpp
FrameOptions f;
f.text = "HIRAN";        // A-Z, 0-9
f.circle = true;         // round canvas
f.frame = {150, 0, 0};   // ring color
f.canvasPercent = 30;    // 15 to 35
saveFrameQr("https://example.com", "frame.png", f);

f.pictureFile = "photo.png";  // a picture instead of text
saveFrameQr("https://example.com", "frame_photo.png", f);
```

## Long data

```cpp
std::string longText(5000, 'a');
auto parts = makeStructured(longText, MEDIUM);
for (size_t i = 0; i < parts.size(); i++) {
    auto png = pngBytes(parts[i], Options());
    writeFile("part" + std::to_string(i + 1) + ".png", png);
}
```

Some scanner apps do not join linked QR codes.

## Memory and console output

```cpp
std::vector<uint8_t> png = qrPngBytes("Hello");  // PNG in memory
printConsole(QrCode("Hello", MEDIUM), true);     // true for a dark terminal
```

## Demo app and tests

    g++ -std=c++17 -O2 main.cpp -o qr && ./qr
    g++ -std=c++17 -O2 tests.cpp -o tests && ./tests

## License

MIT. See `LICENSE`.
