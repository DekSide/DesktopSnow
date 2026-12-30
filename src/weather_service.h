#pragma once
#include "types.h"
#include "net_json.h"

namespace ds {

struct WeatherDay {
    wchar_t weekday[8] = {};
    int weatherCode = 0;
    float minC = 0.0f;
    float maxC = 0.0f;
};

struct WeatherHour {
    int hour = 0;
    int weatherCode = 0;
    float tempC = 0.0f;
};

struct WeatherSnapshot {
    bool hasData = false;
    bool loading = false;
    bool error = false;
    wchar_t cityName[64] = L"\u041c\u043e\u0441\u043a\u0432\u0430";
    float lat = 55.7558f;
    float lon = 37.6173f;

    float tempC = 0.0f;
    float feelsLikeC = 0.0f;
    float windKmh = 0.0f;
    int windDirDeg = 0;
    int humidityPct = 0;
    int pressureMmHg = 760;
    float uvIndex = 0.0f;
    float precipMm = 0.0f;
    int precipProbPct = 0;
    int weatherCode = 0;
    wchar_t conditionText[48] = {};
    wchar_t sunrise[8] = L"07:00";
    wchar_t sunset[8] = L"19:00";
    wchar_t updatedAt[8] = {};

    int hourlyCount = 0;
    WeatherHour hourly[4] = {};

    int dayCount = 0;
    WeatherDay days[7] = {};
    uint32_t version = 0;
};

struct CitySearchItem {
    wchar_t name[48] = {};
    wchar_t region[48] = {};
    float lat = 0.0f;
    float lon = 0.0f;
};

struct CitySearchState {
    bool searching = false;
    bool error = false;
    int count = 0;
    CitySearchItem items[5] = {};
    uint32_t version = 0;
};

class WeatherService {
public:
    void Init(const wchar_t* cityName, float lat, float lon);
    void Shutdown();

    void SetCity(const wchar_t* cityName, float lat, float lon);
    void RequestRefresh();
    void RequestCitySearch(const wchar_t* query);

    void CopyWeather(WeatherSnapshot* out) const;
    void CopySearch(CitySearchState* out) const;

    static const wchar_t* DescribeWeatherCodeRu(int code);
    static LiveWeatherKind ClassifyWeather(int code, float windKmh);
    static bool ParseOpenMeteoForecast(const char* json, WeatherSnapshot& out);
    static bool ParseWttrForecast(const char* json, WeatherSnapshot& out);
    static bool ParseOpenMeteoSearch(const char* json, CitySearchState& out);
    static bool ParseNominatimSearch(const char* json, CitySearchState& out);

private:
    static DWORD WINAPI WorkerProc(LPVOID param);
    void WorkerLoop();
    void FetchForecast(const wchar_t* city, float lat, float lon);
    void PerformCitySearch(const wchar_t* query);

    mutable CRITICAL_SECTION m_lock = {};
    WeatherSnapshot m_weather = {};
    CitySearchState m_search = {};

    HANDLE m_hThread = nullptr;
    HANDLE m_hWake = nullptr;
    volatile LONG m_stopFlag = 0;
    volatile LONG m_needForecast = 1;
    volatile LONG m_needSearch = 0;

    wchar_t m_pendingCity[64] = {};
    float m_pendingLat = 55.7558f;
    float m_pendingLon = 37.6173f;
    wchar_t m_pendingQuery[64] = {};
};

} // namespace ds
