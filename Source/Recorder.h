#pragma once

#include <JuceHeader.h>
#include <array>
#include "ProcessorBase.h"
#include "ListenProcessor.h"

// Рекордер: WAV-файлы одинаковой длины с общим началом - их можно сразу класть на дорожки в DAW.
//
//   DI  - сухая гитара прямо со входа (моно, до тюнера и Input gain)
//   Wet - то, что звучит на выходе (стерео, после Master и Output)
//   Стемы (по желанию, стерео, до ручки Output):
//     Guitar - обработанная гитара без лупа и барабанов
//     Loop   - только лупер
//     Drums  - только барабаны
//   Guitar + Loop + Drums = Wet до ручки Output.
//
// Стемы снимаются тремя узлами-отводами в цепочке: после Fade (гитара), после Looper
// и после Drums. Лупер и барабаны только добавляют свой звук к проходящему сигналу,
// поэтому их дорожки - разность соседних отводов (без задержек, сэмпл в сэмпл).
// Запись на диск - в фоновом потоке (ThreadedWriter), аудиопоток только копирует сэмплы.
// Старт и стоп применяются на границе блока одновременно для обоих файлов.
//
// Re-amp: DI-файл подаётся на вход вместо гитары, а обработанный звук записывается заново.
// В конце файла запись продолжается ещё пару секунд (хвосты delay / reverb) и останавливается.
//
// В графе рекордер представлен двумя узлами: InputNode (первый в цепочке: re-amp + DI)
// и OutputNode (последний: Wet). Методы без пометки - message thread.
class Recorder : private juce::Timer
{
public:
    enum class Format { pcm24 = 0, float32 = 1 };

    struct Options
    {
        bool       recordDi    = true;
        bool       recordWet   = true;
        bool       recordStems = false;   // Guitar / Loop / Drums
        bool       syncToLoop  = true;    // лупер играет - запись начинается с начала круга
        Format     format    = Format::pcm24;
        juce::File folder;   // пусто = Документы\GuitarTX\Recordings
    };

    Recorder();
    ~Recorder() override;

    static juce::File getDefaultFolder();

    void           setOptions(const Options& newOptions);
    const Options& getOptions() const noexcept { return options; }
    juce::File     getFolder() const;

    std::unique_ptr<juce::XmlElement> createXml() const;
    void restoreFromXml(const juce::XmlElement& xml);

    // --- Запись
    bool   start(juce::String& error);   // false + текст ошибки (нет устройства, нет доступа к папке)
    void   stop();
    bool   isRecording() const noexcept { return recording; }

    // Старт ровно в сэмпл startTime часов графа (например, с начала лупа).
    // Файлы создаются сразу, звук пишется с этого момента. -1 - сразу
    bool   startAt(juce::int64 startTime, juce::String& error);
    bool   isWaitingToStart() const noexcept { return recording && armedStart.load() >= 0; }

    // Часы графа (узел Listen); задаёт AudioEngine
    void   setClockSource(ListenProcessor* source) noexcept { clockSource = source; }
    double getRecordedSeconds() const noexcept;

    // Файлы последней записи (пустые, если дорожка не писалась)
    juce::File getLastDiFile() const  { return lastDiFile; }
    juce::File getLastWetFile() const { return lastWetFile; }

    enum class Stem { guitar = 0, loop = 1, drums = 2 };
    static constexpr int numStems = 3;
    static juce::String stemName(Stem stem);

    juce::File getLastStemFile(Stem stem) const { return lastStemFiles[(size_t) stem]; }

    // Все файлы последней записи по порядку: DI, Wet, Guitar, Loop, Drums
    juce::Array<juce::File> getLastFiles() const;

    // --- Re-amp: проиграть DI-файл через риг и записать результат
    bool   startReamp(const juce::File& diFile, juce::String& error);

    // Имя пресета в именах файлов: "GuitarTX 2026-12-18 21-05-33 Doom Rhythm Wet.wav".
    // Пустое - без имени. Символы, недопустимые в имени файла, убираются
    void setTakeName(const juce::String& name);
    juce::String getTakeName() const { return takeName; }
    void   stopReamp();
    bool   isReamping() const noexcept { return reamping.load(); }
    double getReampProgress() const;   // 0..1
    juce::String getReampName() const  { return reampName; }

    // Запись остановилась сама (конец re-amp). Сообщение для строки статуса
    std::function<void(const juce::String& message)> onStoppedAutomatically;

    // --- Узлы графа
    class InputNode;
    class OutputNode;
    class StemNode;

    std::unique_ptr<ProcessorBase> createInputNode();
    std::unique_ptr<ProcessorBase> createOutputNode();

    // Отводы для стемов: guitar - после Fade, loop - после Looper, drums - после Drums
    std::unique_ptr<ProcessorBase> createStemNode(Stem stem);

private:
    // Аудиопоток
    void prepare(double sampleRate, int maxBlockSize);
    void processInput(juce::AudioBuffer<float>& buffer);
    void processOutput(juce::AudioBuffer<float>& buffer);
    void processStem(Stem stem, const juce::AudioBuffer<float>& buffer);

    void timerCallback() override;

    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> createWriter(const juce::File& file, int numChannels,
                                                                          double sampleRate, juce::String& error);

    Options options;

    juce::TimeSliceThread diskThread { "GuitarTX recorder" };
    juce::TimeSliceThread readThread { "GuitarTX re-amp" };

    // Писатели: подменяются под замком, аудиопоток пишет под ним же
    juce::SpinLock writerLock;
    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> diWriter, wetWriter;
    juce::AudioFormatWriter::ThreadedWriter* activeDi  = nullptr;
    juce::AudioFormatWriter::ThreadedWriter* activeWet = nullptr;
    std::array<std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter>, numStems> stemWriters;
    std::array<juce::AudioFormatWriter::ThreadedWriter*, numStems> activeStems {};

    // Аудиопоток: сигнал предыдущего отвода (для разности) и сама разность
    juce::AudioBuffer<float> stemPrevious, stemScratch;

    std::atomic<bool>   requested { false };   // message thread -> аудиопоток
    bool                blockRecording = false; // только аудиопоток: защёлкивается в начале блока
    int                 blockOffset = 0;        // только аудиопоток: первый записываемый сэмпл блока
    std::atomic<juce::int64> armedStart { -1 }; // старт с этого сэмпла часов графа (-1 - сразу)
    ListenProcessor*    clockSource = nullptr;
    std::atomic<juce::int64> samplesRecorded { 0 };
    std::atomic<double> currentSampleRate { 0.0 };
    std::atomic<int>    currentBlockSize { 512 };

    bool       recording = false;
    juce::String takeName;
    juce::File lastDiFile, lastWetFile;
    std::array<juce::File, numStems> lastStemFiles;

    // Re-amp
    juce::AudioFormatManager formats;
    std::unique_ptr<juce::AudioFormatReaderSource> reampSource;
    juce::AudioTransportSource transport;
    juce::AudioBuffer<float>   reampBuffer;   // только аудиопоток
    std::atomic<bool> reamping { false };
    juce::String      reampName;
    double            tailDeadlineMs = 0.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Recorder)
};
