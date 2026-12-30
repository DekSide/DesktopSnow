#include "weather_service.h"
#include <stdio.h>
#include <string.h>

namespace ds {

namespace {

int DayOfWeekFromIsoDate(const char* iso) {
    // iso: "YYYY-MM-DD" -> 0=Sun .. 6=Sat
    if (!iso || strlen(iso) < 10) return 0;
    int y = (iso[0] - '0') * 1000 + (iso[1] - '0') * 100 + (iso[2] - '0') * 10 + (iso[3] - '0');
    int m = (iso[5] - '0') * 10 + (iso[6] - '0');
    int d = (iso[8] - '0') * 10 + (iso[9] - '0');
    static const int t[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (m < 3) y -= 1;
    return (y + y / 4 - y / 100 + y / 400 + t[(m - 1) % 12] + d) % 7;
}

void FormatCoordDot(float v, wchar_t* out, int cap) {
    if (!out || cap < 8) return;
    bool neg = (v < 0.0f);
    double av = neg ? -static_cast<double>(v) : static_cast<double>(v);
    long long scaled = static_cast<long long>(av * 10000.0 + 0.5);
    long long ip = scaled / 10000LL;
    long long fp = scaled % 10000LL;
    swprintf_s(out, static_cast<size_t>(cap), L"%s%lld.%04lld", neg ? L"-" : L"", ip, fp);
}

const char* FindMatchingBraceEnd(const char* objStart) {
    if (!objStart || *objStart != '{') return nullptr;
    int depth = 0;
    bool inStr = false;
    for (const char* p = objStart; *p; ++p) {
        if (*p == '"') {
            inStr = !inStr;
        } else if (inStr) {
            if (*p == '\\' && p[1]) ++p;
        } else {
            if (*p == '{') ++depth;
            else if (*p == '}') {
                if (--depth == 0) return p;
            }
        }
    }
    return nullptr;
}

int MapWwoToWmoCode(int wwo) {
    switch (wwo) {
    case 113: return 0;
    case 116: return 2;
    case 119:
    case 122: return 3;
    case 143:
    case 248:
    case 260: return 45;
    case 176: case 263: case 266: case 281: case 284: return 53;
    case 293: case 296: case 299: case 302: case 305: case 308: case 353: case 356: case 359: return 63;
    case 179: case 182: case 185: case 227: case 230: case 323: case 326: case 329:
    case 332: case 335: case 338: case 368: case 371: case 374: case 377: return 73;
    case 200: case 386: case 389: case 392: case 395: return 95;
    default:  return 2;
    }
}

void FormatWeekday(const char* iso, int idx, wchar_t out[8]) {
    static const wchar_t* kDays[7] = {
        L"\u0412\u0441", L"\u041f\u043d", L"\u0412\u0442", L"\u0421\u0440", L"\u0427\u0442", L"\u041f\u0442", L"\u0421\u0431"
    };
    if (idx == 0) {
        lstrcpynW(out, L"\u0421\u0435\u0433", 8);
    } else if (iso && strlen(iso) >= 10) {
        lstrcpynW(out, kDays[DayOfWeekFromIsoDate(iso) % 7], 8);
    } else {
        lstrcpynW(out, L"---", 8);
    }
}

} // namespace

bool WeatherService::ParseOpenMeteoForecast(const char* buf, WeatherSnapshot& next) {
    if (!buf || !buf[0]) return false;
    const char* curObj = strstr(buf, "\"current\"");
    const char* curBlock = curObj ? strchr(curObj, '{') : nullptr;
    const char* curEnd = FindMatchingBraceEnd(curBlock);
    const char* dailyObj = strstr(buf, "\"daily\"");
    const char* dailyBlock = dailyObj ? strchr(dailyObj, '{') : nullptr;

    double t2m = 0, app = 0, wind = 0, hum = 0, wcode = 0, wdir = 0, pressHpa = 1013.25, precip = 0;
    if (!curBlock || !curEnd || !JsonFindDoubleField(curBlock, "temperature_2m", &t2m, curEnd)) {
        return false;
    }
    JsonFindDoubleField(curBlock, "apparent_temperature", &app, curEnd);
    JsonFindDoubleField(curBlock, "wind_speed_10m", &wind, curEnd);
    JsonFindDoubleField(curBlock, "wind_direction_10m", &wdir, curEnd);
    JsonFindDoubleField(curBlock, "relative_humidity_2m", &hum, curEnd);
    JsonFindDoubleField(curBlock, "surface_pressure", &pressHpa, curEnd);
    JsonFindDoubleField(curBlock, "precipitation", &precip, curEnd);
    JsonFindDoubleField(curBlock, "weather_code", &wcode, curEnd);

    next.hasData = true;
    next.tempC = static_cast<float>(t2m);
    next.feelsLikeC = static_cast<float>(app);
    next.windKmh = static_cast<float>(wind);
    next.windDirDeg = static_cast<int>(wdir + 0.5) % 360;
    next.humidityPct = static_cast<int>(hum + 0.5);
    next.pressureMmHg = static_cast<int>(pressHpa * 0.75006 + 0.5);
    if (next.pressureMmHg < 600 || next.pressureMmHg > 850) next.pressureMmHg = 760;
    next.precipMm = static_cast<float>(precip);
    next.weatherCode = static_cast<int>(wcode + 0.5);
    lstrcpynW(next.conditionText, DescribeWeatherCodeRu(next.weatherCode), 48);

    SYSTEMTIME stNow = {}; GetLocalTime(&stNow);
    swprintf_s(next.updatedAt, L"%02d:%02d", stNow.wHour, stNow.wMinute);

    const char* hourlyObj = strstr(buf, "\"hourly\"");
    const char* hourlyBlock = hourlyObj ? strchr(hourlyObj, '{') : nullptr;
    if (hourlyBlock) {
        const char* arrHT = JsonFindArrayStart(hourlyBlock, "temperature_2m");
        const char* arrHC = JsonFindArrayStart(hourlyBlock, "weather_code");
        const char* arrHP = JsonFindArrayStart(hourlyBlock, "precipitation_probability");
        double hTemps[28] = {}; int hCodes[28] = {}, hProbs[28] = {};
        int nHT = 0, nHC = 0, nHP = 0;
        JsonParseDoubleArray(arrHT, hTemps, 28, &nHT);
        JsonParseIntArray(arrHC, hCodes, 28, &nHC);
        JsonParseIntArray(arrHP, hProbs, 28, &nHP);
        int startH = stNow.wHour;
        int nH = 0;
        for (int k = 0; k < 4 && (startH + k) < nHT && (startH + k) < nHC; ++k) {
            next.hourly[nH].hour = (startH + k) % 24;
            next.hourly[nH].weatherCode = hCodes[startH + k];
            next.hourly[nH].tempC = static_cast<float>(hTemps[startH + k]);
            if (k == 0 && startH < nHP) next.precipProbPct = hProbs[startH];
            ++nH;
        }
        next.hourlyCount = nH;
    }

    if (dailyBlock) {
        const char* arrCode = JsonFindArrayStart(dailyBlock, "weather_code");
        const char* arrMax  = JsonFindArrayStart(dailyBlock, "temperature_2m_max");
        const char* arrMin  = JsonFindArrayStart(dailyBlock, "temperature_2m_min");
        const char* arrTime = JsonFindArrayStart(dailyBlock, "time");
        const char* arrUv   = JsonFindArrayStart(dailyBlock, "uv_index_max");
        const char* arrProb = JsonFindArrayStart(dailyBlock, "precipitation_probability_max");
        const char* arrPSum = JsonFindArrayStart(dailyBlock, "precipitation_sum");
        const char* arrSR   = JsonFindArrayStart(dailyBlock, "sunrise");
        const char* arrSS   = JsonFindArrayStart(dailyBlock, "sunset");

        if (arrUv) { double uvs[2] = {}; int nu = 0; JsonParseDoubleArray(arrUv, uvs, 2, &nu); if (nu > 0) next.uvIndex = static_cast<float>(uvs[0]); }
        if (arrProb) { int ps[2] = {}; int np = 0; JsonParseIntArray(arrProb, ps, 2, &np); if (np > 0) next.precipProbPct = ps[0]; }
        if (arrPSum) { double pm[2] = {}; int nm = 0; JsonParseDoubleArray(arrPSum, pm, 2, &nm); if (nm > 0 && pm[0] > next.precipMm) next.precipMm = static_cast<float>(pm[0]); }
        auto parseHHMM = [](const char* arr, wchar_t out[8]) {
            if (!arr) return;
            const char* tMark = strchr(arr, 'T');
            if (tMark && strlen(tMark) >= 6) {
                wchar_t tmp[8] = {};
                for (int i = 0; i < 5; ++i) tmp[i] = static_cast<wchar_t>(tMark[1 + i]);
                tmp[5] = 0;
                lstrcpynW(out, tmp, 8);
            }
        };
        parseHHMM(arrSR, next.sunrise);
        parseHHMM(arrSS, next.sunset);

        int codes[7] = {};
        double maxs[7] = {}, mins[7] = {};
        int nC = 0, nMax = 0, nMin = 0;
        JsonParseIntArray(arrCode, codes, 7, &nC);
        JsonParseDoubleArray(arrMax, maxs, 7, &nMax);
        JsonParseDoubleArray(arrMin, mins, 7, &nMin);

        int days = nC < nMax ? nC : nMax;
        if (nMin < days) days = nMin;
        if (days > 7) days = 7;
        next.dayCount = days;

        const char* tp = arrTime ? (arrTime + 1) : nullptr;
        for (int i = 0; i < days; ++i) {
            next.days[i].weatherCode = codes[i];
            next.days[i].maxC = static_cast<float>(maxs[i]);
            next.days[i].minC = static_cast<float>(mins[i]);
            lstrcpynW(next.days[i].weekday, L"---", 8);
            if (tp) {
                const char* q1 = strchr(tp, '"');
                const char* q2 = q1 ? strchr(q1 + 1, '"') : nullptr;
                if (q2 && q2 - (q1 + 1) >= 10) {
                    FormatWeekday(q1 + 1, i, next.days[i].weekday);
                    tp = q2 + 1;
                }
            }
        }
    }
    return true;
}

bool WeatherService::ParseWttrForecast(const char* buf, WeatherSnapshot& next) {
    if (!buf || !buf[0]) return false;
    const char* ccArr = JsonFindArrayStart(buf, "current_condition");
    const char* curBlock = ccArr ? strchr(ccArr, '{') : nullptr;
    const char* curEnd = FindMatchingBraceEnd(curBlock);
    double temp = 0, app = 0, wind = 0, hum = 0, wwo = 0;
    if (!curBlock || !curEnd || !JsonFindDoubleField(curBlock, "temp_C", &temp, curEnd)) {
        return false;
    }
    app = temp;
    JsonFindDoubleField(curBlock, "FeelsLikeC", &app, curEnd);
    JsonFindDoubleField(curBlock, "windspeedKmph", &wind, curEnd);
    JsonFindDoubleField(curBlock, "humidity", &hum, curEnd);
    JsonFindDoubleField(curBlock, "weatherCode", &wwo, curEnd);

    next.hasData = true;
    next.tempC = static_cast<float>(temp);
    next.feelsLikeC = static_cast<float>(app);
    next.windKmh = static_cast<float>(wind);
    next.humidityPct = static_cast<int>(hum + 0.5);
    next.weatherCode = MapWwoToWmoCode(static_cast<int>(wwo + 0.5));
    lstrcpynW(next.conditionText, DescribeWeatherCodeRu(next.weatherCode), 48);

    const char* wArr = JsonFindArrayStart(buf, "weather");
    const char* p = wArr;
    int d = 0;
    while (p && d < 7) {
        const char* objStart = strchr(p, '{');
        const char* objEnd = FindMatchingBraceEnd(objStart);
        if (!objStart || !objEnd) break;
        double mx = next.tempC, mn = next.tempC, dwwo = wwo;
        char dateStr[16] = {};
        JsonFindDoubleField(objStart, "maxtempC", &mx, objEnd);
        JsonFindDoubleField(objStart, "mintempC", &mn, objEnd);
        JsonFindStringFieldUtf8(objStart, "date", dateStr, 16, objEnd);
        const char* hArr = JsonFindArrayStart(objStart, "hourly");
        if (hArr && hArr < objEnd) JsonFindDoubleField(hArr, "weatherCode", &dwwo, objEnd);
        FormatWeekday(dateStr, d, next.days[d].weekday);
        next.days[d].maxC = static_cast<float>(mx);
        next.days[d].minC = static_cast<float>(mn);
        next.days[d].weatherCode = MapWwoToWmoCode(static_cast<int>(dwwo + 0.5));
        ++d;
        p = objEnd + 1;
    }
    next.dayCount = d;
    return true;
}

bool WeatherService::ParseOpenMeteoSearch(const char* buf, CitySearchState& res) {
    res.count = 0;
    if (!buf || !buf[0]) return false;
    const char* arr = JsonFindArrayStart(buf, "results");
    const char* p = arr;
    while (p && res.count < 5) {
        const char* objStart = strchr(p, '{');
        const char* objEnd = FindMatchingBraceEnd(objStart);
        if (!objStart || !objEnd) break;

        CitySearchItem& item = res.items[res.count];
        double lat = 0, lon = 0;
        if (JsonFindStringField(objStart, "name", item.name, 48, objEnd) &&
            JsonFindDoubleField(objStart, "latitude", &lat, objEnd) &&
            JsonFindDoubleField(objStart, "longitude", &lon, objEnd)) {
            item.lat = static_cast<float>(lat);
            item.lon = static_cast<float>(lon);
            wchar_t country[32] = {}, admin1[32] = {};
            JsonFindStringField(objStart, "country", country, 32, objEnd);
            JsonFindStringField(objStart, "admin1", admin1, 32, objEnd);
            if (admin1[0] && country[0]) swprintf_s(item.region, L"%s, %s", admin1, country);
            else if (country[0]) lstrcpynW(item.region, country, 48);
            res.count++;
        }
        p = objEnd + 1;
    }
    return res.count > 0;
}

bool WeatherService::ParseNominatimSearch(const char* buf, CitySearchState& res) {
    res.count = 0;
    if (!buf || !buf[0]) return false;
    const char* p = strchr(buf, '[');
    while (p && res.count < 5) {
        const char* objStart = strchr(p, '{');
        const char* objEnd = FindMatchingBraceEnd(objStart);
        if (!objStart || !objEnd) break;

        CitySearchItem& item = res.items[res.count];
        double lat = 0, lon = 0;
        wchar_t disp[128] = {};
        bool gotName = JsonFindStringField(objStart, "name", item.name, 48, objEnd);
        bool gotDisp = JsonFindStringField(objStart, "display_name", disp, 128, objEnd);
        if (!gotName && gotDisp) {
            lstrcpynW(item.name, disp, 48);
            wchar_t* comma = wcschr(item.name, L',');
            if (comma) *comma = 0;
            gotName = item.name[0] != 0;
        }
        if (gotName &&
            JsonFindDoubleField(objStart, "lat", &lat, objEnd) &&
            JsonFindDoubleField(objStart, "lon", &lon, objEnd)) {
            item.lat = static_cast<float>(lat);
            item.lon = static_cast<float>(lon);
            item.region[0] = 0;
            if (gotDisp) {
                const wchar_t* comma = wcschr(disp, L',');
                if (comma && comma[1] == L' ') lstrcpynW(item.region, comma + 2, 48);
                else if (comma) lstrcpynW(item.region, comma + 1, 48);
            }
            res.count++;
        }
        p = objEnd + 1;
    }
    return res.count > 0;
}

const wchar_t* WeatherService::DescribeWeatherCodeRu(int code) {
    if (code == 0) return L"\u042f\u0441\u043d\u043e";
    if (code == 1 || code == 2) return L"\u041c\u0430\u043b\u043e\u043e\u0431\u043b\u0430\u0447\u043d\u043e";
    if (code == 3) return L"\u041f\u0430\u0441\u043c\u0443\u0440\u043d\u043e";
    if (code == 45 || code == 48) return L"\u0422\u0443\u043c\u0430\u043d";
    if (code >= 51 && code <= 57) return L"\u041c\u043e\u0440\u043e\u0441\u044c";
    if ((code >= 61 && code <= 67) || (code >= 80 && code <= 82)) return L"\u0414\u043e\u0436\u0434\u044c";
    if ((code >= 71 && code <= 77) || code == 85 || code == 86) return L"\u0421\u043d\u0435\u0433";
    if (code >= 95) return L"\u0413\u0440\u043e\u0437\u0430";
    return L"\u041e\u0431\u043b\u0430\u0447\u043d\u043e";
}

LiveWeatherKind WeatherService::ClassifyWeather(int code, float windKmh) {
    if (code >= 95 || windKmh >= 34.0f) return LiveWeatherKind::Storm;
    if ((code >= 71 && code <= 77) || code == 85 || code == 86) return LiveWeatherKind::Snow;
    if ((code >= 51 && code <= 67) || (code >= 80 && code <= 82)) return LiveWeatherKind::Rain;
    if (code >= 2) return LiveWeatherKind::Cloudy;
    return LiveWeatherKind::Clear;
}

void WeatherService::Init(const wchar_t* cityName, float lat, float lon) {
    InitializeCriticalSection(&m_lock);
    lstrcpynW(m_pendingCity, (cityName && cityName[0]) ? cityName : L"\u041c\u043e\u0441\u043a\u0432\u0430", 64);
    m_pendingLat = lat;
    m_pendingLon = lon;
    lstrcpynW(m_weather.cityName, m_pendingCity, 64);
    m_weather.lat = lat;
    m_weather.lon = lon;
    m_needForecast = 1;
    m_stopFlag = 0;

    m_hWake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    m_hThread = CreateThread(nullptr, 0, WorkerProc, this, 0, nullptr);
}

void WeatherService::Shutdown() {
    InterlockedExchange(&m_stopFlag, 1);
    if (m_hWake) SetEvent(m_hWake);
    if (m_hThread) {
        WaitForSingleObject(m_hThread, 2500);
        CloseHandle(m_hThread);
        m_hThread = nullptr;
    }
    if (m_hWake) {
        CloseHandle(m_hWake);
        m_hWake = nullptr;
    }
    DeleteCriticalSection(&m_lock);
}

void WeatherService::SetCity(const wchar_t* cityName, float lat, float lon) {
    EnterCriticalSection(&m_lock);
    lstrcpynW(m_pendingCity, (cityName && cityName[0]) ? cityName : L"\u041c\u043e\u0441\u043a\u0432\u0430", 64);
    m_pendingLat = lat;
    m_pendingLon = lon;
    lstrcpynW(m_weather.cityName, m_pendingCity, 64);
    m_weather.lat = lat;
    m_weather.lon = lon;
    m_weather.loading = true;
    m_weather.version++;
    LeaveCriticalSection(&m_lock);

    InterlockedExchange(&m_needForecast, 1);
    if (m_hWake) SetEvent(m_hWake);
}

void WeatherService::RequestRefresh() {
    InterlockedExchange(&m_needForecast, 1);
    if (m_hWake) SetEvent(m_hWake);
}

void WeatherService::RequestCitySearch(const wchar_t* query) {
    EnterCriticalSection(&m_lock);
    lstrcpynW(m_pendingQuery, query ? query : L"", 64);
    m_search.searching = true;
    m_search.error = false;
    m_search.version++;
    LeaveCriticalSection(&m_lock);

    InterlockedExchange(&m_needSearch, 1);
    if (m_hWake) SetEvent(m_hWake);
}

void WeatherService::CopyWeather(WeatherSnapshot* out) const {
    if (!out) return;
    EnterCriticalSection(&m_lock);
    *out = m_weather;
    LeaveCriticalSection(&m_lock);
}

void WeatherService::CopySearch(CitySearchState* out) const {
    if (!out) return;
    EnterCriticalSection(&m_lock);
    *out = m_search;
    LeaveCriticalSection(&m_lock);
}

DWORD WINAPI WeatherService::WorkerProc(LPVOID param) {
    reinterpret_cast<WeatherService*>(param)->WorkerLoop();
    return 0;
}

void WeatherService::FetchForecast(const wchar_t* city, float lat, float lon) {
    wchar_t latS[24] = {}, lonS[24] = {};
    FormatCoordDot(lat, latS, 24);
    FormatCoordDot(lon, lonS, 24);

    wchar_t path[512] = {};
    swprintf_s(path,
               L"/v1/forecast?latitude=%s&longitude=%s"
               L"&current=temperature_2m,relative_humidity_2m,apparent_temperature,weather_code,wind_speed_10m,wind_direction_10m,surface_pressure,precipitation"
               L"&hourly=temperature_2m,weather_code,precipitation_probability"
               L"&daily=weather_code,temperature_2m_max,temperature_2m_min,uv_index_max,precipitation_sum,precipitation_probability_max,sunrise,sunset"
               L"&timezone=auto&forecast_days=7",
               latS, lonS);

    char* buf = static_cast<char*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 49152));
    if (!buf) return;

    WeatherSnapshot next = {};
    lstrcpynW(next.cityName, city, 64);
    next.lat = lat;
    next.lon = lon;

    bool parsed = false;
    if (HttpGetUtf8(L"api.open-meteo.com", path, buf, 49152)) {
        parsed = ParseOpenMeteoForecast(buf, next);
    }
    if (!parsed) {
        // Resilient fallback provider (wttr.in) if api.open-meteo.com is blocked or unresponsive
        wchar_t wttrPath[128] = {};
        swprintf_s(wttrPath, L"/%s,%s?format=j1&lang=ru", latS, lonS);
        if (HttpGetUtf8(L"wttr.in", wttrPath, buf, 49152)) {
            parsed = ParseWttrForecast(buf, next);
        }
    }

    HeapFree(GetProcessHeap(), 0, buf);

    EnterCriticalSection(&m_lock);
    if (next.hasData) {
        next.version = m_weather.version + 1;
        m_weather = next;
    } else {
        m_weather.loading = false;
        m_weather.error = !m_weather.hasData;
        m_weather.version++;
    }
    LeaveCriticalSection(&m_lock);
}

void WeatherService::PerformCitySearch(const wchar_t* query) {
    CitySearchState res = {};
    bool anyHttpOk = false;
    if (query && lstrlenW(query) >= 2) {
        wchar_t enc[200] = {};
        UrlEncodeUtf8W(query, enc, 200);
        char* buf = static_cast<char*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 49152));
        if (buf) {
            wchar_t path[360] = {};
            swprintf_s(path, L"/v1/search?name=%s&count=5&language=ru&format=json", enc);
            if (HttpGetUtf8(L"geocoding-api.open-meteo.com", path, buf, 49152)) {
                anyHttpOk = true;
                ParseOpenMeteoSearch(buf, res);
            }
            if (res.count == 0) {
                // Retry Open-Meteo without language filter for regional/English spellings
                swprintf_s(path, L"/v1/search?name=%s&count=5&format=json", enc);
                if (HttpGetUtf8(L"geocoding-api.open-meteo.com", path, buf, 49152)) {
                    anyHttpOk = true;
                    ParseOpenMeteoSearch(buf, res);
                }
            }
            if (res.count == 0) {
                // Resilient OpenStreetMap Nominatim geocoding fallback
                swprintf_s(path, L"/search?q=%s&format=jsonv2&limit=5&accept-language=ru", enc);
                if (HttpGetUtf8(L"nominatim.openstreetmap.org", path, buf, 49152)) {
                    anyHttpOk = true;
                    ParseNominatimSearch(buf, res);
                }
            }
            HeapFree(GetProcessHeap(), 0, buf);
        }
    }

    EnterCriticalSection(&m_lock);
    res.searching = false;
    res.error = !anyHttpOk && (res.count == 0);
    res.version = m_search.version + 1;
    m_search = res;
    LeaveCriticalSection(&m_lock);
}

void WeatherService::WorkerLoop() {
    uint64_t lastSuccessMs = 0;
    uint64_t lastTryMs = 0;
    while (InterlockedCompareExchange(&m_stopFlag, 0, 0) == 0) {
        if (InterlockedExchange(&m_needSearch, 0) != 0) {
            wchar_t q[64] = {};
            EnterCriticalSection(&m_lock);
            lstrcpynW(q, m_pendingQuery, 64);
            LeaveCriticalSection(&m_lock);
            PerformCitySearch(q);
        }

        uint64_t nowMs = GetTickCount64();
        bool needPeriodic = (lastSuccessMs != 0 && (nowMs - lastSuccessMs) >= 1200000ULL);
        bool retryOffline = (lastSuccessMs == 0 && lastTryMs != 0 && (nowMs - lastTryMs) >= 12000ULL);
        if (InterlockedExchange(&m_needForecast, 0) != 0 || needPeriodic || retryOffline) {
            wchar_t city[64] = {};
            float lat = 0, lon = 0;
            bool okBefore = false;
            EnterCriticalSection(&m_lock);
            lstrcpynW(city, m_pendingCity, 64);
            lat = m_pendingLat;
            lon = m_pendingLon;
            LeaveCriticalSection(&m_lock);
            FetchForecast(city, lat, lon);
            lastTryMs = GetTickCount64();
            EnterCriticalSection(&m_lock);
            okBefore = m_weather.hasData;
            LeaveCriticalSection(&m_lock);
            if (okBefore) lastSuccessMs = lastTryMs;
        }

        WaitForSingleObject(m_hWake, 8000);
    }
}

} // namespace ds
