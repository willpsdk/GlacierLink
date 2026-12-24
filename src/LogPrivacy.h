#pragma once
#include <cstddef>
#include <cstring>
namespace GL {
inline size_t HidePersonal(char* s, size_t n) {
    const auto digit = [](char c) { return c >= '0' && c <= '9'; }; const auto part = [&](char c) { return digit(c) || c == '.' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; };
    size_t w = 0;
    for (size_t i = 0; i < n;) {
        if (s[i] == '7' && n - i >= 17 && (!i || !digit(s[i - 1])) && !memcmp(s + i, "7656119", 7)) {
            size_t k = i; while (k < n && digit(s[k])) ++k;
            if (k - i == 17) { memcpy(s + w, "7656119xxxxxx", 13); memmove(s + w + 13, s + i + 13, 4); w += 17; i = k; continue; }
        }
        if ((s[i] == '\\' || s[i] == '/') && n - i >= 9 && (s[i + 1] | 32) == 'u' && (s[i + 2] | 32) == 's' && (s[i + 3] | 32) == 'e' && (s[i + 4] | 32) == 'r' && (s[i + 5] | 32) == 's') {
            size_t k = i + 6, m = 0; while (k < n && (s[k] == '\\' || s[k] == '/')) { ++k; ++m; }
            size_t e = k; while (e < n && s[e] != '\\' && s[e] != '/' && s[e] != '"' && s[e] != '\n') ++e;
            if (m >= 1 && m <= 2 && e > k && e < n && (s[e] == '\\' || s[e] == '/')) { memmove(s + w, s + i, k - i); w += k - i; s[w++] = '~'; i = e; continue; }
        }
        if (digit(s[i]) && (!i || !part(s[i - 1]))) {
            size_t k = i; int first = -1, parts = 0; bool good = true;
            while (parts < 4 && good) {
                int v = 0, len = 0; while (k < n && digit(s[k]) && len < 4) { v = v * 10 + (s[k++] - '0'); ++len; }
                good = len >= 1 && len <= 3 && v <= 255; if (first < 0) first = v;
                if (++parts < 4 && good) { good = k < n && s[k] == '.'; ++k; }
            }
            if (good && (k >= n || !part(s[k]) || (s[k] == '.' && (k + 1 >= n || !digit(s[k + 1])))) && first != 127 && first != 0) { memcpy(s + w, "x.x.x.x", 7); w += 7; i = k; continue; }
        }
        s[w++] = s[i++];
    }
    return w;
}
}
