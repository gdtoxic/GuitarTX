#pragma once

#include <JuceHeader.h>
#include "AudioEngine.h"

class PedalTile;

// Педалборд v0.7: маршрут сигнала как схема из педалей-картинок.
//
//   IN -> [main] -> <Split> -+-> [A] -+-> <Merge> -> [post] -> OUT
//                            +-> [B] -+
//
//  - педаль перетаскивается внутри ряда и между рядами (подсветка места вставки);
//  - ромбы Split / Merge перетаскиваются вдоль цепочки - меняется место деления;
//  - "+" на каждом проводе: добавить педаль в это место или разделить сигнал здесь;
//  - клик по педали - её параметры внизу; по футсвитчу - вкл / выкл;
//    клик по ромбу - параметры Split (режим, частота) или Merge (уровни, панорама веток);
//  - правый клик: меню педали (дублировать, удалить, MIDI) или маршрута (Blend, убрать деление).
// Родитель должен быть juce::DragAndDropContainer (тот же, что для библиотеки эффектов).
class RouteCanvas : public juce::Component,
                    public juce::DragAndDropTarget,
                    private juce::Timer
{
public:
    explicit RouteCanvas(AudioEngine& engineToUse);
    ~RouteCanvas() override;

    // Пересоздать педали по движку (после загрузки пресета, Undo и т.п.)
    void refresh();

    EffectBase* getSelectedEffect() const noexcept { return selected; }
    void setSelectedEffect(EffectBase* effect);   // педаль, Split или Merge; nullptr - ничего

    std::function<void(EffectBase*)> onSelectionChanged;
    std::function<void()>            onRackChanged;
    std::function<void(EffectBase&, juce::Component&)> onPedalMidiMenu;   // MIDI Learn футсвитча педали

    // Ширина, нужная схеме (для прокрутки в Viewport)
    int getPreferredWidth() const;

    // Куда встанет педаль, брошенная из библиотеки
    struct Slot
    {
        AudioEngine::Lane lane = AudioEngine::Lane::main;
        int index = 0;
        juce::Point<float> position;   // центр "+" на проводе
    };

    // Вставка нового эффекта (из меню "+" или из библиотеки). false - нельзя в этот ряд
    bool addEffectAt(const juce::String& typeId, const Slot& slot);

    // Меню "+" по группам; onPickerSortChanged - сохранить порядок
    static void setPickerAlphabetical(bool shouldBeAlphabetical) noexcept { pickerAlphabetical = shouldBeAlphabetical; }
    static bool isPickerAlphabetical() noexcept                           { return pickerAlphabetical; }
    std::function<void()> onPickerSortChanged;

    // Клик по "+": true - место принято (например, библиотекой эффектов), иначе - меню "+"
    std::function<bool(const Slot&)> onAddRequested;

    // "Путь A, позиция 2" - для подписей
    juce::String describeSlot(const Slot& slot) const;

    static const juce::var pedalDragDescription;
    static constexpr const char* libraryDragPrefix = "GuitarTX.Library:";

    void paint(juce::Graphics& g) override;
    void paintOverChildren(juce::Graphics& g) override;
    void resized() override;

    void mouseMove(const juce::MouseEvent& e) override;
    void mouseExit(const juce::MouseEvent& e) override;
    void mouseDown(const juce::MouseEvent& e) override;
    void mouseDrag(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent& e) override;

    bool isInterestedInDragSource(const SourceDetails& details) override;
    void itemDragEnter(const SourceDetails& details) override;
    void itemDragMove(const SourceDetails& details) override;
    void itemDragExit(const SourceDetails& details) override;
    void itemDropped(const SourceDetails& details) override;

    // Цвет корпуса педали по группе (Drive - оранжевый, Time - синий...)
    static juce::Colour categoryColour(const juce::String& category);

    static constexpr int pedalWidth = 78, pedalHeight = 106;

private:
    friend class PedalTile;

    using Lane = AudioEngine::Lane;

    void timerCallback() override;
    void layoutPedals();

    void showAddMenu(const Slot& slot);
    void showPedalMenu(EffectBase& effect, juce::Component& target);
    void showRouteMenu(juce::Point<int> where);
    void removeEffect(EffectBase* effect);
    void duplicateEffect(EffectBase& effect);
    void changed();

    PedalTile* tileFor(const EffectBase* effect) const;
    std::optional<Slot> nearestSlot(juce::Point<float> point, float maxDistance = 60.0f) const;
    std::optional<Slot> slotUnderMouse(juce::Point<float> point) const;

    // Ряд по вертикали
    float rowCentre(Lane lane) const;

    AudioEngine& engine;

    std::vector<std::unique_ptr<PedalTile>> tiles;
    std::vector<Slot> slots;

    juce::Rectangle<float> splitDiamond, mergeDiamond;
    juce::Point<float> inPoint, outPoint;
    float splitX = 0.0f, mergeX = 0.0f;

    EffectBase* selected = nullptr;
    std::optional<Slot> hoverSlot, dropSlot;

    enum class Handle { none, split, merge };
    Handle draggingHandle = Handle::none;
    Handle hoverHandle = Handle::none;
    float handleDragX = 0.0f;

    static inline bool pickerAlphabetical = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(RouteCanvas)
};

//==============================================================================
// Вкладки сцен над схемой: имя, точка - у сцены есть свои значения.
// Клик - переключить, правый клик - копировать / переименовать (колбэк)
class SceneTabs : public juce::Component,
                  public juce::SettableTooltipClient,
                  private juce::Timer
{
public:
    explicit SceneTabs(AudioEngine& engineToUse);

    std::function<void(int scene)> onSelect;
    std::function<void(int scene, juce::Component& target)> onMenu;

    void paint(juce::Graphics& g) override;
    void mouseDown(const juce::MouseEvent& e) override;
    void mouseMove(const juce::MouseEvent& e) override;
    void mouseExit(const juce::MouseEvent& e) override;

    juce::Rectangle<int> getTabBounds(int scene) const;

private:
    void timerCallback() override;

    AudioEngine& engine;
    int hovered = -1;
    juce::String lastSignature;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SceneTabs)
};
