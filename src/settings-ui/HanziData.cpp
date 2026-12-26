#include "pch.h"

#include "HanziData.h"

#include <algorithm>
#include <fstream>
#include <set>
#include <sstream>
#include <tuple>

using winrt::hstring;

namespace {

// The last `set` that belongs to a charset.
int LastSet(nova::Charset charset) {
    return charset == nova::Charset::Big5 ? 0 : charset == nova::Charset::Big5Hkscs ? 1
                                                                                    : 2;
}

}  // namespace

bool HanziData::Load(std::wstring const& path) {
    std::ifstream file(path.c_str());
    if (!file) {
        return false;
    }
    std::string line;
    while (std::getline(file, line)) {
        std::istringstream in(line);
        std::string kind, text;
        in >> kind;
        if (kind == "R") {
            Radical r{};
            if (in >> r.number >> text >> r.strokes) {
                r.text = winrt::to_hstring(text);
                radicals_.push_back(std::move(r));
            }
        } else if (kind == "C") {
            Item c{};
            if (in >> text >> c.strokes >> c.radical >> c.rest >> c.set) {
                c.text = winrt::to_hstring(text);
                items_.push_back(std::move(c));
            }
        }
    }
    std::stable_sort(items_.begin(), items_.end(), [](Item const& a, Item const& b) {
        return std::tie(a.set, a.radical, a.rest) < std::tie(b.set, b.radical, b.rest);
    });
    return !items_.empty();
}

std::vector<int> HanziData::StrokeCounts(nova::Charset charset) const {
    std::set<int> counts;
    for (Item const& c : items_) {
        if (c.set <= LastSet(charset)) {
            counts.insert(c.strokes);
        }
    }
    return {counts.begin(), counts.end()};
}

std::vector<int> HanziData::RadicalStrokeCounts() const {
    std::set<int> counts;
    for (Radical const& r : radicals_) {
        counts.insert(r.strokes);
    }
    return {counts.begin(), counts.end()};
}

std::vector<int> HanziData::RestCounts(int radical, nova::Charset charset) const {
    std::set<int> counts;
    for (Item const& c : items_) {
        if (c.set <= LastSet(charset) && c.radical == radical) {
            counts.insert(c.rest);
        }
    }
    return {counts.begin(), counts.end()};
}

std::vector<hstring> HanziData::WithStrokes(int strokes, nova::Charset charset) const {
    std::vector<hstring> found;
    for (Item const& c : items_) {
        if (c.set <= LastSet(charset) && c.strokes == strokes) {
            found.push_back(c.text);
        }
    }
    return found;
}

std::vector<hstring> HanziData::WithRadical(int radical, int rest, nova::Charset charset) const {
    std::vector<hstring> found;
    for (Item const& c : items_) {
        if (c.set <= LastSet(charset) && c.radical == radical && (rest < 0 || c.rest == rest)) {
            found.push_back(c.text);
        }
    }
    return found;
}
