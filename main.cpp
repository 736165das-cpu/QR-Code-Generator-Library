// main.cpp - interactive app using qr.hpp
// g++ -std=c++17 -O2 main.cpp -o qr && ./qr
#include "qr.hpp"

using namespace std;
using namespace hiranqrlib;

// ---- Branding settings (edit these) ----
static const string NAME = "Hiran Das";  // shown under the QR; logo = first letter

static string ask(const string& q) {
    cout << q;
    string a;
    getline(cin, a);
    if (!a.empty() && a.back() == '\r') a.pop_back();
    return a;
}

static bool yes(const string& q, bool def) {
    string a = ask(q);
    return a.empty() ? def : (a[0] == 'y' || a[0] == 'Y');
}

static string readLines() {
    cout << "Type your text, then END on a new line:\n";
    string text, line;
    while (getline(cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line == "END" || line == "end") break;
        text += line + "\n";
    }
    if (!text.empty()) text.pop_back();
    return text;
}

// file goes to Download if possible, otherwise next to the program
static void store(const vector<uint8_t>& png, const string& name) {
    string where = "/sdcard/Download/" + name;
    Result r = writeFile(where, png);
    if (!r) { where = name; r = writeFile(where, png); }
    if (r) cout << "Saved: " << where << "  (" << png.size() << " bytes)\n";
    else cout << r.error << "\n";
}

// kind 2 = Micro QR, 3 = rMQR, 4 = Frame QR
static void makeOther(const string& kind, const string& text, const Options& o, bool preview) {
    if (kind == "4") {
        FrameOptions f;
        f.fg = f.frame = o.fg;
        f.circle = yes("Round canvas? (y/n) [n]: ", false);
        f.pictureFile = ask("Picture PNG path for the canvas (empty = text): ");
        if (f.pictureFile.empty()) f.text = ask("Canvas text, A-Z 0-9 [HIRAN]: ");
        if (f.pictureFile.empty() && f.text.empty()) f.text = "HIRAN";
        store(frameQrPngBytes(text, f), "frame_qr.png");
        return;
    }
    Symbol s = kind == "2" ? makeMicroQr(text) : makeRmqr(text);
    if (preview) { cout << "\n"; printConsole(s, true); }
    cout << "Version: " << s.version << "\n";
    store(symbolPngBytes(s, 12, o.fg, o.bg), kind == "2" ? "micro_qr.png" : "rmqr.png");
}

// returns the QR content for the chosen type; throws with the reason if input is wrong
static string content(const string& type) {
    if (type == "2") {
        string ssid = ask("WiFi name: ");
        if (ssid.empty()) return "";
        return wifiText(ssid, ask("Password (empty if open): "));
    }
    if (type == "3") {
        string person = ask("Name: ");
        if (person.empty()) return "";
        string phone = ask("Phone: ");
        return contactText(person, phone, ask("Email (optional): "));
    }
    if (type == "4") return phoneText(ask("Phone: "));
    if (type == "5") {
        string number = ask("Phone: ");
        return smsText(number, ask("Message: "));
    }
    if (type == "6") {
        string to = ask("Email to: ");
        string subject = ask("Subject: ");
        return emailText(to, subject, ask("Message: "));
    }
    if (type == "7") {
        string lat = ask("Latitude: "), lon = ask("Longitude: ");
        auto number = [](const string& t) {
            size_t used = 0;
            double v = 0;
            try { v = stod(t, &used); } catch (const logic_error&) { used = 0; }
            if (!used || t.find_first_not_of(" \t", used) != string::npos)
                throw runtime_error("Latitude and longitude must be numbers");
            return v;
        };
        return locationText(number(lat), number(lon));
    }
    return readLines();
}

int main() {
    cout << "=== QR Code Generator PRO ===\n\n";
    Options o;
    if (yes("Add logo + \"Created by " + NAME + "\"? (y/n) [y]: ", true)) {
        o.name = NAME;
        o.logo = true;
        o.logoFile = ask("Your logo PNG path (empty = letter logo): ");
    }

    const Color colors[] = {BLACK, {0, 51, 153}, {0, 100, 40}, {150, 0, 0}, {90, 0, 130}};
    string pick = ask("Color: 1 Black, 2 Blue, 3 Green, 4 Red, 5 Purple [1]: ");
    if (pick.size() == 1 && pick[0] >= '1' && pick[0] <= '5') o.fg = colors[pick[0] - '1'];

    bool preview = yes("Also show QR in console? (y/n) [n]: ", false);

    while (cin) {
        string kind = ask("\nKind: 1 QR, 2 Micro QR, 3 rMQR, 4 Frame QR, exit [1]: ");
        if (!cin || kind == "exit" || kind == "EXIT") break;
        string type = ask("Type: 1 Text/URL, 2 WiFi, 3 Contact, 4 Phone, 5 SMS, 6 Email, 7 Location, exit [1]: ");
        if (!cin || type == "exit" || type == "EXIT") break;
        try {
            string text = content(type);
            if (text.empty()) { cout << "Nothing entered.\n"; continue; }
            if (kind == "2" || kind == "3" || kind == "4") { makeOther(kind, text, o, preview); continue; }
            vector<QrCode> parts = makeStructured(text, neededEcc(o), o.logo ? 20 : 25);
            if (parts.size() > 1) cout << "Text is long, making " << parts.size() << " linked QR codes...\n";
            for (size_t i = 0; i < parts.size(); i++) {
                if (preview) { cout << "\n"; printConsole(parts[i], true); }
                string extra, name = "qr.png";
                if (parts.size() > 1) {
                    extra = "Part " + to_string(i + 1) + "/" + to_string(parts.size());
                    name = "qr_part" + to_string(i + 1) + ".png";
                }
                store(pngBytes(parts[i], o, extra), name);
            }
        } catch (const exception& e) {
            cout << "Error: " << e.what() << "\n";
        }
    }
    cout << "Program closed.\n";
    return 0;
}
