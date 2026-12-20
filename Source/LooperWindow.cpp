#include "LooperWindow.h"
#include "GuitarTXLookAndFeel.h"
#include "HeaderWidgets.h"

namespace
{
    constexpr double doublePressMs = 400.0;
    constexpr double holdClearMs   = 2000.0;
}

//==============================================================================
juce::Colour LooperWindow::stateColour(LooperProcessor::State state)
{
    using S = LooperProcessor::State;

    switch (state)
    {
        case S::recording:   return juce::Colour::fromRGB(210, 40, 40);
        case S::armed:       return juce::Colour::fromRGB(170, 70, 40);
        case S::playing:     return juce::Colour::fromRGB(40, 170, 80);
        case S::overdubbing: return GuitarTXLookAndFeel::accent;
        case S::stopped:
        case S::empty:       return GuitarTXLookAndFeel::track;
    }

    return GuitarTXLookAndFeel::track;
}

//==============================================================================
void LooperSwitch::switchChanged(bool down)
{
    const double now = juce::Time::getMillisecondCounterHiRes();

    if (! down)
    {
        downSinceMs = -1.0;
        stopTimer();
        return;
    }

    if (now - lastPressMs < doublePressMs)
    {
        // Двойное нажатие: стоп; если первое нажатие только что начало запись - отмена
        if (stateBeforePress == LooperProcessor::State::empty)
            looper.clear();
        else
            looper.stop();

        lastPressMs = -1.0e9;

        if (onStatus)
            onStatus(stateBeforePress == LooperProcessor::State::empty ? "Looper: cancelled" : "Looper: stop");
        return;
    }

    stateBeforePress = looper.getState();
    lastPressMs = now;
    downSinceMs = now;
    cleared = false;
    looper.pressMain();
    startTimerHz(20);
}

void LooperSwitch::timerCallback()
{
    if (downSinceMs < 0.0 || cleared)
        return;

    if (juce::Time::getMillisecondCounterHiRes() - downSinceMs >= holdClearMs)
    {
        cleared = true;
        looper.clear();
        stopTimer();

        if (onStatus)
            onStatus("Looper: cleared");
    }
}

//==============================================================================
// Полоса позиции лупа: деления тактов, заливка до текущей позиции
class LoopProgress : public juce::Component
{
public:
    void set(double newPosition, int newBars, LooperProcessor::State newState)
    {
        if (std::abs(newPosition - position) > 0.002 || newBars != bars || newState != state)
        {
            position = newPosition;
            bars = newBars;
            state = newState;
            repaint();
        }
    }

    void paint(juce::Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat();
        g.setColour(GuitarTXLookAndFeel::panel);
        g.fillRoundedRectangle(r, 4.0f);

        const bool running = state == LooperProcessor::State::playing || state == LooperProcessor::State::overdubbing;

        if (running || state == LooperProcessor::State::stopped)
        {
            g.setColour(LooperWindow::stateColour(state).withAlpha(running ? 0.9f : 0.45f));
            g.fillRoundedRectangle(r.withWidth(r.getWidth() * (float) position), 4.0f);
        }

        // Деления тактов
        g.setColour(GuitarTXLookAndFeel::card);

        for (int b = 1; b < bars; ++b)
        {
            const float x = r.getX() + r.getWidth() * (float) b / (float) bars;
            g.fillRect(x - 1.0f, r.getY(), 2.0f, r.getHeight());
        }
    }

private:
    double position = 0.0;
    int bars = 0;
    LooperProcessor::State state = LooperProcessor::State::empty;
};

//==============================================================================
class LooperWindow::Content : public juce::Component,
                              private juce::Timer
{
public:
    explicit Content(LooperProcessor& looperToUse) : looper(looperToUse)
    {
        setWantsKeyboardFocus(true);

        // Главная кнопка: на ней написано, что произойдёт по нажатию
        mainButton.setTooltip("Record -> Play -> Overdub -> Play (Space). Footswitch: double press - stop, hold 2 s - clear");
        mainButton.onClick = [this] { looper.pressMain(); };
        addAndMakeVisible(mainButton);

        stopButton.setText("Stop");
        undoButton.setText("Undo");
        redoButton.setText("Redo");
        doubleButton.setText("x2");
        loadButton.setText("Load WAV...");
        saveButton.setText("Save WAV");
        clearButton.setText("Clear");

        stopButton.onClick   = [this] { looper.stop(); };
        undoButton.onClick   = [this] { looper.undo(); };
        redoButton.onClick   = [this] { looper.redo(); };
        doubleButton.onClick = [this] { looper.doubleLength(); };
        loadButton.onClick   = [this] { chooseFile(); };
        saveButton.onClick   = [this] { save(); };
        clearButton.onClick  = [this] { looper.clear(); };

        stopButton.setTooltip("Stop (play again with the main button)");
        undoButton.setTooltip("Undo the last overdub");
        redoButton.setTooltip("Bring the last overdub back");
        doubleButton.setTooltip("Double the loop length (layers are merged into the loop)");
        loadButton.setTooltip("Your own WAV / AIFF / FLAC as the loop: replaces the current one and plays right away (with drums - from the next bar). Up to 60 s");
        saveButton.setTooltip("Save the loop to Documents\\GuitarTX\\Recordings\\Loops");
        clearButton.setTooltip("Erase the loop (footswitch: hold 2 s)");

        for (auto* b : { &stopButton, &undoButton, &redoButton, &doubleButton, &loadButton, &saveButton, &clearButton })
            addAndMakeVisible(*b);

        drumsToggle.setButtonText("Drums start / stop with the loop");
        drumsToggle.setTooltip("A free loop (drums stopped) sets the tempo and starts the drums exactly at its start; stopping the loop stops the drums");
        drumsToggle.setToggleState(looper.getDrumsWithLoop(), juce::dontSendNotification);
        drumsToggle.onClick = [this] { looper.setDrumsWithLoop(drumsToggle.getToggleState()); };
        addAndMakeVisible(drumsToggle);

        levelLabel.setText("Level", juce::dontSendNotification);
        levelLabel.setFont(juce::FontOptions(13.0f));
        levelLabel.setColour(juce::Label::textColourId, GuitarTXLookAndFeel::mutedText);
        levelLabel.setJustificationType(juce::Justification::centredRight);
        addAndMakeVisible(levelLabel);

        levelSlider.setSliderStyle(juce::Slider::LinearBar);
        levelSlider.setRange(-60.0, 6.0, 0.5);
        levelSlider.setSkewFactorFromMidPoint(-12.0);
        levelSlider.setTextValueSuffix(" dB");
        levelSlider.setDoubleClickReturnValue(true, 0.0);
        levelSlider.setValue(looper.getLevelDb(), juce::dontSendNotification);
        levelSlider.onValueChange = [this] { looper.setLevelDb((float) levelSlider.getValue()); };
        addAndMakeVisible(levelSlider);

        addAndMakeVisible(progress);

        stateLabel.setFont(juce::FontOptions(18.0f, juce::Font::bold));
        addAndMakeVisible(stateLabel);

        metaLabel.setFont(juce::FontOptions(13.0f));
        metaLabel.setColour(juce::Label::textColourId, GuitarTXLookAndFeel::mutedText);
        metaLabel.setJustificationType(juce::Justification::centredRight);
        addAndMakeVisible(metaLabel);

        infoLabel.setFont(juce::FontOptions(12.5f));
        infoLabel.setColour(juce::Label::textColourId, GuitarTXLookAndFeel::mutedText);
        addAndMakeVisible(infoLabel);

        setSize(640, 392);
        startTimerHz(30);
    }

    bool keyPressed(const juce::KeyPress& key) override
    {
        if (key == juce::KeyPress::spaceKey)
        {
            looper.pressMain();
            return true;
        }

        return false;
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(GuitarTXLookAndFeel::background);
        GuitarTXLookAndFeel::drawSection(g, loopCard, "Loop");
        GuitarTXLookAndFeel::drawSection(g, filesCard, "Files");
        GuitarTXLookAndFeel::drawSection(g, settingsCard, "Settings");
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(14);

        settingsCard = area.removeFromBottom(64);
        area.removeFromBottom(8);
        filesCard = area.removeFromBottom(64);
        area.removeFromBottom(8);
        loopCard = area;

        // Луп: состояние и длина / полоса / большая кнопка / транспорт / подсказка
        auto loop = GuitarTXLookAndFeel::sectionContent(loopCard);

        auto top = loop.removeFromTop(24);
        metaLabel.setBounds(top.removeFromRight(180));
        stateLabel.setBounds(top);
        loop.removeFromTop(4);
        progress.setBounds(loop.removeFromTop(12));
        loop.removeFromTop(10);

        mainButton.setBounds(loop.removeFromTop(54));
        loop.removeFromTop(8);

        auto transport = loop.removeFromTop(32);
        const int gap = 6;
        const int width = (transport.getWidth() - 3 * gap) / 4;

        for (auto* b : { &stopButton, &undoButton, &redoButton, &doubleButton })
        {
            b->setBounds(transport.removeFromLeft(width));
            transport.removeFromLeft(gap);
        }

        loop.removeFromTop(6);
        infoLabel.setBounds(loop.removeFromTop(18).withTrimmedLeft(-4));

        // Файлы: загрузить, сохранить, очистить
        auto files = GuitarTXLookAndFeel::sectionContent(filesCard);
        files = files.withSizeKeepingCentre(files.getWidth(), 32);
        loadButton.setBounds(files.removeFromLeft(170));
        files.removeFromLeft(gap);
        saveButton.setBounds(files.removeFromLeft(160));
        clearButton.setBounds(files.removeFromRight(120));

        // Настройки: барабаны вместе с лупом, громкость
        auto settings = GuitarTXLookAndFeel::sectionContent(settingsCard);
        settings = settings.withSizeKeepingCentre(settings.getWidth(), 30);
        levelSlider.setBounds(settings.removeFromRight(130));
        settings.removeFromRight(6);
        levelLabel.setBounds(settings.removeFromRight(80));
        drumsToggle.setBounds(settings);
    }

private:
    // Что сделает главная кнопка - это и есть её надпись
    static juce::String mainLabel(LooperProcessor::State state)
    {
        using S = LooperProcessor::State;

        switch (state)
        {
            case S::empty:       return "Record";
            case S::armed:       return "Cancel waiting";
            case S::recording:   return "Play";
            case S::playing:     return "Overdub";
            case S::overdubbing: return "Play";
            case S::stopped:     return "Play";
        }

        return {};
    }

    static juce::String stateText(LooperProcessor::State state)
    {
        using S = LooperProcessor::State;

        switch (state)
        {
            case S::empty:       return "Empty";
            case S::armed:       return "Waiting for the downbeat...";
            case S::recording:   return "Recording";
            case S::playing:     return "Playing";
            case S::overdubbing: return "Overdub";
            case S::stopped:     return "Stopped";
        }

        return {};
    }

    void timerCallback() override
    {
        using S = LooperProcessor::State;
        const auto state = looper.getState();
        const auto colour = state == S::empty   ? GuitarTXLookAndFeel::recordRed
                          : state == S::stopped ? juce::Colour(0xff5fae7a)
                                                : LooperWindow::stateColour(state);

        // Цвет кнопки - цвет того, что начнётся по нажатию
        const auto next = state == S::empty                                  ? GuitarTXLookAndFeel::recordRed
                        : state == S::playing                                ? GuitarTXLookAndFeel::accent
                        : state == S::armed                                  ? GuitarTXLookAndFeel::track
                                                                             : LooperWindow::stateColour(S::playing);

        const auto label = mainLabel(state);

        if (mainButton.getButtonText() != label)
            mainButton.setButtonText(label);

        mainButton.setColour(juce::TextButton::buttonColourId, next.withAlpha(0.85f));
        mainButton.setColour(juce::TextButton::textColourOffId, juce::Colours::white);

        stateLabel.setText(stateText(state).toUpperCase(), juce::dontSendNotification);
        stateLabel.setColour(juce::Label::textColourId, state == S::empty ? GuitarTXLookAndFeel::text : colour);

        const bool hasLoop = looper.getLengthSeconds() > 0.0 && state != S::empty;
        stopButton.setEnabled(hasLoop || state == S::armed);
        undoButton.setEnabled(looper.canUndo());
        redoButton.setEnabled(looper.canRedo());
        doubleButton.setEnabled(hasLoop && looper.getLengthSeconds() * 2.0 <= LooperProcessor::maxSeconds
                                && (state == S::playing || state == S::stopped));
        clearButton.setEnabled(state != S::empty);
        saveButton.setEnabled(hasLoop);

        progress.set(looper.getPosition(), looper.getBars(), state);

        juce::String meta;

        if (hasLoop)
        {
            if (const int bars = looper.getBars(); bars > 0)
                meta << bars << (bars == 1 ? " bar   " : " bars   ");

            meta << juce::String(looper.getLengthSeconds(), 2) << " s";
        }

        metaLabel.setText(meta, juce::dontSendNotification);

        juce::String info;

        if (looper.isWaitingForBar())
            info = "Waiting for the downbeat...";
        else if (state == S::empty)
            info = "Space / footswitch: record. With drums playing the loop snaps to bars";
        else if (state == S::recording)
            info = "Press again at the end of the phrase - the loop closes and plays";
        else if (state == S::overdubbing)
            info = "Overdubbing a new layer. Undo removes it";
        else if (state == S::playing)
            info = "Playing. Overdub adds a layer on top";
        else
            info = "Stopped. Play continues from the start";

        if (infoLabel.getText() != info && ! showingMessage)
            infoLabel.setText(info, juce::dontSendNotification);
    }

    void showMessage(const juce::String& text)
    {
        infoLabel.setText(text, juce::dontSendNotification);

        // Сообщение держится 4 с, затем снова подсказка
        showingMessage = true;
        juce::Component::SafePointer<Content> safeThis(this);
        juce::Timer::callAfterDelay(4000, [safeThis] { if (safeThis != nullptr) safeThis->showingMessage = false; });
    }

    static juce::File loopsFolder()
    {
        return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                   .getChildFile("GuitarTX").getChildFile("Recordings").getChildFile("Loops");
    }

    void save()
    {
        const auto file = loopsFolder().getNonexistentChildFile("Loop " + juce::Time::getCurrentTime().formatted("%Y-%m-%d %H-%M-%S"),
                                                                ".wav", false);
        juce::String error;

        showMessage(looper.saveToFile(file, error) ? "Saved: " + file.getFullPathName()
                                                   : "Save failed: " + error);
    }

    void chooseFile()
    {
        const auto folder = loopsFolder();
        chooser = std::make_unique<juce::FileChooser>("File for the loop",
                                                      folder.isDirectory() ? folder : juce::File(),
                                                      "*.wav;*.aif;*.aiff;*.flac");
        juce::Component::SafePointer<Content> safeThis(this);

        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                             [safeThis](const juce::FileChooser& fc)
                             {
                                 const auto file = fc.getResult();

                                 if (safeThis == nullptr || ! file.existsAsFile())
                                     return;

                                 juce::String error;

                                 safeThis->showMessage(safeThis->looper.loadFromFile(file, error)
                                                           ? "Loaded: " + file.getFileName()
                                                           : "Load failed: " + error);
                             });
    }

    LooperProcessor& looper;

    juce::TextButton mainButton;
    IconButton stopButton { "Stop", Icons::Id::stop }, undoButton { "Undo", Icons::Id::undo },
               redoButton { "Redo", Icons::Id::redo }, doubleButton { "x2", Icons::Id::none },
               loadButton { "Load WAV", Icons::Id::none },
               saveButton { "Save WAV", Icons::Id::save },
               clearButton { "Clear", Icons::Id::none };
    juce::ToggleButton drumsToggle;
    juce::Label levelLabel, stateLabel, metaLabel, infoLabel;
    juce::Slider levelSlider;
    LoopProgress progress;
    juce::Rectangle<int> loopCard, filesCard, settingsCard;
    std::unique_ptr<juce::FileChooser> chooser;
    bool showingMessage = false;
};

//==============================================================================
LooperWindow::LooperWindow(LooperProcessor& looper)
    : DocumentWindow("Looper", GuitarTXLookAndFeel::background, DocumentWindow::closeButton)
{
    content = new Content(looper);

    setUsingNativeTitleBar(true);
    setContentOwned(content, true);
    setResizable(false, false);
}

LooperWindow::~LooperWindow() = default;
