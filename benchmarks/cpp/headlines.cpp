#include <cstdlib>
#include <format>
#include <future>
#include <iostream>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "http.hpp"

struct Story {
    std::string title, link;
};

struct Source {
    std::string name, url;
};

const Source sources[] = {
    {"NPR News", "https://feeds.npr.org/1001/rss.xml"},
    {"NPR National", "https://feeds.npr.org/1003/rss.xml"},
    {"PBS NewsHour", "https://www.pbs.org/newshour/feeds/rss/headlines"},
};

std::optional<std::string> between(const std::string &text, const std::string &open, const std::string &close) {
    const auto from = text.find(open);
    const auto to = from == std::string::npos ? from : text.find(close, from + open.size());
    if (to == std::string::npos) return std::nullopt;
    return text.substr(from + open.size(), to - from - open.size());
}

std::string content(const std::string &xml, const std::string &name) {
    const std::string inside = between(xml, "<" + name + ">", "</" + name + ">").value_or("");
    std::string text = between(inside, "<![CDATA[", "]]>").value_or(unescape(trim(inside)));
    // Control characters can do more in a terminal than show.
    for (std::size_t i = 0; i < text.size(); i++) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c < 32 || c == 127) text[i] = ' ';
        else if (c == 0xC2 && i + 1 < text.size() && static_cast<unsigned char>(text[i + 1]) < 0xA0) text.replace(i, 2, " ");
    }
    return trim(text);
}

std::vector<Story> gather(const std::string &url) {
    const Reply reply = fetch(url, 15);
    if (reply.status != 200) throw std::runtime_error(std::format("status {}", reply.status));
    std::vector<Story> stories;
    for (auto at = reply.body.find("<item>"); at != std::string::npos; at = reply.body.find("<item>", at + 1)) {
        const auto end = reply.body.find("</item>", at);
        if (end == std::string::npos) break;
        const std::string item = reply.body.substr(at, end - at);
        if (Story story{content(item, "title"), content(item, "link")}; !story.title.empty()) stories.push_back(story);
    }
    return stories;
}

int main(int argc, char **argv) {
    const int count = argc > 1 ? std::atoi(argv[1]) : 5;
    if (count < 1) {
        std::cerr << "give the number of headlines, such as 5\n";
        return 2;
    }
    Curl curl;
    std::vector<std::future<std::vector<Story>>> pages;
    for (const Source &source : sources) pages.push_back(std::async(std::launch::async, gather, source.url));
    std::set<std::string> seen;
    std::size_t failures = 0;
    for (std::size_t i = 0; i < pages.size(); i++) {
        std::cout << sources[i].name << '\n';
        try {
            int shown = 0;
            for (const Story &story : pages[i].get())
                if (shown < count && seen.insert(story.title).second) std::cout << "  " << story.title << "\n    " << story.link << '\n', shown++;
        } catch (const std::exception &problem) {
            std::cerr << "  " << problem.what() << '\n';
            failures++;
        }
    }
    return failures == std::size(sources);
}
