#include "Recorder.h"

namespace
{
    constexpr int    writerBufferSamples = 1 << 17;   // ~2.7 с при 48 кГц до сброса на диск
    constexpr int    readAheadSamples    = 1 << 15;
    constexpr double reampTailSeconds    = 2.5;       // хвосты delay / reverb после конца файла

    const juce::Identifier recorderTag { "GuitarTXRecorder" };
}

//==============================================================================
// Первый узел цепочки: re-amp (подмена входа) и запись DI
class Recorder::InputNode : public ProcessorBase
{
public:
    explicit InputNode(Recorder& owner) : recorder(owner) {}

    const juce::String getName() const override { return "RecorderInput"; }

    void prepareToPlay(double sampleRate, int maxBlockSize) override { recorder.prepare(sampleRate, maxBlockSize); }

    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override { recorder.processInput(buffer); }

private:
    Recorder& recorder;
};

// Последний узел цепочки: запись Wet
class Recorder::OutputNode : public ProcessorBase
{
public:
    explicit OutputNode(Recorder& owner) : recorder(owner) {}

    const juce::String getName() const override { return "RecorderOutput"; }

    void prepareToPlay(double, int) override {}

    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override { recorder.processOutput(buffer); }

private:
    Recorder& recorder;
};

// Отвод для стемов: сигнал проходит без изменений
class Recorder::StemNode : public ProcessorBase
{
public:
    StemNode(Recorder& owner, Stem stemToTap) : recorder(owner), stem(stemToTap) {}

    const juce::String getName() const override { return "RecorderStem" + stemName(stem); }

    void prepareToPlay(double, int) override {}

    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override { recorder.processStem(stem, buffer); }

private:
    Recorder& recorder;
    const Stem stem;
};

//==============================================================================
Recorder::Recorder()
{
    formats.registerBasicFormats();
    diskThread.startThread();
    readThread.startThread();
}

Recorder::~Recorder()
{
    stopTimer();
    stop();

    transport.setSource(nullptr);
    reampSource.reset();

    diskThread.stopThread(2000);
    readThread.stopThread(2000);
}

std::unique_ptr<ProcessorBase> Recorder::createInputNode()  { return std::make_unique<InputNode>(*this); }
std::unique_ptr<ProcessorBase> Recorder::createOutputNode() { return std::make_unique<OutputNode>(*this); }
std::unique_ptr<ProcessorBase> Recorder::createStemNode(Stem stem) { return std::make_unique<StemNode>(*this, stem); }

void Recorder::setTakeName(const juce::String& name)
{
    // Без запрещённых символов и лишних пробелов; длинные имена укорачиваем
    takeName = juce::File::createLegalFileName(name).replace(".", " ").trim().substring(0, 48).trim();

    while (takeName.contains("  "))
        takeName = takeName.replace("  ", " ");
}

juce::String Recorder::stemName(Stem stem)
{
    switch (stem)
    {
        case Stem::guitar: return "Guitar";
        case Stem::loop:   return "Loop";
        case Stem::drums:  return "Drums";
    }

    return {};
}

juce::Array<juce::File> Recorder::getLastFiles() const
{
    juce::Array<juce::File> files;

    for (const auto& file : { lastDiFile, lastWetFile, lastStemFiles[0], lastStemFiles[1], lastStemFiles[2] })
        if (file != juce::File())
            files.add(file);

    return files;
}

juce::File Recorder::getDefaultFolder()
{
    return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
               .getChildFile("GuitarTX")
               .getChildFile("Recordings");
}

juce::File Recorder::getFolder() const
{
    return options.folder == juce::File() ? getDefaultFolder() : options.folder;
}

void Recorder::setOptions(const Options& newOptions)
{
    // Формат и дорожки меняются только между записями
    if (! recording)
        options = newOptions;
}

std::unique_ptr<juce::XmlElement> Recorder::createXml() const
{
    auto xml = std::make_unique<juce::XmlElement>(recorderTag);
    xml->setAttribute("recordDi",  options.recordDi);
    xml->setAttribute("recordWet", options.recordWet);
    xml->setAttribute("stems",     options.recordStems);
    xml->setAttribute("syncToLoop", options.syncToLoop);
    xml->setAttribute("format",    options.format == Format::float32 ? "float32" : "pcm24");
    xml->setAttribute("folder",    options.folder.getFullPathName());
    return xml;
}

void Recorder::restoreFromXml(const juce::XmlElement& xml)
{
    if (! xml.hasTagName(recorderTag))
        return;

    Options restored;
    restored.recordDi  = xml.getBoolAttribute("recordDi", true);
    restored.recordWet = xml.getBoolAttribute("recordWet", true);
    restored.recordStems = xml.getBoolAttribute("stems", false);
    restored.syncToLoop  = xml.getBoolAttribute("syncToLoop", true);
    restored.format    = xml.getStringAttribute("format") == "float32" ? Format::float32 : Format::pcm24;

    const auto folder = xml.getStringAttribute("folder");

    if (juce::File::isAbsolutePath(folder))
        restored.folder = juce::File(folder);

    // Хотя бы одна дорожка
    if (! restored.recordDi && ! restored.recordWet)
        restored.recordWet = true;

    setOptions(restored);
}

//==============================================================================
std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> Recorder::createWriter(const juce::File& file, int numChannels,
                                                                                double sampleRate, juce::String& error)
{
    auto stream = file.createOutputStream();

    if (stream == nullptr)
    {
        error = "Cannot write " + file.getFullPathName();
        return nullptr;
    }

    const auto writerOptions = juce::AudioFormatWriterOptions{}
                                   .withSampleRate(sampleRate)
                                   .withNumChannels(numChannels)
                                   .withBitsPerSample(options.format == Format::float32 ? 32 : 24)
                                   .withSampleFormat(options.format == Format::float32
                                                         ? juce::AudioFormatWriterOptions::SampleFormat::floatingPoint
                                                         : juce::AudioFormatWriterOptions::SampleFormat::integral);

    std::unique_ptr<juce::OutputStream> output(stream.release());
    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor(output, writerOptions);

    if (writer == nullptr)
    {
        error = "WAV writer could not be created (" + juce::String(sampleRate, 0) + " Hz)";
        file.deleteFile();
        return nullptr;
    }

    return std::make_unique<juce::AudioFormatWriter::ThreadedWriter>(writer.release(), diskThread, writerBufferSamples);
}

bool Recorder::start(juce::String& error)
{
    return startAt(-1, error);
}

bool Recorder::startAt(juce::int64 startTime, juce::String& error)
{
    if (recording)
        return true;

    const double sampleRate = currentSampleRate.load();

    if (sampleRate <= 0.0)
    {
        error = "Audio device is not running";
        return false;
    }

    const auto folder = getFolder();

    if (! folder.createDirectory())
    {
        error = "Cannot create folder " + folder.getFullPathName();
        return false;
    }

    const auto stamp = juce::Time::getCurrentTime().formatted("%Y-%m-%d %H-%M-%S");
    const auto base  = "GuitarTX " + stamp + (takeName.isNotEmpty() ? " " + takeName : juce::String())
                     + (reamping.load() ? " Reamp" : "");

    auto uniqueFile = [&folder](const juce::String& name)
    {
        return folder.getNonexistentChildFile(name, ".wav", false);
    };

    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> newDi, newWet;
    juce::File diFile, wetFile;

    // В re-amp сухая дорожка уже есть - это сам файл
    if (options.recordDi && ! reamping.load())
    {
        diFile = uniqueFile(base + " DI");
        newDi  = createWriter(diFile, 1, sampleRate, error);

        if (newDi == nullptr)
            return false;
    }

    std::array<std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter>, numStems> newStems;
    std::array<juce::File, numStems> stemFiles;

    // Ошибка на любой дорожке - закрываем и удаляем уже созданные файлы
    auto abandon = [&]
    {
        newDi.reset();
        newWet.reset();

        for (auto& writer : newStems)
            writer.reset();

        for (const auto& file : { diFile, wetFile, stemFiles[0], stemFiles[1], stemFiles[2] })
            if (file != juce::File())
                file.deleteFile();

        return false;
    };

    if (options.recordWet || reamping.load())
    {
        wetFile = uniqueFile(base + " Wet");
        newWet  = createWriter(wetFile, 2, sampleRate, error);

        if (newWet == nullptr)
            return abandon();
    }

    if (options.recordStems)
    {
        for (int i = 0; i < numStems; ++i)
        {
            stemFiles[(size_t) i] = uniqueFile(base + " " + stemName((Stem) i));
            newStems[(size_t) i]  = createWriter(stemFiles[(size_t) i], 2, sampleRate, error);

            if (newStems[(size_t) i] == nullptr)
                return abandon();
        }
    }

    samplesRecorded.store(0);
    armedStart.store(clockSource != nullptr ? startTime : -1);

    {
        const juce::SpinLock::ScopedLockType lock(writerLock);
        diWriter  = std::move(newDi);
        wetWriter = std::move(newWet);
        activeDi  = diWriter.get();
        activeWet = wetWriter.get();

        for (int i = 0; i < numStems; ++i)
        {
            stemWriters[(size_t) i] = std::move(newStems[(size_t) i]);
            activeStems[(size_t) i] = stemWriters[(size_t) i].get();
        }
    }

    lastDiFile    = diFile;
    lastWetFile   = wetFile;
    lastStemFiles = stemFiles;
    recording   = true;
    requested.store(true);

    startTimerHz(10);
    return true;
}

void Recorder::stop()
{
    if (! recording)
        return;

    requested.store(false);
    armedStart.store(-1);

    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> oldDi, oldWet;
    std::array<std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter>, numStems> oldStems;

    {
        const juce::SpinLock::ScopedLockType lock(writerLock);
        activeDi  = nullptr;
        activeWet = nullptr;
        oldDi  = std::move(diWriter);
        oldWet = std::move(wetWriter);

        for (int i = 0; i < numStems; ++i)
        {
            activeStems[(size_t) i] = nullptr;
            oldStems[(size_t) i]    = std::move(stemWriters[(size_t) i]);
        }
    }

    // Деструкторы дописывают буфер на диск и закрывают файлы
    oldDi.reset();
    oldWet.reset();

    for (auto& writer : oldStems)
        writer.reset();

    recording = false;

    if (! reamping.load())
        stopTimer();
}

double Recorder::getRecordedSeconds() const noexcept
{
    const double sampleRate = currentSampleRate.load();
    return sampleRate > 0.0 ? (double) samplesRecorded.load() / sampleRate : 0.0;
}

//==============================================================================
bool Recorder::startReamp(const juce::File& diFile, juce::String& error)
{
    stopReamp();

    std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(diFile));

    if (reader == nullptr)
    {
        error = "Cannot read " + diFile.getFileName();
        return false;
    }

    const double fileRate = reader->sampleRate;

    reampSource = std::make_unique<juce::AudioFormatReaderSource>(reader.release(), true);
    // Новый источник стартует с начала файла; setSource сам заполняет буфер чтения
    transport.setSource(reampSource.get(), readAheadSamples, &readThread, fileRate, 2);

    reampName = diFile.getFileNameWithoutExtension();
    tailDeadlineMs = 0.0;
    reamping.store(true);

    if (! start(error))
    {
        stopReamp();
        return false;
    }

    transport.start();
    startTimerHz(10);
    return true;
}

void Recorder::stopReamp()
{
    if (! reamping.load() && reampSource == nullptr)
        return;

    transport.stop();
    reamping.store(false);

    // Аудиопоток больше не читает transport (reamping == false), источник можно убрать
    transport.setSource(nullptr);
    reampSource.reset();
    tailDeadlineMs = 0.0;
}

double Recorder::getReampProgress() const
{
    const double length = transport.getLengthInSeconds();
    return length > 0.0 ? juce::jlimit(0.0, 1.0, transport.getCurrentPosition() / length) : 0.0;
}

void Recorder::timerCallback()
{
    if (! reamping.load())
    {
        if (! recording)
            stopTimer();

        return;
    }

    if (! transport.hasStreamFinished())
        return;

    const double now = juce::Time::getMillisecondCounterHiRes();

    if (tailDeadlineMs <= 0.0)
    {
        tailDeadlineMs = now + reampTailSeconds * 1000.0;
        return;
    }

    if (now < tailDeadlineMs)
        return;

    const auto name = reampName;
    stop();
    stopReamp();
    stopTimer();

    if (onStoppedAutomatically != nullptr)
        onStoppedAutomatically("Re-amp done: " + name + "  ->  " + lastWetFile.getFileName());
}

//==============================================================================
// Аудиопоток
void Recorder::prepare(double sampleRate, int maxBlockSize)
{
    currentSampleRate.store(sampleRate);
    currentBlockSize.store(juce::jmax(1, maxBlockSize));

    reampBuffer.setSize(2, juce::jmax(1, maxBlockSize), false, true, false);
    stemPrevious.setSize(2, juce::jmax(1, maxBlockSize), false, true, false);
    stemScratch.setSize(2, juce::jmax(1, maxBlockSize), false, true, false);
    transport.prepareToPlay(juce::jmax(1, maxBlockSize), sampleRate);
}

void Recorder::processInput(juce::AudioBuffer<float>& buffer)
{
    const int numSamples  = buffer.getNumSamples();
    const int numChannels = buffer.getNumChannels();

    // Старт/стоп - на границе блока, одинаково для DI и Wet. Отложенный старт - с точного сэмпла
    blockRecording = requested.load();
    blockOffset = 0;

    if (blockRecording && clockSource != nullptr)
    {
        if (const auto start = armedStart.load(); start >= 0)
        {
            // Узел записи стоит в графе раньше Listen: начало этого блока - "следующее" для Listen
            const auto blockStart = clockSource->getNextBlockStart();

            if (start >= blockStart + numSamples)
            {
                blockRecording = false;
            }
            else
            {
                blockOffset = (int) juce::jlimit<juce::int64>(0, numSamples, start - blockStart);
                armedStart.store(-1);
            }
        }
    }

    if (numSamples < 1 || numChannels < 1)
        return;

    // Re-amp: файл вместо гитары (после конца файла - тишина для хвостов)
    if (reamping.load())
    {
        for (int start = 0; start < numSamples; start += reampBuffer.getNumSamples())
        {
            const int count = juce::jmin(reampBuffer.getNumSamples(), numSamples - start);

            juce::AudioSourceChannelInfo info(&reampBuffer, 0, count);
            transport.getNextAudioBlock(info);

            for (int ch = 0; ch < numChannels; ++ch)
                buffer.copyFrom(ch, start, reampBuffer, 0, 0, count);
        }
    }

    if (! blockRecording)
        return;

    const juce::SpinLock::ScopedLockType lock(writerLock);

    const int count = numSamples - blockOffset;

    if (activeDi != nullptr && count > 0)
    {
        const float* channels[1] { buffer.getReadPointer(0) + blockOffset };
        activeDi->write(channels, count);

        if (activeWet == nullptr)
            samplesRecorded.fetch_add(count);
    }
}

void Recorder::processOutput(juce::AudioBuffer<float>& buffer)
{
    const int numSamples = buffer.getNumSamples();

    if (! blockRecording || numSamples < 1 || buffer.getNumChannels() < 1)
        return;

    const juce::SpinLock::ScopedLockType lock(writerLock);

    const int count = numSamples - juce::jmin(blockOffset, numSamples);

    if (activeWet != nullptr && count > 0)
    {
        const float* channels[2] { buffer.getReadPointer(0) + blockOffset,
                                   buffer.getReadPointer(juce::jmin(1, buffer.getNumChannels() - 1)) + blockOffset };
        activeWet->write(channels, count);
        samplesRecorded.fetch_add(count);
    }
}

void Recorder::processStem(Stem stem, const juce::AudioBuffer<float>& buffer)
{
    const int numSamples  = buffer.getNumSamples();
    const int numChannels = buffer.getNumChannels();

    if (numSamples < 1 || numChannels < 1 || numSamples > stemPrevious.getNumSamples())
        return;

    // Предыдущий отвод нужен и до старта записи: первый записанный блок - уже разность
    if (! blockRecording)
    {
        for (int ch = 0; ch < 2; ++ch)
            stemPrevious.copyFrom(ch, 0, buffer, juce::jmin(ch, numChannels - 1), 0, numSamples);

        return;
    }

    const juce::SpinLock::ScopedLockType lock(writerLock);

    if (activeStems[(size_t) Stem::guitar] == nullptr)   // стемы в этой записи не пишутся
        return;

    const float* input[2] { buffer.getReadPointer(0), buffer.getReadPointer(juce::jmin(1, numChannels - 1)) };

    const int offset = juce::jmin(blockOffset, numSamples);
    const int count  = numSamples - offset;

    if (stem == Stem::guitar)
    {
        const float* part[2] { input[0] + offset, input[1] + offset };

        if (count > 0)
            activeStems[(size_t) Stem::guitar]->write(part, count);
    }
    else
    {
        // Вклад лупера / барабанов: этот отвод минус предыдущий
        for (int ch = 0; ch < 2; ++ch)
        {
            auto* out        = stemScratch.getWritePointer(ch);
            const auto* prev = stemPrevious.getReadPointer(ch);

            for (int i = 0; i < numSamples; ++i)
                out[i] = input[ch][i] - prev[i];
        }

        const float* difference[2] { stemScratch.getReadPointer(0) + offset, stemScratch.getReadPointer(1) + offset };

        if (auto* writer = activeStems[(size_t) stem]; writer != nullptr && count > 0)
            writer->write(difference, count);
    }

    for (int ch = 0; ch < 2; ++ch)
        stemPrevious.copyFrom(ch, 0, input[ch], numSamples);
}
