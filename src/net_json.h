#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <stdint.h>

namespace ds {

constexpr int kMaxWordTags = 16;

struct LrcLine {
    int64_t timeMs = 0;
    wchar_t text[128] = {};
    uint8_t wordTagCount = 0;
    uint8_t wordTagCharPos[kMaxWordTags] = {};
    uint16_t wordTagRelMs[kMaxWordTags] = {};
};

constexpr int kMaxLrcLines = 160;

// Performs an HTTPS GET request via WinHTTP and writes UTF-8 body into outBuf (null-terminated).
bool HttpGetUtf8(const wchar_t* host, const wchar_t* pathAndQuery, char* outBuf, int outCap, int* outLen = nullptr);

// Encodes UTF-16 string into URL-escaped UTF-8 wide string (%XX) for query parameters.
void UrlEncodeUtf8W(const wchar_t* src, wchar_t* dst, int dstCap);

// Minimal zero-allocation JSON helpers over UTF-8 buffer
bool JsonFindStringField(const char* json, const char* key, wchar_t* outW, int outCapW, const char* searchEnd = nullptr);
bool JsonFindStringFieldUtf8(const char* json, const char* key, char* outU8, int outCapU8, const char* searchEnd = nullptr);
bool JsonFindDoubleField(const char* json, const char* key, double* outVal, const char* searchEnd = nullptr);
const char* JsonFindArrayStart(const char* json, const char* key);
bool JsonParseDoubleArray(const char* arrayStart, double* outArr, int maxCount, int* outCount);
bool JsonParseIntArray(const char* arrayStart, int* outArr, int maxCount, int* outCount);

// Parses LRC "[mm:ss.xx] text" into sorted LrcLine array
int ParseLrcLyrics(const char* utf8Lrc, LrcLine* outLines, int maxLines);

} // namespace ds
