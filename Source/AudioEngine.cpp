#include "AudioEngine.h"
#include "EffectRegistry.h"
#include "NoiseGateProcessor.h"
#include "DistortionProcessor.h"
#include "CabinetProcessor.h"

namespace
{
    // Если аудиоустройство не работает, блоки не идут - не ждём бесконечно
    constexpr double topologyTimeoutMs = 150.0;

    // Сколько блоков подождать после пересборки, чтобы аудиопоток точно
    // переключился на новый граф (переключение идёт через try-lock)
    constexpr juce::uint32 blocksToWaitAfterSwap = 3;

    const juce::Identifier rackTag     { "GuitarTXRack" };
    const juce::Identifier effectTag   { "Effect" };
    const juce::Identifier typeAttr    { "type" };
    const juce::Identifier laneAttr    { "lane" };
    const juce::Identifier masterTag   { "Master" };
    const juce::Identifier versionAttr { "version" };
    const juce::Identifier snapshotAttr { "snapshot" };   // A/B до v0.7
    const juce::Identifier sceneAttr    { "scene" };
    const juce::Identifier formAttr     { "form" };
    const juce::Identifier routeTag     { "Route" };
    const juce::Identifier splitTag     { "Split" };
    const juce::Identifier mergeTag     { "Merge" };
    const juce::Identifier pathBAttr    { "pathB" };
    const juce::Identifier scenesTag    { "Scenes" };
    const juce::Identifier sceneTag     { "Scene" };
    const juce::Identifier indexAttr    { "index" };
    const juce::Identifier nameAttr     { "name" };

    // 3 - маршрут Split / Merge и 4 сцены (v0.7)
    constexpr int rackStateVersion = 3;

    const char* laneName(AudioEngine::Lane lane)
    {
        switch (lane)
        {
            case AudioEngine::Lane::main:  return "main";
            case AudioEngine::Lane::pathA: return "a";
            case AudioEngine::Lane::pathB: return "b";
            case AudioEngine::Lane::post:  return "post";
        }

        return "main";
    }

    AudioEngine::Lane laneFromName(const juce::String& name)
    {
        if (name == "a")    return AudioEngine::Lane::pathA;
        if (name == "b")    return AudioEngine::Lane::pathB;
        if (name == "post") return AudioEngine::Lane::post;
        return AudioEngine::Lane::main;
    }
}

//==============================================================================
AudioEngine::AudioEngine(const juce::XmlElement* savedDeviceState)
{
    createGraph();

    player.setProcessor(&graph);
    graph.enableAllBuses();

    auto error = deviceManager.initialise(
        2,          // inputs
        2,          // outputs
        savedDeviceState,
        true);

    if (error.isNotEmpty())
    {
        juce::Logger::writeToLog("Audio init error: " + error);
        lastDeviceError = error;
    }

   #if JUCE_WINDOWS
    // Автовыбор ASIO только при первом запуске
    // или если сохранённое устройство открыть не удалось
    if (savedDeviceState == nullptr || error.isNotEmpty())
        selectAsioDevice();
   #endif

    // Устройство всё же открылось, но не то, что было сохранено
    if (deviceManager.getCurrentAudioDevice() != nullptr && lastDeviceError.isNotEmpty())
        lastDeviceError = "Saved device could not be opened (" + lastDeviceError
                        + "), switched to another device.";

    // Callback подключаем ПОСЛЕ выбора устройства
    deviceManager.addAudioCallback(&player);

    printCurrentDevice();

    // Fade стартует заглушённым: первая сборка цепочки его откроет
    requestTopologyUpdate();
}

AudioEngine::AudioEngine(PluginMode)
    : pluginMode(true)
{
    createGraph();
    graph.enableAllBuses();

    // Fade стартует заглушённым: первая сборка цепочки его откроет
    requestTopologyUpdate();
}

void AudioEngine::prepareForHost(double sampleRate, int maximumBlockSize)
{
    jassert(pluginMode);

    hostSampleRate.store(sampleRate);
    hostBlockSize.store(maximumBlockSize);
    hostLoad.reset(sampleRate, maximumBlockSize);

    graph.setPlayConfigDetails(2, 2, sampleRate, maximumBlockSize);
    graph.prepareToPlay(sampleRate, maximumBlockSize);
}

void AudioEngine::releaseForHost()
{
    graph.releaseResources();
}

void AudioEngine::processForHost(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi, const HostTransport& transport)
{
    const juce::AudioProcessLoadMeasurer::ScopedTimer timer(hostLoad, buffer.getNumSamples());

    if (transport.bpm.has_value() && *transport.bpm > 0.0
        && std::abs(*transport.bpm - GlobalTempo::get().getBpm()) > 1.0e-4)
        GlobalTempo::get().setBpm(*transport.bpm);

    // Барабаны с транспортом DAW: старт - с ближайшего такта таймлайна, стоп - вместе с DAW
    if (drumsFollowHost.load() && transport.playing != hostWasPlaying)
    {
        if (transport.playing)
        {
            if (drumsArmedByHost || drums->isPlaying())
            {
                const double rate = hostSampleRate.load();
                const double beatSamples = GlobalTempo::get().getBeatSamples(rate > 0.0 ? rate : 48000.0);
                const double beatsPerBar = transport.beatsPerBarNumerator * 4.0 / juce::jmax(1, transport.beatsPerBarDenominator);

                double samplesToBar = 0.0;

                if (transport.ppqPosition.has_value() && beatsPerBar > 0.0)
                {
                    const double intoBar = std::fmod(juce::jmax(0.0, *transport.ppqPosition), beatsPerBar);

                    if (intoBar > 1.0e-3 && beatsPerBar - intoBar > 1.0e-3)
                        samplesToBar = (beatsPerBar - intoBar) * beatSamples;
                }

                drums->setPlaying(false);
                drums->requestStartAt(listener->getNextBlockStart() + (juce::int64) std::llround(samplesToBar));
            }

            drumsArmedByHost = false;
        }
        else
        {
            drumsArmedByHost = drums->isPlaying();
            drums->requestStartAt(-1);
            drums->setPlaying(false);
        }
    }

    hostWasPlaying = transport.playing;

    const juce::ScopedLock lock(graph.getCallbackLock());

    if (graph.isSuspended())
    {
        buffer.clear();
        return;
    }

    graph.processBlock(buffer, midi);
}

int AudioEngine::getRoundTripLatency() const
{
    if (auto* device = deviceManager.getCurrentAudioDevice())
        return device->getInputLatencyInSamples() + device->getOutputLatencyInSamples();

    return 0;
}

//==============================================================================
AudioEngine::~AudioEngine()
{
    stopTimer();

    // Сначала отключаем callback, потом процессор.
    // Граф и узлы удалятся вместе с членами класса.
    if (! pluginMode)
    {
        deviceManager.removeAudioCallback(&player);
        player.setProcessor(nullptr);
    }
}

//==============================================================================
void AudioEngine::createGraph()
{
    graph.clear(UpdateKind::none);

    for (auto& lane : lanes)
        lane.clear();

    graph.setPlayConfigDetails(2, 2, 48000.0, 512);

    audioInputNode = graph.addNode(
        std::make_unique<AudioGraphIOProcessor>(AudioGraphIOProcessor::audioInputNode),
        std::nullopt, UpdateKind::none);

    audioOutputNode = graph.addNode(
        std::make_unique<AudioGraphIOProcessor>(AudioGraphIOProcessor::audioOutputNode),
        std::nullopt, UpdateKind::none);

    recorderInNode  = graph.addNode(recorder.createInputNode(),  std::nullopt, UpdateKind::none);
    recorderOutNode = graph.addNode(recorder.createOutputNode(), std::nullopt, UpdateKind::none);
    stemGuitarNode  = graph.addNode(recorder.createStemNode(Recorder::Stem::guitar), std::nullopt, UpdateKind::none);
    stemLoopNode    = graph.addNode(recorder.createStemNode(Recorder::Stem::loop),   std::nullopt, UpdateKind::none);
    stemDrumsNode   = graph.addNode(recorder.createStemNode(Recorder::Stem::drums),  std::nullopt, UpdateKind::none);

    sampler  = addFixedNode(std::make_unique<InputSampler>(),           samplerNode);
    meterIn  = addFixedNode(std::make_unique<MeterProcessor>("MeterIn"),  meterInNode);
    tuner    = addFixedNode(std::make_unique<TunerProcessor>(),           tunerNode);
    gain     = addFixedNode(std::make_unique<GainProcessor>(),            gainNode);
    master   = addFixedNode(std::make_unique<MasterProcessor>(),          masterNode);
    drums    = addFixedNode(std::make_unique<DrumMachine>(),              drumsNode);
    listener = addFixedNode(std::make_unique<ListenProcessor>(),          listenNode);
    drums->setOnsetSource(listener);
    looper   = addFixedNode(std::make_unique<LooperProcessor>(),          looperNode);
    looper->setClockSource(listener);
    looper->setDrums(drums);
    recorder.setClockSource(listener);
    outputGain = addFixedNode(std::make_unique<GainProcessor>(),          outputGainNode);
    fade     = addFixedNode(std::make_unique<FadeProcessor>(),            fadeNode);
    splitter = addFixedNode(std::make_unique<SplitProcessor>(),           splitNode);
    merger   = addFixedNode(std::make_unique<MergeProcessor>(),           mergeNode);
    meterOut = addFixedNode(std::make_unique<MeterProcessor>("MeterOut"), meterOutNode);

    rebuildConnections();
}

//==============================================================================
void AudioEngine::rebuildConnections()
{
    for (auto& connection : graph.getConnections())
        graph.removeConnection(connection, UpdateKind::none);

    auto connectStereo = [this](juce::AudioProcessorGraph::NodeID from, int fromChannel,
                                juce::AudioProcessorGraph::NodeID to, int toChannel)
    {
        graph.addConnection({ { from, fromChannel },     { to, toChannel } },     UpdateKind::none);
        graph.addConnection({ { from, fromChannel + 1 }, { to, toChannel + 1 } }, UpdateKind::none);
    };

    // Цепочка узлов друг за другом: first -> nodes... ; возвращает последний узел (и его каналы)
    auto chainFrom = [&](juce::AudioProcessorGraph::NodeID from, int fromChannel, const std::vector<Node::Ptr>& nodes)
    {
        for (auto& node : nodes)
        {
            connectStereo(from, fromChannel, node->nodeID, 0);
            from = node->nodeID;
            fromChannel = 0;
        }

        return std::pair<juce::AudioProcessorGraph::NodeID, int> { from, fromChannel };
    };

    std::vector<Node::Ptr> head { samplerNode,      // сэмплер: вместо гитары звучит сэмпл на высоте сыгранной ноты
                                  recorderInNode, listenNode, meterInNode, tunerNode, gainNode };

    std::vector<Node::Ptr> tail { fadeNode,         // глушит только гитару: луп и барабаны не прерываются при смене пресета
                                  stemGuitarNode,   // стемы рекордера: гитара / + луп / + барабаны
                                  looperNode, stemLoopNode, drumsNode, stemDrumsNode,
                                  outputGainNode, meterOutNode, recorderOutNode };

    // Моно-гитара (вход 0) -> оба канала первого узла
    graph.addConnection({ { audioInputNode->nodeID, 0 }, { head.front()->nodeID, 0 } }, UpdateKind::none);
    graph.addConnection({ { audioInputNode->nodeID, 0 }, { head.front()->nodeID, 1 } }, UpdateKind::none);

    const std::vector<Node::Ptr> afterInput(head.begin() + 1, head.end());
    auto end = chainFrom(head.front()->nodeID, 0, afterInput);
    end = chainFrom(end.first, end.second, nodesFor(Lane::main));

    if (split)
    {
        connectStereo(end.first, end.second, splitNode->nodeID, 0);

        // Ветка A: каналы 0-1 Split -> педали -> входы 0-1 Merge (пустая - прямой провод)
        const auto endA = chainFrom(splitNode->nodeID, 0, nodesFor(Lane::pathA));
        connectStereo(endA.first, endA.second, mergeNode->nodeID, 0);

        // Ветка B: каналы 2-3 Split -> ... -> входы 2-3 Merge
        if (pathBMode == PathBMode::blend)
        {
            // Каждая педаль - отдельно от Split, выходы складываются (пустая ветка молчит)
            for (auto& node : nodesFor(Lane::pathB))
            {
                connectStereo(splitNode->nodeID, 2, node->nodeID, 0);
                connectStereo(node->nodeID, 0, mergeNode->nodeID, 2);
            }
        }
        else
        {
            const auto endB = chainFrom(splitNode->nodeID, 2, nodesFor(Lane::pathB));
            connectStereo(endB.first, endB.second, mergeNode->nodeID, 2);
        }

        end = chainFrom(mergeNode->nodeID, 0, nodesFor(Lane::post));
    }

    connectStereo(end.first, end.second, masterNode->nodeID, 0);

    end = chainFrom(masterNode->nodeID, 0, tail);
    connectStereo(end.first, end.second, audioOutputNode->nodeID, 0);

    // Одна синхронная пересборка вместо пересборки на каждое соединение
    graph.rebuild();
}

//==============================================================================
// Перестройка графа без щелчков
void AudioEngine::requestTopologyUpdate()
{
    topologyDirty = true;

    if (topologyState != TopologyState::idle)
        return; // изменение подхватит текущий цикл

    fade->fadeOut();
    topologyState = TopologyState::fadingOut;
    stateStartMs  = juce::Time::getMillisecondCounterHiRes();
    startTimer(5);
}

void AudioEngine::applyTopology()
{
    topologyDirty = false;
    rebuildConnections();

    blockCountAtSwap = fade->getBlockCount();
    stateStartMs     = juce::Time::getMillisecondCounterHiRes();
    topologyState    = TopologyState::waitingForSwap;
}

void AudioEngine::timerCallback()
{
    const double elapsedMs = juce::Time::getMillisecondCounterHiRes() - stateStartMs;

    switch (topologyState)
    {
        case TopologyState::fadingOut:
            if (fade->isSilent() || elapsedMs > topologyTimeoutMs)
                applyTopology();
            break;

        case TopologyState::waitingForSwap:
            // Пока ждали, пришли новые изменения - звук ещё заглушён, применяем сразу
            if (topologyDirty)
            {
                applyTopology();
                break;
            }

            if (fade->getBlockCount() - blockCountAtSwap >= blocksToWaitAfterSwap
                || elapsedMs > topologyTimeoutMs)
            {
                fade->fadeIn();
                retiredNodes.clear();
                topologyState = TopologyState::idle;
                stopTimer();
            }
            break;

        case TopologyState::idle:
            stopTimer();
            break;
    }
}

//==============================================================================
// Педалборд
EffectBase* AudioEngine::getEffect(int index, Lane lane) const noexcept
{
    const auto& nodes = nodesFor(lane);

    if (! juce::isPositiveAndBelow(index, (int) nodes.size()))
        return nullptr;

    return static_cast<EffectBase*>(nodes[(size_t) index]->getProcessor());
}

int AudioEngine::indexOf(const EffectBase* effect, Lane lane) const noexcept
{
    const auto& nodes = nodesFor(lane);

    for (size_t i = 0; i < nodes.size(); ++i)
        if (nodes[i]->getProcessor() == effect)
            return (int) i;

    return -1;
}

bool AudioEngine::locate(const EffectBase* effect, Lane& lane, int& index) const noexcept
{
    for (auto candidate : allLanes)
    {
        if (const int i = indexOf(effect, candidate); i >= 0)
        {
            lane  = candidate;
            index = i;
            return true;
        }
    }

    return false;
}

std::vector<EffectBase*> AudioEngine::getAllEffects() const
{
    std::vector<EffectBase*> effects;

    for (auto lane : allLanes)
        for (auto& node : nodesFor(lane))
            effects.push_back(static_cast<EffectBase*>(node->getProcessor()));

    return effects;
}

std::vector<EffectBase*> AudioEngine::getSceneParticipants() const
{
    auto effects = getAllEffects();
    effects.push_back(splitter);
    effects.push_back(merger);
    effects.push_back(master);
    return effects;
}

bool AudioEngine::canPlace(const juce::String& typeId, Lane lane) const
{
    if (lane != Lane::main && ! split)
        return false;

    // Sub 808 и подобные дают только свой звук: в последовательной цепочке они заглушили бы гитару
    if (EffectRegistry::isParallelOnly(typeId))
        return lane == Lane::pathA || lane == Lane::pathB;

    return true;
}

void AudioEngine::updateBlendFlags()
{
    for (auto lane : allLanes)
        for (auto& node : nodesFor(lane))
            static_cast<EffectBase*>(node->getProcessor())
                ->setParallelBranch(lane == Lane::pathB && pathBMode == PathBMode::blend);
}

EffectBase* AudioEngine::insertEffect(const juce::String& typeId, int index, Lane lane)
{
    auto& nodes = nodesFor(lane);

    if ((int) nodes.size() >= maxEffects || ! canPlace(typeId, lane))
        return nullptr;

    auto effect = EffectRegistry::create(typeId);

    if (effect == nullptr)
    {
        juce::Logger::writeToLog("Unknown effect type: " + typeId);
        return nullptr;
    }

    effect->setParallelBranch(lane == Lane::pathB && pathBMode == PathBMode::blend);

    // Новая педаль в пресете со сценами: во всех сценах одинаковая (копия текущих значений)
    effect->loadState(effect->saveState(), activeScene);

    auto* raw  = effect.get();
    auto  node = graph.addNode(std::move(effect), std::nullopt, UpdateKind::none);

    if (node == nullptr)
        return nullptr;

    if (index < 0 || index > (int) nodes.size())
        index = (int) nodes.size();

    nodes.insert(nodes.begin() + index, node);
    requestTopologyUpdate();

    return raw;
}

void AudioEngine::removeEffect(int index, Lane lane)
{
    auto& nodes = nodesFor(lane);

    if (! juce::isPositiveAndBelow(index, (int) nodes.size()))
        return;

    const auto node = nodes[(size_t) index];
    nodes.erase(nodes.begin() + index);

    // Узел держим до конца перестройки: аудиопоток может ещё доигрывать старый граф
    graph.removeNode(node->nodeID, UpdateKind::none);
    retiredNodes.push_back(node);

    requestTopologyUpdate();
}

void AudioEngine::moveEffect(int fromIndex, int toIndex, Lane lane)
{
    auto& nodes = nodesFor(lane);
    const int size = (int) nodes.size();

    if (! juce::isPositiveAndBelow(fromIndex, size))
        return;

    toIndex = juce::jlimit(0, size - 1, toIndex);

    if (fromIndex == toIndex)
        return;

    const auto first = nodes.begin();

    if (fromIndex < toIndex)
        std::rotate(first + fromIndex, first + fromIndex + 1, first + toIndex + 1);
    else
        std::rotate(first + toIndex, first + fromIndex, first + fromIndex + 1);

    requestTopologyUpdate();
}

bool AudioEngine::moveEffectToLane(Lane from, int fromIndex, Lane to, int toIndex)
{
    if (from == to)
    {
        moveEffect(fromIndex, toIndex < 0 ? getNumEffects(from) - 1 : toIndex, from);
        return true;
    }

    auto& source = nodesFor(from);
    auto& target = nodesFor(to);

    if (! juce::isPositiveAndBelow(fromIndex, (int) source.size()) || (int) target.size() >= maxEffects)
        return false;

    auto node = source[(size_t) fromIndex];

    if (! canPlace(static_cast<EffectBase*>(node->getProcessor())->getTypeId(), to))
        return false;

    source.erase(source.begin() + fromIndex);

    if (toIndex < 0 || toIndex > (int) target.size())
        toIndex = (int) target.size();

    target.insert(target.begin() + toIndex, node);
    updateBlendFlags();
    requestTopologyUpdate();
    return true;
}

void AudioEngine::clearEffects()
{
    bool any = false;

    for (auto& nodes : lanes)
    {
        for (auto& node : nodes)
        {
            graph.removeNode(node->nodeID, UpdateKind::none);
            retiredNodes.push_back(node);
            any = true;
        }

        nodes.clear();
    }

    if (any)
        requestTopologyUpdate();
}

void AudioEngine::createDefaultRack()
{
    clearEffects();

    activeScene = 0;
    sceneNames.fill({});

    split = false;
    pathBMode = PathBMode::serial;

    for (auto* processor : { static_cast<EffectBase*>(master), static_cast<EffectBase*>(splitter), static_cast<EffectBase*>(merger) })
    {
        resetToDefaults(*processor);
        processor->clearScenes();
        processor->loadState(processor->saveState(), 0);
    }

    insertEffect(NoiseGateProcessor::typeId);
    insertEffect(DistortionProcessor::typeId);
    insertEffect(CabinetProcessor::typeId);

    requestTopologyUpdate();
}

//==============================================================================
// Деление сигнала
void AudioEngine::setSplit(bool shouldSplit)
{
    if (shouldSplit == split)
        return;

    if (shouldSplit)
    {
        // Чистое деление: Y, ветки по 0 dB во всех сценах
        for (auto* processor : { static_cast<EffectBase*>(splitter), static_cast<EffectBase*>(merger) })
        {
            resetToDefaults(*processor);
            processor->clearScenes();
            processor->loadState(processor->saveState(), activeScene);
        }

        split = true;
    }
    else
    {
        auto& main = nodesFor(Lane::main);

        for (auto lane : { Lane::pathA, Lane::pathB, Lane::post })
        {
            for (auto& node : nodesFor(lane))
            {
                const auto typeId = static_cast<EffectBase*>(node->getProcessor())->getTypeId();

                // Без ветки педаль только со своим звуком заглушила бы гитару
                if (EffectRegistry::isParallelOnly(typeId) || (int) main.size() >= maxEffects)
                {
                    graph.removeNode(node->nodeID, UpdateKind::none);
                    retiredNodes.push_back(node);
                }
                else
                {
                    main.push_back(node);
                }
            }

            nodesFor(lane).clear();
        }

        split = false;
        pathBMode = PathBMode::serial;
    }

    updateBlendFlags();
    requestTopologyUpdate();
}

// Граница двух соседних рядов: first + second = одна последовательность, первые index - в first
bool AudioEngine::moveBoundary(Lane first, Lane second, int index)
{
    if (! split)
        return false;

    auto& a = nodesFor(first);
    auto& b = nodesFor(second);

    std::vector<Node::Ptr> combined(a);
    combined.insert(combined.end(), b.begin(), b.end());

    index = juce::jlimit(0, (int) combined.size(), index);

    if (index == (int) a.size())
        return true;

    // Педали только со своим звуком не могут уйти из ветки
    for (int i = 0; i < (int) combined.size(); ++i)
    {
        const auto lane = i < index ? first : second;
        const auto typeId = static_cast<EffectBase*>(combined[(size_t) i]->getProcessor())->getTypeId();

        if (! canPlace(typeId, lane) || (i < index ? index : (int) combined.size() - index) > maxEffects)
            return false;
    }

    a.assign(combined.begin(), combined.begin() + index);
    b.assign(combined.begin() + index, combined.end());

    updateBlendFlags();
    requestTopologyUpdate();
    return true;
}

bool AudioEngine::setSplitPosition(int splitIndex)
{
    return moveBoundary(Lane::main, Lane::pathA, splitIndex);
}

bool AudioEngine::setMergePosition(int pathALength)
{
    return moveBoundary(Lane::pathA, Lane::post, pathALength);
}

void AudioEngine::setPathBMode(PathBMode mode)
{
    if (mode == pathBMode || ! split)
        return;

    pathBMode = mode;
    updateBlendFlags();
    requestTopologyUpdate();
}

//==============================================================================
void AudioEngine::resetToDefaults(EffectBase& effect)
{
    for (auto* parameter : effect.getParameters())
        parameter->setValueNotifyingHost(parameter->getDefaultValue());
}

std::unique_ptr<juce::XmlElement> AudioEngine::createRackState(bool canonical) const
{
    auto xml = std::make_unique<juce::XmlElement>(rackTag);

    xml->setAttribute(versionAttr, rackStateVersion);

    const auto form = canonical ? EffectBase::StateForm::canonical : EffectBase::StateForm::normal;

    if (canonical)
        xml->setAttribute(formAttr, "canonical");
    else if (activeScene != 0)
        xml->setAttribute(sceneAttr, activeScene);

    for (auto lane : allLanes)
    {
        for (int i = 0; i < getNumEffects(lane); ++i)
        {
            auto* effect = getEffect(i, lane);
            auto* child  = xml->createNewChildElement(effectTag);

            child->setAttribute(typeAttr, effect->getTypeId());

            if (lane != Lane::main)
                child->setAttribute(laneAttr, laneName(lane));

            if (auto state = effect->saveState(form).createXml())
                child->addChildElement(state.release());
        }
    }

    if (split)
    {
        auto* route = xml->createNewChildElement(routeTag);
        route->setAttribute(pathBAttr, pathBMode == PathBMode::blend ? "blend" : "serial");

        if (auto state = splitter->saveState(form).createXml())
            route->createNewChildElement(splitTag)->addChildElement(state.release());

        if (auto state = merger->saveState(form).createXml())
            route->createNewChildElement(mergeTag)->addChildElement(state.release());
    }

    if (auto state = master->saveState(form).createXml())
        xml->createNewChildElement(masterTag)->addChildElement(state.release());

    bool anyName = false;

    for (const auto& name : sceneNames)
        anyName = anyName || name.isNotEmpty();

    if (anyName)
    {
        auto* scenes = xml->createNewChildElement(scenesTag);

        for (int scene = 0; scene < numScenes; ++scene)
        {
            if (sceneNames[(size_t) scene].isEmpty())
                continue;

            auto* child = scenes->createNewChildElement(sceneTag);
            child->setAttribute(indexAttr, scene);
            child->setAttribute(nameAttr, sceneNames[(size_t) scene]);
        }
    }

    return xml;
}

std::unique_ptr<juce::XmlElement> AudioEngine::upgradeRackState(const juce::XmlElement& xml)
{
    auto upgraded = std::make_unique<juce::XmlElement>(xml);

    if (! xml.hasTagName(rackTag) || xml.getIntAttribute(versionAttr, 1) >= rackStateVersion)
        return upgraded;

    // Снапшот B был активен -> сцена 2 (старый <SNAPSHOT> педали прочтёт loadState)
    if (upgraded->getStringAttribute(snapshotAttr) == "B")
        upgraded->setAttribute(sceneAttr, 1);

    upgraded->removeAttribute(snapshotAttr);

    // Дорожка parallel (и parallelOnly-педали без дорожки в совсем старых) -> ветка B / Blend
    bool anyParallel = false;

    for (auto* child : upgraded->getChildWithTagNameIterator(effectTag))
        anyParallel = anyParallel || child->getStringAttribute(laneAttr) == "parallel"
                                  || EffectRegistry::isParallelOnly(child->getStringAttribute(typeAttr));

    if (anyParallel)
    {
        for (auto* child : upgraded->getChildWithTagNameIterator(effectTag))
        {
            const bool parallel = child->getStringAttribute(laneAttr) == "parallel"
                               || EffectRegistry::isParallelOnly(child->getStringAttribute(typeAttr));
            child->setAttribute(laneAttr, parallel ? "b" : "a");
        }

        // Split Y и Merge 0 dB по умолчанию: A + B = основная цепочка + параллель, как было.
        // Route - перед Master, как в createRackState
        auto route = std::make_unique<juce::XmlElement>(routeTag);
        route->setAttribute(pathBAttr, "blend");

        int masterIndex = -1;

        for (int i = 0; i < upgraded->getNumChildElements(); ++i)
            if (upgraded->getChildElement(i)->hasTagName(masterTag))
                masterIndex = i;

        upgraded->insertChildElement(route.release(), masterIndex);
    }

    upgraded->setAttribute(versionAttr, rackStateVersion);
    return upgraded;
}

bool AudioEngine::restoreRackState(const juce::XmlElement& sourceXml)
{
    if (! sourceXml.hasTagName(rackTag))
        return false;

    const auto xml = upgradeRackState(sourceXml);
    const int scene = juce::jlimit(0, numScenes - 1, xml->getIntAttribute(sceneAttr, 0));

    clearEffects();

    activeScene = scene;

    auto* route = xml->getChildByName(routeTag);
    split = route != nullptr;
    pathBMode = route != nullptr && route->getStringAttribute(pathBAttr) == "blend" ? PathBMode::blend : PathBMode::serial;

    for (auto* child : xml->getChildWithTagNameIterator(effectTag))
    {
        const auto typeId = child->getStringAttribute(typeAttr);
        auto* effect = insertEffect(typeId, -1, laneFromName(child->getStringAttribute(laneAttr)));

        if (effect == nullptr)
            continue;

        if (auto* state = child->getFirstChildElement())
            effect->loadState(juce::ValueTree::fromXml(*state), scene);
    }

    auto loadOrReset = [scene](EffectBase& processor, const juce::XmlElement* holder)
    {
        if (holder != nullptr && holder->getFirstChildElement() != nullptr)
        {
            processor.loadState(juce::ValueTree::fromXml(*holder->getFirstChildElement()), scene);
        }
        else
        {
            resetToDefaults(processor);
            processor.clearScenes();
            processor.loadState(processor.saveState(), scene);
        }
    };

    // Пресеты до v.0.1.0 не знали про мастер - для них настройки по умолчанию
    loadOrReset(*master,   xml->getChildByName(masterTag));
    loadOrReset(*splitter, route != nullptr ? route->getChildByName(splitTag) : nullptr);
    loadOrReset(*merger,   route != nullptr ? route->getChildByName(mergeTag) : nullptr);

    sceneNames.fill({});

    if (auto* scenes = xml->getChildByName(scenesTag))
        for (auto* child : scenes->getChildWithTagNameIterator(sceneTag))
            if (const int index = child->getIntAttribute(indexAttr, -1); juce::isPositiveAndBelow(index, numScenes))
                sceneNames[(size_t) index] = child->getStringAttribute(nameAttr).substring(0, 24);

    updateBlendFlags();
    requestTopologyUpdate();
    return true;
}

AudioEngine::ApplyResult AudioEngine::applyRackState(const juce::XmlElement& sourceXml)
{
    if (! sourceXml.hasTagName(rackTag))
        return ApplyResult::failed;

    const auto xml = upgradeRackState(sourceXml);
    const int scene = juce::jlimit(0, numScenes - 1, xml->getIntAttribute(sceneAttr, 0));

    auto* route = xml->getChildByName(routeTag);
    const auto mode = route != nullptr && route->getStringAttribute(pathBAttr) == "blend" ? PathBMode::blend : PathBMode::serial;

    // Совпадает ли маршрут: деление, режим B и те же типы в том же порядке в каждом ряду
    std::vector<std::pair<EffectBase*, const juce::XmlElement*>> targets;
    std::array<int, numLanes> counts {};
    bool sameChain = (route != nullptr) == split && (! split || mode == pathBMode);

    for (auto* child : xml->getChildWithTagNameIterator(effectTag))
    {
        if (! sameChain)
            break;

        const auto typeId = child->getStringAttribute(typeAttr);
        const auto lane   = laneFromName(child->getStringAttribute(laneAttr));
        auto* effect = getEffect(counts[(size_t) lane]++, lane);

        if (effect == nullptr || effect->getTypeId() != typeId)
            sameChain = false;
        else
            targets.emplace_back(effect, child->getFirstChildElement());
    }

    for (auto lane : allLanes)
        sameChain = sameChain && counts[(size_t) lane] == getNumEffects(lane);

    if (! sameChain)
        return restoreRackState(*xml) ? ApplyResult::rebuilt : ApplyResult::failed;

    // Загружаем только изменившиеся педали: у остальных не трогаем ни звук, ни IR
    auto loadIfChanged = [scene](EffectBase& effect, const juce::XmlElement* state)
    {
        if (state == nullptr)
        {
            resetToDefaults(effect);
            effect.clearScenes();
            effect.loadState(effect.saveState(), scene);
            return;
        }

        const auto current = effect.saveState().createXml();

        if (current == nullptr || effect.getLiveScene() != scene || ! current->isEquivalentTo(state, false))
            effect.loadState(juce::ValueTree::fromXml(*state), scene);
    };

    for (const auto& [effect, state] : targets)
        if (state != nullptr)
            loadIfChanged(*effect, state);

    auto firstChildOf = [](const juce::XmlElement* holder) -> const juce::XmlElement*
    {
        return holder != nullptr ? holder->getFirstChildElement() : nullptr;
    };

    loadIfChanged(*master, firstChildOf(xml->getChildByName(masterTag)));

    if (route != nullptr)
    {
        loadIfChanged(*splitter, firstChildOf(route->getChildByName(splitTag)));
        loadIfChanged(*merger,   firstChildOf(route->getChildByName(mergeTag)));
    }

    activeScene = scene;

    sceneNames.fill({});

    if (auto* scenes = xml->getChildByName(scenesTag))
        for (auto* child : scenes->getChildWithTagNameIterator(sceneTag))
            if (const int index = child->getIntAttribute(indexAttr, -1); juce::isPositiveAndBelow(index, numScenes))
                sceneNames[(size_t) index] = child->getStringAttribute(nameAttr).substring(0, 24);

    return ApplyResult::inPlace;
}

//==============================================================================
// Сцены
void AudioEngine::selectScene(int scene)
{
    scene = juce::jlimit(0, numScenes - 1, scene);

    if (scene == activeScene)
        return;

    for (auto* effect : getSceneParticipants())
        effect->selectScene(scene);

    activeScene = scene;
}

void AudioEngine::copySceneTo(int target)
{
    if (! juce::isPositiveAndBelow(target, numScenes) || target == activeScene)
        return;

    for (auto* effect : getSceneParticipants())
        effect->copyLiveToScene(target);
}

bool AudioEngine::sceneHasValues(int scene) const
{
    if (scene == activeScene)
        return true;

    for (auto* effect : getSceneParticipants())
        if (effect->getSceneValues(scene).has_value())
            return true;

    return false;
}

bool AudioEngine::hasScenes() const
{
    for (auto* effect : getSceneParticipants())
        if (effect->hasScenes())
            return true;

    return false;
}

juce::String AudioEngine::getSceneName(int scene) const
{
    if (! juce::isPositiveAndBelow(scene, numScenes))
        return {};

    return sceneNames[(size_t) scene].isNotEmpty() ? sceneNames[(size_t) scene]
                                                   : "Scene " + juce::String(scene + 1);
}

void AudioEngine::setSceneName(int scene, const juce::String& name)
{
    if (juce::isPositiveAndBelow(scene, numScenes))
        sceneNames[(size_t) scene] = name.trim().substring(0, 24);
}

//==============================================================================
// Входной и выходной gain
void AudioEngine::setInputGainDb(float db)
{
    inputGainDb = db;
    gain->setGain(juce::Decibels::decibelsToGain(db, -60.0f));
}

void AudioEngine::setOutputGainDb(float db)
{
    outputGainDb = db;
    outputGain->setGain(juce::Decibels::decibelsToGain(db, -60.0f));
}

//==============================================================================
// Индикаторы
float AudioEngine::getAndResetInputPeak()
{
    return meterIn->getAndResetPeak();
}

float AudioEngine::getAndResetOutputPeak()
{
    return meterOut->getAndResetPeak();
}

//==============================================================================
void AudioEngine::selectAsioDevice()
{
    juce::String asioTypeName;

    for (auto* type : deviceManager.getAvailableDeviceTypes())
    {
        auto typeName = type->getTypeName();

        if (typeName.containsIgnoreCase("ASIO"))
        {
            asioTypeName = typeName;
            break;
        }
    }

    if (asioTypeName.isEmpty())
    {
        juce::Logger::writeToLog("No ASIO support found.");
        return;
    }

    juce::Logger::writeToLog("Switching to: " + asioTypeName);

    deviceManager.setCurrentAudioDeviceType(asioTypeName, true);

    auto* currentType = deviceManager.getCurrentDeviceTypeObject();

    if (currentType == nullptr)
        return;

    auto devices = currentType->getDeviceNames();

    juce::String preferredDevice;

    for (auto& dev : devices)
        if (dev.containsIgnoreCase("ASIO4ALL"))
            preferredDevice = dev;

    if (preferredDevice.isEmpty() && ! devices.isEmpty())
        preferredDevice = devices[0];

    if (preferredDevice.isEmpty())
        return;

    juce::Logger::writeToLog("Selected: " + preferredDevice);

    juce::AudioDeviceManager::AudioDeviceSetup setup;
    deviceManager.getAudioDeviceSetup(setup);

    setup.inputDeviceName  = preferredDevice;
    setup.outputDeviceName = preferredDevice;

    setup.sampleRate = 48000.0;
    setup.bufferSize = 128;

    setup.useDefaultInputChannels  = true;
    setup.useDefaultOutputChannels = true;

    auto result = deviceManager.setAudioDeviceSetup(setup, true);

    if (result.isNotEmpty())
    {
        juce::Logger::writeToLog("Setup error: " + result);
        lastDeviceError = preferredDevice + ": " + result;
    }
}

//==============================================================================
void AudioEngine::printCurrentDevice()
{
    auto* device = deviceManager.getCurrentAudioDevice();

    if (device == nullptr)
        return;

    juce::Logger::writeToLog("ACTIVE DEVICE: " + device->getName()
        + " | " + device->getTypeName()
        + " | " + juce::String(device->getCurrentSampleRate()) + " Hz"
        + " | " + juce::String(device->getCurrentBufferSizeSamples()) + " samples");
}

//==============================================================================
juce::String AudioEngine::getDeviceDescription() const
{
    if (pluginMode)
    {
        const double rate = hostSampleRate.load();

        if (rate <= 0.0)
            return "VST3 plugin  |  waiting for the host";

        return "VST3 plugin  |  " + juce::String(rate, 0) + " Hz  |  "
             + juce::String(hostBlockSize.load()) + " samples  |  "
             + juce::String(juce::roundToInt(GlobalTempo::get().getBpm())) + " BPM from the host";
    }

    auto* device = deviceManager.getCurrentAudioDevice();

    if (device == nullptr)
        return "No audio device";

    const double sampleRate = device->getCurrentSampleRate();

    juce::String text = device->getTypeName() + ": " + device->getName()
                      + "  |  " + juce::String(sampleRate, 0) + " Hz"
                      + "  |  " + juce::String(device->getCurrentBufferSizeSamples()) + " samples";

    if (sampleRate > 0.0)
    {
        const double latencySamples = device->getInputLatencyInSamples()
                                    + device->getOutputLatencyInSamples();

        text += "  |  ~" + juce::String(latencySamples * 1000.0 / sampleRate, 1) + " ms";
    }

    return text;
}

