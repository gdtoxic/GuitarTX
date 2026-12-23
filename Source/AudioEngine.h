#pragma once

#include <JuceHeader.h>
#include "EffectBase.h"
#include "FadeProcessor.h"
#include "MasterProcessor.h"
#include "GainProcessor.h"
#include "MeterProcessor.h"
#include "TunerProcessor.h"
#include "Recorder.h"
#include "InputSampler.h"
#include "DrumMachine.h"
#include "ListenProcessor.h"
#include "LooperProcessor.h"
#include "RouteProcessors.h"

// Аудиодвижок: устройство + граф обработки.
//
// Граф:
//   Input -> Sampler -> RecIn -> Listen -> MeterIn -> Tuner -> InputGain -> [маршрут] -> Master -> Fade -> [Guitar]
//         -> Looper -> [Loop] -> Drums -> [Drums] -> OutputGain -> MeterOut -> RecOut -> Output
//
// Маршрут (v0.7):
//   без деления:  [main]
//   с делением:   [main] -> Split -+-> [A] -+-> Merge -> [post]
//                                  +-> [B] -+
//   Split: Y (копия в обе ветки) или Crossover (низ в A, верх в B).
//   Merge: уровень, панорама и Mute каждой ветки. Пустая ветка - прямой провод.
//   Ветка B в режиме Blend (старая "параллель" до v0.7): каждая педаль получает сигнал
//   от Split отдельно, выходы складываются, выключенная педаль молчит.
//
// Looper - лупер: пишет обработанную гитару (без барабанов), смена пресета луп не прерывает.
// Listen - "уши" драм-машины: запись риффа (LISTEN) и атаки для FOLLOW, по сухому сигналу.
// Drums - драм-машина: барабаны добавляются к гитаре после мастер-секции и Fade
// (перестройка цепочки при смене пресета их не прерывает).
// Sampler - сэмплер на входе: гитара запускает загруженный звук на высоте сыгранной ноты.
// RecIn / RecOut - рекордер: re-amp и запись DI в начале, запись Wet в самом конце.
// Tuner - анализ высоты для тюнера и mute всего, что после него.

// Педалборд - упорядоченный список эффектов, который можно менять на ходу.
// Любая перестройка идёт так: Fade глушит звук -> граф пересобирается ->
// после переключения аудиопотока на новый граф звук плавно возвращается.
//
// Все методы педалборда вызываются только из message thread.
class AudioEngine : private juce::Timer
{
public:
    static constexpr int maxEffects = 16;

    // savedDeviceState: XML от deviceManager.createStateXml() или nullptr
    explicit AudioEngine(const juce::XmlElement* savedDeviceState = nullptr);

    // Режим плагина (VST3): своего аудиоустройства нет, граф обрабатывает блоки хоста
    struct PluginMode {};
    explicit AudioEngine(PluginMode);
    bool isPlugin() const noexcept { return pluginMode; }

    // Транспорт хоста на начало блока
    struct HostTransport
    {
        std::optional<double> bpm;
        std::optional<double> ppqPosition;
        int  beatsPerBarNumerator = 4, beatsPerBarDenominator = 4;
        bool playing = false;
    };

    // Плагин: аудиопоток хоста
    void prepareForHost(double sampleRate, int maximumBlockSize);
    void processForHost(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi, const HostTransport& transport);
    void releaseForHost();
    double getHostSampleRate() const noexcept { return hostSampleRate.load(); }
    int    getHostBlockSize() const noexcept  { return hostBlockSize.load(); }
    double getHostLoad() const noexcept       { return hostLoad.getLoadAsProportion(); }

    // Барабаны стартуют и останавливаются вместе с транспортом DAW (с начала такта)
    void setDrumsFollowHost(bool shouldFollow) noexcept { drumsFollowHost.store(shouldFollow); }
    bool getDrumsFollowHost() const noexcept            { return drumsFollowHost.load(); }
    ~AudioEngine() override;

    juce::AudioDeviceManager& getDeviceManager() { return deviceManager; }

    // Краткое описание текущего устройства для строки статуса
    juce::String getDeviceDescription() const;

    // Последняя ошибка открытия устройства при запуске (пусто, если ошибок нет)
    juce::String getLastDeviceError() const { return lastDeviceError; }
    void clearLastDeviceError()             { lastDeviceError.clear(); }

    // Входной и выходной (master) gain. Глобальные: пресеты их не меняют
    void  setInputGainDb(float db);
    float getInputGainDb() const noexcept { return inputGainDb; }

    void  setOutputGainDb(float db);
    float getOutputGainDb() const noexcept { return outputGainDb; }

    // Педалборд: ряды маршрута. main - до Split (или вся цепочка без деления), post - после Merge
    enum class Lane { main, pathA, pathB, post };
    static constexpr int numLanes = 4;
    static constexpr std::array<Lane, numLanes> allLanes { Lane::main, Lane::pathA, Lane::pathB, Lane::post };

    int getNumEffects(Lane lane = Lane::main) const noexcept { return (int) nodesFor(lane).size(); }
    EffectBase* getEffect(int index, Lane lane = Lane::main) const noexcept;
    int indexOf(const EffectBase* effect, Lane lane = Lane::main) const noexcept;   // -1, если нет

    // Где стоит педаль: ряд и позиция; false - не найдена
    bool locate(const EffectBase* effect, Lane& lane, int& index) const noexcept;

    // Все педали по порядку рядов (main, A, B, post). Split и Merge не входят
    std::vector<EffectBase*> getAllEffects() const;

    // Можно ли поставить педаль в ряд: parallelOnly (Sub 808 - только свой звук, без гитары) -
    // только в ветки A / B; в ветки и post - только при включённом делении
    bool canPlace(const juce::String& typeId, Lane lane) const;

    // index < 0 или больше размера - в конец. nullptr при неизвестном типе, полном ряде
    // или если педаль нельзя поставить в этот ряд (canPlace)
    EffectBase* insertEffect(const juce::String& typeId, int index = -1, Lane lane = Lane::main);
    void removeEffect(int index, Lane lane = Lane::main);
    void moveEffect(int fromIndex, int toIndex, Lane lane = Lane::main);   // toIndex - итоговая позиция

    // Перенести педаль в другой ряд (тот же объект: звук, IR и сцены сохраняются).
    // toIndex < 0 - в конец. false - нельзя (canPlace / полный ряд)
    bool moveEffectToLane(Lane from, int fromIndex, Lane to, int toIndex);

    void clearEffects();
    void createDefaultRack();

    // --- Деление сигнала
    bool isSplit() const noexcept { return split; }

    // Включить: Split и Merge встают в конец main, ветки пусты, уровни по умолчанию.
    // Выключить: A, затем B, затем post переходят в конец main (parallelOnly-педали удаляются)
    void setSplit(bool shouldSplit);

    // Перенос Split / Merge вдоль цепочки (педали остаются на местах, меняется граница рядов):
    //  setSplitPosition(n) - из педалей main + A первые n идут до Split, остальные - в ветку A;
    //  setMergePosition(n) - из педалей A + post первые n остаются в ветке A, остальные - после Merge.
    // false - нельзя (Sub 808 вышел бы из ветки, ряд переполнен)
    bool setSplitPosition(int splitIndex);
    bool setMergePosition(int pathALength);

    enum class PathBMode { serial, blend };
    PathBMode getPathBMode() const noexcept { return pathBMode; }
    void setPathBMode(PathBMode mode);

    SplitProcessor& getSplitProcessor() noexcept { return *splitter; }
    MergeProcessor& getMergeProcessor() noexcept { return *merger; }

    // Состояние педалборда (маршрут, параметры, сцены) - это же формат пресета.
    // canonical = true: всегда в виде "активна сцена 1" - для сравнения с загруженным пресетом
    std::unique_ptr<juce::XmlElement> createRackState(bool canonical = false) const;
    bool restoreRackState(const juce::XmlElement& xml);

    // Старый формат (до v0.7: дорожки main / parallel, снапшоты A/B) -> текущий.
    // Параллель становится веткой B в режиме Blend, основная цепочка - веткой A
    static std::unique_ptr<juce::XmlElement> upgradeRackState(const juce::XmlElement& xml);

    // Применить состояние педалборда (Undo / Redo / Compare).
    // Тот же состав цепочки - меняются только отличающиеся значения: граф не пересобирается,
    // звук не прерывается, ручки плавно едут к новым значениям. Иначе - как restoreRackState
    enum class ApplyResult { failed, inPlace, rebuilt };
    ApplyResult applyRackState(const juce::XmlElement& xml);

    // Сцены (вкладки пресета): 4 набора значений одной цепочки - On/Off педалей, ручки,
    // уровни веток, мастер. Переключение мгновенное, без перестройки графа (хвосты доигрывают)
    static constexpr int numScenes = EffectBase::numScenes;
    int  getActiveScene() const noexcept { return activeScene; }
    void selectScene(int scene);

    // Сцена target = копия текущей
    void copySceneTo(int target);

    // Есть ли у сцены свои значения (активная - всегда есть)
    bool sceneHasValues(int scene) const;
    bool hasScenes() const;   // хоть у одной неактивной сцены есть значения

    // Имена сцен (пусто - "Scene N"); хранятся в пресете
    juce::String getSceneName(int scene) const;
    void setSceneName(int scene, const juce::String& name);

    // Мастер-секция (компрессор + лимитер). Её состояние входит в пресет
    MasterProcessor& getMaster() noexcept { return *master; }

    // Тюнер: анализ входа и mute выхода
    TunerProcessor& getTuner() noexcept { return *tuner; }

    // Рекордер DI + Wet и re-amp
    Recorder& getRecorder() noexcept { return recorder; }

    // Драм-машина и её вход (сухая гитара)
    DrumMachine& getDrums() noexcept { return *drums; }
    ListenProcessor& getListener() noexcept { return *listener; }
    LooperProcessor& getLooper() noexcept   { return *looper; }
    InputSampler& getSampler() noexcept     { return *sampler; }

    // Задержка вход + выход текущего устройства (сэмплы)
    int getRoundTripLatency() const;

    // Пики для индикаторов (линейные значения), с max-hold и сбросом
    float getAndResetInputPeak();
    float getAndResetOutputPeak();

private:
    using AudioGraphIOProcessor =
        juce::AudioProcessorGraph::AudioGraphIOProcessor;
    using Node       = juce::AudioProcessorGraph::Node;
    using UpdateKind = juce::AudioProcessorGraph::UpdateKind;

    enum class TopologyState { idle, fadingOut, waitingForSwap };

    void createGraph();
    static void resetToDefaults(EffectBase& effect);
    void requestTopologyUpdate();
    void applyTopology();
    void rebuildConnections();
    void timerCallback() override;

    void selectAsioDevice();
    void printCurrentDevice();

    template <typename ProcessorType>
    ProcessorType* addFixedNode(std::unique_ptr<ProcessorType> processor, Node::Ptr& node)
    {
        auto* raw = processor.get();
        node = graph.addNode(std::move(processor), std::nullopt, UpdateKind::none);
        return raw;
    }

    // Узлы рекордера ссылаются на него: создаётся раньше графа
    Recorder recorder;

    juce::AudioDeviceManager deviceManager;
    juce::AudioProcessorPlayer player;
    juce::AudioProcessorGraph graph;

    juce::String lastDeviceError;

    // Плагин
    bool pluginMode = false;
    std::atomic<double> hostSampleRate { 0.0 };
    std::atomic<int>    hostBlockSize { 0 };
    juce::AudioProcessLoadMeasurer hostLoad;
    std::atomic<bool>   drumsFollowHost { true };
    bool hostWasPlaying = false, drumsArmedByHost = false;   // аудиопоток

    Node::Ptr audioInputNode, audioOutputNode;
    Node::Ptr recorderInNode, recorderOutNode, stemGuitarNode, stemLoopNode, stemDrumsNode;
    Node::Ptr samplerNode, listenNode, looperNode, meterInNode, tunerNode, gainNode, masterNode, drumsNode, outputGainNode, fadeNode, meterOutNode;

    MeterProcessor* meterIn  = nullptr;
    TunerProcessor* tuner    = nullptr;
    GainProcessor*  gain     = nullptr;
    GainProcessor*  outputGain = nullptr;
    MasterProcessor* master    = nullptr;
    DrumMachine*    drums    = nullptr;
    ListenProcessor* listener = nullptr;
    LooperProcessor* looper   = nullptr;
    InputSampler*    sampler  = nullptr;
    FadeProcessor*  fade     = nullptr;
    MeterProcessor* meterOut = nullptr;

    std::vector<Node::Ptr>&       nodesFor(Lane lane) noexcept       { return lanes[(size_t) lane]; }
    const std::vector<Node::Ptr>& nodesFor(Lane lane) const noexcept { return lanes[(size_t) lane]; }

    void updateBlendFlags();
    bool moveBoundary(Lane first, Lane second, int index);
    std::vector<EffectBase*> getSceneParticipants() const;   // педали + Split + Merge + Master

    std::array<std::vector<Node::Ptr>, numLanes> lanes;

    // Удалённые узлы живут до завершения перестройки графа
    std::vector<Node::Ptr> retiredNodes;

    Node::Ptr splitNode, mergeNode;
    SplitProcessor* splitter = nullptr;
    MergeProcessor* merger   = nullptr;
    bool split = false;
    PathBMode pathBMode = PathBMode::serial;

    int activeScene = 0;
    std::array<juce::String, numScenes> sceneNames;

    float inputGainDb  = 0.0f;
    float outputGainDb = 0.0f;

    // Перестройка графа
    TopologyState topologyState = TopologyState::idle;
    bool          topologyDirty = false;
    double        stateStartMs  = 0.0;
    juce::uint32  blockCountAtSwap = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AudioEngine)
};
