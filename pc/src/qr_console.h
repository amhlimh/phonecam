#pragma once
// Prints a QR code in the console with half-block characters and explicit black/white
// colours (ANSI escape codes), so it scans on both dark and light console themes.

#include "qrcodegen/qrcodegen.hpp"

#include <cstdio>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

inline void enableConsoleColorsAndUtf8() {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (GetConsoleMode(h, &mode))
        SetConsoleMode(h, mode | 0x0004 /* ENABLE_VIRTUAL_TERMINAL_PROCESSING */);
#endif
}

inline void printQr(const std::string& text) {
    using qrcodegen::QrCode;
    const QrCode qr = QrCode::encodeText(text.c_str(), QrCode::Ecc::MEDIUM);
    const int border = 2;
    const int size = qr.getSize();
    auto dark = [&](int x, int y) {
        return x >= 0 && y >= 0 && x < size && y < size && qr.getModule(x, y);
    };
    // Each character cell shows two module rows: top half = foreground, bottom = background.
    for (int y = -border; y < size + border; y += 2) {
        std::string line = "  ";
        for (int x = -border; x < size + border; ++x) {
            bool top = dark(x, y), bottom = dark(x, y + 1);
            line += top ? "\x1b[30m" : "\x1b[97m";
            line += bottom ? "\x1b[40m" : "\x1b[107m";
            line += "\xE2\x96\x80";  // U+2580 UPPER HALF BLOCK
        }
        line += "\x1b[0m\n";
        std::fputs(line.c_str(), stdout);
    }
    std::fflush(stdout);
}
