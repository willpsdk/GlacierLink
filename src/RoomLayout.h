#pragma once
namespace GL::Room {
constexpr float kWidth = 760, kSide = 40, kTallest = 400;
constexpr float kName = 30, kNameSize = 18, kTitle = 52, kTitleSize = 40, kRule = 108, kRuleHeight = 2;
constexpr float kHeading = 134, kHeadingSize = 18, kBoxes = 168, kBoxHeight = 100, kNoteSize = 20, kHintSize = 18, kBarHeight = 58;
struct Layout { float height, note, bar , hint; int noteLines; };
constexpr Layout Place(bool boxes, bool bar) {
    Layout l{}; l.height = bar ? 400.f : 345.f; l.bar = bar ? l.height - kBarHeight : 0; l.hint = bar ? l.bar + (kBarHeight - kHintSize) / 2 : 0;
    l.note = boxes ? kBoxes + kBoxHeight + (bar ? 14.f : 24.f) : 200.f; l.noteLines = 2; return l;
}
}
