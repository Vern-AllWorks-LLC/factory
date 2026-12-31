// The part of libcurl that the samples need.
#pragma once
#include <curl/curl.h>

#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

struct Reply {
    long status = 0;
    std::string body;
};

struct Curl {
    Curl() { curl_global_init(CURL_GLOBAL_DEFAULT); }
    ~Curl() { curl_global_cleanup(); }
};

inline Reply fetch(const std::string &url, long timeout, bool head = false) {
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), curl_easy_cleanup);
    if (!curl) throw std::runtime_error("libcurl does not start");
    Reply reply;
    const auto collect = +[](char *data, std::size_t size, std::size_t n, void *body) {
        static_cast<std::string *>(body)->append(data, size * n);
        return size * n;
    };
    curl_easy_setopt(curl.get(), CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, timeout);
    curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_NOBODY, head ? 1L : 0L);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, collect);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &reply.body);
    if (const CURLcode error = curl_easy_perform(curl.get())) throw std::runtime_error(curl_easy_strerror(error));
    curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &reply.status);
    return reply;
}

inline std::string encode(std::string_view text) {
    std::unique_ptr<char, decltype(&curl_free)> encoded(curl_easy_escape(nullptr, text.data(), static_cast<int>(text.size())), curl_free);
    return encoded ? encoded.get() : "";
}

inline std::string unescape(std::string_view text) {
    static constexpr std::pair<std::string_view, std::string_view> names[] = {
        {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&apos;", "'"}, {"&#39;", "'"}, {"&nbsp;", "\u00a0"}, {"&amp;", "&"}};
    std::string out;
    while (!text.empty()) {
        std::size_t used = 1;
        std::string_view plain = text.substr(0, 1);
        for (const auto &[name, value] : names)
            if (text.starts_with(name)) used = name.size(), plain = value;
        out += plain;
        text.remove_prefix(used);
    }
    return out;
}

inline std::string trim(const std::string &text) {
    const char *space = " \t\r\n";
    const auto from = text.find_first_not_of(space);
    return from == std::string::npos ? "" : text.substr(from, text.find_last_not_of(space) - from + 1);
}
