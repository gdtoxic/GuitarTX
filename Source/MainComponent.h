#pragma once

#include <JuceHeader.h>
#include "AppSettings.h"
#include "AudioEngine.h"
#include "AudioSettingsWindow.h"
#include "EffectPanel.h"
#include "GuitarTXLookAndFeel.h"
#include "LevelMeter.h"
#include "PresetBar.h"
#include "PresetManager.h"
#include "RouteCanvas.h"
#include "EffectLibrary.h"
#include "TunerComponent.h"
#include "MidiController.h"
#include "MidiWindow.h"
#include "DrumLibrary.h"
#include "DrumWindow.h"
#include "DrumAssistant.h"
#include "LooperWindow.h"
#include "HeaderWidgets.h"
#include "EditHistory.h"

//==============================================================================
class MainComponent : public juce::Component,
                      public juce::DragAndDropContainer,
                      public MidiLearnHost,
                      private juce::Timer,
                      private juce::ChangeListener
{
public:
    // asPlugin: окно VST3-плагина - звук от хоста, состояние хранится в проекте DAW
    explicit MainComponent(bool asPlugin = false);
    ~MainComponent() override;

    bool isPlugin() const noexcept { return pluginMode; }
    AudioEngine&    getAudioEngine() noexcept { return audioEngine; }
    MidiController& getMidi() noexcept        { return midi; }

    // Плагин: всё состояние (цепочка, сессия, барабаны, MIDI, лупер) - для проекта DAW
    std::unique_ptr<juce::XmlElement> createPluginState() const;
    void restorePluginState(const juce::XmlElement& xml);
    static constexpr const char* pluginStateTag = "GuitarTXPluginState";

    static constexpr int windowWidth = 980, windowHeight = 720;

    void paint(juce::Graphics&) override;
    void resized() override;
    void parentHierarchyChanged() override;

private:
    // Окно настроек звука; меню кнопки настроек (звук, масштаб интерфейса)
    void showAudioSettings();
    void showSettingsMenu();
    void applyInterfaceScale(float scale);
    void saveUiSettings();   // масштаб интерфейса, порядок меню педалей
    void updateCpuLabel();
    void updateStatusLabel();
    void showDeviceError(const juce::String& error);
    juce::String getCurrentDeviceName();

    // Педалборд
    void restoreRack();
    void restoreSession(const juce::XmlElement* oldRackState);
    void applySession(const juce::XmlElement& session);
    void syncGainKnobs();
    void migrateLegacyState(const juce::XmlElement& legacy);
    void showPanelFor(EffectBase* effect);
    void onPresetLoaded();
    void onRouteSelection(EffectBase* effect);
    void refreshRacks();
    void showMaster();
    void updateMasterButton();
    void setTunerVisible(bool shouldShow);

    // MIDI
    void setupMidi();
    void saveMidiSettings();
    void showMidiWindow();
    void showMidiMenu(EffectBase& effect, const juce::String& parameterId, juce::Component& target) override;
    void showTransientStatus(const juce::String& text, double seconds = 4.0);

    // Рекордер
    void setupRecorder();
    void saveRecorderSettings();
    void toggleRecording();
    void showRecorderMenu();
    void chooseReampFile();
    void updateRecordButton();

    // Сэмплер на входе: гитара запускает сэмпл на высоте сыгранной ноты
    void setupSampler();
    void saveSamplerSettings();
    void showSamplerMenu();
    void chooseSample();
    void toggleSampler();
    void updateSamplerDisplay();

    // Драм-машина
    void setupDrums();
    void showDrumWindow();
    void toggleDrums();
    void updateDrumButtons();

    // Лупер
    void setupLooper();
    void showLooperWindow();
    void updateLooperButton();

    // Полоса сцены (запись / лупер / барабаны) и шапка
    void setupHeader();

    // Кнопки инструментов: открыть / закрыть окно, подсветка открытых
    void toggleWindow(juce::Component* window, const std::function<void()>& show);
    void updateWindowButtons();

    // Undo / Redo правок и Compare с сохранённым пресетом (Ctrl+Z / Ctrl+Y / Ctrl+Shift+Z)
    void setupHistory();
    void undoEdit();
    void redoEdit();
    void toggleCompare();
    void runHistoryAction(const std::function<EditHistory::Result()>& action, const juce::String& verb);
    void updateHistoryButtons();
    bool handleShortcut(const juce::KeyPress& key);

    // Сцены (вкладки пресета)
    void setupScenes();
    void selectScene(int index);
    void showSceneMenu(int index);
    void updateSceneButtons();

    void setupKnob(juce::Slider& knob, juce::Label& label, const juce::String& name);

    // Сохранение состояния (цепочка + сессия: gain'ы и текущий пресет)
    std::unique_ptr<juce::XmlElement> createSessionState() const;
    void saveStateIfChanged();
    void saveDeviceState();

    void timerCallback() override;
    void changeListenerCallback(juce::ChangeBroadcaster*) override;

    // Порядок важен: lookAndFeel живёт дольше всех компонентов,
    // settings создаётся раньше audioEngine, а UI (rack, panel) удаляется раньше движка
    bool pluginMode = false;
    GuitarTXLookAndFeel lookAndFeel;
    AppSettings settings;
    std::unique_ptr<AudioEngine> engineOwner;
    AudioEngine& audioEngine;

    AppLogo logo;
    IconButton audioSettingsButton { "Audio settings: interface, sample rate, buffer", Icons::Id::settings };
    IconButton tunerButton { "Tuner (Esc to close)", Icons::Id::tuner };
    IconButton midiButton  { "MIDI: pedals, footswitches, program change", Icons::Id::midi };
    StageStrip stage;
    std::unique_ptr<juce::FileChooser> reampChooser, sampleChooser;

    // Кнопка с отдельной реакцией на правый клик (меню вместо нажатия)
    struct RightClickButton : public juce::TextButton
    {
        std::function<void()> onRightClick;

        void mouseDown(const juce::MouseEvent& e) override
        {
            rightClick = e.mods.isPopupMenu() && onRightClick != nullptr;

            if (rightClick) onRightClick();
            else            juce::TextButton::mouseDown(e);
        }

        void mouseUp(const juce::MouseEvent& e) override
        {
            if (! rightClick)
                juce::TextButton::mouseUp(e);
        }

    private:
        bool rightClick = false;
    };



    IconButton undoButton    { "Undo (Ctrl+Z)", Icons::Id::undo };
    IconButton redoButton    { "Redo (Ctrl+Y)", Icons::Id::redo };
    IconButton compareButton { "Compare with the saved preset", Icons::Id::compare };
    juce::Label statusLabel, cpuLabel;
    float cpuDisplay = 0.0f, interfaceScale = 1.0f;
    int cpuTicks = 0;

    // Входной/выходной gain и индикаторы
    juce::Label  inputLabel, outputLabel;
    juce::Slider inputKnob, outputKnob;

    // Auto level: 5 секунд игры -> Input gain так, чтобы пик был -12 dBFS
    // (уровень, под который выровнены заводские пресеты). ПКМ по ручке IN
    static constexpr float inputTargetPeakDb = -12.0f;
    static constexpr int   calibrationTicksTotal = 150;   // 5 с при таймере 30 Гц

    struct ClickListener : public juce::MouseListener
    {
        std::function<void(const juce::MouseEvent&)> onDown;
        void mouseDown(const juce::MouseEvent& e) override { if (onDown != nullptr) onDown(e); }
    };

    ClickListener inputClicks;
    bool  calibratingInput = false;
    int   calibrationTicks = 0;
    float calibrationPeak  = 0.0f;

    void showInputMenu();
    void startInputCalibration();
    void finishInputCalibration();
    LevelMeter inputMeter  { "IN" };
    LevelMeter outputMeter { "OUT" };
    juce::TextButton masterButton { "Master" };

    PresetManager presetManager { audioEngine };
    PresetBar     presetBar     { presetManager };
    EditHistory   history       { audioEngine };
    int historyTicks = 0;

    // Горячие клавиши: слушатель на окне верхнего уровня - срабатывает, где бы ни был фокус
    struct ShortcutListener : public juce::KeyListener
    {
        std::function<bool(const juce::KeyPress&)> onKey;

        bool keyPressed(const juce::KeyPress& key, juce::Component*) override
        {
            return onKey != nullptr && onKey(key);
        }
    };

    ShortcutListener shortcuts;
    juce::Component::SafePointer<juce::Component> shortcutTarget;

    // Педалборд: схема маршрута (прокрутка по горизонтали) и вкладки сцен над ней
    RouteCanvas routeCanvas { audioEngine };
    juce::Viewport routeViewport;
    SceneTabs sceneTabs { audioEngine };

    // Библиотека эффектов справа поверх педалборда; "+" при открытой библиотеке выбирает место
    EffectLibrary library { audioEngine };
    juce::TextButton libraryButton { "Library" };
    std::optional<RouteCanvas::Slot> libraryTarget;
    void setLibraryVisible(bool shouldBeVisible);
    void setLibraryTarget(std::optional<RouteCanvas::Slot> slot);
    void addFromLibrary(const juce::String& typeId);
    void applyRouteTemplate(EffectLibrary::Template preset);
    std::unique_ptr<EffectPanel> panel;
    juce::Viewport panelViewport;   // прокрутка, если панель выше свободного места

    // Поверх всего остального (добавляется последним)
    TunerComponent tuner { audioEngine.getTuner() };

    DrumLibrary drumLibrary;
    DrumAssistant drumAssistant { audioEngine.getDrums(), audioEngine.getListener() };
    std::unique_ptr<DrumWindow> drumWindow;
    LooperSwitch looperSwitch { audioEngine.getLooper() };
    std::unique_ptr<LooperWindow> looperWindow;

    // MIDI: удаляется первым (колбэки ссылаются на UI выше)
    MidiController midi { audioEngine };
    std::unique_ptr<MidiWindow> midiWindow;

    // Временное сообщение в строке статуса (MIDI Learn и т.п.)
    juce::String transientStatus;
    int transientTicks = 0;

    std::unique_ptr<juce::XmlElement> lastSavedRack, lastSavedSession, lastSavedDrums;
    int saveTicks = 0;
    bool changingSelection = false;

    int headerBottom = 0;

    float inputDisplay  = 0.0f;
    float outputDisplay = 0.0f;

    std::unique_ptr<AudioSettingsWindow> settingsWindow;
    juce::ScopedMessageBox deviceErrorBox;
    juce::String lastDeviceName;   // тип/имя устройства, чтобы заметить его смену

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MainComponent)
};
