#include <algorithm>
#include <format>
#include <iostream>
#include <nlohmann/json.hpp>
#include <string>

#include "http.hpp"

using nlohmann::json;

constexpr int days = 5;

json get(const std::string &url) {
    const Reply reply = fetch(url, 15);
    if (reply.status != 200) throw std::runtime_error(std::format("the weather service answered with status {}", reply.status));
    return json::parse(reply.body);
}

bool is_zip(const std::string &place) {
    return place.size() == 5 && std::ranges::all_of(place, [](char c) { return c >= '0' && c <= '9'; });
}

std::string lower(std::string text) {
    for (char &c : text)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return text;
}

json find(const std::string &wanted) {
    const auto comma = wanted.find(',');
    const std::string name = trim(wanted.substr(0, comma));
    const std::string region = comma == std::string::npos ? "" : lower(trim(wanted.substr(comma + 1)));
    std::string url = "https://geocoding-api.open-meteo.com/v1/search?count=20&language=en&format=json&name=" + encode(name);
    if (is_zip(wanted)) url += "&countryCode=US";
    const json answer = get(url);
    for (const json &place : answer.value("results", json::array())) {
        const json codes = place.value("postcodes", json::array());
        const bool right_zip = !is_zip(wanted) || std::ranges::find(codes, json(wanted)) != codes.end();
        const bool right_region = region.empty() || lower(place.value("admin1", "")) == region || lower(place.value("country", "")) == region;
        if (right_zip && right_region) return place;
    }
    throw std::runtime_error("no place found for " + wanted);
}

std::string sky(int code) {
    if (code == 0) return "clear";
    if (code >= 1 && code <= 3) return "cloudy";
    if (code == 45 || code == 48) return "fog";
    if (code >= 51 && code <= 57) return "drizzle";
    if ((code >= 61 && code <= 67) || (code >= 80 && code <= 82)) return "rain";
    if ((code >= 71 && code <= 77) || code == 85 || code == 86) return "snow";
    return code >= 95 && code <= 99 ? "thunderstorms" : "unknown";
}

void report(const std::string &wanted) {
    const json place = find(wanted);
    const json daily = get(std::format("https://api.open-meteo.com/v1/forecast?latitude={:.4f}&longitude={:.4f}"
                                       "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max"
                                       "&temperature_unit=fahrenheit&timezone=auto&forecast_days={}",
                                       place.at("latitude").get<double>(), place.at("longitude").get<double>(), days))
                           .at("daily");
    const std::string name = place.at("name"), region = place.value("admin1", place.value("country", ""));
    std::cout << (region.empty() || region == name ? name : name + ", " + region) << '\n';
    for (std::size_t i = 0; i < daily.at("time").size(); i++) {
        const json &rain = daily.at("precipitation_probability_max").at(i);
        std::cout << std::format("{}  {:.0f} to {:.0f} F, {}{}\n", daily.at("time").at(i).get<std::string>(), daily.at("temperature_2m_min").at(i).get<double>(),
                                 daily.at("temperature_2m_max").at(i).get<double>(), sky(daily.at("weather_code").at(i)),
                                 rain.is_null() ? "" : std::format(", {}% chance of rain or snow", rain.get<int>()));
    }
}

int main(int argc, char **argv) {
    std::string wanted;
    for (int i = 1; i < argc; i++) wanted += std::string(i > 1 ? " " : "") + argv[i];
    wanted = trim(wanted);
    if (wanted.empty()) {
        std::cerr << "give a city or a ZIP code\n";
        return 2;
    }
    Curl curl;
    try {
        report(wanted);
    } catch (const std::exception &problem) {
        std::cerr << problem.what() << '\n';
        return 1;
    }
}
