#include "net_json.h"
#include <winhttp.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#pragma comment(lib, "winhttp.lib")

namespace ds {

namespace {
int DecodeJsonString(const char* p, char* outU8, int outCapU8) {
    int out = 0;
    while (*p && out < outCapU8 - 4) {
        char c = *p++;
        if (c == '"') break;
        if (c == '\\' && *p) {
            char e = *p++;
            switch (e) {
            case '"':  outU8[out++] = '"'; break;
            case '\\': outU8[out++] = '\\'; break;
            case '/':  outU8[out++] = '/'; break;
            case 'n':  outU8[out++] = '\n'; break;
            case 'r':  break;
            case 't':  outU8[out++] = ' '; break;
            case 'u': {
                unsigned int cp = 0;
                int ok = 1;
                for (int i = 0; i < 4; ++i) {
                    char h = p[i];
                    if (!h) { ok = 0; break; }
                    cp <<= 4;
                    if (h >= '0' && h <= '9') cp |= (h - '0');
                    else if (h >= 'a' && h <= 'f') cp |= (h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') cp |= (h - 'A' + 10);
                    else { ok = 0; break; }
                }
                if (ok) {
                    p += 4;
                    if (cp < 0x80u) {
                        outU8[out++] = static_cast<char>(cp);
                    } else if (cp < 0x800u) {
                        outU8[out++] = static_cast<char>(0xC0u | (cp >> 6));
                        outU8[out++] = static_cast<char>(0x80u | (cp & 0x3Fu));
                    } else {
                        outU8[out++] = static_cast<char>(0xE0u | (cp >> 12));
                        outU8[out++] = static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu));
                        outU8[out++] = static_cast<char>(0x80u | (cp & 0x3Fu));
                    }
                }
                break;
            }
            default:
                outU8[out++] = e;
                break;
            }
        } else {
            outU8[out++] = c;
        }
    }
    outU8[out] = 0;
    return out;
}

const char* FindJsonKeyValue(const char* json, const char* key, const char* searchEnd) {
    if (!json || !key) return nullptr;
    size_t klen = strlen(key);
    const char* p = json;
    while (*p && (!searchEnd || p < searchEnd)) {
        if (*p == '"') {
            ++p;
            if (strncmp(p, key, klen) == 0 && p[klen] == '"') {
                const char* q = p + klen + 1;
                while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') ++q;
                if (*q == ':') {
                    ++q;
                    while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') ++q;
                    return q;
                }
            }
            // Skip rest of quoted string safely
            while (*p && *p != '"') {
                if (*p == '\\' && p[1]) p += 2;
                else ++p;
            }
            if (*p == '"') ++p;
        } else {
            ++p;
        }
    }
    return nullptr;
}
bool TryWinHttpGet(DWORD accessType, const wchar_t* host, const wchar_t* pathAndQuery,
                   char* outBuf, int outCap, int* outLen) {
    HINTERNET hSession = WinHttpOpen(L"DesktopSnow/1.0 (+https://github.com/DesktopSnow)",
                                     accessType, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return false;

    // Explicit timeouts: 4s resolve, 5s connect, 4s send, 6s receive
    WinHttpSetTimeouts(hSession, 4000, 5000, 4000, 6000);
#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 0x00000800
#endif
#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3 0x00002000
#endif
    DWORD tls = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(hSession, WINHTTP_OPTION_SECURE_PROTOCOLS, &tls, sizeof(tls))) {
        DWORD tls12 = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(hSession, WINHTTP_OPTION_SECURE_PROTOCOLS, &tls12, sizeof(tls12));
    }

    HINTERNET hConnect = WinHttpConnect(hSession, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        return false;
    }

    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", pathAndQuery, nullptr,
                                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                            WINHTTP_FLAG_SECURE);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return false;
    }

    BOOL ok = WinHttpSendRequest(hRequest, L"Accept: application/json\r\n", static_cast<DWORD>(-1L),
                                 WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    if (ok) ok = WinHttpReceiveResponse(hRequest, nullptr);

    DWORD status = 0;
    DWORD statusSz = sizeof(status);
    if (ok) {
        WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSz, WINHTTP_NO_HEADER_INDEX);
    }

    int total = 0;
    if (ok && status >= 200 && status < 300) {
        DWORD avail = 0;
        while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0) {
            int space = (outCap - 1) - total;
            if (space <= 0) break;
            DWORD toRead = avail < static_cast<DWORD>(space) ? avail : static_cast<DWORD>(space);
            DWORD read = 0;
            if (!WinHttpReadData(hRequest, outBuf + total, toRead, &read) || read == 0) break;
            total += static_cast<int>(read);
        }
    }
    outBuf[total] = 0;
    if (outLen) *outLen = total;

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return (ok && status >= 200 && status < 300 && total > 0);
}

bool TryWinInetGet(const wchar_t* host, const wchar_t* pathAndQuery, char* outBuf, int outCap, int* outLen) {
    HMODULE hMod = LoadLibraryW(L"wininet.dll");
    if (!hMod) return false;

    using FnInternetOpenW = LPVOID(WINAPI*)(LPCWSTR, DWORD, LPCWSTR, LPCWSTR, DWORD);
    using FnInternetConnectW = LPVOID(WINAPI*)(LPVOID, LPCWSTR, WORD, LPCWSTR, LPCWSTR, DWORD, DWORD, DWORD_PTR);
    using FnHttpOpenRequestW = LPVOID(WINAPI*)(LPVOID, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR*, DWORD, DWORD_PTR);
    using FnHttpSendRequestW = BOOL(WINAPI*)(LPVOID, LPCWSTR, DWORD, LPVOID, DWORD);
    using FnHttpQueryInfoW = BOOL(WINAPI*)(LPVOID, DWORD, LPVOID, LPDWORD, LPDWORD);
    using FnInternetReadFile = BOOL(WINAPI*)(LPVOID, LPVOID, DWORD, LPDWORD);
    using FnInternetCloseHandle = BOOL(WINAPI*)(LPVOID);

    auto pOpen    = reinterpret_cast<FnInternetOpenW>(GetProcAddress(hMod, "InternetOpenW"));
    auto pConn    = reinterpret_cast<FnInternetConnectW>(GetProcAddress(hMod, "InternetConnectW"));
    auto pReq     = reinterpret_cast<FnHttpOpenRequestW>(GetProcAddress(hMod, "HttpOpenRequestW"));
    auto pSend    = reinterpret_cast<FnHttpSendRequestW>(GetProcAddress(hMod, "HttpSendRequestW"));
    auto pQuery   = reinterpret_cast<FnHttpQueryInfoW>(GetProcAddress(hMod, "HttpQueryInfoW"));
    auto pRead    = reinterpret_cast<FnInternetReadFile>(GetProcAddress(hMod, "InternetReadFile"));
    auto pClose   = reinterpret_cast<FnInternetCloseHandle>(GetProcAddress(hMod, "InternetCloseHandle"));
    if (!pOpen || !pConn || !pReq || !pSend || !pQuery || !pRead || !pClose) return false;

    // INTERNET_OPEN_TYPE_PRECONFIG=0, INTERNET_SERVICE_HTTP=3
    LPVOID hInet = pOpen(L"DesktopSnow/1.0", 0, nullptr, nullptr, 0);
    if (!hInet) return false;
    LPVOID hConn = pConn(hInet, host, 443, nullptr, nullptr, 3, 0, 0);
    if (!hConn) { pClose(hInet); return false; }

    // RELOAD | NO_CACHE_WRITE | SECURE | NO_UI = 0x84800200
    LPVOID hReq = pReq(hConn, L"GET", pathAndQuery, nullptr, nullptr, nullptr, 0x84800200u, 0);
    if (!hReq) { pClose(hConn); pClose(hInet); return false; }

    bool success = false;
    int total = 0;
    if (pSend(hReq, L"Accept: application/json\r\n", static_cast<DWORD>(-1L), nullptr, 0)) {
        DWORD status = 0, stSz = sizeof(status);
        if (pQuery(hReq, 19u | 0x20000000u, &status, &stSz, nullptr) && status >= 200 && status < 300) {
            DWORD read = 0;
            while (total < outCap - 1) {
                DWORD space = static_cast<DWORD>((outCap - 1) - total);
                DWORD chunk = space < 8192u ? space : 8192u;
                if (!pRead(hReq, outBuf + total, chunk, &read) || read == 0) break;
                total += static_cast<int>(read);
            }
            outBuf[total] = 0;
            if (outLen) *outLen = total;
            success = (total > 0);
        }
    }
    pClose(hReq);
    pClose(hConn);
    pClose(hInet);
    return success;
}

} // namespace

bool HttpGetUtf8(const wchar_t* host, const wchar_t* pathAndQuery, char* outBuf, int outCap, int* outLen) {
    if (!host || !pathAndQuery || !outBuf || outCap < 16) return false;
    outBuf[0] = 0;
    if (outLen) *outLen = 0;

    // 1) Configured default proxy -> 2) Direct (works without WinHttpAutoProxySvc!) -> 3) WPAD -> 4) WinINet
    if (TryWinHttpGet(WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, host, pathAndQuery, outBuf, outCap, outLen)) return true;
    if (TryWinHttpGet(WINHTTP_ACCESS_TYPE_NO_PROXY, host, pathAndQuery, outBuf, outCap, outLen)) return true;
    if (TryWinHttpGet(WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, host, pathAndQuery, outBuf, outCap, outLen)) return true;
    return TryWinInetGet(host, pathAndQuery, outBuf, outCap, outLen);
}

void UrlEncodeUtf8W(const wchar_t* src, wchar_t* dst, int dstCap) {
    if (!src || !dst || dstCap < 2) return;
    char utf8[512] = {};
    int uLen = WideCharToMultiByte(CP_UTF8, 0, src, -1, utf8, sizeof(utf8), nullptr, nullptr);
    int out = 0;
    static const wchar_t kHex[] = L"0123456789ABCDEF";
    for (int i = 0; i < uLen - 1 && out < dstCap - 4; ++i) {
        unsigned char c = static_cast<unsigned char>(utf8[i]);
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            dst[out++] = static_cast<wchar_t>(c);
        } else if (c == ' ') {
            dst[out++] = L'+';
        } else {
            dst[out++] = L'%';
            dst[out++] = kHex[(c >> 4) & 0xF];
            dst[out++] = kHex[c & 0xF];
        }
    }
    dst[out] = 0;
}

bool JsonFindStringFieldUtf8(const char* json, const char* key, char* outU8, int outCapU8, const char* searchEnd) {
    if (!outU8 || outCapU8 < 2) return false;
    outU8[0] = 0;
    const char* v = FindJsonKeyValue(json, key, searchEnd);
    if (!v || *v != '"') return false;
    DecodeJsonString(v + 1, outU8, outCapU8);
    return true;
}

bool JsonFindStringField(const char* json, const char* key, wchar_t* outW, int outCapW, const char* searchEnd) {
    if (!outW || outCapW < 2) return false;
    outW[0] = 0;
    char tmp[1024] = {};
    if (!JsonFindStringFieldUtf8(json, key, tmp, sizeof(tmp), searchEnd)) return false;
    MultiByteToWideChar(CP_UTF8, 0, tmp, -1, outW, outCapW);
    outW[outCapW - 1] = 0;
    return true;
}

bool JsonFindDoubleField(const char* json, const char* key, double* outVal, const char* searchEnd) {
    if (!outVal) return false;
    const char* v = FindJsonKeyValue(json, key, searchEnd);
    if (!v) return false;
    if (*v == '"') ++v; // Accept both numeric fields and quoted numbers like "55.7558"
    if ((*v >= '0' && *v <= '9') || *v == '-' || *v == '+') {
        char* endP = nullptr;
        double d = strtod(v, &endP);
        if (endP && endP != v) {
            *outVal = d;
            return true;
        }
    }
    return false;
}

const char* JsonFindArrayStart(const char* json, const char* key) {
    const char* v = FindJsonKeyValue(json, key, nullptr);
    if (!v || *v != '[') return nullptr;
    return v;
}

bool JsonParseDoubleArray(const char* arrayStart, double* outArr, int maxCount, int* outCount) {
    if (!arrayStart || *arrayStart != '[' || !outArr) return false;
    const char* p = arrayStart + 1;
    int cnt = 0;
    while (*p && *p != ']' && cnt < maxCount) {
        while (*p == ' ' || *p == ',' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
        if (*p == ']' || !*p) break;
        char* endPtr = nullptr;
        double val = strtod(p, &endPtr);
        if (endPtr == p) {
            while (*p && *p != ',' && *p != ']') ++p;
            val = 0.0;
        } else {
            p = endPtr;
        }
        outArr[cnt++] = val;
    }
    if (outCount) *outCount = cnt;
    return cnt > 0;
}

bool JsonParseIntArray(const char* arrayStart, int* outArr, int maxCount, int* outCount) {
    double tmp[32] = {};
    int limit = maxCount < 32 ? maxCount : 32;
    int cnt = 0;
    if (!JsonParseDoubleArray(arrayStart, tmp, limit, &cnt)) return false;
    for (int i = 0; i < cnt; ++i) outArr[i] = static_cast<int>(tmp[i] + 0.5);
    if (outCount) *outCount = cnt;
    return true;
}

int ParseLrcLyrics(const char* utf8Lrc, LrcLine* outLines, int maxLines) {
    if (!utf8Lrc || !outLines || maxLines <= 0) return 0;
    int count = 0;
    const char* p = utf8Lrc;

    while (*p && count < maxLines) {
        const char* lineEnd = p;
        while (*lineEnd && *lineEnd != '\n') ++lineEnd;

        // Collect all leading timestamp tags "[mm:ss.xx]" (supports compressed LRC)
        int64_t lineTimes[8] = {};
        int timeCount = 0;
        const char* textStart = p;
        const char* q = p;
        while (q < lineEnd && *q == '[') {
            int mm = 0, ss = 0, frac = 0;
            const char* c = q + 1;
            if (*c >= '0' && *c <= '9') {
                while (c < lineEnd && *c >= '0' && *c <= '9') { mm = mm * 10 + (*c - '0'); ++c; }
                if (c < lineEnd && *c == ':') {
                    ++c;
                    while (c < lineEnd && *c >= '0' && *c <= '9') { ss = ss * 10 + (*c - '0'); ++c; }
                    int fracDiv = 1;
                    if (c < lineEnd && (*c == '.' || *c == ':')) {
                        ++c;
                        int digits = 0;
                        while (c < lineEnd && *c >= '0' && *c <= '9' && digits < 3) {
                            frac = frac * 10 + (*c - '0');
                            fracDiv *= 10;
                            ++digits;
                            ++c;
                        }
                    }
                    if (c < lineEnd && *c == ']') {
                        if (timeCount < 8) {
                            int msPart = (frac * 1000) / fracDiv;
                            lineTimes[timeCount++] = static_cast<int64_t>(mm) * 60000LL +
                                                     static_cast<int64_t>(ss) * 1000LL + msPart;
                        }
                        q = c + 1;
                        textStart = q;
                        continue;
                    }
                }
            }
            break;
        }

        if (timeCount > 0) {
            while (textStart < lineEnd && (*textStart == ' ' || *textStart == '\t')) ++textStart;
            // Strip optional enhanced-LRC inline word timestamps "<mm:ss.xx>" and record word offsets
            char tmp[384] = {};
            int copyLen = 0;
            int wideCharIdx = 0;
            uint8_t tagCnt = 0;
            uint8_t tagCharPos[kMaxWordTags] = {};
            int64_t tagAbsMs[kMaxWordTags] = {};
            const char* s = textStart;
            while (s < lineEnd && copyLen < 380) {
                if (*s == '<') {
                    const char* close = s + 1;
                    bool isWordTag = (close < lineEnd && *close >= '0' && *close <= '9');
                    if (isWordTag) {
                        int wm = 0, ws = 0, wf = 0, wdiv = 1;
                        while (close < lineEnd && *close >= '0' && *close <= '9') { wm = wm * 10 + (*close - '0'); ++close; }
                        if (close < lineEnd && *close == ':') {
                            ++close;
                            while (close < lineEnd && *close >= '0' && *close <= '9') { ws = ws * 10 + (*close - '0'); ++close; }
                            if (close < lineEnd && (*close == '.' || *close == ':')) {
                                ++close;
                                int dig = 0;
                                while (close < lineEnd && *close >= '0' && *close <= '9' && dig < 3) {
                                    wf = wf * 10 + (*close - '0');
                                    wdiv *= 10;
                                    ++dig;
                                    ++close;
                                }
                            }
                            if (close < lineEnd && *close == '>') {
                                if (tagCnt < kMaxWordTags && timeCount == 1) {
                                    tagCharPos[tagCnt] = static_cast<uint8_t>(wideCharIdx < 127 ? wideCharIdx : 127);
                                    tagAbsMs[tagCnt] = static_cast<int64_t>(wm) * 60000LL +
                                                       static_cast<int64_t>(ws) * 1000LL + (wf * 1000) / wdiv;
                                    ++tagCnt;
                                }
                                s = close + 1;
                                continue;
                            }
                        }
                    }
                    while (close < lineEnd && *close != '>' && *close != '<') ++close;
                    if (isWordTag && close < lineEnd && *close == '>') {
                        s = close + 1;
                        continue;
                    }
                }
                char ch = *s++;
                if (ch != '\r') {
                    tmp[copyLen++] = ch;
                    if ((static_cast<unsigned char>(ch) & 0xC0u) != 0x80u) ++wideCharIdx;
                }
            }
            while (copyLen > 0 && (tmp[copyLen - 1] == ' ' || tmp[copyLen - 1] == '\t')) tmp[--copyLen] = 0;
            tmp[copyLen] = 0;

            if (copyLen > 0) {
                wchar_t wideLine[128] = {};
                MultiByteToWideChar(CP_UTF8, 0, tmp, -1, wideLine, 128);
                wideLine[127] = 0;
                for (int ti = 0; ti < timeCount && count < maxLines; ++ti) {
                    outLines[count].timeMs = lineTimes[ti];
                    lstrcpynW(outLines[count].text, wideLine, 128);
                    outLines[count].wordTagCount = 0;
                    if (timeCount == 1 && tagCnt > 0) {
                        outLines[count].wordTagCount = tagCnt;
                        for (uint8_t wi = 0; wi < tagCnt; ++wi) {
                            outLines[count].wordTagCharPos[wi] = tagCharPos[wi];
                            int64_t rel = tagAbsMs[wi] - lineTimes[0];
                            if (rel < 0) rel = 0;
                            if (rel > 65000) rel = 65000;
                            outLines[count].wordTagRelMs[wi] = static_cast<uint16_t>(rel);
                        }
                    }
                    ++count;
                }
            }
        }

        p = (*lineEnd == '\n') ? (lineEnd + 1) : lineEnd;
    }

    // Insertion sort by timeMs in case multi-tag lines appear
    for (int i = 1; i < count; ++i) {
        LrcLine key = outLines[i];
        int j = i - 1;
        while (j >= 0 && outLines[j].timeMs > key.timeMs) {
            outLines[j + 1] = outLines[j];
            --j;
        }
        outLines[j + 1] = key;
    }
    return count;
}

} // namespace ds
