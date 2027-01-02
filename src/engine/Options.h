// NovaChangJie - user-configurable behaviour shared by the engine, the text
// service and the settings application.
#pragma once

#include <cstddef>
#include <cstdint>

namespace nova {

enum class CangjieVersion : uint32_t {
    V5 = 0,
    V3 = 1,
    Mixed = 2
};  // Mixed: 三五代混打
enum class Charset : uint32_t {
    All = 0,
    Big5Hkscs = 1,
    Big5 = 2
};
enum class CandidateOrder : uint32_t {
    Frequency = 0,
    Traditional = 1
};
enum class CodeHints : uint32_t {
    Full = 0,
    Remaining = 1,
    None = 2
};  // 完整字根, 其餘字根, 不顯示
enum class CandidateLayout : uint32_t {
    Vertical = 0,
    Horizontal = 1
};
// What tapping a Shift key does.
enum class ShiftAction : uint32_t {
    CommitBeforeCursor = 0,
    ToggleChinese = 1,
    None = 2
};
// The arrow key that changes the character at the cursor; the other one lists the choices.
enum class SwitchKey : uint32_t {
    None = 0,
    Up = 1,
    Down = 2
};
enum class PrefixKey : uint32_t {
    Grave = 0,
    Apostrophe = 1
};

// The defaults follow Microsoft New ChangJie / New Quick 2010.
struct Options {
    CangjieVersion version = CangjieVersion::V3;
    Charset charset = Charset::All;
    CandidateOrder order = CandidateOrder::Frequency;
    CandidateLayout layout = CandidateLayout::Vertical;
    uint32_t pageSize = 9;        // 5..9
    uint32_t fontSize = 18;       // Points at 96 DPI scale.
    bool useCodeColors = true;    // Show codes in codeColor and errorColor; off: the text colour.
    uint32_t codeColor = 0x008000;   // The radicals being typed (0x00BBGGRR): green.
    uint32_t errorColor = 0x0000E0;  // A code with no character (0x00BBGGRR, like COLORREF): red.

    bool sentenceMode = true;     // 智慧選字: compose whole sentences like 新注音.
    bool wordPairs = true;        // 智慧選字 scores which words follow which (bigram model).
    bool neuralRerank = true;     // 智慧選字 asks the neural model (NovaChangJieLM) to re-rank.
    bool codeCandidates = false;  // Sentence mode: list candidates while typing a code.
    bool quick = false;           // 速成: first + last radical. Set by the active profile; not saved.
    bool association = false;     // 聯想詞 after committing.
    bool prediction = false;      // Show characters whose code begins with the input.
    bool zWildcard = true;        // Z after the first key of a code is a wildcard, like *.
    bool spaceCommits = false;    // Sentence mode: Space sends the sentence; off: it types a space.
    bool punctuationCommits = false;  // Sentence mode: ，。；？！ send the sentence.
    bool escapeCommits = false;   // Sentence mode: Esc sends the sentence; off: it clears it.
    bool changeHints = true;      // Sentence mode: highlight characters the last conversion changed.
    SwitchKey switchKey = SwitchKey::Up;  // Sentence mode.
    bool autoCommitUnique = false;  // Commit when only one candidate can match.
    bool autoCommitOnOverflow = false;  // 6th key commits the first candidate.
    bool learning = true;         // Adaptive candidate order.
    bool showLetters = false;     // Show "oiar" instead of 人戈日口.
    bool traditionalLook = false; // 傳統模式: radicals in a small box, classic candidate list.
    bool outputSimplified = false;  // 輸出簡體中文.
    ShiftAction leftShift = ShiftAction::ToggleChinese;
    ShiftAction rightShift = ShiftAction::ToggleChinese;
    bool startInChinese = false;
    bool startFullShape = false;
    bool chinesePunctuation = false;
    bool ctrlPunctuation = true;  // Ctrl+punctuation types ，。；、【】.
    PrefixKey prefixKey = PrefixKey::Grave;  // 多功能前導字元鍵
    CodeHints codeHints = CodeHints::Remaining;  // Shown beside predicted candidates; wildcard matches show the full code unless None.
    bool prefixHints = true;      // List what can follow the prefix key.
    bool beep = true;             // Beep when a code has no character.

    // Sentence search size (not saved; ncj-eval changes them for experiments).
    size_t sentenceBeam = 16;         // Partial sentences kept per position.
    size_t sentenceBeamPerWord = 16;  // ... of which at most this many end in the same word.
    size_t sentenceAlternatives = 16; // Whole sentences re-ranked by the neural model.
    size_t sentenceFirstChars = 100;  // Most likely first characters searched for words.
    double outsideBig5Penalty = 5.0;  // Characters and words outside Big5 and HKSCS (tuned with ncj-eval --rare).
    // The neural log-probability counts this much in the sentence score. A
    // Quick code says less about the character, so the context counts more.
    double neuralWeight = 0.75;       // ChangJie.
    double neuralWeightQuick = 1.25;
    double cantonesePenalty = 5.0;    // 冇 with no other Cantonese character in the sentence (tuned with ncj-eval --canto).
};

}  // namespace nova
