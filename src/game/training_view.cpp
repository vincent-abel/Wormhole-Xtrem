#include "game/training_view.h"

#include <algorithm>
#include <cmath>

#include "core/format.h"

namespace wx {

void drawTraining(ui::Canvas& ui, const Training& training, const Settings& settings, float right, float bottom) {
    if (!training.active()) return;
    using ui::Align;
    using ui::Tone;
    using ui::Type;
    const std::vector<Step>& steps = lessonSteps(training.lesson());
    const int lesson = int(training.lesson()), count = int(steps.size()), done = training.stepIndex();
    const std::string key = keyName(settings.key[int(Action::TutorialNext)]);
    StepText text;
    std::string hint = key + ": skip this step";
    if (!training.finished()) text = stepText(steps[size_t(done)], settings);
    else if (lesson + 1 < kLessonCount) {
        text = {"Lesson done", {std::string("Next: ") + lessonTitle(Lesson(lesson + 1)) + "."}};
        hint = key + ": next lesson";
    } else {
        text = {"You know it all", {"A whole universe is waiting. The guide, in the", "menu, keeps what you have just learnt."}};
        hint = key + ": back to your game";
    }
    const bool ticked = training.progress() >= 1.0;
    const float pad = ui.px(18), gap = ui.px(5), lh = ui.lineHeight(), title = ui.lineHeight(Type::Title), label = ui.lineHeight(Type::Label), small = ui.lineHeight(Type::Small);
    float w = ui.px(400);
    for (const std::string& line : text.how) w = std::max(w, std::round(ui.textWidth(line) + 2 * pad));
    const float h = std::round(ui.px(14) + label + ui.px(10) + ui.px(4) + ui.px(14) + title + ui.px(8) + float(text.how.size()) * (lh + gap) + ui.px(10) + small + ui.px(14));
    const float x = std::round(right - w), y0 = std::round(bottom - h);
    ui.panel({x, y0, w, h}, 0.82f, true);
    float y = y0 + ui.px(14);
    ui.text(x + pad, y, fmt("Lesson %d  -  %s", lesson + 1, lessonTitle(training.lesson())), Type::Label, ui.tone(Tone::Accent));
    ui.text(x + w - pad, y, fmt("%d / %d", std::min(done + 1, count), count), Type::Label, ui.tone(Tone::Dim), Align::Right);
    y += label + ui.px(10);
    // A mark for each step: full once done, filling for the current one.
    const float each = (w - 2 * pad - gap * float(count - 1)) / float(count);
    for (int i = 0; i < count; ++i) {
        const float level = i < done ? 1.0f : i == done ? ui.eased("tutorial-step", float(training.progress()), 8.0f) : 0.0f;
        ui.progress({x + pad + float(i) * (each + gap), y, each, ui.px(4)}, level, Tone::Accent);
    }
    y += ui.px(4) + ui.px(14);
    ui.text(x + pad, y, ticked ? "Done" : text.what, Type::Title, ui.tone(ticked ? Tone::Accent : Tone::Text));
    y += title + ui.px(8);
    for (const std::string& line : text.how) {
        ui.text(x + pad, y, line, Type::Body, ui.tone(Tone::Text, ticked ? 0.45f : 0.86f));
        y += lh + gap;
    }
    ui.hints(x + w - pad, y + ui.px(10), hint, Align::Right);
}

}  // namespace wx
