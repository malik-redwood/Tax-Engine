// Minimal CSV reading: comma-separated, first row is a header, no quoted fields.
#pragma once
#include <fstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace taxengine::csv {

inline std::vector<std::string> split(const std::string& line) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : line) {
        if (c == ',') { out.push_back(cur); cur.clear(); }
        else if (c != '\r') cur.push_back(c);
    }
    out.push_back(cur);
    return out;
}

struct Table {
    std::unordered_map<std::string, std::size_t> col;
    std::vector<std::vector<std::string>> rows;
    const std::string& get(const std::vector<std::string>& row, const std::string& name) const {
        auto it = col.find(name);
        if (it == col.end()) throw std::invalid_argument("missing column: " + name);
        return row.at(it->second);
    }
};

inline Table read(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot open " + path);
    Table t;
    std::string line;
    if (!std::getline(in, line)) throw std::runtime_error("empty file: " + path);
    auto header = split(line);
    for (std::size_t i = 0; i < header.size(); ++i) t.col[header[i]] = i;
    while (std::getline(in, line)) {
        if (line.empty() || line == "\r") continue;
        auto row = split(line);
        if (row.size() != header.size())
            throw std::invalid_argument(path + ": row has " + std::to_string(row.size()) +
                                        " fields, header has " + std::to_string(header.size()));
        t.rows.push_back(std::move(row));
    }
    return t;
}

}  // namespace taxengine::csv
