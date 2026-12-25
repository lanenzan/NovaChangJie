// NovaChangJie 輸入法整合器 - stroke counts and radicals for 筆劃 and 部首查詢, read
// from nova-hanzi.txt (written by tools/fetch-data.ps1, which describes it).
#pragma once

#include <string>
#include <vector>

#include "Options.h"

struct HanziData {
    struct Radical {
        int number;
        int strokes;
        winrt::hstring text;
    };

    bool Load(std::wstring const& path);

    std::vector<Radical> const& Radicals() const { return radicals_; }
    // Only characters of `charset`; the most widely used sets come first.
    std::vector<int> StrokeCounts(nova::Charset charset) const;
    std::vector<int> RadicalStrokeCounts() const;
    std::vector<int> RestCounts(int radical, nova::Charset charset) const;  // Strokes besides the radical.
    std::vector<winrt::hstring> WithStrokes(int strokes, nova::Charset charset) const;
    std::vector<winrt::hstring> WithRadical(int radical, int rest, nova::Charset charset) const;  // rest -1: any.

private:
    struct Item {
        winrt::hstring text;
        int strokes, radical, rest, set;
    };
    std::vector<Radical> radicals_;
    std::vector<Item> items_;  // By set, radical and strokes besides the radical.
};
