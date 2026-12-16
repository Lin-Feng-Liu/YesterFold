#include "diary_format.h"

#include "ui_render.h"
#include "agent_entry.h"
#include "agent_inbox.h"

#include <cstdio>
#include <sstream>

namespace {
using Json = nlohmann::json;

bool separator(const std::string& line) {
    if (line.size() < 6 || line.size() % 3) return false;
    for (size_t i = 0; i < line.size(); i += 3)
        if (line.compare(i, 3, "—")) return false;
    return true;
}

std::string header(const Json& row) {
    std::string time = row.value("time", "");
    if (!agent::attributed(row)) return time + ";";
    const auto& meta = row["agent"];
    std::string stamp = meta.value("posted", "");
    if (stamp.size() == 19) time = stamp.substr(11);
    auto source = meta.value("source", "");
    return time + ";" + agent::byline(row) + (source.empty() ? "" : " [" + source + "]");
}

// Only accept an attribution on a dedicated time header. Imported rows are
// descriptive history, never a live delivery with a withdrawal ID.
bool parseHeader(std::string line, const std::string& date, Json& row) {
    if (line.size() < 6 || line[0] < '0' || line[0] > '9') return false;
    if (!line.compare(2, 3, "：")) line.replace(2, 3, ":");
    if (line.size() >= 3 && line.compare(line.size() - 3, 3, "；") == 0)
        line.replace(line.size() - 3, 3, ";");
    auto sep = line.find(';');
    if (sep != 5 && sep != 8) return false;
    std::string time = line.substr(0, sep);
    auto stamp = date + " " + time + (sep == 5 ? ":00" : "");
    if (agent::calendarDay(stamp) < 0) return false;
    Json parsed{{"time", time.substr(0, 5)}};
    if (sep + 1 != line.size()) {
        const std::string open = "  「", close = "代写」", revised = "代写 · 已修订」";
        auto tail = line.substr(sep + 1);
        if (tail.compare(0, open.size(), open)) return false;
        auto end = tail.find("代写", open.size());
        if (end == std::string::npos) return false;
        std::string name = tail.substr(open.size(), end - open.size());
        if (!agent::validName(name)) return false;
        bool edited = tail.compare(end, revised.size(), revised) == 0;
        if (!edited && tail.compare(end, close.size(), close)) return false;
        auto source = tail.substr(end + (edited ? revised.size() : close.size()));
        if (!source.empty()) {
            if (source.size() < 4 || source.compare(0, 2, " [") || source.back() != ']') return false;
            source = source.substr(2, source.size() - 3);
            if (!agent::validSource(source)) return false;
        }
        parsed["agent"] = {{"name", name}, {"source", source}, {"edited", edited}, {"posted", stamp}};
    } else if (sep != 5) return false;
    row = std::move(parsed);
    return true;
}

bool needsEscape(const std::string& line) {
    Json ignored;
    return (!line.empty() && line.front() == '\\') || separator(line) ||
           parseHeader(line, "2000/01/01", ignored);
}
} // namespace

std::vector<nlohmann::json> parseDiaryPlain(const std::string& text) {
    std::vector<Json> entries;
    Json entry, row;
    std::string date, body, line;
    auto finishRow = [&]() {
        if (row.is_null()) return;
        if (!body.empty() && body.back() == '\n') body.pop_back();
        if (!body.empty() && body.back() == '\n') body.pop_back();
        row["content"] = std::move(body);
        body.clear();
        entry["segments"].push_back(std::move(row));
        row = nullptr;
    };
    auto finishDay = [&]() {
        finishRow();
        if (!entry.is_null() && !entry["segments"].empty()) entries.push_back(std::move(entry));
        entry = nullptr;
    };
    std::istringstream stream(text);
    bool needDate = false;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.compare(0, 3, "\xef\xbb\xbf")) line.erase(0, 3);
        if (separator(line)) {
            finishDay();
            needDate = true;
        } else if (needDate) {
            int y, m, d;
            char extra;
            if (std::sscanf(line.c_str(), "%4d/%2d/%2d%c", &y, &m, &d, &extra) != 3) continue;
            char buf[32];
            std::snprintf(buf, sizeof buf, "%04d/%02d/%02d", y, m, d);
            date = buf;
            if (agent::calendarDay(date + " 00:00:00") < 0) continue;
            entry = {{"year", y}, {"month", m}, {"day", d}, {"segments", Json::array()}};
            needDate = false;
        } else if (!entry.is_null()) {
            Json next;
            if (parseHeader(line, date, next)) {
                finishRow();
                row = std::move(next);
            } else if (!row.is_null()) {
                if (!line.empty() && line.front() == '\\' && needsEscape(line.substr(1))) line.erase(0, 1);
                body += line + "\n";
            }
        }
    }
    finishDay();
    return entries;
}

void displaySegments(const nlohmann::json& entry) {
    if (!entry.contains("segments") || !entry["segments"].is_array()) return;
    for (const auto& seg : entry["segments"]) {
        std::string time = seg.value("time", "");
        std::string content = seg.value("content", "");
        wprint(L"  ");
        wprint(utf8_to_wstring(time));
        wprintln(utf8_to_wstring(";" + agent::byline(seg)));
        if (!content.empty()) {
            wprintln(utf8_to_wstring(content));
        }
        wprintln();
    }
}

std::string formatDiaryPlain(const nlohmann::json& entry) {
    int y = entry.value("year", 0);
    int m = entry.value("month", 0);
    int d = entry.value("day", 0);
    std::string result;
    result += "————————————————————————\n";
    result += std::to_string(y) + "/" + std::to_string(m) + "/" + std::to_string(d) + "\n";
    result += "\n";

    if (entry.contains("segments") && entry["segments"].is_array()) {
        for (const auto& seg : entry["segments"]) {
            std::string content = seg.value("content", "");
            result += header(seg) + "\n";
            std::istringstream lines(content);
            std::string line;
            while (std::getline(lines, line)) {
                if (needsEscape(line)) result += "\\";
                result += line + "\n";
            }
            if (!content.empty() && content.back() == '\n') result += "\n";
            result += "\n";
        }
    }
    return result;
}

void printDiary(const nlohmann::json& entry) {
    int y = entry.value("year", 0);
    int m = entry.value("month", 0);
    int d = entry.value("day", 0);

    wprintln(L"————————————————————————");
    wprintln(utf8_to_wstring(std::to_string(y) + "/" + std::to_string(m) + "/" + std::to_string(d)));
    wprintln();

    if (entry.contains("segments") && entry["segments"].is_array()) {
        for (const auto& seg : entry["segments"]) {
            std::string time = seg.value("time", "");
            std::string content = seg.value("content", "");
            wprint(utf8_to_wstring(time));
            wprintln(utf8_to_wstring(";" + agent::byline(seg)));
            if (!content.empty()) {
                wprintln(utf8_to_wstring(content));
            }
            wprintln();
        }
    }
}
