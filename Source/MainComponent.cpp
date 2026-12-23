#include "MainComponent.h"
#include "EffectRegistry.h"
#include "PitchDetector.h"
#include "NoiseGateProcessor.h"
#include "OverdriveProcessor.h"
#include "CabinetProcessor.h"

namespace
{
    const juce::String rackSettingsKey    = "rack";
    const juce::String sessionSettingsKey = "session";
    const juce::String legacySettingsKey = "state";   // формат v.0.0.5 и раньше

    // Значение в единицах параметра (дБ, мс, %), а не 0..1
    void setParameterValue(EffectBase& effect, const juce::String& id, float value)
    {
        if (auto* parameter = effect.getValueTreeState().getParameter(id))
            parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    }
}

//==============================================================================
MainComponent::MainComponent(bool asPlugin)
    : pluginMode(asPlugin),
      // Сохранённое состояние устройства передаём в движок до его инициализации
      engineOwner(asPlugin ? std::make_unique<AudioEngine>(AudioEngine::PluginMode {})
                           : std::make_unique<AudioEngine>(settings.loadXml("audioDevice").get())),
      audioEngine(*engineOwner)
{
    // Оформление для всего окна, меню и диалогов
    juce::LookAndFeel::setDefaultLookAndFeel(&lookAndFeel);
    setLookAndFeel(&lookAndFeel);

    addAndMakeVisible(logo);

    // Кнопка окна настроек звука
    audioSettingsButton.setTooltip("Settings: audio / MIDI device, interface scale");
    audioSettingsButton.onClick = [this] { showSettingsMenu(); };
    addAndMakeVisible(audioSettingsButton);

    // Тюнер: окно поверх педалборда, по умолчанию глушит выход
    tunerButton.setText("Tuner");
    tunerButton.onClick = [this] { setTunerVisible(! tuner.isActive()); };
    addAndMakeVisible(tunerButton);

    // Полоса сцены - до ручек Input / Output: они лежат поверх неё
    addAndMakeVisible(stage);

    tuner.onCloseRequested = [this] { setTunerVisible(false); };

    hintLabel.setText("drag pedals and diamonds  |  + to add  |  right-click: options",
                      juce::dontSendNotification);
    hintLabel.setJustificationType(juce::Justification::centredRight);
    hintLabel.setFont(juce::FontOptions(12.0f));

    hintLabel.setColour(juce::Label::textColourId, juce::Colours::grey);
    addAndMakeVisible(hintLabel);

    // Строка статуса (текущее аудиоустройство) и загрузка процессора справа
    statusLabel.setFont(juce::FontOptions(13.0f));
    statusLabel.setColour(juce::Label::textColourId, juce::Colours::grey);
    addAndMakeVisible(statusLabel);

    cpuLabel.setFont(juce::FontOptions(13.0f));
    cpuLabel.setJustificationType(juce::Justification::centredRight);
    cpuLabel.setTooltip("Audio processing load (share of the buffer time). Above ~70 % - raise the buffer size");
    addAndMakeVisible(cpuLabel);

    // Масштаб интерфейса - до первого показа окна
    if (auto ui = settings.loadXml("ui"))
    {
        // В плагине общий масштаб рабочего стола не трогаем: это окно хоста
        if (! pluginMode)
            applyInterfaceScale((float) ui->getDoubleAttribute("scale", 1.0));

        RouteCanvas::setPickerAlphabetical(ui->getStringAttribute("pedalSort") == "az");
    }

    // Педалборд, gain'ы и текущий пресет
    restoreRack();

    // Входной и выходной gain (в дБ)
    setupKnob(inputKnob,  inputLabel,  "IN");
    setupKnob(outputKnob, outputLabel, "OUT");

    inputKnob.setValue(audioEngine.getInputGainDb(), juce::dontSendNotification);
    inputKnob.onValueChange = [this] { audioEngine.setInputGainDb((float) inputKnob.getValue()); };
    inputKnob.setTooltip("Input gain. Right-click: Auto level - play for 5 seconds, the gain sets itself");

    inputClicks.onDown = [this](const juce::MouseEvent& e)
    {
        if (e.mods.isPopupMenu())
            showInputMenu();
    };
    inputKnob.addMouseListener(&inputClicks, true);
    inputLabel.addMouseListener(&inputClicks, false);

    outputKnob.setValue(audioEngine.getOutputGainDb(), juce::dontSendNotification);
    outputKnob.onValueChange = [this] { audioEngine.setOutputGainDb((float) outputKnob.getValue()); };

    // Индикаторы уровня
    addAndMakeVisible(inputMeter);
    addAndMakeVisible(outputMeter);

    // Мастер-секция: компрессор + лимитер после суммы дорожек
    masterButton.setTooltip("Master compressor and limiter");
    masterButton.setClickingTogglesState(false);
    masterButton.setColour(juce::TextButton::buttonOnColourId, GuitarTXLookAndFeel::accent.darker(0.3f));
    masterButton.onClick = [this] { showMaster(); };
    addAndMakeVisible(masterButton);

    // Пресеты
    presetBar.onPresetLoaded = [this] { onPresetLoaded(); };
    presetBar.onPresetSaved  = [this] { saveStateIfChanged(); };
    presetBar.updateDisplay();
    addAndMakeVisible(presetBar);

    routeCanvas.onSelectionChanged  = [this](EffectBase* effect) { onRouteSelection(effect); };
    routeCanvas.onRackChanged       = [this] { saveStateIfChanged(); };
    routeCanvas.onPickerSortChanged = [this] { saveUiSettings(); };
    routeCanvas.onPedalMidiMenu     = [this](EffectBase& effect, juce::Component& target) { showMidiMenu(effect, {}, target); };

    routeViewport.setViewedComponent(&routeCanvas, false);
    routeViewport.setScrollBarsShown(false, true);
    routeViewport.setScrollBarThickness(8);
    addAndMakeVisible(routeViewport);

    routeCanvas.onAddRequested = [this](const RouteCanvas::Slot& slot)
    {
        if (! library.isVisible())
            return false;

        libraryTarget = slot;
        library.setTargetText(routeCanvas.describeSlot(slot));
        return true;
    };

    library.onAdd      = [this](const juce::String& typeId) { addFromLibrary(typeId); };
    library.onTemplate = [this](EffectLibrary::Template preset) { applyRouteTemplate(preset); };
    library.onClose    = [this] { setLibraryVisible(false); };
    addChildComponent(library);

    libraryButton.setTooltip("Effect library: what each pedal does, where to put it, route templates and tips");
    libraryButton.setClickingTogglesState(false);
    libraryButton.onClick = [this] { setLibraryVisible(! library.isVisible()); };
    addAndMakeVisible(libraryButton);

    sceneTabs.onSelect = [this](int scene) { selectScene(scene); };
    sceneTabs.onMenu   = [this](int scene, juce::Component&) { showSceneMenu(scene); };
    addAndMakeVisible(sceneTabs);

    refreshRacks();

    panelViewport.setScrollBarsShown(true, false);
    panelViewport.setScrollBarThickness(10);
    addChildComponent(panelViewport);

    // Последним - чтобы лежал поверх педалборда
    addChildComponent(tuner);

    setupMidi();
    setupRecorder();
    setupSampler();
    setupDrums();
    setupLooper();
    setupScenes();
    setupHistory();
    setupHeader();

    lastSavedRack    = audioEngine.createRackState();
    lastSavedSession = createSessionState();

    updateStatusLabel();

    lastDeviceName = getCurrentDeviceName();

    // Ошибка открытия устройства при запуске
    const auto startupError = audioEngine.getLastDeviceError();

    if (startupError.isNotEmpty())
        showDeviceError(startupError);

    // Следим за сменой устройства: сохраняем его и обновляем строку статуса
    audioEngine.getDeviceManager().addChangeListener(this);

    startTimerHz(30);

    // setSize в конце, когда все компоненты уже созданы
    inputMeter.setVertical(true);
    outputMeter.setVertical(true);

    // Размер окна фиксированный: раскладка рассчитана под него
    setSize(windowWidth, windowHeight);
}

//==============================================================================
MainComponent::~MainComponent()
{
    stopTimer();

    if (shortcutTarget != nullptr)
        shortcutTarget->removeKeyListener(&shortcuts);

    inputKnob.removeMouseListener(&inputClicks);
    inputLabel.removeMouseListener(&inputClicks);
    audioEngine.getDeviceManager().removeChangeListener(this);

    // Дописать файлы, пока движок жив
    audioEngine.getRecorder().onStoppedAutomatically = nullptr;
    audioEngine.getRecorder().stopReamp();
    audioEngine.getRecorder().stop();
    saveSamplerSettings();

    saveStateIfChanged();
    saveDeviceState();

    EffectPanel::setMidiLearnHost(nullptr);   // панели находят своё окно сами (findMidiLearnHost)
    midiWindow.reset();
    drumWindow.reset();
    looperWindow.reset();

    juce::XmlElement looperSettings("GuitarTXLooper");
    looperSettings.setAttribute("level", (double) audioEngine.getLooper().getLevelDb());
    looperSettings.setAttribute("drumsWithLoop", audioEngine.getLooper().getDrumsWithLoop());
    settings.saveXml("looper", &looperSettings);

    panelViewport.setViewedComponent(nullptr, false);
    panel.reset();
    settingsWindow.reset();

    setLookAndFeel(nullptr);

    // Несколько окон плагина в одном процессе: сбрасываем, только если это наше оформление
    if (&juce::LookAndFeel::getDefaultLookAndFeel() == &lookAndFeel)
        juce::LookAndFeel::setDefaultLookAndFeel(nullptr);
}

//==============================================================================
void MainComponent::restoreRack()
{
    // Плагин начинает с цепочки по умолчанию, дальше состояние приходит из проекта DAW
    if (pluginMode)
    {
        audioEngine.createDefaultRack();
        return;
    }

    auto savedRack = settings.loadXml(rackSettingsKey);

    if (savedRack == nullptr || ! audioEngine.restoreRackState(*savedRack))
    {
        audioEngine.createDefaultRack();

        // Первый запуск после v.0.0.5: переносим старые настройки
        if (auto legacy = settings.loadXml(legacySettingsKey))
            migrateLegacyState(*legacy);
    }

    restoreSession(savedRack.get());
}

void MainComponent::restoreSession(const juce::XmlElement* oldRackState)
{
    auto session = settings.loadXml(sessionSettingsKey);

    if (session == nullptr || ! session->hasTagName("GuitarTXSession"))
    {
        // v.0.0.7-0.0.8 хранили входной gain в состоянии цепочки
        if (oldRackState != nullptr && oldRackState->hasAttribute("inputGainDb"))
            audioEngine.setInputGainDb((float) oldRackState->getDoubleAttribute("inputGainDb"));

        return;
    }

    applySession(*session);
}

void MainComponent::applySession(const juce::XmlElement& sessionXml)
{
    const auto* session = &sessionXml;

    audioEngine.setInputGainDb ((float) session->getDoubleAttribute("inputGainDb",  0.0));
    audioEngine.setOutputGainDb((float) session->getDoubleAttribute("outputGainDb", 0.0));

    tuner.setReferenceA4((float) session->getDoubleAttribute("tunerA4", 440.0));
    tuner.setMuteEnabled(session->getBoolAttribute("tunerMute", true));

    const auto presetName = session->getStringAttribute("presetName");

    if (presetName.isNotEmpty())
    {
        std::unique_ptr<juce::XmlElement> baseline;

        if (auto* stored = session->getChildByName("GuitarTXRack"))
            baseline = std::make_unique<juce::XmlElement>(*stored);

        // Сохранённый пресет в обычной форме (для Compare, с v0.5.2)
        std::unique_ptr<juce::XmlElement> saved;

        if (auto* wrapper = session->getChildByName("SavedPreset"))
            if (auto* stored = wrapper->getFirstChildElement())
                saved = std::make_unique<juce::XmlElement>(*stored);

        const auto presetFile = session->getStringAttribute("presetFile");

        presetManager.restoreCurrent(presetName,
                                     session->getBoolAttribute("presetFactory"),
                                     std::move(baseline),
                                     juce::File::isAbsolutePath(presetFile) ? juce::File(presetFile) : juce::File(),
                                     std::move(saved));
    }
}

void MainComponent::migrateLegacyState(const juce::XmlElement& legacy)
{
    if (! legacy.hasTagName("GuitarTXState"))
        return;

    if (legacy.hasAttribute("gainDb"))
        audioEngine.setInputGainDb((float) legacy.getDoubleAttribute("gainDb"));

    // Старый ключ -> id параметра нового эффекта
    struct Mapping { const char* legacyKey; const char* parameterId; };

    auto apply = [&legacy](EffectBase& effect, std::initializer_list<Mapping> mappings)
    {
        for (const auto& m : mappings)
            if (legacy.hasAttribute(m.legacyKey))
                setParameterValue(effect, m.parameterId,
                                  (float) legacy.getDoubleAttribute(m.legacyKey));
    };

    for (int i = 0; i < audioEngine.getNumEffects(); ++i)
    {
        auto* effect = audioEngine.getEffect(i);
        const auto type = effect->getTypeId();

        if (type == NoiseGateProcessor::typeId)
        {
            apply(*effect, { { "gateOn",        EffectBase::enabledParameterId },
                             { "gateThreshold", "threshold" },
                             { "gateAttack",    "attack" },
                             { "gateHold",      "hold" },
                             { "gateRelease",   "release" } });
        }
        else if (type == OverdriveProcessor::typeId)
        {
            apply(*effect, { { "overdriveOn",      EffectBase::enabledParameterId },
                             { "driveDb",          "drive" },
                             { "tonePercent",      "tone" },
                             { "overdriveLevelDb", "level" } });
        }
        else if (auto* cabinet = dynamic_cast<CabinetProcessor*>(effect))
        {
            apply(*effect, { { "cabinetOn",      EffectBase::enabledParameterId },
                             { "cabinetLevelDb", "level" } });

            const auto irPath = legacy.getStringAttribute("irPath");

            if (irPath.isNotEmpty())
                cabinet->loadImpulseResponse(juce::File(irPath));
        }
    }
}

void MainComponent::showPanelFor(EffectBase* effect)
{
    panelViewport.setViewedComponent(nullptr, false);
    panel.reset();

    if (effect != nullptr)
    {
        panel = createEffectPanel(*effect);
        panelViewport.setViewedComponent(panel.get(), false);
    }

    panelViewport.setVisible(panel != nullptr);

    updateMasterButton();
    updateRecordButton();
    updateSceneButtons();
    resized();
}

void MainComponent::showMaster()
{
    {
        // Снимаем выбор с педалей, не трогая панель через их колбэки
        const juce::ScopedValueSetter<bool> guard(changingSelection, true);
        routeCanvas.setSelectedEffect(nullptr);
    }

    showPanelFor(&audioEngine.getMaster());
}

void MainComponent::updateMasterButton()
{
    const bool shown = panel != nullptr && &panel->getEffect() == &audioEngine.getMaster();
    masterButton.setToggleState(shown, juce::dontSendNotification);

    const float gr = audioEngine.getMaster().getGainReductionDb();
    const auto text = gr < -0.1f ? "MASTER   GR " + juce::String(gr, 1) + " dB"
                                 : juce::String("MASTER");

    if (masterButton.getButtonText() != text)
        masterButton.setButtonText(text);
}

void MainComponent::setTunerVisible(bool shouldShow)
{
    tuner.setActive(shouldShow);
    tuner.setVisible(shouldShow);
    tunerButton.setToggleState(shouldShow, juce::dontSendNotification);

    if (shouldShow)
    {
        tuner.toFront(false);
        tuner.grabKeyboardFocus();
    }

    saveStateIfChanged();
}

//==============================================================================
// MIDI
void MainComponent::setupMidi()
{
    auto& devices = audioEngine.getDeviceManager();
    const auto saved = settings.loadXml("midi");

    // Плагин: привязки приложения - как стартовые, дальше они хранятся в проекте
    if (saved != nullptr)
        midi.restoreFromXml(*saved);

    if (! pluginMode)
    {
        // Первый запуск: включаем все MIDI-входы (дальше - как выбрано в Audio Settings)
        if (saved == nullptr || ! saved->getBoolAttribute("inputsInitialised"))
        {
            for (const auto& device : juce::MidiInput::getAvailableDevices())
                devices.setMidiInputDeviceEnabled(device.identifier, true);

            saveMidiSettings();
            saveDeviceState();
        }

        // В плагине MIDI идёт от хоста (processBlock), свои порты не открываем
        midi.attach(devices);
    }

    midi.onProgramChange = [this](int index)
    {
        const auto presets = presetManager.getPresets();

        if (juce::isPositiveAndBelow(index, (int) presets.size()))
        {
            presetBar.loadPreset(presets[(size_t) index]);
            showTransientStatus("MIDI: preset " + juce::String(index) + " - " + presets[(size_t) index].name);
        }
    };

    midi.onPresetStep    = [this](int direction) { presetBar.step(direction); };
    midi.onToggleTuner   = [this] { setTunerVisible(! tuner.isActive()); };
    midi.onToggleRecord  = [this] { toggleRecording(); };
    midi.onToggleSnapshot = [this]
    {
        selectScene(audioEngine.getActiveScene() == 0 ? 1 : 0);
        showTransientStatus("MIDI: " + audioEngine.getSceneName(audioEngine.getActiveScene()), 2.0);
    };
    midi.onSelectScene = [this](int scene)
    {
        selectScene(scene);
        showTransientStatus("MIDI: " + audioEngine.getSceneName(scene), 2.0);
    };
    midi.onNextScene = [this]
    {
        selectScene((audioEngine.getActiveScene() + 1) % AudioEngine::numScenes);
        showTransientStatus("MIDI: " + audioEngine.getSceneName(audioEngine.getActiveScene()), 2.0);
    };
    midi.onToggleDrums = [this] { toggleDrums(); };
    midi.onListen      = [this] { drumAssistant.toggleListen(); };
    midi.onToggleSampler = [this] { toggleSampler(); };

    // Режим Hold: пока держишь - включено
    midi.onHold = [this](MidiController::Kind kind, bool down)
    {
        using K = MidiController::Kind;
        auto& recorder = audioEngine.getRecorder();

        switch (kind)
        {
            case K::snapshot:
                selectScene(down ? 1 : 0);
                showTransientStatus("MIDI: " + audioEngine.getSceneName(down ? 1 : 0) + (down ? " (hold)" : ""), 2.0);
                break;

            case K::tuner:
                setTunerVisible(down);
                break;

            case K::record:
                if (down != recorder.isRecording())
                    toggleRecording();
                break;

            case K::drums:
                if (down != audioEngine.getDrums().isPlaying())
                    toggleDrums();
                break;

            case K::listen:
            {
                // Нажал - слушает, отпустил - анализ (или отмена, если так и не сыграл)
                const auto state = drumAssistant.getListenState();

                if (down && state == DrumAssistant::ListenState::idle)
                    drumAssistant.toggleListen();
                else if (! down && state == DrumAssistant::ListenState::recording)
                    drumAssistant.toggleListen();
                else if (! down && state == DrumAssistant::ListenState::waiting)
                    drumAssistant.cancelListen();
                break;
            }

            case K::parameter:
            case K::footswitch:
            case K::nextPreset:
            case K::previousPreset:
            case K::tapTempo:
            case K::looper:
            case K::looperStop:
            case K::looperUndo:
            case K::looperClear:
            case K::sampler:
                break;
        }
    };

    midi.onLooperSwitch = [this](bool down) { looperSwitch.switchChanged(down); };
    midi.onLooperAction = [this](MidiController::Kind kind)
    {
        auto& looper = audioEngine.getLooper();

        switch (kind)
        {
            case MidiController::Kind::looperStop:  looper.stop(); break;
            case MidiController::Kind::looperClear: looper.clear(); showTransientStatus("Looper: cleared", 2.0); break;
            case MidiController::Kind::looperUndo:
                if (looper.canUndo())      looper.undo();
                else if (looper.canRedo()) looper.redo();
                break;

            case MidiController::Kind::parameter:
            case MidiController::Kind::footswitch:
            case MidiController::Kind::nextPreset:
            case MidiController::Kind::previousPreset:
            case MidiController::Kind::tuner:
            case MidiController::Kind::record:
            case MidiController::Kind::snapshot:
            case MidiController::Kind::tapTempo:
            case MidiController::Kind::drums:
            case MidiController::Kind::listen:
            case MidiController::Kind::looper:
            case MidiController::Kind::sampler:
            case MidiController::Kind::sceneNext:
            case MidiController::Kind::scene1:
            case MidiController::Kind::scene2:
            case MidiController::Kind::scene3:
            case MidiController::Kind::scene4:
                break;
        }
    };
    midi.onTapTempo = [this](double bpm)
    {
        showTransientStatus("MIDI: tap tempo " + juce::String(juce::roundToInt(bpm)) + " BPM", 2.0);
    };
    midi.onLearnTimeout = [this]
    {
        showTransientStatus("MIDI Learn cancelled: no controller moved in 15 s");

        if (midiWindow != nullptr)
            midiWindow->refresh();
    };
    midi.onLearned       = [this](const MidiController::Mapping& m) { showTransientStatus("MIDI learned: " + midi.describe(m)); };
    midi.onMappingsChanged = [this]
    {
        saveMidiSettings();

        if (midiWindow != nullptr)
            midiWindow->refresh();
    };

    EffectPanel::setMidiLearnHost(this);

    midiButton.setText("MIDI");
    midiButton.onClick = [this] { toggleWindow(midiWindow.get(), [this] { showMidiWindow(); }); };
    addAndMakeVisible(midiButton);
}

//==============================================================================
// Рекордер
void MainComponent::setupRecorder()
{
    auto& recorder = audioEngine.getRecorder();

    if (auto saved = settings.loadXml("recorder"))
        recorder.restoreFromXml(*saved);

    recorder.onStoppedAutomatically = [this](const juce::String& message) { showTransientStatus(message, 8.0); };

    updateRecordButton();
}

//==============================================================================
// Сэмплер на входе
namespace
{
    juce::String noteName(int midiNote)
    {
        return juce::String(PitchDetector::getNoteName(midiNote)) + juce::String(PitchDetector::getOctave(midiNote));
    }
}

void MainComponent::setupSampler()
{
    if (auto saved = settings.loadXml("sampler"))
        audioEngine.getSampler().restoreFromXml(*saved);

    stage.onInputButton = [this] { toggleSampler(); };
    stage.onInputMenu   = [this] { showSamplerMenu(); };

    updateSamplerDisplay();
}

void MainComponent::saveSamplerSettings()
{
    settings.saveXml("sampler", audioEngine.getSampler().createXml().get());
}

void MainComponent::toggleSampler()
{
    auto& sampler = audioEngine.getSampler();

    if (! sampler.isLoaded())
    {
        chooseSample();
        return;
    }

    sampler.setEnabled(! sampler.isEnabled());
    showTransientStatus(sampler.isEnabled() ? "Sampler on: the guitar plays " + sampler.getFile().getFileName()
                                            : juce::String("Sampler off: guitar"), 3.0);
    saveSamplerSettings();
    updateSamplerDisplay();
}

void MainComponent::showSamplerMenu()
{
    using Sens = InputSampler::Sensitivity;
    auto& sampler = audioEngine.getSampler();
    const bool loaded = sampler.isLoaded();

    // Основная нота: авто (найденная при загрузке) или вручную по октавам
    juce::PopupMenu roots;
    const int detected = sampler.getDetectedRoot();
    roots.addItem(1000, "Auto (" + (detected >= 0 ? noteName(detected) : juce::String("no pitch found, C4")) + ")",
                  true, sampler.getRootOverride() < 0);

    for (int octave = 0; octave <= 6; ++octave)
    {
        juce::PopupMenu notes;

        for (int n = 0; n < 12; ++n)
        {
            const int midiNote = (octave + 1) * 12 + n;
            notes.addItem(1000 + 1 + midiNote, noteName(midiNote), true, sampler.getRootOverride() == midiNote);
        }

        roots.addSubMenu("Octave " + juce::String(octave), notes, true, nullptr,
                         sampler.getRootOverride() >= (octave + 1) * 12 && sampler.getRootOverride() < (octave + 2) * 12);
    }

    juce::PopupMenu transpose;
    for (const int st : { 24, 12, 7, 5, 0, -5, -7, -12, -24 })
        transpose.addItem(2000 + 100 + st, (st > 0 ? "+" : "") + juce::String(st)
                                               + (std::abs(st) == 12 ? " (octave)" : std::abs(st) == 24 ? " (2 octaves)" : ""),
                          true, sampler.getTranspose() == st);

    juce::PopupMenu sensitivity;
    sensitivity.addItem(3000, "Low (hard picking only)", true, sampler.getSensitivity() == Sens::low);
    sensitivity.addItem(3001, "Medium",                  true, sampler.getSensitivity() == Sens::medium);
    sensitivity.addItem(3002, "High (light notes too)",  true, sampler.getSensitivity() == Sens::high);

    juce::PopupMenu levels;
    for (const int db : { 6, 3, 0, -3, -6, -12, -18 })
        levels.addItem(4000 + 100 + db, (db > 0 ? "+" : "") + juce::String(db) + " dB", true,
                       juce::roundToInt(sampler.getLevelDb()) == db);

    juce::PopupMenu menu;
    menu.addSectionHeader(loaded ? "Sampler: " + sampler.getFile().getFileName() : juce::String("Sampler"));
    menu.addItem(1, loaded ? "Load another sample..." : "Load a sample (WAV, AIFF, FLAC, MP3)...");
    menu.addItem(2, "Sampler on (the guitar plays the sample)", loaded, sampler.isEnabled() && loaded);
    menu.addSeparator();
    menu.addItem(3, "Follow pitch (sample at the note you play)", true, sampler.getFollowPitch());
    menu.addSubMenu("Root note of the sample", roots, sampler.getFollowPitch());
    menu.addSubMenu("Transpose", transpose);
    menu.addItem(4, "Dynamics (louder when you pick harder)", true, sampler.getDynamics());
    menu.addSubMenu("Pick sensitivity", sensitivity);
    menu.addSubMenu("Level", levels);
    menu.addSeparator();
    menu.addItem(5, "Unload sample", loaded);

    juce::Component::SafePointer<MainComponent> safeThis(this);

    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&stage.getInputMenuTarget()),
                       [safeThis](int result)
                       {
                           if (safeThis == nullptr || result == 0)
                               return;

                           auto& sm = safeThis->audioEngine.getSampler();

                           if (result == 1)       { safeThis->chooseSample(); return; }
                           else if (result == 2)  { safeThis->toggleSampler(); return; }
                           else if (result == 3)  sm.setFollowPitch(! sm.getFollowPitch());
                           else if (result == 4)  sm.setDynamics(! sm.getDynamics());
                           else if (result == 5)  sm.unload();
                           else if (result >= 4000) sm.setLevelDb((float) (result - 4100));
                           else if (result >= 3000) sm.setSensitivity((Sens) (result - 3000));
                           else if (result >= 2000) sm.setTranspose(result - 2100);
                           else if (result == 1000) sm.setRootOverride(InputSampler::autoRoot);
                           else if (result > 1000)  sm.setRootOverride(result - 1001);

                           safeThis->saveSamplerSettings();
                           safeThis->updateSamplerDisplay();
                       });
}

void MainComponent::chooseSample()
{
    auto& sampler = audioEngine.getSampler();
    const auto start = sampler.getFile().existsAsFile() ? sampler.getFile().getParentDirectory()
                                                        : audioEngine.getRecorder().getFolder();

    sampleChooser = std::make_unique<juce::FileChooser>("Sample for the guitar", start, InputSampler::getWildcard());

    juce::Component::SafePointer<MainComponent> safeThis(this);

    sampleChooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                               [safeThis](const juce::FileChooser& chooser)
                               {
                                   const auto file = chooser.getResult();

                                   if (safeThis == nullptr || ! file.existsAsFile())
                                       return;

                                   auto& sm = safeThis->audioEngine.getSampler();
                                   juce::String error;

                                   if (sm.load(file, error))
                                   {
                                       sm.setEnabled(true);
                                       const int root = sm.getDetectedRoot();
                                       safeThis->showTransientStatus("Sampler: " + file.getFileName() + "  -  root "
                                                                     + (root >= 0 ? noteName(root) : juce::String("not found (set it in the menu)"))
                                                                     + ". Play a note!", 6.0);
                                   }
                                   else
                                   {
                                       safeThis->showTransientStatus("Sample failed: " + error, 8.0);
                                   }

                                   safeThis->saveSamplerSettings();
                                   safeThis->updateSamplerDisplay();
                               });
}

void MainComponent::updateSamplerDisplay()
{
    auto& sampler = audioEngine.getSampler();
    const int note = sampler.getLastNote();

    juce::String meta;

    if (sampler.isActive())
        meta = sampler.getFollowPitch() ? (note >= 0 ? noteName(note) : juce::String("play"))
                                        : juce::String("fixed");
    else if (sampler.isLoaded())
        meta = "off";

    stage.setInputSource(sampler.isLoaded(), sampler.isActive(), sampler.getFile().getFileNameWithoutExtension(), meta);
}

//==============================================================================
// Драм-машина
void MainComponent::setupDrums()
{
    auto& drums = audioEngine.getDrums();

    if (auto saved = settings.loadXml("drums"))
        drums.restoreState(*saved);
    else
        drums.setPattern(DrumLibrary::getFactoryPatterns()[1], true);   // Doom Half-Time

    lastSavedDrums = drums.createState();
    drums.setLatencyCompensation(audioEngine.getRoundTripLatency());

    drumAssistant.onChanged = [this]
    {
        if (drumWindow != nullptr && drumWindow->isVisible())
            drumWindow->refresh();

        if (drumAssistant.getStatus().isNotEmpty())
            showTransientStatus(drumAssistant.getStatus(), 4.0);
    };

    updateDrumButtons();
}

void MainComponent::showDrumWindow()
{
    if (drumWindow == nullptr)
    {
        drumWindow = std::make_unique<DrumWindow>(audioEngine.getDrums(), drumLibrary, drumAssistant,
                                                  [this] { return audioEngine.getRecorder().getLastDiFile(); });
        drumWindow->centreAroundComponent(this, drumWindow->getWidth(), drumWindow->getHeight());
    }

    drumWindow->refresh();
    drumWindow->setVisible(true);
    drumWindow->toFront(true);
}

void MainComponent::toggleDrums()
{
    auto& drums = audioEngine.getDrums();
    drums.togglePlaying();
    updateDrumButtons();

    showTransientStatus(drums.isPlaying() ? "Drums: " + drums.getPattern().name + ", "
                                              + juce::String(juce::roundToInt(GlobalTempo::get().getBpm())) + " BPM"
                                          : juce::String("Drums stopped"), 2.0);
}

void MainComponent::updateDrumButtons()
{
    auto& drums = audioEngine.getDrums();
    stage.setDrums(drums.isPlaying(), GlobalTempo::get().getBpm(), drums.getPattern().name);
}

//==============================================================================
// Лупер
void MainComponent::setupLooper()
{
    auto& looper = audioEngine.getLooper();

    if (auto saved = settings.loadXml("looper"))
    {
        looper.setLevelDb((float) saved->getDoubleAttribute("level", 0.0));
        looper.setDrumsWithLoop(saved->getBoolAttribute("drumsWithLoop", true));
    }

    looperSwitch.onStatus = [this](const juce::String& text) { showTransientStatus(text, 2.0); };
}

void MainComponent::setupHeader()
{
    stage.onRecord      = [this] { toggleRecording(); };
    stage.onRecordMenu  = [this] { showRecorderMenu(); };
    stage.onLoopMain    = [this] { audioEngine.getLooper().pressMain(); };
    stage.onLoopUndo    = [this] { audioEngine.getLooper().undo(); };
    stage.onLoopRedo    = [this] { audioEngine.getLooper().redo(); };
    stage.onLoopOpen    = [this] { toggleWindow(looperWindow.get(), [this] { showLooperWindow(); }); };
    stage.onDrumsToggle = [this] { toggleDrums(); };
    stage.onDrumsOpen   = [this] { toggleWindow(drumWindow.get(), [this] { showDrumWindow(); }); };


    updateRecordButton();
    updateDrumButtons();
    updateLooperButton();
}

void MainComponent::showLooperWindow()
{
    if (looperWindow == nullptr)
    {
        looperWindow = std::make_unique<LooperWindow>(audioEngine.getLooper());
        looperWindow->centreAroundComponent(this, looperWindow->getWidth(), looperWindow->getHeight());
    }

    looperWindow->setVisible(true);
    looperWindow->toFront(true);
}

void MainComponent::updateLooperButton()
{
    const auto& looper = audioEngine.getLooper();
    stage.setLooper(looper.getState(), looper.getPosition(), looper.getBars(), looper.getLengthSeconds(),
                    looper.canUndo(), looper.canRedo(), looper.isWaitingForBar());
}

void MainComponent::saveRecorderSettings()
{
    settings.saveXml("recorder", audioEngine.getRecorder().createXml().get());
}

void MainComponent::toggleRecording()
{
    auto& recorder = audioEngine.getRecorder();

    if (recorder.isReamping())
    {
        recorder.stop();
        recorder.stopReamp();
        showTransientStatus("Re-amp stopped: " + recorder.getLastWetFile().getFileName(), 6.0);
    }
    else if (recorder.isRecording())
    {
        recorder.stop();

        const auto saved = recorder.getLastFiles();

        // Стемы: имена длинные, поэтому в статусе - общее начало и список дорожек
        if (saved.size() > 2)
        {
            juce::StringArray tracks;

            for (const auto& file : saved)
                tracks.add(file.getFileNameWithoutExtension().fromLastOccurrenceOf(" ", false, false));

            showTransientStatus("Saved " + juce::String(saved.size()) + " tracks (" + tracks.joinIntoString(", ")
                                + ") to " + recorder.getFolder().getFileName(), 8.0);
        }
        else
        {
            juce::StringArray files;

            for (const auto& file : saved)
                files.add(file.getFileName());

            showTransientStatus("Saved: " + files.joinIntoString("  +  "), 8.0);
        }
    }
    else
    {
        juce::String error;

        recorder.setTakeName(presetManager.getCurrentName());

        // Лупер играет - дорожки начинаются ровно с начала круга (удобно класть в DAW)
        const auto loopStart = recorder.getOptions().syncToLoop ? audioEngine.getLooper().getNextLoopStart() : -1;

        if (recorder.startAt(loopStart, error))
            showTransientStatus(loopStart >= 0 ? juce::String("Recording starts with the next loop cycle")
                                               : "Recording to " + recorder.getFolder().getFullPathName(), 3.0);
        else
            showTransientStatus("Recording failed: " + error, 8.0);
    }

    updateRecordButton();
}

void MainComponent::showRecorderMenu()
{
    auto& recorder = audioEngine.getRecorder();
    const auto options = recorder.getOptions();
    const bool busy = recorder.isRecording();

    juce::PopupMenu menu;
    menu.addSectionHeader("Recorder");
    menu.addItem(1, "Open recordings folder");

    if (recorder.isReamping())
        menu.addItem(2, "Stop re-amp (" + recorder.getReampName() + ")");
    else
        menu.addItem(3, "Re-amp a DI file...", ! busy);

    menu.addSeparator();
    menu.addItem(10, "Record DI (dry input, mono)",       ! busy && options.recordWet, options.recordDi);
    menu.addItem(11, "Record Wet (processed, stereo)",    ! busy && options.recordDi,  options.recordWet);
    menu.addItem(12, "Record stems: Guitar / Loop / Drums", ! busy, options.recordStems);
    menu.addItem(13, "Start with the loop (when the looper plays)", ! busy, options.syncToLoop);
    menu.addSeparator();
    menu.addItem(20, "WAV 24-bit",          ! busy, options.format == Recorder::Format::pcm24);
    menu.addItem(21, "WAV 32-bit float",    ! busy, options.format == Recorder::Format::float32);
    menu.addSeparator();
    menu.addItem(30, "Change folder...", ! busy);

    if (options.folder != juce::File())
        menu.addItem(31, "Use default folder", ! busy);

    juce::Component::SafePointer<MainComponent> safeThis(this);

    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&stage.getRecordMenuTarget()),
                       [safeThis](int result)
                       {
                           if (safeThis == nullptr || result == 0)
                               return;

                           auto& self = *safeThis;
                           auto& rec  = self.audioEngine.getRecorder();
                           auto  opts = rec.getOptions();

                           switch (result)
                           {
                               case 1:
                                   rec.getFolder().createDirectory();
                                   rec.getFolder().startAsProcess();
                                   return;

                               case 2:  self.toggleRecording();  return;
                               case 3:  self.chooseReampFile();  return;
                               case 10: opts.recordDi  = ! opts.recordDi;  break;
                               case 11: opts.recordWet = ! opts.recordWet; break;
                               case 12: opts.recordStems = ! opts.recordStems; break;
                               case 13: opts.syncToLoop  = ! opts.syncToLoop;  break;
                               case 20: opts.format = Recorder::Format::pcm24;   break;
                               case 21: opts.format = Recorder::Format::float32; break;
                               case 31: opts.folder = juce::File(); break;

                               case 30:
                               {
                                   self.reampChooser = std::make_unique<juce::FileChooser>("Recordings folder", rec.getFolder());

                                   self.reampChooser->launchAsync(juce::FileBrowserComponent::openMode
                                                                      | juce::FileBrowserComponent::canSelectDirectories,
                                                                  [safeThis](const juce::FileChooser& chooser)
                                                                  {
                                                                      const auto folder = chooser.getResult();

                                                                      if (safeThis == nullptr || ! folder.isDirectory())
                                                                          return;

                                                                      auto& r = safeThis->audioEngine.getRecorder();
                                                                      auto o  = r.getOptions();
                                                                      o.folder = folder;
                                                                      r.setOptions(o);
                                                                      safeThis->saveRecorderSettings();
                                                                  });
                                   return;
                               }

                               default: return;
                           }

                           rec.setOptions(opts);
                           self.saveRecorderSettings();
                       });
}

void MainComponent::chooseReampFile()
{
    auto& recorder = audioEngine.getRecorder();

    reampChooser = std::make_unique<juce::FileChooser>("DI file to re-amp", recorder.getFolder(), "*.wav;*.aif;*.aiff;*.flac");

    juce::Component::SafePointer<MainComponent> safeThis(this);

    reampChooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [safeThis](const juce::FileChooser& chooser)
                              {
                                  const auto file = chooser.getResult();

                                  if (safeThis == nullptr || ! file.existsAsFile())
                                      return;

                                  juce::String error;

                                  safeThis->audioEngine.getRecorder().setTakeName(safeThis->presetManager.getCurrentName());

                                  if (safeThis->audioEngine.getRecorder().startReamp(file, error))
                                      safeThis->showTransientStatus("Re-amp: " + file.getFileName()
                                                                    + "  (guitar input muted until it ends)", 6.0);
                                  else
                                      safeThis->showTransientStatus("Re-amp failed: " + error, 8.0);

                                  safeThis->updateRecordButton();
                              });
}

void MainComponent::updateRecordButton()
{
    auto& recorder = audioEngine.getRecorder();
    juce::String detail;

    if (recorder.isReamping())
    {
        detail = "Re-amp " + juce::String(juce::roundToInt(recorder.getReampProgress() * 100.0)) + "%";
    }
    else if (recorder.isWaitingToStart())
    {
        detail = "Wait loop";
    }
    else if (recorder.isRecording())
    {
        const int seconds = (int) recorder.getRecordedSeconds();
        detail = juce::String(seconds / 60).paddedLeft('0', 2) + ":" + juce::String(seconds % 60).paddedLeft('0', 2);
    }
    else
    {
        const auto options = recorder.getOptions();
        detail = juce::String(options.recordDi && options.recordWet ? "DI + Wet" : options.recordDi ? "DI only" : "Wet only")
               + juce::String::fromUTF8("  \xe2\x96\xbe");
    }

    stage.setRecorder(recorder.isRecording() || recorder.isReamping(), detail);
}

//==============================================================================
// Сцены (вкладки пресета)
void MainComponent::setupScenes()
{
    sceneTabs.setTooltip("Scenes: 4 sets of knob values and On/Off for the same route, switch instantly. "
                         "Dot - the scene has its own values. Right-click: copy, rename");
    updateSceneButtons();
}

void MainComponent::selectScene(int index)
{
    audioEngine.selectScene(index);
    updateSceneButtons();
}

void MainComponent::showSceneMenu(int index)
{
    const int active = audioEngine.getActiveScene();

    juce::PopupMenu copyMenu;

    for (int i = 0; i < AudioEngine::numScenes; ++i)
        if (i != active)
            copyMenu.addItem(10 + i, audioEngine.getSceneName(i));

    juce::PopupMenu menu;
    menu.addSectionHeader(audioEngine.getSceneName(index));

    if (index != active)
        menu.addItem(1, "Switch to " + audioEngine.getSceneName(index));

    menu.addSubMenu("Copy " + audioEngine.getSceneName(active) + " to", copyMenu);
    menu.addItem(2, "Rename " + audioEngine.getSceneName(index) + "...");

    juce::Component::SafePointer<MainComponent> safeThis(this);

    menu.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea(sceneTabs.localAreaToGlobal(sceneTabs.getTabBounds(index))),
                       [safeThis, index](int result)
                       {
                           if (safeThis == nullptr || result == 0)
                               return;

                           auto& engine = safeThis->audioEngine;

                           if (result == 1)
                           {
                               safeThis->selectScene(index);
                           }
                           else if (result == 2)
                           {
                               auto dialog = std::make_shared<juce::AlertWindow>("Rename scene", "Scene name:",
                                                                                 juce::MessageBoxIconType::NoIcon);
                               dialog->addTextEditor("name", engine.getSceneName(index));
                               dialog->addButton("OK", 1, juce::KeyPress(juce::KeyPress::returnKey));
                               dialog->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
                               dialog->enterModalState(true, juce::ModalCallbackFunction::create([safeThis, dialog, index](int ok)
                               {
                                   if (safeThis == nullptr || ok != 1)
                                       return;

                                   const auto name = dialog->getTextEditorContents("name").trim();
                                   safeThis->audioEngine.setSceneName(index, name == "Scene " + juce::String(index + 1) ? juce::String() : name);
                                   safeThis->updateSceneButtons();
                               }));
                           }
                           else if (result >= 10)
                           {
                               const int target = result - 10;
                               engine.copySceneTo(target);
                               safeThis->updateSceneButtons();
                               safeThis->showTransientStatus(engine.getSceneName(engine.getActiveScene()) + " copied to "
                                                             + engine.getSceneName(target), 3.0);
                           }
                       });
}

void MainComponent::updateSceneButtons()
{
    sceneTabs.repaint();
}

//==============================================================================
// Undo / Redo и Compare
void MainComponent::setupHistory()
{
    undoButton.setTooltip("Undo the last edit (Ctrl+Z)");
    redoButton.setTooltip("Redo (Ctrl+Y or Ctrl+Shift+Z)");
    compareButton.setTooltip("Compare: hear the saved preset, click again to return to your edits");
    compareButton.setClickingTogglesState(false);

    undoButton.onClick    = [this] { undoEdit(); };
    redoButton.onClick    = [this] { redoEdit(); };
    compareButton.onClick = [this] { toggleCompare(); };

    for (auto* button : { &undoButton, &redoButton, &compareButton })
        addAndMakeVisible(*button);

    shortcuts.onKey = [this](const juce::KeyPress& key) { return handleShortcut(key); };

    // Ручки под MIDI-экспрессией (CC) двигает нога: это игра, а не правка
    history.setIgnoredParameters([this](const juce::String& effectType, const juce::String& parameterId)
    {
        for (const auto& mapping : midi.getMappings())
            if (mapping.kind == MidiController::Kind::parameter
                && mapping.effectType == effectType && mapping.parameterId == parameterId)
                return true;

        return false;
    });

    // Точка отсчёта - цепочка, восстановленная при запуске
    history.reset();
    updateHistoryButtons();
}

void MainComponent::parentHierarchyChanged()
{
    auto* top = getTopLevelComponent();

    if (top == shortcutTarget.getComponent())
        return;

    if (shortcutTarget != nullptr)
        shortcutTarget->removeKeyListener(&shortcuts);

    shortcutTarget = top;

    if (top != nullptr)
        top->addKeyListener(&shortcuts);
}

bool MainComponent::handleShortcut(const juce::KeyPress& key)
{
    const auto mods = key.getModifiers();

    if (! mods.isCommandDown() || mods.isAltDown())
        return false;

    const auto code = juce::CharacterFunctions::toLowerCase((juce::juce_wchar) key.getKeyCode());

    if (code == 'z')
    {
        if (mods.isShiftDown()) redoEdit();
        else                    undoEdit();

        return true;
    }

    if (code == 'y' && ! mods.isShiftDown())
    {
        redoEdit();
        return true;
    }

    return false;
}

void MainComponent::undoEdit()
{
    runHistoryAction([this] { return history.undo(); },
                     history.isComparing() ? juce::String("Compare off") : juce::String("Undo"));
}

void MainComponent::redoEdit()
{
    runHistoryAction([this] { return history.redo(); }, "Redo");
}

void MainComponent::toggleCompare()
{
    if (history.isComparing())
    {
        runHistoryAction([this] { return history.stopCompare(); }, "Compare off");
        return;
    }

    auto saved = presetManager.createSavedState();

    if (saved == nullptr || ! presetManager.isModified())
    {
        updateHistoryButtons();
        return;
    }

    runHistoryAction([this, &saved] { return history.startCompare(*saved); }, "Compare");

    if (history.isComparing())
        showTransientStatus("Compare: the saved preset is playing - click Compare again to return to your edits", 6.0);
}

void MainComponent::runHistoryAction(const std::function<EditHistory::Result()>& action, const juce::String& verb)
{
    // Что выбрано: после перестройки цепочки выбираем ту же позицию
    auto lane = AudioEngine::Lane::main;
    int index = -1;
    auto* selectedEffect = routeCanvas.getSelectedEffect();
    const bool splitShown = selectedEffect == &audioEngine.getSplitProcessor();
    const bool mergeShown = selectedEffect == &audioEngine.getMergeProcessor();

    if (selectedEffect != nullptr && ! splitShown && ! mergeShown)
        audioEngine.locate(selectedEffect, lane, index);

    const bool masterShown = panel != nullptr && index < 0 && ! splitShown && ! mergeShown;

    const auto result = action();

    if (! result.done())
    {
        updateHistoryButtons();
        return;
    }

    if (result.rebuilt())
    {
        // Педали пересозданы: новые плитки, выбор - на ту же позицию (или ближайшую)
        {
            const juce::ScopedValueSetter<bool> guard(changingSelection, true);
            routeCanvas.setSelectedEffect(nullptr);
        }

        routeCanvas.refresh();

        if (masterShown)
        {
            showMaster();
        }
        else if ((splitShown || mergeShown) && audioEngine.isSplit())
        {
            routeCanvas.setSelectedEffect(splitShown ? static_cast<EffectBase*>(&audioEngine.getSplitProcessor())
                                                     : static_cast<EffectBase*>(&audioEngine.getMergeProcessor()));
        }
        else
        {
            const int count = audioEngine.getNumEffects(lane);
            auto* effect = count > 0 ? audioEngine.getEffect(juce::jlimit(0, count - 1, index), lane) : nullptr;

            if (effect == nullptr)
            {
                const auto all = audioEngine.getAllEffects();
                effect = all.empty() ? nullptr : all.front();
            }

            routeCanvas.setSelectedEffect(effect);

            if (effect == nullptr)
                showPanelFor(nullptr);
        }
    }
    else
    {
        // Те же педали: панель пересоздаём - у неё могут быть не только ручки (имя IR и т.п.)
        if (masterShown)
            showPanelFor(&audioEngine.getMaster());
        else if (splitShown || mergeShown)
            showPanelFor(selectedEffect);
        else if (index >= 0)
            showPanelFor(audioEngine.getEffect(index, lane));

        routeCanvas.repaint();
    }

    updateSceneButtons();
    presetBar.updateDisplay();
    updateHistoryButtons();
    saveStateIfChanged();

    showTransientStatus(result.what.isNotEmpty() ? verb + ": " + result.what : verb, 2.5);
}

void MainComponent::updateHistoryButtons()
{
    const bool comparing = history.isComparing();

    undoButton.setEnabled(history.canUndo());
    redoButton.setEnabled(history.canRedo());

    compareButton.setToggleState(comparing, juce::dontSendNotification);
    compareButton.setEnabled(comparing || (presetManager.hasCurrentPreset() && presetManager.isModified()));
}

void MainComponent::saveMidiSettings()
{
    if (pluginMode)
        return;

    auto xml = midi.createXml();
    xml->setAttribute("inputsInitialised", true);
    settings.saveXml("midi", xml.get());
}

void MainComponent::toggleWindow(juce::Component* window, const std::function<void()>& show)
{
    // Кнопка инструмента открывает и закрывает его окно
    if (window != nullptr && window->isVisible())
        window->setVisible(false);
    else
        show();

    updateWindowButtons();
}

void MainComponent::updateWindowButtons()
{
    auto isOpen = [](const juce::Component* window) { return window != nullptr && window->isVisible(); };

    midiButton.setToggleState(isOpen(midiWindow.get()), juce::dontSendNotification);
    stage.setWindowsOpen(isOpen(looperWindow.get()), isOpen(drumWindow.get()));
}

void MainComponent::showMidiWindow()
{
    if (midiWindow == nullptr)
    {
        midiWindow = std::make_unique<MidiWindow>(midi, audioEngine.getDeviceManager(),
                                                  pluginMode ? std::function<void()>()
                                                             : std::function<void()>([this] { showAudioSettings(); }));
        midiWindow->centreAroundComponent(this, midiWindow->getWidth(), midiWindow->getHeight());
    }

    midiWindow->refresh();
    midiWindow->setVisible(true);
    midiWindow->toFront(true);
}

void MainComponent::showMidiMenu(EffectBase& effect, const juce::String& parameterId, juce::Component& target)
{
    const MidiController::LearnTarget learnTarget { parameterId.isEmpty() ? MidiController::Kind::footswitch
                                                                          : MidiController::Kind::parameter,
                                                    effect.getTypeId(), parameterId };
    const auto* existing = midi.findMapping(learnTarget);

    juce::PopupMenu menu;
    menu.addSectionHeader(midi.describeTarget(learnTarget));
    menu.addItem(1, existing != nullptr ? "MIDI Learn  (now " + MidiController::sourceName(existing->controller) + ")"
                                        : juce::String("MIDI Learn"));

    if (existing != nullptr)
    {
        menu.addItem(2, "Remove MIDI (" + MidiController::sourceName(existing->controller) + ")");

        if (MidiController::supportsHold(learnTarget.kind))
        {
            menu.addSeparator();
            menu.addItem(5, MidiController::modeName(MidiController::SwitchMode::momentary), true,
                         existing->switchMode == MidiController::SwitchMode::momentary);
            menu.addItem(6, MidiController::modeName(MidiController::SwitchMode::latching), true,
                         existing->switchMode == MidiController::SwitchMode::latching);
        }
    }

    if (midi.isLearning())
        menu.addItem(3, "Cancel MIDI Learn");

    menu.addSeparator();
    menu.addItem(4, "MIDI window...");

    juce::Component::SafePointer<MainComponent> safeThis(this);

    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&target),
                       [safeThis, learnTarget](int result)
                       {
                           if (safeThis == nullptr)
                               return;

                           auto& self = *safeThis;

                           switch (result)
                           {
                               case 1:
                                   self.midi.startLearn(learnTarget);
                                   self.showTransientStatus("MIDI Learn: move a pedal or press a switch for  "
                                                            + self.midi.describeTarget(learnTarget), 15.0);
                                   break;

                               case 2:
                                   self.midi.removeMappingsFor(learnTarget);
                                   self.showTransientStatus("MIDI removed: " + self.midi.describeTarget(learnTarget));
                                   break;

                               case 3:
                                   self.midi.cancelLearn();
                                   self.showTransientStatus("MIDI Learn cancelled");
                                   break;

                               case 4:
                                   self.showMidiWindow();
                                   break;

                               case 5:
                               case 6:
                                   self.midi.setSwitchMode(learnTarget, result == 6 ? MidiController::SwitchMode::latching
                                                                                    : MidiController::SwitchMode::momentary);
                                   self.showTransientStatus("MIDI " + self.midi.describeTarget(learnTarget) + ": "
                                                            + MidiController::modeName(result == 6 ? MidiController::SwitchMode::latching
                                                                                                   : MidiController::SwitchMode::momentary));
                                   break;

                               default:
                                   break;
                           }
                       });
}

void MainComponent::showTransientStatus(const juce::String& text, double seconds)
{
    transientStatus = text;
    transientTicks  = juce::jmax(1, juce::roundToInt(seconds * 30.0));   // таймер 30 Гц
    updateStatusLabel();
}

void MainComponent::onPresetLoaded()
{
    // Цепочка заменена целиком: пересоздаём плитки и выбираем первую педаль
    refreshRacks();

    // Новый пресет - новая точка отсчёта для Undo и Compare
    history.reset();
    updateHistoryButtons();

    saveStateIfChanged();
}

void MainComponent::refreshRacks()
{
    routeCanvas.setSelectedEffect(nullptr);
    routeCanvas.refresh();
    resized();

    const auto all = audioEngine.getAllEffects();
    routeCanvas.setSelectedEffect(all.empty() ? nullptr : all.front());
}

void MainComponent::setLibraryVisible(bool shouldBeVisible)
{
    libraryTarget.reset();
    library.setTargetText({});
    library.setVisible(shouldBeVisible);
    libraryButton.setToggleState(shouldBeVisible, juce::dontSendNotification);

    if (shouldBeVisible)
        library.toFront(false);

    resized();
}

void MainComponent::addFromLibrary(const juce::String& typeId)
{
    using L = AudioEngine::Lane;
    RouteCanvas::Slot slot;

    if (libraryTarget.has_value())
    {
        slot = *libraryTarget;
    }
    else
    {
        // После выбранной педали, иначе - в конец цепочки до деления
        L lane = L::main;
        int index = -1;

        if (auto* effect = routeCanvas.getSelectedEffect(); effect != nullptr && audioEngine.locate(effect, lane, index))
            slot = { lane, index + 1, {} };
        else
            slot = { L::main, audioEngine.getNumEffects(L::main), {} };

        // Sub 808 - только в ветку: без деления создаём его (B в режиме Blend, как раньше параллель)
        if (EffectRegistry::isParallelOnly(typeId) && slot.lane != L::pathA && slot.lane != L::pathB)
        {
            if (! audioEngine.isSplit())
            {
                audioEngine.setSplit(true);
                audioEngine.setPathBMode(AudioEngine::PathBMode::blend);
            }

            slot = { L::pathB, audioEngine.getNumEffects(L::pathB), {} };
        }
    }

    libraryTarget.reset();
    library.setTargetText({});

    if (routeCanvas.addEffectAt(typeId, slot))
        saveStateIfChanged();
}

void MainComponent::applyRouteTemplate(EffectLibrary::Template preset)
{
    juce::Component::SafePointer<MainComponent> safeThis(this);

    juce::AlertWindow::showAsync(juce::MessageBoxOptions()
                                     .withIconType(juce::MessageBoxIconType::QuestionIcon)
                                     .withTitle(EffectLibrary::templateName(preset))
                                     .withMessage("Replace the pedals of this preset with the \"" + EffectLibrary::templateName(preset)
                                                  + "\" route? Undo brings them back.")
                                     .withButton("Replace")
                                     .withButton("Cancel"),
                                 [safeThis, preset](int result)
                                 {
                                     if (safeThis == nullptr || result != 1)
                                         return;

                                     {
                                         const juce::ScopedValueSetter<bool> guard(safeThis->changingSelection, true);
                                         safeThis->routeCanvas.setSelectedEffect(nullptr);
                                     }

                                     safeThis->showPanelFor(nullptr);
                                     EffectLibrary::applyTemplate(safeThis->audioEngine, preset);
                                     safeThis->refreshRacks();
                                     safeThis->saveStateIfChanged();
                                     safeThis->showTransientStatus("Route: " + EffectLibrary::templateName(preset), 3.0);
                                 });
}

void MainComponent::onRouteSelection(EffectBase* effect)
{
    if (changingSelection)
        return;

    showPanelFor(effect);
}

//==============================================================================
// Auto level входа
void MainComponent::showInputMenu()
{
    juce::PopupMenu menu;

    if (calibratingInput)
        menu.addItem(2, "Cancel Auto level");
    else
        menu.addItem(1, "Auto level: play for 5 seconds");

    menu.addItem(3, "Reset to 0 dB", ! calibratingInput);

    juce::Component::SafePointer<MainComponent> safeThis(this);

    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&inputKnob),
                       [safeThis](int result)
                       {
                           if (safeThis == nullptr)
                               return;

                           if (result == 1)
                               safeThis->startInputCalibration();

                           if (result == 2)
                           {
                               safeThis->calibratingInput = false;
                               safeThis->inputLabel.setText("IN", juce::dontSendNotification);
                               safeThis->showTransientStatus("Auto level cancelled", 3.0);
                           }

                           if (result == 3)
                               safeThis->inputKnob.setValue(0.0, juce::sendNotificationSync);
                       });
}

void MainComponent::startInputCalibration()
{
    calibratingInput = true;
    calibrationTicks = 0;
    calibrationPeak  = 0.0f;
    inputLabel.setText("AUTO 5", juce::dontSendNotification);
    showTransientStatus("Auto level: play hard for 5 seconds - riffs and full chords, as loud as you play", 5.5);
}

void MainComponent::finishInputCalibration()
{
    calibratingInput = false;
    inputLabel.setText("IN", juce::dontSendNotification);

    // Пик до ручки IN: сколько нужно добавить, чтобы попасть в цель
    const float peakDb = juce::Decibels::gainToDecibels(calibrationPeak, -100.0f);

    if (peakDb < -60.0f)
    {
        showTransientStatus("Auto level: no signal - check the guitar cable and the input in Audio settings", 8.0);
        return;
    }

    const auto range = inputKnob.getRange();
    const float wanted = inputTargetPeakDb - peakDb;
    const float gain = (float) juce::jlimit(range.getStart(), range.getEnd(), (double) wanted);

    inputKnob.setValue(std::round(gain * 2.0f) / 2.0f, juce::sendNotificationSync);

    juce::String message = "Auto level: input " + juce::String(gain >= 0.0f ? "+" : "") + juce::String(gain, 1) + " dB";

    if (peakDb > -1.0f)
        message += " - your interface input is clipping, turn its gain down and run Auto level again";
    else if (wanted > (float) range.getEnd())
        message += " - the signal is weak, turn the interface gain up and run Auto level again";

    showTransientStatus(message, 8.0);
}

void MainComponent::setupKnob(juce::Slider& knob, juce::Label& label, const juce::String& name)
{
    label.setText(name, juce::dontSendNotification);
    label.setJustificationType(juce::Justification::centred);
    label.setFont(juce::FontOptions(11.0f, juce::Font::bold));
    label.setColour(juce::Label::textColourId, juce::Colour(0xff9aa0a6));

    knob.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    knob.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 62, 16);
    knob.setRange(-60.0, 12.0, 0.1);
    knob.setSkewFactorFromMidPoint(-12.0);
    knob.setTextValueSuffix(" dB");
    knob.setDoubleClickReturnValue(true, 0.0);

    addAndMakeVisible(label);
    addAndMakeVisible(knob);
}

//==============================================================================
std::unique_ptr<juce::XmlElement> MainComponent::createSessionState() const
{
    auto xml = std::make_unique<juce::XmlElement>("GuitarTXSession");

    xml->setAttribute("inputGainDb",  (double) audioEngine.getInputGainDb());
    xml->setAttribute("outputGainDb", (double) audioEngine.getOutputGainDb());
    xml->setAttribute("tunerA4",      (double) tuner.getReferenceA4());
    xml->setAttribute("tunerMute",    tuner.isMuteEnabled());

    if (presetManager.hasCurrentPreset())
    {
        xml->setAttribute("presetName",    presetManager.getCurrentName());
        xml->setAttribute("presetFactory", presetManager.isCurrentFactory());

        if (! presetManager.isCurrentFactory())
            xml->setAttribute("presetFile", presetManager.getCurrentFile().getFullPathName());

        if (auto* baseline = presetManager.getBaseline())
            xml->addChildElement(new juce::XmlElement(*baseline));

        // В обёртке: getChildByName("GuitarTXRack") должен находить эталон, а не эту копию
        if (auto* saved = presetManager.getSavedState())
            xml->createNewChildElement("SavedPreset")->addChildElement(new juce::XmlElement(*saved));
    }

    return xml;
}

void MainComponent::syncGainKnobs()
{
    inputKnob.setValue(audioEngine.getInputGainDb(), juce::dontSendNotification);
    outputKnob.setValue(audioEngine.getOutputGainDb(), juce::dontSendNotification);
}

std::unique_ptr<juce::XmlElement> MainComponent::createPluginState() const
{
    auto xml = std::make_unique<juce::XmlElement>(pluginStateTag);
    xml->setAttribute("version", ProjectInfo::versionString);

    // Каждая часть - в своей обёртке: внутри сессии тоже есть GuitarTXRack (эталон пресета)
    xml->createNewChildElement("Rack")->addChildElement(audioEngine.createRackState().release());
    xml->createNewChildElement("Session")->addChildElement(createSessionState().release());
    xml->createNewChildElement("Drums")->addChildElement(audioEngine.getDrums().createState().release());
    xml->createNewChildElement("Midi")->addChildElement(midi.createXml().release());

    auto& looper = audioEngine.getLooper();
    auto* looperXml = xml->createNewChildElement("Looper");
    looperXml->setAttribute("level", (double) looper.getLevelDb());
    looperXml->setAttribute("drumsWithLoop", looper.getDrumsWithLoop());

    xml->setAttribute("drumsFollowHost", audioEngine.getDrumsFollowHost());
    xml->setAttribute("bpm", GlobalTempo::get().getBpm());
    return xml;
}

void MainComponent::restorePluginState(const juce::XmlElement& xml)
{
    if (! xml.hasTagName(pluginStateTag))
        return;

    auto firstIn = [&xml](const char* wrapper) -> const juce::XmlElement*
    {
        auto* holder = xml.getChildByName(wrapper);
        return holder != nullptr ? holder->getFirstChildElement() : nullptr;
    };

    if (auto* rack = firstIn("Rack"); rack == nullptr || ! audioEngine.restoreRackState(*rack))
        audioEngine.createDefaultRack();

    if (auto* session = firstIn("Session"); session != nullptr && session->hasTagName("GuitarTXSession"))
        applySession(*session);

    if (auto* drums = firstIn("Drums"))
        audioEngine.getDrums().restoreState(*drums);

    if (auto* mappings = firstIn("Midi"))
        midi.restoreFromXml(*mappings);

    if (auto* looperXml = xml.getChildByName("Looper"))
    {
        audioEngine.getLooper().setLevelDb((float) looperXml->getDoubleAttribute("level", 0.0));
        audioEngine.getLooper().setDrumsWithLoop(looperXml->getBoolAttribute("drumsWithLoop", true));
    }

    audioEngine.setDrumsFollowHost(xml.getBoolAttribute("drumsFollowHost", true));

    // Темп до первого блока хоста (дальше его задаёт DAW)
    if (xml.hasAttribute("bpm"))
        GlobalTempo::get().setBpm(xml.getDoubleAttribute("bpm", 120.0));

    refreshRacks();
    presetBar.updateDisplay();
    syncGainKnobs();
    history.reset();
    updateHistoryButtons();
    updateSceneButtons();
    updateDrumButtons();
    updateMasterButton();

    if (drumWindow != nullptr)
        drumWindow->refresh();

    if (midiWindow != nullptr)
        midiWindow->refresh();
}

void MainComponent::saveStateIfChanged()
{
    // Плагин хранит состояние в проекте DAW (getStateInformation), не в общих настройках
    if (pluginMode)
        return;

    auto rackState = audioEngine.createRackState();

    if (lastSavedRack == nullptr || ! rackState->isEquivalentTo(lastSavedRack.get(), false))
    {
        settings.saveXml(rackSettingsKey, rackState.get());
        lastSavedRack = std::move(rackState);
    }

    auto drumState = audioEngine.getDrums().createState();

    if (lastSavedDrums == nullptr || ! drumState->isEquivalentTo(lastSavedDrums.get(), false))
    {
        settings.saveXml("drums", drumState.get());
        lastSavedDrums = std::move(drumState);
    }

    auto session = createSessionState();

    if (lastSavedSession == nullptr || ! session->isEquivalentTo(lastSavedSession.get(), false))
    {
        settings.saveXml(sessionSettingsKey, session.get());
        lastSavedSession = std::move(session);
    }
}

void MainComponent::saveDeviceState()
{
    if (pluginMode)
        return;

    if (auto xml = audioEngine.getDeviceManager().createStateXml())
        settings.saveXml("audioDevice", xml.get());
}

//==============================================================================
void MainComponent::showSettingsMenu()
{
    juce::PopupMenu scaleMenu;

    for (const int percent : { 80, 90, 100, 110, 125 })
        scaleMenu.addItem(100 + percent, juce::String(percent) + " %", true,
                          std::abs(interfaceScale * 100.0f - (float) percent) < 0.5f);

    juce::PopupMenu menu;

    if (pluginMode)
    {
        menu.addSectionHeader("VST3 plugin");
        menu.addItem(2, "Drums start and stop with the DAW", true, audioEngine.getDrumsFollowHost());
    }
    else
    {
        menu.addItem(1, "Audio / MIDI device...");
        menu.addSubMenu("Interface scale", scaleMenu);
    }

    juce::Component::SafePointer<MainComponent> safeThis(this);

    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&audioSettingsButton),
                       [safeThis](int result)
                       {
                           if (safeThis == nullptr)
                               return;

                           if (result == 1)
                           {
                               safeThis->showAudioSettings();
                           }
                           else if (result == 2)
                           {
                               auto& engine = safeThis->audioEngine;
                               engine.setDrumsFollowHost(! engine.getDrumsFollowHost());
                           }
                           else if (result > 100)
                           {
                               safeThis->applyInterfaceScale((float) (result - 100) / 100.0f);
                               safeThis->saveUiSettings();
                           }
                       });
}

void MainComponent::saveUiSettings()
{
    juce::XmlElement ui("GuitarTXUi");
    ui.setAttribute("scale", (double) interfaceScale);
    ui.setAttribute("pedalSort", RouteCanvas::isPickerAlphabetical() ? "az" : "group");
    settings.saveXml("ui", &ui);
}

void MainComponent::applyInterfaceScale(float scale)
{
    // Масштаб всего интерфейса (все окна); окно фиксированного логического размера растёт / уменьшается
    interfaceScale = juce::jlimit(0.8f, 1.25f, scale);
    juce::Desktop::getInstance().setGlobalScaleFactor(interfaceScale);
}

void MainComponent::updateCpuLabel()
{
    const float usage = (float) (pluginMode ? audioEngine.getHostLoad()
                                            : audioEngine.getDeviceManager().getCpuUsage()) * 100.0f;
    cpuDisplay = usage > cpuDisplay ? usage : cpuDisplay * 0.7f + usage * 0.3f;

    const auto text = "CPU " + juce::String(juce::roundToInt(cpuDisplay)) + " %";

    if (cpuLabel.getText() != text)
        cpuLabel.setText(text, juce::dontSendNotification);

    cpuLabel.setColour(juce::Label::textColourId, cpuDisplay >= 80.0f ? juce::Colours::red
                                                : cpuDisplay >= 60.0f ? juce::Colours::orange
                                                                      : juce::Colours::grey);
}

void MainComponent::showAudioSettings()
{
    if (settingsWindow == nullptr)
    {
        settingsWindow = std::make_unique<AudioSettingsWindow>(
            audioEngine.getDeviceManager());

        settingsWindow->centreAroundComponent(this,
                                              settingsWindow->getWidth(),
                                              settingsWindow->getHeight());
    }

    settingsWindow->setVisible(true);
    settingsWindow->toFront(true);
}

void MainComponent::updateStatusLabel()
{
    const bool hasDevice = pluginMode || audioEngine.getDeviceManager().getCurrentAudioDevice() != nullptr;
    const auto error     = audioEngine.getLastDeviceError();

    juce::String text = audioEngine.getDeviceDescription();

    if (error.isNotEmpty())
        text += "  |  " + error;

    // Временное сообщение (MIDI Learn и т.п.) - поверх строки устройства
    if (transientStatus.isNotEmpty())
    {
        statusLabel.setText(transientStatus, juce::dontSendNotification);
        statusLabel.setTooltip(transientStatus);
        statusLabel.setColour(juce::Label::textColourId, GuitarTXLookAndFeel::accent);
        return;
    }

    statusLabel.setText(text, juce::dontSendNotification);
    statusLabel.setTooltip(text);
    statusLabel.setColour(juce::Label::textColourId,
                          hasDevice && error.isEmpty() ? juce::Colours::grey
                                                       : juce::Colours::orange);
}

juce::String MainComponent::getCurrentDeviceName()
{
    auto* device = audioEngine.getDeviceManager().getCurrentAudioDevice();
    return device != nullptr ? device->getTypeName() + "/" + device->getName() : juce::String();
}

void MainComponent::showDeviceError(const juce::String& error)
{
    // Ошибки при выборе устройства в окне Audio Settings JUCE показывает сам,
    // здесь — ошибки, возникшие при запуске
    deviceErrorBox = juce::AlertWindow::showScopedAsync(
        juce::MessageBoxOptions()
            .withIconType(juce::MessageBoxIconType::WarningIcon)
            .withTitle("Audio device error")
            .withMessage(error)
            .withButton("OK"),
        nullptr);
}

//==============================================================================
void MainComponent::changeListenerCallback(juce::ChangeBroadcaster*)
{
    // Открыто другое устройство — старая ошибка больше не актуальна
    const auto deviceName = getCurrentDeviceName();

    if (deviceName != lastDeviceName && deviceName.isNotEmpty())
        audioEngine.clearLastDeviceError();

    lastDeviceName = deviceName;

    saveDeviceState();
    updateStatusLabel();
    audioEngine.getDrums().setLatencyCompensation(audioEngine.getRoundTripLatency());
}

//==============================================================================
void MainComponent::timerCallback()
{
    // Быстрая атака, плавное падение
    const float decay = 0.88f;

    const float inputPeak = audioEngine.getAndResetInputPeak();
    inputDisplay  = juce::jmax(inputPeak, inputDisplay * decay);

    if (calibratingInput)
    {
        calibrationPeak = juce::jmax(calibrationPeak, inputPeak);

        if (++calibrationTicks % 30 == 0)
            inputLabel.setText("AUTO " + juce::String((calibrationTicksTotal - calibrationTicks) / 30), juce::dontSendNotification);

        if (calibrationTicks >= calibrationTicksTotal)
            finishInputCalibration();
    }
    outputDisplay = juce::jmax(audioEngine.getAndResetOutputPeak(),
                               outputDisplay * decay);

    inputMeter.setLevel(inputDisplay);
    outputMeter.setLevel(outputDisplay);

    updateMasterButton();
    updateDrumButtons();
    updateLooperButton();
    updateSamplerDisplay();

    if (audioEngine.getRecorder().isRecording() || audioEngine.getRecorder().isReamping())
        updateRecordButton();

    // Окна могли закрыть крестиком
    updateWindowButtons();

    if (++cpuTicks >= 15)
    {
        cpuTicks = 0;
        updateCpuLabel();
    }

    if (transientTicks > 0 && --transientTicks == 0 && ! midi.isLearning())
    {
        transientStatus.clear();
        updateStatusLabel();
    }

    // История правок: ~5 опросов в секунду, правка фиксируется, когда ручку отпустили
    if (++historyTicks >= 6)
    {
        historyTicks = 0;
        history.poll();
        updateHistoryButtons();
    }

    // Раз в ~2 секунды сохраняем состояние, если оно изменилось
    if (++saveTicks >= 60)
    {
        saveTicks = 0;
        saveStateIfChanged();
    }
}

//==============================================================================
void MainComponent::paint(juce::Graphics& g)
{
    g.fillAll(GuitarTXLookAndFeel::background);

    g.setColour(juce::Colour::fromRGB(35, 38, 42));
    g.fillRoundedRectangle(getLocalBounds().reduced(8).toFloat(), 10.0f);

    // Линия под шапкой
    g.setColour(juce::Colour(0xff3b4045));
    g.fillRect(20, headerBottom, getWidth() - 40, 1);
}

//==============================================================================
void MainComponent::resized()
{
    auto area = getLocalBounds().reduced(20, 12);

    // Строка статуса внизу, справа - загрузка CPU
    auto statusRow = area.removeFromBottom(20);
    cpuLabel.setBounds(statusRow.removeFromRight(90));
    statusLabel.setBounds(statusRow);

    // Шапка: значок | пресет + A/B (по центру) | тюнер, MIDI, настройки
    auto header = area.removeFromTop(56);
    headerBottom = header.getBottom() + 1;

    logo.setBounds(header.removeFromLeft(38).withSizeKeepingCentre(38, 38));

    auto tools = header.removeFromRight(228);
    audioSettingsButton.setBounds(tools.removeFromRight(40).withSizeKeepingCentre(40, 38));
    tools.removeFromRight(6);
    midiButton.setBounds(tools.removeFromRight(84).withSizeKeepingCentre(84, 38));
    tools.removeFromRight(6);
    tunerButton.setBounds(tools.removeFromRight(92).withSizeKeepingCentre(92, 38));

    // Пресет | Undo, Redo, Compare
    constexpr int abWidth = 0, abGap = 0;
    constexpr int historyButton = 32, historyGap = 8, historyWidth = 3 * historyButton + 2 * 2;
    auto centre = header.withSizeKeepingCentre(PresetBar::preferredWidth + historyGap + historyWidth + abGap + abWidth, 42);
    presetBar.setBounds(centre.removeFromLeft(PresetBar::preferredWidth));
    centre.removeFromLeft(historyGap);

    for (auto* button : { &undoButton, &redoButton, &compareButton })
    {
        button->setBounds(centre.removeFromLeft(historyButton));

        if (button != &compareButton)
            centre.removeFromLeft(2);
    }


    area.removeFromTop(10);

    // Тюнер закрывает всё ниже шапки
    tuner.setBounds(area);

    // Сцена: IN | REC | LOOP | DRUMS | OUT; у ручек - вертикальные индикаторы уровня
    stage.setBounds(area.removeFromTop(82));

    auto placeKnob = [this](juce::Rectangle<int> slot, juce::Label& label, juce::Slider& knob, LevelMeter& meter, bool meterLeft)
    {
        slot = slot.translated(stage.getX(), stage.getY()).reduced(6, 8);
        auto meterArea = meterLeft ? slot.removeFromLeft(6) : slot.removeFromRight(6);
        meter.setBounds(meterArea.reduced(0, 2));
        label.setBounds(slot.removeFromTop(12));
        knob.setBounds(slot);
    };

    placeKnob(stage.getInputSlot(),  inputLabel,  inputKnob,  inputMeter,  false);
    placeKnob(stage.getOutputSlot(), outputLabel, outputKnob, outputMeter, true);

    area.removeFromTop(10);

    // Вкладки сцен | подсказка | Library, Master справа
    auto mainTitle = area.removeFromTop(24);
    const int libraryTop = mainTitle.getY();
    masterButton.setBounds(mainTitle.removeFromRight(170));
    mainTitle.removeFromRight(6);
    libraryButton.setBounds(mainTitle.removeFromRight(80));
    mainTitle.removeFromRight(10);

    // Библиотека - справа поверх педалборда и панели параметров
    if (library.isVisible())
        library.setBounds(getWidth() - 20 - 330, libraryTop + 28, 330, statusRow.getY() - 8 - (libraryTop + 28));
    sceneTabs.setBounds(mainTitle.removeFromLeft(4 * 130));
    mainTitle.removeFromLeft(10);
    hintLabel.setBounds(mainTitle);
    area.removeFromTop(4);

    // Схема маршрута: по высоте - два ряда педалей (ветки A и B), по ширине - с прокруткой
    routeViewport.setBounds(area.removeFromTop(2 * RouteCanvas::pedalHeight + 26));
    const int canvasHeight = routeViewport.getHeight() - routeViewport.getScrollBarThickness();
    routeCanvas.setSize(juce::jmax(routeCanvas.getPreferredWidth(), routeViewport.getWidth()), canvasHeight);

    area.removeFromTop(8);

    // Параметры выбранной педали: целиком, а если не помещается - с прокруткой
    if (panel != nullptr)
    {
        const int preferred = panel->getPreferredHeight(area.getWidth());
        const bool scroll   = preferred > area.getHeight();
        const int width     = area.getWidth() - (scroll ? panelViewport.getScrollBarThickness() + 2 : 0);

        panelViewport.setBounds(area.removeFromTop(juce::jmin(area.getHeight(), preferred)));
        panel->setSize(width, panel->getPreferredHeight(width));
    }
}
