#pragma once

#include <JuceHeader.h>
#include "AudioEngine.h"

// Библиотека эффектов (боковая панель): карточки по группам с описанием и подсказкой,
// куда педаль обычно ставят; поиск; заготовки маршрутов; советы по текущей цепочке.
//  - карточку можно перетащить на провод схемы (DragAndDrop, описание RouteCanvas::libraryDragPrefix + typeId);
//  - клик по карточке - onAdd (схема вставляет педаль в выбранное "+" или после выбранной педали).
class EffectLibrary : public juce::Component,
                      private juce::Timer
{
public:
    explicit EffectLibrary(AudioEngine& engineToUse);
    ~EffectLibrary() override;

    // Короткое описание и "куда ставить" (для карточек и подсказок)
    struct Info
    {
        const char* typeId;
        const char* description;
        const char* placement;
    };
    static const Info* findInfo(const juce::String& typeId);

    // Мягкие советы по порядку педалей: ничего не запрещают
    static juce::StringArray adviseRoute(const AudioEngine& engine);

    // Заготовки маршрутов: заменяют педали и деление текущего пресета
    enum class Template { basicRig, wetDry, lowHighSplit, dualAmp };
    static juce::String templateName(Template preset);
    static void applyTemplate(AudioEngine& engine, Template preset);

    // Куда добавлять: подпись "Adding to: ..." (пусто - после выбранной педали / в конец).
    // canSplit - показать действие "Split the signal here" для этого места
    void setTargetText(const juce::String& text, bool canSplit = false);

    std::function<void(const juce::String& typeId)> onAdd;
    std::function<void()> onSplitHere;
    std::function<void(Template)> onTemplate;
    std::function<void()> onClose;

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    class CardList;

    void timerCallback() override;

    AudioEngine& engine;

    juce::Label titleLabel, targetLabel, tipsTitle, tipsLabel;
    juce::TextButton closeButton { juce::String::charToString((juce::juce_wchar) 0x00d7) };   // "×"
    juce::TextButton templatesButton { "Route templates..." };
    juce::TextButton splitButton { "Split the signal here" };
    juce::TextEditor searchBox;
    juce::Viewport viewport;
    std::unique_ptr<CardList> cards;
    juce::String lastTips;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(EffectLibrary)
};
