#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>

#include "utf8.hpp"

std::string escape(std::string_view text) {
    std::string out;
    for (char c : text) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        case '\'': out += "&#39;"; break;
        default: out += c;
        }
    }
    return out;
}

std::string_view trim(std::string_view text) {
    const char *space = " \t\r\n";
    const auto from = text.find_first_not_of(space);
    return from == std::string_view::npos ? "" : text.substr(from, text.find_last_not_of(space) - from + 1);
}

std::string body(std::string_view notes) {
    std::string out;
    bool in_list = false;
    for (std::size_t start = 0; start <= notes.size();) {
        const auto end = std::min(notes.find('\n', start), notes.size());
        const auto line = trim(notes.substr(start, end - start));
        start = end + 1;
        const bool item = line.starts_with("- ");
        if (item != in_list) out += item ? "<ul>\n" : "</ul>\n";
        in_list = item;
        if (item) out += "<li>" + escape(trim(line.substr(2))) + "</li>\n";
        else if (line.starts_with("# ")) out += "<h1>" + escape(trim(line.substr(2))) + "</h1>\n";
        else if (!line.empty()) out += "<p>" + escape(line) + "</p>\n";
    }
    return in_list ? out + "</ul>\n" : out;
}

int main(int argc, char **argv) {
    if (argc != 3) {
        std::cerr << "give a text file and the page to write\n";
        return 2;
    }
    std::ifstream in(argv[1], std::ios::binary);
    const std::string notes{std::istreambuf_iterator<char>(in), {}};
    if (!in || !valid_utf8(notes)) {
        std::cerr << "cannot read " << argv[1] << '\n';
        return 1;
    }
    std::ofstream out(argv[2], std::ios::binary);
    out << "<!DOCTYPE html>\n<html lang=\"en\">\n<meta charset=\"utf-8\">\n<title>" << escape(argv[1]) << "</title>\n" << body(notes) << "</html>\n";
    if (!out.flush()) {
        std::cerr << "cannot write " << argv[2] << '\n';
        return 1;
    }
}
