#pragma once

#include <JuceHeader.h>
#include "DrumMachine.h"
#include "DrumLibrary.h"
#include "DrumAssistant.h"

// Окно драм-машины (v0.6.0). Сверху всегда строка "Игра": старт, темп, Tap, набор, громкость,
// сбивка, "Следовать за мной". Ниже три вкладки - откуда берётся бит:
//   "Паттерн"        - заводские / свои паттерны, сохранение, сетка / шаги / свинг
//   "Сгенерировать"  - стиль, плотность, "Новый бит", "Вариация", "По риффу"
//   "Из риффа"       - "Сыграй рифф" (бывший LISTEN), разбор файла / последней DI, ещё вариант
// Сетка шагов и дорожки видны всегда.
// Закрытие окна его только скрывает.
class DrumWindow : public juce::DocumentWindow
{
public:
    // lastDiFile - последняя DI-запись рекордера (кнопка Last DI)
    DrumWindow(DrumMachine& drums, DrumLibrary& library, DrumAssistant& assistant,
               std::function<juce::File()> lastDiFile);
    ~DrumWindow() override;

    void closeButtonPressed() override { setVisible(false); }

    // Состояние поменялось снаружи (MIDI, восстановление сессии)
    void refresh();

private:
    class Content;
    Content* content = nullptr;   // принадлежит окну (setContentOwned)

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(DrumWindow)
};
