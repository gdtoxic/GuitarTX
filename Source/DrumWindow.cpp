#include "DrumWindow.h"
#include "GuitarTXLookAndFeel.h"
#include "HeaderWidgets.h"
#include "GlitchProcessor.h"
#include "UiText.h"

namespace
{
    constexpr int rowHeight    = 34;
    constexpr int trackPanelW  = 300;
    constexpr int factoryIdBase = 1;
    constexpr int userIdBase    = 1001;

    // Левая кнопка: пусто -> удар -> акцент -> пусто (ghost -> удар)
    std::uint8_t nextOnClick(std::uint8_t value) noexcept
    {
        switch (value)
        {
            case 0:  return 2;
            case 2:  return 3;
            case 1:  return 2;
            default: return 0;
        }
    }
}

//==============================================================================
// Сетка шагов: клик - удар / акцент / пусто, правый клик - ghost, протяжка рисует по строке
class StepGrid : public juce::Component
{
public:
    std::function<void(int track, int step, std::uint8_t value)> onCellChanged;

    void setPattern(const DrumPattern& newPattern)
    {
        pattern = newPattern;
        repaint();
    }

    void setPlayStep(int newStep)
    {
        if (newStep != playStep)
        {
            playStep = newStep;
            repaint();
        }
    }

    void paint(juce::Graphics& g) override
    {
        const int spb = juce::jmax(1, pattern.stepsPerBeat());

        for (int s = 0; s < pattern.length; ++s)
        {
            const auto column = cellBounds(0, s).withHeight(getHeight());

            if (s == playStep)
            {
                g.setColour(juce::Colours::white.withAlpha(0.10f));
                g.fillRect(column);
            }

            for (int t = 0; t < DrumPattern::numTracks; ++t)
            {
                const auto cell  = cellBounds(t, s).reduced(2).toFloat();
                const auto value = pattern.get(t, s);
                const bool oddBeat = (s / spb) % 2 == 1;

                auto base = GuitarTXLookAndFeel::track.withMultipliedBrightness(oddBeat ? 0.8f : 1.0f);
                g.setColour(base);
                g.fillRoundedRectangle(cell, 3.0f);

                if (value > 0)
                {
                    const float alpha = value == 1 ? 0.35f : value == 2 ? 0.75f : 1.0f;
                    g.setColour(GuitarTXLookAndFeel::accent.withAlpha(alpha));
                    g.fillRoundedRectangle(cell, 3.0f);

                    if (value == 3)
                    {
                        g.setColour(juce::Colours::white.withAlpha(0.85f));
                        g.drawRoundedRectangle(cell.reduced(1.0f), 3.0f, 1.5f);
                    }
                }

                if (s == playStep && value > 0)
                {
                    g.setColour(juce::Colours::white.withAlpha(0.35f));
                    g.fillRoundedRectangle(cell, 3.0f);
                }
            }

            // Номер доли над первым шагом доли
            if (s % spb == 0)
            {
                g.setColour(juce::Colours::white.withAlpha(0.06f));
                g.fillRect(column.withWidth(1));
            }
        }
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        const auto [track, step] = cellAt(e.getPosition());

        if (track < 0)
            return;

        const auto current = pattern.get(track, step);
        paintValue = e.mods.isPopupMenu() ? (current == 1 ? 0 : 1) : nextOnClick(current);
        dragTrack  = track;
        setCell(track, step, paintValue);
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        const auto [track, step] = cellAt(e.getPosition());

        if (track == dragTrack && track >= 0 && pattern.get(track, step) != paintValue)
            setCell(track, step, paintValue);
    }

    void mouseUp(const juce::MouseEvent&) override { dragTrack = -1; }

private:
    juce::Rectangle<int> cellBounds(int track, int step) const
    {
        const float w = (float) getWidth() / (float) juce::jmax(1, pattern.length);
        const int x0 = juce::roundToInt(w * (float) step);
        const int x1 = juce::roundToInt(w * (float) (step + 1));
        return { x0, track * rowHeight, x1 - x0, rowHeight };
    }

    std::pair<int, int> cellAt(juce::Point<int> p) const
    {
        if (! getLocalBounds().contains(p))
            return { -1, -1 };

        const int track = p.y / rowHeight;
        const int step  = (int) ((float) p.x / ((float) getWidth() / (float) juce::jmax(1, pattern.length)));

        if (! juce::isPositiveAndBelow(track, DrumPattern::numTracks) || ! juce::isPositiveAndBelow(step, pattern.length))
            return { -1, -1 };

        return { track, step };
    }

    void setCell(int track, int step, std::uint8_t value)
    {
        pattern.set(track, step, value);
        repaint(cellBounds(track, step));

        if (onCellChanged)
            onCellChanged(track, step, value);
    }

    DrumPattern pattern;
    int playStep = -1;
    int dragTrack = -1;
    std::uint8_t paintValue = 0;
};

//==============================================================================
// Дорожка: имя (прослушать), меню сэмпла, Mute, Level / Tune / Decay / Pan
class TrackRow : public juce::Component
{
public:
    TrackRow(DrumMachine& drumsToUse, int trackIndex, std::function<void(TrackRow&)> showMenu)
        : drums(drumsToUse), index(trackIndex), openMenu(std::move(showMenu))
    {
        nameButton.setButtonText(DrumPattern::trackNames()[index]);
        nameButton.onClick = [this] { drums.preview(index); };
        addAndMakeVisible(nameButton);

        menuButton.setButtonText(juce::String::charToString(0x25be));
        menuButton.setTooltip(u8text("Свой сэмпл на дорожку / вернуть синтезированный звук"));
        menuButton.onClick = [this] { if (openMenu) openMenu(*this); };
        addAndMakeVisible(menuButton);

        muteButton.setButtonText("M");
        muteButton.setClickingTogglesState(true);
        muteButton.setColour(juce::TextButton::buttonOnColourId, juce::Colour::fromRGB(200, 40, 40));
        muteButton.setTooltip(u8text("Заглушить дорожку"));
        muteButton.onClick = [this] { drums.getTrack(index).mute.store(muteButton.getToggleState()); };
        addAndMakeVisible(muteButton);

        auto& settings = drums.getTrack(index);
        setupKnob(level, -60.0, 6.0, 0.5, 0.0, " dB", [&settings](double v) { settings.levelDb.store((float) v); });
        setupKnob(tune,  -12.0, 12.0, 0.5, 0.0, " st", [&settings](double v) { settings.tune.store((float) v); });
        setupKnob(decay,  10.0, 100.0, 1.0, 100.0, " %", [&settings](double v) { settings.decay.store((float) v); });
        setupKnob(pan,  -100.0, 100.0, 1.0, 0.0, "",   [&settings](double v) { settings.pan.store((float) v); });
        level.setSkewFactorFromMidPoint(-12.0);

        refresh();
    }

    int getIndex() const noexcept { return index; }
    juce::Component& getMenuButton() noexcept { return menuButton; }

    void refresh()
    {
        const auto& settings = drums.getTrack(index);
        level.setValue(settings.levelDb.load(), juce::dontSendNotification);
        tune.setValue(settings.tune.load(), juce::dontSendNotification);
        decay.setValue(settings.decay.load(), juce::dontSendNotification);
        pan.setValue(settings.pan.load(), juce::dontSendNotification);
        muteButton.setToggleState(settings.mute.load(), juce::dontSendNotification);

        const auto sample = drums.getSampleFile(index);
        const bool custom = sample != juce::File();
        nameButton.setColour(juce::TextButton::textColourOffId, custom ? GuitarTXLookAndFeel::accent : juce::Colours::white);
        nameButton.setTooltip(custom ? u8text("Сэмпл: ") + sample.getFullPathName() + u8text("\nКлик - прослушать")
                                     : u8text("Синтезированный звук. Клик - прослушать"));
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(0, 3);
        nameButton.setBounds(area.removeFromLeft(100));
        menuButton.setBounds(area.removeFromLeft(22));
        area.removeFromLeft(6);
        muteButton.setBounds(area.removeFromLeft(28));
        area.removeFromLeft(8);

        for (auto* knob : { &level, &tune, &decay, &pan })
            knob->setBounds(area.removeFromLeft(34).withSizeKeepingCentre(30, 30));
    }

private:
    void setupKnob(juce::Slider& knob, double min, double max, double interval, double defaultValue,
                   const juce::String& suffix, std::function<void(double)> apply)
    {
        knob.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        knob.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        knob.setRange(min, max, interval);
        knob.setDoubleClickReturnValue(true, defaultValue);
        knob.setTextValueSuffix(suffix);
        knob.setPopupDisplayEnabled(true, true, nullptr);
        knob.onValueChange = [&knob, apply = std::move(apply)] { apply(knob.getValue()); };
        addAndMakeVisible(knob);
    }

    DrumMachine& drums;
    const int index;
    std::function<void(TrackRow&)> openMenu;

    juce::TextButton nameButton, menuButton, muteButton;
    juce::Slider level, tune, decay, pan;
};

//==============================================================================
class DrumWindow::Content : public juce::Component,
                            private juce::Timer
{
public:
    // Откуда берётся бит: свой / заводской паттерн, генератор по стилю или по сыгранному риффу
    enum class Tab { pattern = 0, generate = 1, riff = 2 };

    Content(DrumMachine& drumsToUse, DrumLibrary& libraryToUse, DrumAssistant& assistantToUse,
            std::function<juce::File()> lastDi)
        : drums(drumsToUse), library(libraryToUse), assistant(assistantToUse), lastDiFile(std::move(lastDi))
    {
        setWantsKeyboardFocus(true);

        // --- Воспроизведение (всегда сверху)
        playButton.setClickingTogglesState(true);
        playButton.setTooltip(u8text("Старт / стоп (пробел)"));
        playButton.onClick = [this] { drums.setPlaying(playButton.getToggleState()); updateTransport(); };
        addAndMakeVisible(playButton);

        tempoSlider.setSliderStyle(juce::Slider::LinearBar);
        tempoSlider.setRange(GlobalTempo::minBpm, GlobalTempo::maxBpm, 1.0);
        tempoSlider.setTextValueSuffix(" BPM");
        tempoSlider.setTooltip(u8text("Общий темп: барабаны, лупер и Glitch с Sync"));
        tempoSlider.onValueChange = [this] { GlobalTempo::get().setBpm(tempoSlider.getValue()); };
        addAndMakeVisible(tempoSlider);

        tapButton.setButtonText("Tap");
        tapButton.setTooltip(u8text("Простучи долю: 2 и больше нажатий задают темп"));
        tapButton.onClick = [this]
        {
            if (const auto bpm = tapTempo.tap(juce::Time::getMillisecondCounterHiRes()))
            {
                GlobalTempo::get().setBpm(*bpm);
                tempoSlider.setValue(GlobalTempo::get().getBpm(), juce::dontSendNotification);
            }
        };
        addAndMakeVisible(tapButton);

        setupLabel(kitLabel, u8text("Набор"));
        kitBox.addItemList(DrumSynth::kitNames(), 1);
        kitBox.setTooltip(u8text("Звучание барабанов (свой WAV на дорожке - меню рядом с её именем)"));
        kitBox.onChange = [this] { drums.setKit((DrumMachine::Kit) (kitBox.getSelectedId() - 1)); };
        addAndMakeVisible(kitBox);

        setupLabel(levelLabel, u8text("Громкость"));
        levelSlider.setSliderStyle(juce::Slider::LinearBar);
        levelSlider.setRange(-60.0, 6.0, 0.5);
        levelSlider.setSkewFactorFromMidPoint(-12.0);
        levelSlider.setTextValueSuffix(" dB");
        levelSlider.setDoubleClickReturnValue(true, -10.0);
        levelSlider.onValueChange = [this] { drums.setLevelDb((float) levelSlider.getValue()); };
        addAndMakeVisible(levelSlider);

        setupLabel(fillLabel, u8text("Сбивка"));
        fillBox.addItem(u8text("нет"), 1);
        for (int n : { 2, 4, 8 })
            fillBox.addItem(u8text("каждый ") + juce::String(n) + u8text("-й"), n);
        fillBox.setTooltip(u8text("Сбивка в конце каждого N-го повтора паттерна, после неё - тарелка"));
        fillBox.onChange = [this] { drums.setFillEvery(fillBox.getSelectedId() == 1 ? 0 : fillBox.getSelectedId()); };
        addAndMakeVisible(fillBox);

        newFillButton.setButtonText(u8text("Другая"));
        newFillButton.setTooltip(u8text("Другой вариант сбивки"));
        newFillButton.onClick = [this] { drums.newFill(); };
        addAndMakeVisible(newFillButton);

        followButton.setButtonText(u8text("Следовать за мной"));
        followButton.setTooltip(u8text("Барабаны вступают с первой сыгранной ноты и дальше подстраивают "
                                       "темп и долю под твою игру (ровная игра, в пределах ~30 % от темпа)"));
        followButton.onClick = [this] { drums.setFollow(followButton.getToggleState()); updateAssistant(); };
        addAndMakeVisible(followButton);

        // --- Вкладки: откуда берётся бит
        const std::array<juce::String, 3> tabNames { u8text("Паттерн"), u8text("Сгенерировать"), u8text("Из риффа") };
        const std::array<juce::String, 3> tabTips {
            u8text("Готовые и свои паттерны, ручная правка сетки"),
            u8text("Новый бит по стилю - каждый раз другой"),
            u8text("Сыграй рифф - темп и бит подберутся под него") };

        for (int i = 0; i < 3; ++i)
        {
            auto& tab = tabButtons[(size_t) i];
            tab.setButtonText(tabNames[(size_t) i]);
            tab.setTooltip(tabTips[(size_t) i]);
            tab.setClickingTogglesState(true);
            tab.setRadioGroupId(4701);
            tab.setColour(juce::TextButton::buttonOnColourId, GuitarTXLookAndFeel::accent.darker(0.3f));
            tab.setConnectedEdges((i > 0 ? juce::Button::ConnectedOnLeft : 0) | (i < 2 ? juce::Button::ConnectedOnRight : 0));
            tab.onClick = [this, i] { if (tabButtons[(size_t) i].getToggleState()) showTab((Tab) i); };
            addAndMakeVisible(tab);
        }

        // --- Вкладка "Паттерн"
        prevButton.onClick = [this] { stepPattern(-1); };
        nextButton.onClick = [this] { stepPattern(1); };
        addChildComponent(prevButton);
        addChildComponent(nextButton);

        patternBox.setTooltip(u8text("Паттерн. Во время игры новый включается с начала следующего такта"));
        patternBox.onChange = [this] { loadSelectedPattern(); };
        addChildComponent(patternBox);

        saveButton.setButtonText(u8text("Сохранить..."));
        deleteButton.setButtonText(u8text("Удалить"));
        clearButton.setButtonText(u8text("Очистить"));
        saveButton.onClick = [this] { askSaveName(); };
        deleteButton.onClick = [this] { askDelete(); };
        clearButton.onClick = [this] { edit([](DrumPattern& p) { p.clear(); }); };
        clearButton.setTooltip(u8text("Стереть все удары в сетке"));
        addChildComponent(saveButton);
        addChildComponent(deleteButton);
        addChildComponent(clearButton);

        setupLabel(gridLabel, u8text("Сетка"), false);
        gridBox.addItemList(DrumPattern::gridNames(), 1);
        gridBox.onChange = [this]
        {
            const auto newGrid = (DrumPattern::Grid) (gridBox.getSelectedId() - 1);
            edit([newGrid](DrumPattern& p) { p.grid = newGrid; });
        };
        addChildComponent(gridBox);

        setupLabel(lengthLabel, u8text("Шагов"), false);
        for (int n = 1; n <= DrumPattern::maxSteps; ++n)
            lengthBox.addItem(juce::String(n), n);
        lengthBox.onChange = [this]
        {
            const int length = lengthBox.getSelectedId();
            edit([length](DrumPattern& p) { p.length = length; });
        };
        addChildComponent(lengthBox);

        setupLabel(swingLabel, u8text("Свинг"), false);
        swingSlider.setSliderStyle(juce::Slider::LinearBar);
        swingSlider.setRange(0.0, 75.0, 1.0);
        swingSlider.setTextValueSuffix(" %");
        swingSlider.setDoubleClickReturnValue(true, 0.0);
        swingSlider.onValueChange = [this]
        {
            const auto swing = (float) swingSlider.getValue();
            edit([swing](DrumPattern& p) { p.swing = swing; });
        };
        addChildComponent(swingSlider);

        // --- Вкладка "Сгенерировать"
        setupLabel(styleLabel, u8text("Стиль"), false);
        styleBox.addItemList(DrumGenerator::styleNames(), 1);
        styleBox.onChange = [this] { drums.setStyle((DrumMachine::Style) (styleBox.getSelectedId() - 1)); };
        addChildComponent(styleBox);

        setupLabel(densityLabel, u8text("Плотность"), false);
        densitySlider.setSliderStyle(juce::Slider::LinearBar);
        densitySlider.setRange(0.0, 100.0, 1.0);
        densitySlider.setTextValueSuffix(" %");
        densitySlider.setDoubleClickReturnValue(true, 60.0);
        densitySlider.setTooltip(u8text("Сколько ударов: меньше - просторнее, больше - плотнее"));
        densitySlider.onValueChange = [this] { drums.setDensity((float) densitySlider.getValue() / 100.0f); };
        addChildComponent(densitySlider);

        generateButton.setButtonText(u8text("Новый бит"));
        generateButton.setTooltip(u8text("Новый паттерн в этом стиле. Каждое нажатие - другой вариант"));
        generateButton.onClick = [this] { assistant.generate(); };
        addChildComponent(generateButton);

        varyButton.setButtonText(u8text("Вариация"));
        varyButton.setTooltip(u8text("Изменить текущий паттерн: бочка, призрачные ноты, хэт - а малый на 2 и 4 остаётся"));
        varyButton.onClick = [this] { assistant.vary(); };
        addChildComponent(varyButton);

        riffButton.setButtonText(u8text("По риффу"));
        riffButton.setClickingTogglesState(true);
        riffButton.setColour(juce::TextButton::buttonOnColourId, GuitarTXLookAndFeel::accent);
        riffButton.setTooltip(u8text("Новый бит строится по последнему разобранному риффу (бочка идёт за риффом)"));
        riffButton.onClick = [this] { assistant.useRiff = riffButton.getToggleState(); };
        addChildComponent(riffButton);

        // --- Вкладка "Из риффа"
        listenButton.setClickingTogglesState(false);
        listenButton.setAccentColour(GuitarTXLookAndFeel::recordRed);
        listenButton.setIconColour(GuitarTXLookAndFeel::recordRed);
        listenButton.setTooltip(u8text("Нажми и сыграй рифф с сильной доли (1-2 такта), потом перестань играть - "
                                       "темп и подходящий бит выставятся сами. Esc - отмена"));
        listenButton.onClick = [this] { assistant.toggleListen(); updateAssistant(); };
        addChildComponent(listenButton);

        listenHint.setFont(juce::FontOptions(12.0f));
        listenHint.setColour(juce::Label::textColourId, GuitarTXLookAndFeel::mutedText);
        listenHint.setJustificationType(juce::Justification::centredLeft);
        addChildComponent(listenHint);

        fileButton.setButtonText(u8text("Из файла..."));
        fileButton.setTooltip(u8text("Разобрать рифф из WAV / AIFF / FLAC. Каждый дубль \"Сыграй рифф\" "
                                     "сохраняется в Documents\\GuitarTX\\Recordings\\Listen (последние 30)"));
        fileButton.onClick = [this] { chooseRiffFile(); };
        addChildComponent(fileButton);

        lastDiButton.setButtonText(u8text("Последняя DI-запись"));
        lastDiButton.setTooltip(u8text("Разобрать последнюю сухую запись рекордера (REC)"));
        lastDiButton.onClick = [this]
        {
            const auto file = lastDiFile ? lastDiFile() : juce::File();

            if (file.existsAsFile())
                assistant.analyzeFile(file);
            else
                statusLabel.setText(u8text("DI-записи пока нет: сначала запиши рифф кнопкой REC"), juce::dontSendNotification);
        };
        addChildComponent(lastDiButton);

        moreRiffButton.setButtonText(u8text("Ещё вариант по риффу"));
        moreRiffButton.setTooltip(u8text("Другой бит под тот же рифф"));
        moreRiffButton.onClick = [this]
        {
            assistant.useRiff = true;
            assistant.generate();
            updateAssistant();
        };
        addChildComponent(moreRiffButton);

        // --- Сетка и дорожки
        grid.onCellChanged = [this](int track, int step, std::uint8_t value)
        {
            auto pattern = drums.getPattern();
            pattern.set(track, step, value);
            drums.setPattern(pattern, true);
            modified = true;
            updatePatternBox();
        };
        addAndMakeVisible(grid);

        for (int t = 0; t < DrumPattern::numTracks; ++t)
        {
            rows[(size_t) t] = std::make_unique<TrackRow>(drums, t, [this](TrackRow& row) { showTrackMenu(row); });
            addAndMakeVisible(*rows[(size_t) t]);
        }

        for (auto* label : { &knobHeader[0], &knobHeader[1], &knobHeader[2], &knobHeader[3] })
        {
            label->setFont(juce::FontOptions(11.0f));
            label->setJustificationType(juce::Justification::centred);
            label->setColour(juce::Label::textColourId, juce::Colours::grey);
            addAndMakeVisible(*label);
        }

        knobHeader[0].setText(u8text("Громк."), juce::dontSendNotification);
        knobHeader[1].setText(u8text("Строй"), juce::dontSendNotification);
        knobHeader[2].setText(u8text("Длина"), juce::dontSendNotification);
        knobHeader[3].setText(u8text("Панор."), juce::dontSendNotification);

        statusLabel.setFont(juce::FontOptions(12.0f));
        statusLabel.setColour(juce::Label::textColourId, juce::Colours::grey);
        addAndMakeVisible(statusLabel);

        // поля 28 + карточка игры + вкладки + карточка вкладки + статус 26 + заголовок дорожек 34
        setSize(1120, 28 + (cardHeight + 8) + (tabHeight + 4) + (cardHeight + 8) + 26 + 34
                          + DrumPattern::numTracks * rowHeight);

        tabButtons[0].setToggleState(true, juce::dontSendNotification);
        showTab(Tab::pattern);

        refresh();
        startTimerHz(30);
    }

    void refresh()
    {
        userPatterns = library.getUserPatterns();
        rebuildPatternBox();

        kitBox.setSelectedId((int) drums.getKit() + 1, juce::dontSendNotification);
        styleBox.setSelectedId((int) drums.getStyle() + 1, juce::dontSendNotification);
        densitySlider.setValue(drums.getDensity() * 100.0, juce::dontSendNotification);
        fillBox.setSelectedId(drums.getFillEvery() == 0 ? 1 : drums.getFillEvery(), juce::dontSendNotification);
        updateAssistant();
        levelSlider.setValue(drums.getLevelDb(), juce::dontSendNotification);
        tempoSlider.setValue(GlobalTempo::get().getBpm(), juce::dontSendNotification);

        for (auto& row : rows)
            row->refresh();

        showPattern();
        updateTransport();
    }

    bool keyPressed(const juce::KeyPress& key) override
    {
        if (key == juce::KeyPress::spaceKey)
        {
            drums.togglePlaying();
            updateTransport();
            return true;
        }

        if (key == juce::KeyPress::escapeKey && assistant.getListenState() != DrumAssistant::ListenState::idle)
        {
            assistant.cancelListen();
            updateAssistant();
            return true;
        }

        return false;
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(GuitarTXLookAndFeel::background);

        GuitarTXLookAndFeel::drawSection(g, playCard, {});
        GuitarTXLookAndFeel::drawSection(g, tabCard, {});

        g.setColour(GuitarTXLookAndFeel::mutedText);
        g.setFont(juce::FontOptions(11.0f, juce::Font::bold));
        g.drawText(u8text("ИГРА"), playCard.withWidth(cardTitleWidth).withTrimmedLeft(14),
                   juce::Justification::centredLeft, false);

        g.setColour(GuitarTXLookAndFeel::panel);
        g.fillRoundedRectangle(gridArea.expanded(8).toFloat(), 6.0f);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(14);

        // ИГРА: ▶ | темп, Tap | Набор | Громкость | Сбивка, Другая | Следовать за мной
        playCard = area.removeFromTop(cardHeight);
        area.removeFromTop(8);

        auto row1 = playCard.withTrimmedLeft(cardTitleWidth).reduced(0, 8).withTrimmedRight(12);
        playButton.setBounds(row1.removeFromLeft(36).withSizeKeepingCentre(36, 36));
        row1.removeFromLeft(12);
        row1 = row1.withSizeKeepingCentre(row1.getWidth(), 30);
        tempoSlider.setBounds(row1.removeFromLeft(120));
        row1.removeFromLeft(4);
        tapButton.setBounds(row1.removeFromLeft(48));
        row1.removeFromLeft(12);
        kitLabel.setBounds(row1.removeFromLeft(48));
        kitBox.setBounds(row1.removeFromLeft(112));
        row1.removeFromLeft(10);
        levelLabel.setBounds(row1.removeFromLeft(76));
        levelSlider.setBounds(row1.removeFromLeft(96));
        row1.removeFromLeft(10);
        fillLabel.setBounds(row1.removeFromLeft(56));
        fillBox.setBounds(row1.removeFromLeft(104));
        row1.removeFromLeft(4);
        newFillButton.setBounds(row1.removeFromLeft(62));
        row1.removeFromLeft(10);
        followButton.setBounds(row1);

        // Вкладки
        auto tabs = area.removeFromTop(tabHeight).withTrimmedLeft(4);

        for (auto& tab : tabButtons)
            tab.setBounds(tabs.removeFromLeft(150));

        area.removeFromTop(4);
        tabCard = area.removeFromTop(cardHeight);
        area.removeFromTop(8);

        auto row = tabCard.reduced(14, 8).withSizeKeepingCentre(tabCard.getWidth() - 28, 30);

        // Паттерн: ‹ имя › Сохранить Удалить Очистить | Сетка, Шагов, Свинг
        {
            auto r = row;
            prevButton.setBounds(r.removeFromLeft(32));
            r.removeFromLeft(4);
            patternBox.setBounds(r.removeFromLeft(200));
            r.removeFromLeft(4);
            nextButton.setBounds(r.removeFromLeft(32));
            r.removeFromLeft(10);
            saveButton.setBounds(r.removeFromLeft(100));
            r.removeFromLeft(4);
            deleteButton.setBounds(r.removeFromLeft(76));
            r.removeFromLeft(4);
            clearButton.setBounds(r.removeFromLeft(80));
            r.removeFromLeft(20);
            gridLabel.setBounds(r.removeFromLeft(50));
            gridBox.setBounds(r.removeFromLeft(80));
            r.removeFromLeft(12);
            lengthLabel.setBounds(r.removeFromLeft(50));
            lengthBox.setBounds(r.removeFromLeft(62));
            r.removeFromLeft(12);
            swingLabel.setBounds(r.removeFromLeft(48));
            swingSlider.setBounds(r.removeFromLeft(90));
        }

        // Сгенерировать: Стиль, Плотность | Новый бит, Вариация, По риффу
        {
            auto r = row;
            styleLabel.setBounds(r.removeFromLeft(50));
            styleBox.setBounds(r.removeFromLeft(150));
            r.removeFromLeft(16);
            densityLabel.setBounds(r.removeFromLeft(80));
            densitySlider.setBounds(r.removeFromLeft(120));
            r.removeFromLeft(24);
            generateButton.setBounds(r.removeFromLeft(130));
            r.removeFromLeft(6);
            varyButton.setBounds(r.removeFromLeft(110));
            r.removeFromLeft(6);
            riffButton.setBounds(r.removeFromLeft(100));
        }

        // Из риффа: [Сыграй рифф] подсказка | Из файла, Последняя DI, Ещё вариант
        {
            auto r = row;
            listenButton.setBounds(r.removeFromLeft(170));
            r.removeFromLeft(12);
            moreRiffButton.setBounds(r.removeFromRight(170));
            r.removeFromRight(6);
            lastDiButton.setBounds(r.removeFromRight(160));
            r.removeFromRight(6);
            fileButton.setBounds(r.removeFromRight(110));
            r.removeFromRight(12);
            listenHint.setBounds(r);
        }

        statusLabel.setBounds(area.removeFromBottom(20));
        area.removeFromBottom(6);

        area.removeFromTop(6);
        auto header = area.removeFromTop(16);
        auto knobs = header.withTrimmedLeft(100 + 22 + 6 + 28 + 8).withWidth(4 * 34);

        for (auto& label : knobHeader)
            label.setBounds(knobs.removeFromLeft(34));

        area.removeFromTop(4);
        auto tracks = area.removeFromLeft(trackPanelW);

        for (auto& trackRow : rows)
            trackRow->setBounds(tracks.removeFromTop(rowHeight));

        area.removeFromLeft(10);
        gridArea = area.withHeight(DrumPattern::numTracks * rowHeight);
        grid.setBounds(gridArea);
    }

private:
    void setupLabel(juce::Label& label, const juce::String& text, bool visible = true)
    {
        label.setText(text, juce::dontSendNotification);
        label.setFont(juce::FontOptions(13.0f));
        label.setJustificationType(juce::Justification::centredRight);

        if (visible)
            addAndMakeVisible(label);
        else
            addChildComponent(label);
    }

    void showTab(Tab tab)
    {
        currentTab = tab;

        const auto setShown = [](std::initializer_list<juce::Component*> items, bool shown)
        {
            for (auto* item : items)
                item->setVisible(shown);
        };

        setShown({ &prevButton, &patternBox, &nextButton, &saveButton, &deleteButton, &clearButton,
                   &gridLabel, &gridBox, &lengthLabel, &lengthBox, &swingLabel, &swingSlider }, tab == Tab::pattern);
        setShown({ &styleLabel, &styleBox, &densityLabel, &densitySlider, &generateButton, &varyButton, &riffButton },
                 tab == Tab::generate);
        setShown({ &listenButton, &listenHint, &fileButton, &lastDiButton, &moreRiffButton }, tab == Tab::riff);

        updateAssistant();
        repaint();
    }

    void timerCallback() override
    {
        grid.setPlayStep(drums.getCurrentStep());

        if (playButton.getToggleState() != drums.isPlaying())
            updateTransport();

        if (! tempoSlider.isMouseButtonDown() && std::abs(tempoSlider.getValue() - GlobalTempo::get().getBpm()) > 0.01)
            tempoSlider.setValue(GlobalTempo::get().getBpm(), juce::dontSendNotification);

        const bool queued = drums.hasQueuedPattern();

        if (queued != lastQueued)
        {
            lastQueued = queued;
            updateStatus();
        }

        const bool fillNow = drums.isPlayingFill();

        if (fillNow != lastFill)
        {
            lastFill = fillNow;
            grid.setPattern(fillNow ? drums.getFill() : drums.getPattern());
        }

        // LISTEN мигает, пока ждёт ноту / пишет; FOLLOW - пока ждёт первую ноту
        const auto listenState = assistant.getListenState();
        const bool blink = (juce::Time::getMillisecondCounter() / 300) % 2 == 0;
        listenButton.setToggleState(listenState == DrumAssistant::ListenState::recording
                                    || (listenState == DrumAssistant::ListenState::waiting && blink), juce::dontSendNotification);

        if (listenState == DrumAssistant::ListenState::recording)
            listenButton.setText(u8text("Слушаю ") + juce::String(assistant.getRecordedSeconds(), 1) + u8text(" с"));

        followButton.setToggleState(drums.isFollowing() && ! (drums.isWaitingForFirstNote() && ! blink), juce::dontSendNotification);

        if (listenState != lastListenState)
        {
            lastListenState = listenState;
            updateAssistant();
        }
    }

    // Состояние ассистента: кнопки и строка статуса
    void updateAssistant()
    {
        const auto listenState = assistant.getListenState();
        listenButton.setText(listenState == DrumAssistant::ListenState::idle    ? u8text("Сыграй рифф")
                           : listenState == DrumAssistant::ListenState::waiting ? u8text("Жду ноту...")
                                                                                : listenButton.getText());

        // Подсказка рядом с кнопкой: что сейчас происходит и что делать дальше
        listenHint.setText(listenState == DrumAssistant::ListenState::waiting
                               ? u8text("Начинай с сильной доли. Esc - отмена")
                           : listenState == DrumAssistant::ListenState::recording
                               ? u8text("Играй 1-2 такта и остановись - дальше разберу сам")
                           : assistant.hasRiff()
                               ? u8text("Рифф разобран: темп и бит выставлены")
                               : u8text("Нажми и сыграй 1-2 такта с сильной доли"),
                           juce::dontSendNotification);

        riffButton.setEnabled(assistant.hasRiff());
        riffButton.setToggleState(assistant.hasRiff() && assistant.useRiff, juce::dontSendNotification);
        moreRiffButton.setEnabled(assistant.hasRiff() && listenState == DrumAssistant::ListenState::idle);

        if (drums.isWaitingForFirstNote())
            statusLabel.setText(u8text("Следую за тобой: жду первую ноту..."), juce::dontSendNotification);
        else if (assistant.getStatus().isNotEmpty())
            statusLabel.setText(assistant.getStatus(), juce::dontSendNotification);
    }

    void chooseRiffFile()
    {
        // По умолчанию - папка дублей LISTEN: удобно переанализировать последний
        const auto takes = assistant.getTakesFolder();
        riffChooser = std::make_unique<juce::FileChooser>(u8text("Рифф для разбора (лучше всего - сухая DI-гитара)"),
                                                          takes.isDirectory() ? takes : juce::File(),
                                                          "*.wav;*.aif;*.aiff;*.flac");
        juce::Component::SafePointer<Content> safeThis(this);

        riffChooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                 [safeThis](const juce::FileChooser& chooser)
                                 {
                                     const auto file = chooser.getResult();

                                     if (safeThis != nullptr && file.existsAsFile())
                                         safeThis->assistant.analyzeFile(file);
                                 });
    }

    void updateTransport()
    {
        const bool playing = drums.isPlaying();
        playButton.setToggleState(playing, juce::dontSendNotification);
        playButton.setIcon(playing ? Icons::Id::stop : Icons::Id::play);
    }

    void updateStatus()
    {
        juce::String text = u8text("Клик: удар / акцент / пусто   Правый клик: тихая нота   Протяжка: рисует по строке   "
                                   "Имя дорожки: прослушать   Пробел: старт / стоп");

        if (lastQueued)
            text = "\"" + drums.getPattern().name + u8text("\" включится с начала такта...");

        statusLabel.setText(text, juce::dontSendNotification);
    }

    // --- Паттерны
    void rebuildPatternBox()
    {
        patternBox.clear(juce::dontSendNotification);
        patternBox.addSectionHeading(u8text("Заводские"));

        const auto& factory = DrumLibrary::getFactoryPatterns();

        for (size_t i = 0; i < factory.size(); ++i)
            patternBox.addItem(factory[i].name, factoryIdBase + (int) i);

        if (! userPatterns.empty())
        {
            patternBox.addSeparator();
            patternBox.addSectionHeading(u8text("Мои"));

            for (size_t i = 0; i < userPatterns.size(); ++i)
                patternBox.addItem(userPatterns[i].name, userIdBase + (int) i);
        }
    }

    // Все паттерны подряд: заводские, потом свои
    std::vector<std::pair<int, const DrumPattern*>> allPatterns() const
    {
        std::vector<std::pair<int, const DrumPattern*>> all;
        const auto& factory = DrumLibrary::getFactoryPatterns();

        for (size_t i = 0; i < factory.size(); ++i)
            all.emplace_back(factoryIdBase + (int) i, &factory[i]);

        for (size_t i = 0; i < userPatterns.size(); ++i)
            all.emplace_back(userIdBase + (int) i, &userPatterns[i]);

        return all;
    }

    const DrumPattern* patternForId(int id) const
    {
        for (const auto& [itemId, pattern] : allPatterns())
            if (itemId == id)
                return pattern;

        return nullptr;
    }

    int idForCurrent() const
    {
        const auto& name = drums.getPattern().name;

        // Свои паттерны важнее заводских с тем же именем
        for (size_t i = 0; i < userPatterns.size(); ++i)
            if (userPatterns[i].name == name)
                return userIdBase + (int) i;

        const auto& factory = DrumLibrary::getFactoryPatterns();

        for (size_t i = 0; i < factory.size(); ++i)
            if (factory[i].name == name)
                return factoryIdBase + (int) i;

        return 0;
    }

    void loadSelectedPattern()
    {
        if (const auto* pattern = patternForId(patternBox.getSelectedId()))
            loadPattern(*pattern);
    }

    void loadPattern(const DrumPattern& pattern)
    {
        drums.setPattern(pattern, false);
        modified = false;
        showPattern();
        lastQueued = drums.hasQueuedPattern();
        updateStatus();
    }

    void stepPattern(int direction)
    {
        const auto all = allPatterns();

        if (all.empty())
            return;

        const int currentId = idForCurrent();
        int index = 0;

        for (size_t i = 0; i < all.size(); ++i)
            if (all[i].first == currentId)
                index = (int) i;

        index = (index + direction + (int) all.size()) % (int) all.size();
        loadPattern(*all[(size_t) index].second);
    }

    void showPattern()
    {
        const auto& pattern = drums.getPattern();
        grid.setPattern(pattern);
        gridBox.setSelectedId((int) pattern.grid + 1, juce::dontSendNotification);
        lengthBox.setSelectedId(pattern.length, juce::dontSendNotification);
        swingSlider.setValue(pattern.swing, juce::dontSendNotification);

        if (const auto* source = patternForId(idForCurrent()))
            modified = *source != pattern;
        else
            modified = true;

        updatePatternBox();
        updateStatus();
    }

    void updatePatternBox()
    {
        const auto& name = drums.getPattern().name;
        const int id = idForCurrent();

        if (id != 0 && ! modified)
            patternBox.setSelectedId(id, juce::dontSendNotification);
        else
            patternBox.setText(name + (modified ? " *" : ""), juce::dontSendNotification);

        const bool isUser = id >= userIdBase;
        deleteButton.setEnabled(isUser);
    }

    void edit(const std::function<void(DrumPattern&)>& change)
    {
        auto pattern = drums.getPattern();
        change(pattern);

        if (pattern == drums.getPattern())
            return;

        drums.setPattern(pattern, true);
        modified = true;
        grid.setPattern(pattern);
        updatePatternBox();
    }

    void askSaveName()
    {
        const auto& current = drums.getPattern();
        const bool factory = DrumLibrary::isFactoryName(current.name) && ! library.userPatternExists(current.name);

        nameDialog = std::make_unique<juce::AlertWindow>(u8text("Сохранить паттерн"), u8text("Название:"), juce::MessageBoxIconType::NoIcon);
        nameDialog->addTextEditor("name", factory ? current.name + u8text(" (мой)") : current.name);
        nameDialog->addButton(u8text("Сохранить"), 1, juce::KeyPress(juce::KeyPress::returnKey));
        nameDialog->addButton(u8text("Отмена"), 0, juce::KeyPress(juce::KeyPress::escapeKey));

        juce::Component::SafePointer<Content> safeThis(this);

        nameDialog->enterModalState(true, juce::ModalCallbackFunction::create([safeThis](int result)
        {
            if (safeThis == nullptr || safeThis->nameDialog == nullptr)
                return;

            const auto name = juce::File::createLegalFileName(safeThis->nameDialog->getTextEditorContents("name").trim());
            safeThis->nameDialog.reset();

            if (result == 1 && name.isNotEmpty())
                safeThis->savePattern(name);
        }));
    }

    void savePattern(const juce::String& name)
    {
        auto pattern = drums.getPattern();
        pattern.name = name;

        if (! library.saveUserPattern(pattern))
        {
            statusLabel.setText(u8text("Не удалось сохранить паттерн в ") + library.getDirectory().getFullPathName(), juce::dontSendNotification);
            return;
        }

        drums.setPattern(pattern, true);
        userPatterns = library.getUserPatterns();
        rebuildPatternBox();
        modified = false;
        showPattern();
        statusLabel.setText(u8text("Сохранён \"") + name + "\"", juce::dontSendNotification);
    }

    void askDelete()
    {
        const auto name = drums.getPattern().name;

        if (! library.userPatternExists(name))
            return;

        juce::Component::SafePointer<Content> safeThis(this);

        messageBox = juce::AlertWindow::showScopedAsync(
            juce::MessageBoxOptions()
                .withIconType(juce::MessageBoxIconType::QuestionIcon)
                .withTitle(u8text("Удалить паттерн"))
                .withMessage(u8text("Удалить свой паттерн \"") + name + u8text("\"? Он доиграет, пока не выберешь другой."))
                .withButton(u8text("Удалить"))
                .withButton(u8text("Отмена")),
            [safeThis, name](int result)
            {
                if (safeThis == nullptr || result != 1)
                    return;

                safeThis->library.deleteUserPattern(name);
                safeThis->userPatterns = safeThis->library.getUserPatterns();
                safeThis->rebuildPatternBox();
                safeThis->modified = true;
                safeThis->updatePatternBox();
            });
    }

    // --- Сэмплы
    void showTrackMenu(TrackRow& row)
    {
        const int track = row.getIndex();
        const auto sample = drums.getSampleFile(track);

        juce::PopupMenu menu;
        menu.addSectionHeader(DrumPattern::trackNames()[track]);
        menu.addItem(1, u8text("Загрузить сэмпл..."));
        menu.addItem(2, u8text("Синтезированный звук"), sample != juce::File());

        if (sample != juce::File())
            menu.addItem(3, u8text("Сэмпл: ") + sample.getFileName(), false, true);

        juce::Component::SafePointer<Content> safeThis(this);

        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&row.getMenuButton()),
                           [safeThis, track](int result)
                           {
                               if (safeThis == nullptr)
                                   return;

                               if (result == 1)
                                   safeThis->chooseSample(track);

                               if (result == 2)
                               {
                                   safeThis->drums.clearSample(track);
                                   safeThis->rows[(size_t) track]->refresh();
                               }
                           });
    }

    void chooseSample(int track)
    {
        const auto current = drums.getSampleFile(track);
        sampleChooser = std::make_unique<juce::FileChooser>(u8text("Сэмпл для ") + DrumPattern::trackNames()[track],
                                                            current != juce::File() ? current.getParentDirectory() : juce::File(),
                                                            "*.wav;*.aif;*.aiff;*.flac");

        juce::Component::SafePointer<Content> safeThis(this);

        sampleChooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                   [safeThis, track](const juce::FileChooser& chooser)
                                   {
                                       const auto file = chooser.getResult();

                                       if (safeThis == nullptr || ! file.existsAsFile())
                                           return;

                                       juce::String error;

                                       if (safeThis->drums.loadSample(track, file, error))
                                       {
                                           safeThis->rows[(size_t) track]->refresh();
                                           safeThis->drums.preview(track);
                                       }
                                       else
                                       {
                                           safeThis->statusLabel.setText(error, juce::dontSendNotification);
                                       }
                                   });
    }

    DrumMachine& drums;
    DrumLibrary& library;
    DrumAssistant& assistant;
    std::function<juce::File()> lastDiFile;
    std::vector<DrumPattern> userPatterns;
    GlitchProcessor::TapTempo tapTempo;

    IconButton playButton { "Play / Stop (Space)", Icons::Id::play, IconButton::Style::round };
    juce::TextButton tapButton;
    juce::Slider tempoSlider, levelSlider, swingSlider;
    juce::Label kitLabel, levelLabel, gridLabel, lengthLabel, swingLabel, statusLabel;
    juce::ComboBox kitBox, patternBox, gridBox, lengthBox;
    IconButton prevButton { "Previous pattern", Icons::Id::previous }, nextButton { "Next pattern", Icons::Id::next };
    juce::TextButton saveButton, deleteButton, clearButton;

    static constexpr int cardHeight = 52, cardTitleWidth = 64, tabHeight = 30;
    juce::Rectangle<int> playCard, tabCard;
    std::array<juce::TextButton, 3> tabButtons;
    Tab currentTab = Tab::pattern;

    StepGrid grid;
    std::array<std::unique_ptr<TrackRow>, DrumPattern::numTracks> rows;
    std::array<juce::Label, 4> knobHeader;
    juce::Rectangle<int> gridArea;

    bool modified = false;
    bool lastQueued = false, lastFill = false;
    DrumAssistant::ListenState lastListenState = DrumAssistant::ListenState::idle;

    juce::Label fillLabel, styleLabel, densityLabel;
    juce::ComboBox fillBox, styleBox;
    juce::Slider densitySlider;
    IconButton listenButton { "Play a riff", Icons::Id::record };
    juce::Label listenHint;
    juce::TextButton newFillButton, fileButton, lastDiButton, moreRiffButton, generateButton, varyButton, riffButton;
    juce::ToggleButton followButton;
    std::unique_ptr<juce::FileChooser> riffChooser;

    std::unique_ptr<juce::AlertWindow> nameDialog;
    juce::ScopedMessageBox messageBox;
    std::unique_ptr<juce::FileChooser> sampleChooser;
};

//==============================================================================
DrumWindow::DrumWindow(DrumMachine& drums, DrumLibrary& library, DrumAssistant& assistant,
                       std::function<juce::File()> lastDiFile)
    : DocumentWindow(u8text("Барабаны"), GuitarTXLookAndFeel::background, DocumentWindow::closeButton)
{
    content = new Content(drums, library, assistant, std::move(lastDiFile));

    setUsingNativeTitleBar(true);
    setContentOwned(content, true);
    setResizable(true, false);
    setResizeLimits(1100, content->getHeight(), 1800, content->getHeight() + 200);
}

DrumWindow::~DrumWindow() = default;

void DrumWindow::refresh()
{
    if (content != nullptr)
        content->refresh();
}
