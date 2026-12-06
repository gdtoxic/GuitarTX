#pragma once

#include <JuceHeader.h>
#include "AudioEngine.h"

// История правок педалборда (Undo / Redo) и Compare с сохранённым пресетом.
//
// Правки не нужно сообщать по одной: poll() (~5 раз в секунду) сравнивает цепочку с последним
// зафиксированным состоянием. Изменение, которое продержалось settlePolls опросов подряд
// (ручку отпустили), становится одним шагом: поворот ручки - один шаг, а не сотня.
// Сравнение идёт в каноничной форме: переключение A/B правкой не считается.
//
// Undo / Redo / Compare меняют только значения, если состав цепочки тот же (без паузы звука),
// и пересобирают цепочку, если педали добавляли, удаляли или переставляли.
// Активный снапшот (A или B) при этом сохраняется.
//
// Все методы вызываются из message thread.
class EditHistory
{
public:
    struct Result
    {
        AudioEngine::ApplyResult apply = AudioEngine::ApplyResult::failed;
        juce::String what;   // что изменилось: имя педали, "Master" или "Pedal chain"

        bool done() const noexcept    { return apply != AudioEngine::ApplyResult::failed; }
        bool rebuilt() const noexcept { return apply == AudioEngine::ApplyResult::rebuilt; }
    };

    explicit EditHistory(AudioEngine& engineToUse, int settlePollsToUse = 1, int maxStepsToUse = 100);

    // Параметры, которые двигает MIDI-экспрессия (wah, whammy...): их движение - не правка,
    // а Undo / Redo / Compare не возвращают их назад (педаль остаётся там, где стоит нога)
    using ParameterFilter = std::function<bool(const juce::String& effectType, const juce::String& parameterId)>;
    void setIgnoredParameters(ParameterFilter filter) { ignored = std::move(filter); }

    // Новая точка отсчёта (загружен пресет, восстановлена сессия): история и Compare сбрасываются
    void reset();

    // Периодический опрос. true - история изменилась (новый шаг или выход из Compare правкой)
    bool poll();

    // Зафиксировать незавершённую правку сразу, не дожидаясь опроса
    void flush();

    bool canUndo() const noexcept { return comparing || ! undoStack.empty(); }
    bool canRedo() const noexcept { return ! comparing && ! redoStack.empty(); }
    int  getNumUndoSteps() const noexcept { return (int) undoStack.size(); }
    int  getNumRedoSteps() const noexcept { return (int) redoStack.size(); }

    // Во время Compare Undo просто возвращает свои правки
    Result undo();
    Result redo();

    // Compare: включить сохранённый пресет (savedPreset - обычная форма createRackState),
    // stopCompare() возвращает свои правки. Правка во время Compare выходит из него:
    // она продолжается от пресета, а своя версия остаётся шагом в истории (Undo вернёт к ней)
    bool isComparing() const noexcept { return comparing; }
    Result startCompare(const juce::XmlElement& savedPreset);
    Result stopCompare();

    // Имя для строки статуса: "Distortion (High Gain)" -> "Distortion"
    static juce::String describeDifference(const juce::XmlElement& before, const juce::XmlElement& after);

private:
    struct State
    {
        std::unique_ptr<juce::XmlElement> full;        // для восстановления
        std::unique_ptr<juce::XmlElement> canonical;   // для сравнения

        bool isValid() const noexcept { return full != nullptr && canonical != nullptr; }
        bool sameAs(const State& other) const;
    };

    State capture() const;
    void stripIgnored(juce::XmlElement& canonical) const;
    void keepIgnoredValues(juce::XmlElement& target, const juce::XmlElement& current) const;
    Result apply(const State& target, const State& current);
    void push(std::vector<State>& stack, State state);
    void commit(State now);
    void leaveCompareByEdit();
    void clearPending();

    AudioEngine& engine;
    ParameterFilter ignored;
    const int settlePolls;
    const size_t maxSteps;

    State committed, pending;
    int stablePolls = 0;
    std::vector<State> undoStack, redoStack;

    bool comparing = false;
    State beforeCompare;   // свои правки на время Compare

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(EditHistory)
};
