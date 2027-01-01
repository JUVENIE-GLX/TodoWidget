#pragma once
#include <windows.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace todo {
using Json = nlohmann::json;

inline std::string utf8(const std::wstring& s) {
    if (s.empty()) return {};
    const auto n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0,
                                       nullptr, nullptr);
    if (!n) throw std::runtime_error("Invalid UTF-16");
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), int(s.size()), out.data(), n, nullptr,
                        nullptr);
    return out;
}

inline std::wstring wide(const std::string& s) {
    if (s.empty()) return {};
    const auto n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0);
    if (!n) throw std::runtime_error("Invalid UTF-8");
    std::wstring out(n, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), out.data(), n);
    return out;
}

inline std::string dayKey(const SYSTEMTIME& local) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%04d-%02d-%02d", local.wYear, local.wMonth, local.wDay);
    return buf;
}

inline std::wstring trimmed(const std::wstring& value) {
    constexpr auto space = L" \t\r\n\v\f\u00a0\ufeff\u1680\u2000\u2001\u2002\u2003\u2004"
                           L"\u2005\u2006\u2007\u2008\u2009\u200a\u2028\u2029\u202f\u205f\u3000";
    auto start = value.find_first_not_of(space);
    if (start == std::wstring::npos) return {};
    return value.substr(start, value.find_last_not_of(space) - start + 1);
}

struct Task {
    std::wstring text;
    bool done;
    // Cache the exact UTF-8 object. Editing a single task never re-encodes the rest.
    std::string encoded;

    static Task fromJson(const Json& obj) {
        return {wide(obj.at("text").get_ref<const std::string&>()), obj.value("done", false), obj.dump()};
    }
    void update(const std::wstring& newText, bool newDone) {
        // Carry unknown fields (for example old IDs or tags) through changes.
        auto obj = Json::parse(encoded);
        obj["text"] = utf8(newText);
        obj["done"] = newDone;
        encoded = obj.dump();
        text = newText;
        done = newDone;
    }
};

// Only the current date is mutable in the UI. The view always uses this order.
class Board {
    std::string prefix;
    std::vector<Task> tasks;

    static void validate(const Json& all) {
        if (!all.is_object()) throw std::runtime_error("Expected calendar");
        for (auto it = all.begin(); it != all.end(); ++it) {
            const auto& key = it.key();
            if (key.size() != 10 || key[4] != '-' || key[7] != '-' ||
                key.find_first_not_of("0123456789-") != std::string::npos ||
                std::count(key.begin(), key.end(), '-') != 2 || !it->is_array())
                throw std::runtime_error("Expected ISO date and list");
            for (const auto& t : *it) {
                if (!t.is_object() || !t.contains("text") || !t["text"].is_string() ||
                    (t.contains("done") && !t["done"].is_boolean()))
                    throw std::runtime_error("Invalid task");
            }
        }
    }
    size_t insertPending(Task task) {
        auto where = std::find_if(tasks.begin(), tasks.end(), [](const Task& t) { return t.done; });
        auto inserted = tasks.insert(where, std::move(task));
        return size_t(inserted - tasks.begin());
    }

  public:
    std::string day;
    size_t size() const { return tasks.size(); }
    const Task& operator[](size_t i) const { return tasks.at(i); }

    // Returns true only if inheritance, cleanup or deduplication changed the data.
    bool load(Json all, const std::string& date) {
        validate(all);
        day = date;
        bool changed = !all.contains(day);
        if (changed) {
            // Use precisely the most recent earlier day, including an empty one.
            const auto& dates = all.get_ref<const Json::object_t&>();
            auto prior = dates.lower_bound(day);
            Json inherited = Json::array();
            if (prior != dates.begin()) {
                for (const auto& task : std::prev(prior)->second)
                    if (!task.value("done", false)) inherited.push_back(task);
            }
            all[day] = std::move(inherited);
        }

        tasks.clear();
        tasks.reserve(all[day].size());
        std::unordered_set<std::string> seen;
        for (const auto& obj : all[day]) {
            if (seen.emplace(obj.at("text").get_ref<const std::string&>()).second)
                tasks.push_back(Task::fromJson(obj));
            else
                changed = true;
        }
        all.erase(day);

        for (auto it = all.begin(); it != all.end() && it.key() < day;) {
            auto& items = it->get_ref<Json::array_t&>();
            auto end = std::remove_if(items.begin(), items.end(),
                                      [](const Json& t) { return t.value("done", false); });
            if (end != items.end()) {
                items.erase(end, items.end());
                changed = true;
            }
            if (items.empty()) {
                it = all.erase(it);
                changed = true;
            } else
                ++it;
        }
        // Reuse the serialized history until the local date changes.
        prefix = all.dump();
        prefix.pop_back();
        if (!all.empty()) prefix += ',';
        prefix += Json(day).dump() + ":[";
        return changed;
    }

    std::string snapshot() const {
        size_t bytes = prefix.size() + 2;
        for (const Task& t : tasks) bytes += t.encoded.size() + 1;
        std::string result;
        result.reserve(bytes);
        result += prefix;
        for (const Task& t : tasks) {
            result += t.encoded;
            result += ',';
        }
        if (!tasks.empty()) result.pop_back();
        // The explicit empty date prevents cleared tasks coming back on restart.
        result += "]}";
        return result;
    }

    size_t add(const std::wstring& text) {
        return insertPending(Task::fromJson({{"text", utf8(text)}, {"done", false}}));
    }

    bool edit(size_t i, const std::wstring& text) {
        if (i >= size() || text.empty() || text == tasks[i].text) return false;
        tasks[i].update(text, tasks[i].done);
        return true;
    }

    size_t toggle(size_t i) {
        auto& task = tasks.at(i);
        task.update(task.text, !task.done);
        Task moved = std::move(task);
        erase(i);
        if (!moved.done) return insertPending(std::move(moved));
        tasks.push_back(std::move(moved));
        return tasks.size() - 1;
    }

    void erase(size_t i) { tasks.erase(tasks.begin() + i); }

    void move(size_t from, size_t to) {
        if (from >= size() || to >= size() || from == to) return;
        auto first = tasks.begin();
        if (from < to)
            std::rotate(first + from, first + from + 1, first + to + 1);
        else
            std::rotate(first + to, first + from, first + from + 1);
    }

    enum class Clear { Completed, Pending, All };
    bool clear(Clear what) {
        auto n = size();
        tasks.erase(std::remove_if(tasks.begin(), tasks.end(),
                                   [what](const Task& task) {
                                       return what == Clear::All || task.done == (what == Clear::Completed);
                                   }),
                    tasks.end());
        return n != size();
    }
};
} // namespace todo
