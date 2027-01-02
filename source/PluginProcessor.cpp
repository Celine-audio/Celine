#include "PluginProcessor.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <CelineEngine/Components/Finite.h>
#include "PluginEditor.h"
#include "Schematic/ExampleSchematics.h"
#include "Schematic/ModelLibrary.h"
#include "PresetLibrary.h"
#include "dsp/CabinetIrLoader.h"

//==============================================================================
PluginProcessor::PluginProcessor()
     : AudioProcessor (BusesProperties()
                     #if ! JucePlugin_IsMidiEffect
                      #if ! JucePlugin_IsSynth
                       .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                      #endif
                       .withOutput ("Output", juce::AudioChannelSet::stereo(), true)
                     #endif
                       ),
    apvts (*this, nullptr, "PARAMETERS", createParameterLayout())
{
    bypassParameter = dynamic_cast<juce::AudioParameterBool*> (apvts.getParameter ("bypass"));
    jassert (bypassParameter != nullptr);

    channelModeParameter = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter ("channels"));
    jassert (channelModeParameter != nullptr);

    // Parameter values processBlock reads, resolved here so the audio thread never builds
    // an id.
    bypassValue = apvts.getRawParameterValue ("bypass");
    inputGainValue = apvts.getRawParameterValue ("input");
    outputGainValue = apvts.getRawParameterValue ("output");

    jassert (bypassValue != nullptr && inputGainValue != nullptr && outputGainValue != nullptr);

    for (int i = 0; i < maxLiveControls; ++i)
    {
        controlValues[(size_t) i] = apvts.getRawParameterValue (getControlParameterId (i));
        jassert (controlValues[(size_t) i] != nullptr);
    }

    // The user's models, from beside the preset folder's settings, before any sheet that
    // might name one is read. Once per process: a second instance finds it already open.
    SchematicModel::ModelLibrary::instance().useFile (
        SchematicModel::ModelLibrary::fileBeside (PresetLibrary().getSettingsFile()));

    SchematicModel::Examples::load (schematic, SchematicModel::Examples::defaultIndex);

    // Build now, so an editor opened before playback finds a circuit.
    rebuild();
}

juce::AudioProcessorValueTreeState::ParameterLayout PluginProcessor::createParameterLayout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;

    // Input gain: one volt of circuit voltage per unit of full scale, so a 0 dBFS sine is
    // 1 V peak on the input net.
    params.push_back (std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "input", 1 },
        "Input (dB)",
        juce::NormalisableRange<float> (-40.0f, 40.0f, 0.1f),
        0.0f));

    // A fixed pool of knob parameters; the drawn controls map onto it in order.
    for (int i = 0; i < maxLiveControls; ++i)
    {
        params.push_back (std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID { getControlParameterId (i), 1 },
            "Knob " + juce::String (i + 1),
            juce::NormalisableRange<float> (0.0f, 1.0f, 0.001f),
            0.5f));
    }

    params.push_back (std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "output", 1 },
        "Output (dB)",
        juce::NormalisableRange<float> (-40.0f, 40.0f, 0.1f),
        0.0f));

    params.push_back (std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID { "bypass", 1 },
        "Bypass",
        false));

    // Stereo runs one circuit per channel; the mono modes run one and copy its output.
    params.push_back (std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID { "channels", 1 },
        "Channels",
        juce::StringArray { "Stereo", "Mono L", "Mono R", "Mono L+R" },
        0));

    return { params.begin(), params.end() };
}

PluginProcessor::~PluginProcessor()
{
}

//==============================================================================
juce::String PluginProcessor::getBuildVersion()
{
    // From the VERSION file, via CMake.
    return VERSION;
}

int PluginProcessor::compareVersions (const juce::String& a, const juce::String& b)
{
    const auto left = juce::StringArray::fromTokens (a, ".", "");
    const auto right = juce::StringArray::fromTokens (b, ".", "");

    for (int i = 0; i < juce::jmax (left.size(), right.size()); ++i)
    {
        // Missing components count as zero; getIntValue() stops at the first non-digit, so
        // "3-rc1" reads as 3.
        const int l = i < left.size() ? left[i].trim().getIntValue() : 0;
        const int r = i < right.size() ? right[i].trim().getIntValue() : 0;

        if (l != r)
            return l < r ? -1 : 1;
    }

    return 0;
}

//==============================================================================
const juce::String PluginProcessor::getName() const
{
    // fromUTF8: String(const char*) would read the name as ASCII and mangle the "é".
    return juce::String::fromUTF8 (JucePlugin_Name);
}

bool PluginProcessor::acceptsMidi() const
{
   #if JucePlugin_WantsMidiInput
    return true;
   #else
    return false;
   #endif
}

bool PluginProcessor::producesMidi() const
{
   #if JucePlugin_ProducesMidiOutput
    return true;
   #else
    return false;
   #endif
}

bool PluginProcessor::isMidiEffect() const
{
   #if JucePlugin_IsMidiEffect
    return true;
   #else
    return false;
   #endif
}

double PluginProcessor::getTailLengthSeconds() const
{
    if (! audioEngineEnabled.load (std::memory_order_relaxed)
        || ! cabinetActive.load (std::memory_order_acquire))
        return 0.0;

    const auto rate = atomicSampleRate.load (std::memory_order_relaxed);
    const auto length = cabinetLength.load (std::memory_order_relaxed);
    return rate > 0.0 && length > 0 ? static_cast<double> (length) / rate : 0.0;
}

int PluginProcessor::getNumPrograms()
{
    return 1;   // NB: some hosts don't cope very well if you tell them there are 0 programs,
                // so this should be at least 1, even if you're not really implementing programs.
}

int PluginProcessor::getCurrentProgram()
{
    return 0;
}

void PluginProcessor::setCurrentProgram (int index)
{
    juce::ignoreUnused (index);
}

const juce::String PluginProcessor::getProgramName (int index)
{
    juce::ignoreUnused (index);

    // Named: VST3 validation fails a plugin whose only program has no name.
    return "Default";
}

void PluginProcessor::changeProgramName (int index, const juce::String& newName)
{
    juce::ignoreUnused (index, newName);
}

// ==============================================================================
// Building and swapping
// ==============================================================================

SchematicModel::BuildResult PluginProcessor::rebuild()
{
    int pendingLatency = -1;
    SchematicModel::BuildResult result;
    {
        const std::scoped_lock docLock (documentLock);
        result = rebuildAtLocked (oversamplingFactor, nullptr, pendingLatency);
    }

    if (pendingLatency >= 0)
        setLatencySamples (pendingLatency);

    return result;
}

PluginProcessor::PreparedOversampler PluginProcessor::makeOversampler (int factor) const
{
    PreparedOversampler prepared;
    prepared.channels = static_cast<size_t> (juce::jlimit (1, 2, getTotalNumOutputChannels()));
    prepared.maxBlockSize = juce::jmax (1, preparedBlockSize);

    if (factor > 1)
    {
        // Polyphase IIR halfbands: much cheaper than FIR; the phase shift doesn't matter here.
        const auto stages = static_cast<size_t> (juce::findHighestSetBit (static_cast<juce::uint32> (factor)));

        prepared.filters = std::make_unique<juce::dsp::Oversampling<float>> (
            prepared.channels, stages, juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR, true, false);

        prepared.filters->initProcessing (static_cast<size_t> (prepared.maxBlockSize));
        prepared.filters->reset();

        prepared.latency = juce::roundToInt (prepared.filters->getLatencyInSamples());
    }

    return prepared;
}

void PluginProcessor::installOversamplerNowLocked (PreparedOversampler& fresh, int factor, int& latencyOut)
{
    // Swapped under the lock so the audio thread never uses a destroyed oversampler. The
    // old one is freed with `fresh`, off-lock.
    {
        const juce::SpinLock::ScopedLockType lock (circuitLock);

        // A circuit fading out on the shared filters keeps them until its fade ends.
        if (fadeOutRemaining > 0 && ! fadingOwnOversampler)
        {
            fadingOversampler = std::move (oversampler);
            fadingOversamplerChannels = oversamplerChannels;
            fadingOversamplerMaxBlockSize = oversamplerMaxBlockSize;
            fadingOwnOversampler = true;
        }

        fresh.filters.swap (oversampler);
        oversamplerChannels = fresh.channels;
        oversamplerMaxBlockSize = fresh.maxBlockSize;
    }

    oversamplingFactor = factor;

    // Published after documentLock is released; zero latency while audio engine is disabled.
    currentLatency.store (fresh.latency, std::memory_order_relaxed);
    latencyOut = audioEngineEnabled.load (std::memory_order_relaxed) ? fresh.latency : 0;
}

void PluginProcessor::setAudioEngineEnabledLocked (bool enabled, int& latencyOut)
{
    const bool wasEnabled = audioEngineEnabled.exchange (enabled, std::memory_order_relaxed);
    if (wasEnabled == enabled)
        return;

    if (! enabled)
    {
        std::vector<std::unique_ptr<Circuit>> staleLive, staleFading;
        std::unique_ptr<juce::dsp::Oversampling<float>> staleFilters;

        {
            const juce::SpinLock::ScopedLockType lock (circuitLock);
            staleLive.swap (circuits);
            staleFading.swap (fadingCircuits);
            staleFilters.swap (fadingOversampler);
            fadingOwnOversampler = false;
            fadeOutRemaining = 0;
            fadeInRemaining = 0;

            for (auto& trace : scopeTraces)
                trace.live.store (false, std::memory_order_relaxed);
            inspectedLive.store (false, std::memory_order_release);
        }

        cabinet.requestClearHistory();
        resetDspOnNextBlock.store (true, std::memory_order_release);
        latencyOut = 0;
    }
    else
    {
        cabinet.requestClearHistory();
        resetDspOnNextBlock.store (true, std::memory_order_release);
        latencyOut = currentLatency.load (std::memory_order_relaxed);
    }
}

void PluginProcessor::setAudioEngineEnabled (bool enabled)
{
    int pendingLatency = -1;
    {
        const std::scoped_lock docLock (documentLock);
        setAudioEngineEnabledLocked (enabled, pendingLatency);
    }

    if (pendingLatency >= 0)
        setLatencySamples (pendingLatency);
}

void PluginProcessor::cancelRebuildFade()
{
    std::vector<std::unique_ptr<Circuit>> stale;
    std::unique_ptr<juce::dsp::Oversampling<float>> staleFilters;

    {
        const juce::SpinLock::ScopedLockType lock (circuitLock);
        stale.swap (fadingCircuits);
        staleFilters.swap (fadingOversampler);
        fadingOwnOversampler = false;
        fadeOutRemaining = 0;
        fadeInRemaining = 0;
    }
}

void PluginProcessor::rebuildFallbackFromBuiltLocked()
{
    if (! builtSchematic.isValid() || ! audioEngineEnabled.load (std::memory_order_relaxed))
        return;

    SchematicModel::Schematic previous;
    previous.restoreFromValueTree (builtSchematic);

    const auto channelCount = juce::jmax (1, getTotalNumOutputChannels());
    const double rate = currentSampleRate * oversamplingFactor;
    auto rebuilt = SchematicModel::buildCircuits (previous, rate, channelCount);

    if (! rebuilt.isValid())
        return;

    if (rebuilt.controls.size() > static_cast<size_t> (maxLiveControls))
    {
        for (auto& circuit : rebuilt.circuits)
        {
            for (size_t i = static_cast<size_t> (maxLiveControls); i < rebuilt.controls.size(); ++i)
                if (const auto* part = previous.findElement (rebuilt.controls[i].primaryElementId()))
                    rebuilt.controls[i].apply (*circuit, part->getControlPosition());

            circuit->reset();
        }
    }

    auto incomingControls = rebuilt.controls;
    auto incomingProbes = rebuilt.probes;
    auto incomingCurrentProbes = rebuilt.currentProbes;
    std::vector<std::unique_ptr<Circuit>> outgoingCircuits;

    {
        const juce::SpinLock::ScopedLockType lock (circuitLock);
        outgoingCircuits.swap (circuits);
        circuits.swap (rebuilt.circuits);
        controls.swap (incomingControls);
        probes.swap (incomingProbes);
        currentProbes.swap (incomingCurrentProbes);
        prepareScopesLocked (rate);
    }

    messageControls = rebuilt.controls;
}

SchematicModel::BuildResult PluginProcessor::rebuildAtLocked (int factor, PreparedOversampler* fresh, int& latencyOut)
{
    const auto channelCount = juce::jmax (1, getTotalNumOutputChannels());

    // The expensive work (stamping, factorising, bias solve) happens here, off-lock, with
    // the old circuit still running. The circuit runs at the oversampled rate.
    const double rate = currentSampleRate * factor;
    auto result = SchematicModel::buildCircuits (schematic, rate, channelCount);

    // Model substitutions from the last load, put at the front of the build messages, and
    // what it has to say that is no problem (library models the sheet brought) after them.
    auto substitutions = schematic.takeLoadWarnings();
    auto notes = schematic.takeLoadNotes();

    if (! substitutions.isEmpty() || ! notes.isEmpty())
    {
        std::vector<SchematicModel::Diagnostic> combined;
        combined.reserve (static_cast<size_t> (substitutions.size() + notes.size()) + result.diagnostics.size());

        for (const auto& text : substitutions)
        {
            SchematicModel::Diagnostic d;
            d.severity = SchematicModel::Diagnostic::Severity::Warning;
            d.text = text;
            combined.push_back (std::move (d));
        }

        for (const auto& text : notes)
        {
            SchematicModel::Diagnostic d;
            d.severity = SchematicModel::Diagnostic::Severity::Info;
            d.text = text;
            combined.push_back (std::move (d));
        }

        for (auto& existing : result.diagnostics)
            combined.push_back (std::move (existing));

        result.diagnostics = std::move (combined);
    }

    lastBuildFailed.store (! result.isValid(), std::memory_order_release);
    lastBuildOutcome.failed = ! result.isValid();
    lastBuildOutcome.error = result.error;
    lastBuildOutcome.diagnostics = result.diagnostics;

    if (! result.isValid())
    {
        // On failure keep the running circuit and its matching oversampler intact so we
        // never run an old circuit discretised for one rate through filters at another.
        bool hasRunningCircuit = false;
        {
            const juce::SpinLock::ScopedLockType lock (circuitLock);
            hasRunningCircuit = ! circuits.empty();
        }

        if (fresh != nullptr && ! hasRunningCircuit)
            installOversamplerNowLocked (*fresh, factor, latencyOut);

        return result;
    }

    // A control past the knob pool has no parameter, so the audio thread never sets it and
    // a pot would sit where the engine adds it, at mid-track. Each starts where its first
    // part is drawn instead, and the bias is solved again with them there. Off-lock: the
    // circuits are not live yet.
    if (result.controls.size() > static_cast<size_t> (maxLiveControls))
    {
        for (auto& circuit : result.circuits)
        {
            for (size_t i = static_cast<size_t> (maxLiveControls); i < result.controls.size(); ++i)
                if (const auto* part = schematic.findElement (result.controls[i].primaryElementId()))
                    result.controls[i].apply (*circuit, part->getControlPosition());

            circuit->reset();
        }
    }

    // Copied off-lock, since copying allocates.
    auto incomingControls = result.controls;
    auto incomingProbes = result.probes;
    auto incomingCurrentProbes = result.currentProbes;

    // Freed after the lock is released.
    std::vector<std::unique_ptr<Circuit>> outgoingCircuits, finishedCircuits;
    std::unique_ptr<juce::dsp::Oversampling<float>> outgoingFilters, finishedFilters;

    // At the host rate: the fade is applied after downsampling.
    const int fadeLength = juce::jmax (1, juce::roundToInt (rebuildFadeSeconds * currentSampleRate));

    // The locked part: swaps and moves only, no allocation or destruction.
    const bool engineOn = audioEngineEnabled.load (std::memory_order_relaxed);
    {
        const juce::SpinLock::ScopedLockType lock (circuitLock);
        rebuildFadeLength = fadeLength;

        if (! engineOn)
        {
            // Keep the live audio engine completely unloaded in design-only mode, while still
            // updating controls, probes, and builtSchematic for validation and BENCH.
            outgoingCircuits.swap (circuits);
            finishedCircuits.swap (fadingCircuits);
            fadeOutRemaining = 0;
            fadeInRemaining = 0;

            if (fresh != nullptr)
            {
                outgoingFilters = std::move (oversampler);
                oversampler = std::move (fresh->filters);
                oversamplerChannels = fresh->channels;
                oversamplerMaxBlockSize = fresh->maxBlockSize;
            }
        }
        else if (circuits.empty())
        {
            // Nothing playing (first build, re-enable, or after a failure): no fade out needed.
            circuits.swap (result.circuits);
            if (resetDspOnNextBlock.load (std::memory_order_relaxed))
                fadeInRemaining = fadeLength;

            if (fresh != nullptr)
            {
                outgoingFilters = std::move (oversampler);
                oversampler = std::move (fresh->filters);
                oversamplerChannels = fresh->channels;
                oversamplerMaxBlockSize = fresh->maxBlockSize;
            }
        }
        else if (fadeOutRemaining > 0)
        {
            // Already fading out an older circuit: let that finish; the unheard one waiting to
            // fade in is replaced by this one.
            outgoingCircuits.swap (circuits);
            circuits.swap (result.circuits);

            if (fresh != nullptr)
            {
                // The fading circuit keeps its own filters.
                if (fadingOwnOversampler)
                {
                    outgoingFilters = std::move (oversampler);
                }
                else
                {
                    fadingOversampler = std::move (oversampler);
                    fadingOversamplerChannels = oversamplerChannels;
                    fadingOversamplerMaxBlockSize = oversamplerMaxBlockSize;
                }

                fadingOwnOversampler = true;
                oversampler = std::move (fresh->filters);
                oversamplerChannels = fresh->channels;
                oversamplerMaxBlockSize = fresh->maxBlockSize;
            }
        }
        else
        {
            // Start fading out from the current level, so an interrupted fade in turns round
            // without a step.
            finishedCircuits.swap (fadingCircuits);
            finishedFilters = std::move (fadingOversampler);

            fadingCircuits.swap (circuits);
            circuits.swap (result.circuits);

            // A new factor: the old circuit fades out on its own filters and the new one uses the
            // new ones. Same factor: they share one set.
            fadingOwnOversampler = fresh != nullptr;

            if (fresh != nullptr)
            {
                fadingOversampler = std::move (oversampler);
                fadingOversamplerChannels = oversamplerChannels;
                fadingOversamplerMaxBlockSize = oversamplerMaxBlockSize;
                oversampler = std::move (fresh->filters);
                oversamplerChannels = fresh->channels;
                oversamplerMaxBlockSize = fresh->maxBlockSize;
            }

            fadeOutRemaining = juce::jmax (1, fadeLength - fadeInRemaining);
            fadeInRemaining = 0;
            rebuildFadeFinished.store (false);
        }

        controls.swap (incomingControls);

        // Swapped with the circuits: probe node names belong to the circuit they came from.
        probes.swap (incomingProbes);
        currentProbes.swap (incomingCurrentProbes);

        // Update scope timing in the same circuitLock critical section so probes and column
        // timing are never observed out of sync by the audio thread.
        prepareScopesLocked (rate);
    }

    // Message-thread copy updated off-lock so getLiveControls() and adoptControlPositions()
    // never contend with the audio thread on circuitLock.
    messageControls = result.controls;

    // What BENCH measures: what is heard.
    builtSchematic = schematic.toValueTree();
    buildCount.fetch_add (1, std::memory_order_acq_rel);

    // The old contents are freed when these locals go out of scope, off-lock.

    if (fresh != nullptr)
    {
        oversamplingFactor = factor;

        // Caller publishes latency outside documentLock so host callbacks cannot deadlock.
        currentLatency.store (fresh->latency, std::memory_order_relaxed);
        latencyOut = engineOn ? fresh->latency : 0;
    }

    // Report controls that don't fit the parameter pool.
    if (static_cast<int> (result.controls.size()) > maxLiveControls)
    {
        const int dropped = static_cast<int> (result.controls.size()) - maxLiveControls;

        juce::StringArray names;

        for (size_t i = static_cast<size_t> (maxLiveControls); i < result.controls.size(); ++i)
            names.add (result.controls[i].name);

        result.add (SchematicModel::Diagnostic::Severity::Warning,
                    juce::String (dropped) + (dropped == 1 ? " part has" : " parts have")
                        + " no control: " + names.joinIntoString (", ")
                        + ". There are " + juce::String (maxLiveControls)
                        + " controls available in the lower strip and the schematic uses more. Additional controls still function at the value they were drawn with.");
    }

    // Load the cabinet with the sheet.
    if (const auto problem = refreshCabinet(); problem.isNotEmpty())
        result.add (SchematicModel::Diagnostic::Severity::Warning, problem, "Cab");

    // The circuits were moved out; the controls stay for the caller.
    result.circuits.clear();
    return result;
}

void PluginProcessor::releaseFadedCircuits()
{
    if (! rebuildFadeFinished.exchange (false))
        return;

    std::vector<std::unique_ptr<Circuit>> finished;
    std::unique_ptr<juce::dsp::Oversampling<float>> finishedFilters;

    {
        const juce::SpinLock::ScopedLockType lock (circuitLock);

        // A newer fade out may have started since the flag was set.
        if (fadeOutRemaining == 0)
        {
            finished.swap (fadingCircuits);
            finishedFilters.swap (fadingOversampler);
            fadingOwnOversampler = false;
        }
    }
}

std::vector<SchematicModel::LiveControl> PluginProcessor::getLiveControls() const
{
    const std::scoped_lock docLock (documentLock);
    return messageControls;
}

PluginProcessor::BuiltDrawing PluginProcessor::copyBuiltSchematic() const
{
    const std::scoped_lock docLock (documentLock);
    return { builtSchematic.createCopy(), buildCount.load (std::memory_order_acquire) };
}

juce::StringArray PluginProcessor::getOpenSheetUserModelIds() const
{
    const std::scoped_lock docLock (documentLock);
    return schematic.getUserModelIds();
}

std::vector<std::pair<SchematicModel::ElementType, int>> PluginProcessor::getOpenSheetUserModelSlots() const
{
    const std::scoped_lock docLock (documentLock);
    return schematic.getUserModelSlots();
}

bool PluginProcessor::relinkUserModelSlot (SchematicModel::ElementType type, int oldSlot, int newSlot)
{
    if (oldSlot < 0 || newSlot < 0 || oldSlot == newSlot)
        return false;

    const std::scoped_lock docLock (documentLock);
    const int factoryCount = SchematicModel::getFactoryModelCount (type);
    const int oldIndex = factoryCount + oldSlot;
    const int newIndex = factoryCount + newSlot;
    bool relinked = false;

    for (auto& element : schematic.getElements())
    {
        if (element.type == type && element.unresolvedModelId.isEmpty() && element.modelIndex == oldIndex)
        {
            element.modelIndex = newIndex;
            relinked = true;
        }
    }

    return relinked;
}

size_t PluginProcessor::getLiveControlCount() const
{
    const std::scoped_lock docLock (documentLock);
    return messageControls.size();
}

// ==============================================================================
// Rounds down to a supported power of two (the halfband chain only does powers of
// two).
static int normaliseOversamplingFactor (int factor) noexcept
{
    factor = juce::jlimit (1, PluginProcessor::maximumOversamplingFactor, factor);
    return 1 << juce::findHighestSetBit (static_cast<juce::uint32> (factor));
}

SchematicModel::BuildResult PluginProcessor::setOversamplingFactor (int factor)
{
    factor = normaliseOversamplingFactor (factor);

    int pendingLatency = -1;
    SchematicModel::BuildResult result;
    {
        const std::scoped_lock docLock (documentLock);
        // A new factor needs new circuits (the discretisation depends on the timestep). They
        // swap in with the filters, through the rebuild fade.
        auto filters = makeOversampler (factor);
        result = rebuildAtLocked (factor, &filters, pendingLatency);
    }

    if (pendingLatency >= 0)
        setLatencySamples (pendingLatency);

    return result;
}

void PluginProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    if (! CircuitComponents::Finite::isFinite (sampleRate) || sampleRate <= 0.0)
        return;

    int pendingLatency = -1;
    {
        const std::scoped_lock docLock (documentLock);

        currentSampleRate = sampleRate;
        atomicSampleRate.store (sampleRate, std::memory_order_relaxed);
        preparedBlockSize = juce::jmax (1, samplesPerBlock);

        inputGainSmoother.reset (sampleRate, gainSmoothSeconds);
        inputGainSmoother.setCurrentAndTargetValue (
            juce::Decibels::decibelsToGain (inputGainValue->load (std::memory_order_relaxed)));

        outputGainSmoother.reset (sampleRate, gainSmoothSeconds);
        outputGainSmoother.setCurrentAndTargetValue (
            juce::Decibels::decibelsToGain (outputGainValue->load (std::memory_order_relaxed)));

        // At the host rate, sized for the longest response at the highest rate. Allocates,
        // so only here.
        cabinet.prepare (juce::jmax (1, getTotalNumOutputChannels()), maximumCabinetSamples);

        // prepare() reset the convolver: forget the file so refreshCabinet() reloads it.
        loadedCabinetFile = juce::File{};
        loadedCabinetModTime = juce::Time{};
        loadedCabinetFileSize = -1;
        loadedCabinetHash = 0;
        cabinetLength.store (0);

        cabinetDryScratch.setSize (juce::jmax (2, getTotalNumOutputChannels()), preparedBlockSize, false, true, false);
        cabinetFadeSamples = juce::jmax (1, juce::roundToInt (sampleRate * BypassFade::fadeSeconds));

        // A file at another rate is resampled again in the background.
        inputFile.prepare (sampleRate);

        // Swap in directly: audio is stopped, nothing to fade.
        {
            auto filters = makeOversampler (oversamplingFactor);
            installOversamplerNowLocked (filters, oversamplingFactor, pendingLatency);
        }

        const auto built = rebuildAtLocked (oversamplingFactor, nullptr, pendingLatency);
        cancelRebuildFade();

        // If the open drawing has errors, re-discretise the last valid built schematic at the
        // new rate/channel layout and reload the cabinet wiped by cabinet.prepare().
        if (! built.isValid())
        {
            rebuildFallbackFromBuiltLocked();
            refreshCabinet();
        }

        bypassFade.prepare (juce::jmax (1, getTotalNumOutputChannels()), preparedBlockSize,
                            maximumOversamplingLatency, sampleRate);
        bypassFade.reset (bypassValue->load (std::memory_order_relaxed) > 0.5f);
        cabinetMix = cabinetActive.load (std::memory_order_relaxed) ? 1.0f : 0.0f;
    }

    if (pendingLatency >= 0)
        setLatencySamples (pendingLatency);

    jassert (getLatencySamples() <= maximumOversamplingLatency);
}

void PluginProcessor::prepareScopes()
{
    const std::scoped_lock docLock (documentLock);
    const double rate = currentSampleRate * oversamplingFactor;
    const juce::SpinLock::ScopedLockType lock (circuitLock);
    prepareScopesLocked (rate);
}

void PluginProcessor::prepareScopesLocked (double rate)
{
    const auto count = juce::jmin (static_cast<int> (probes.size()), maxScopes);

    for (int i = 0; i < maxScopes; ++i)
    {
        // Per probe window; unused slots get a non-zero default (it is a divisor).
        const auto seconds = i < count ? probes[static_cast<size_t> (i)].windowSeconds
                                       : scopeWindowSeconds;

        // As few samples to a column as fit the span in the columns it is shown in, then as
        // many columns as that makes, so they cover the span (to a column's rounding) rather
        // than overrunning it; and twice that in the ring, for the trigger's sake.
        const int samples = juce::jmax (2, juce::roundToInt (rate * seconds));
        const int perColumn = (samples + ScopeTrace::shownColumns - 1) / ScopeTrace::shownColumns;
        samplesPerScopeColumn[static_cast<size_t> (i)] = perColumn;
        scopeColumnCounts[static_cast<size_t> (i)] = 2 * juce::jlimit (2, ScopeTrace::shownColumns, juce::roundToInt ((double) samples / perColumn));
    }

    // The current readout keeps the default window.
    samplesPerCurrentWindow = juce::jmax (
        1, juce::roundToInt (rate * scopeWindowSeconds));

    for (int i = 0; i < maxScopes; ++i)
    {
        auto& trace = scopeTraces[static_cast<size_t> (i)];
        const bool used = i < count && audioEngineEnabled.load (std::memory_order_relaxed);

        // No need to zero all 2048 minimum/maximum entries under circuitLock: both the UI
        // and sampleScopes() only read indices within `filled`, which is reset to 0 here.
        trace.columnCount.store (scopeColumnCounts[static_cast<size_t> (i)], std::memory_order_relaxed);
        trace.filled.store (0, std::memory_order_relaxed);
        trace.writeColumn.store (0, std::memory_order_release);
        trace.dcAverage.store (0.0f, std::memory_order_relaxed);
        trace.peakToPeak.store (0.0f, std::memory_order_relaxed);

        trace.live.store (used, std::memory_order_relaxed);
        scopeAccumulators[static_cast<size_t> (i)] = {};
        scopeColumnTotals[static_cast<size_t> (i)] = 0.0;

        // Published under the lock so getScopeTrace() needn't read `probes`.
        scopeElementIds[static_cast<size_t> (i)].store (
            used ? probes[static_cast<size_t> (i)].elementId : 0, std::memory_order_relaxed);
    }

    // The nets were re-extracted, so reset the accumulator.
    currentAccumulator = {};
    lastInspectedElement = 0;
    inspectedResultElement.store (0, std::memory_order_relaxed);
    inspectedLive.store (false, std::memory_order_release);
}

void PluginProcessor::refreshScopeTiming()
{
    const std::scoped_lock docLock (documentLock);

    // Resolve every trace element's window from the schematic BEFORE taking circuitLock
    // so we don't scan the schematic while holding the audio spinlock.
    std::array<std::pair<int, double>, maxScopes> windows {};
    int windowCount = 0;

    for (const auto& element : schematic.getElements())
    {
        if (SchematicModel::isTracePart (element.type) && windowCount < maxScopes)
            windows[static_cast<size_t> (windowCount++)] = { element.id, element.scopeSeconds };
    }

    const double rate = currentSampleRate * oversamplingFactor;

    // Update each probe's time base and scope geometry under a single circuitLock acquisition.
    const juce::SpinLock::ScopedLockType lock (circuitLock);

    for (auto& probe : probes)
        for (int i = 0; i < windowCount; ++i)
            if (windows[static_cast<size_t> (i)].first == probe.elementId)
            {
                probe.windowSeconds = windows[static_cast<size_t> (i)].second;
                break;
            }

    prepareScopesLocked (rate);
}

void PluginProcessor::setInspectedElement (int elementId) noexcept
{
    if (inspectedElement.exchange (elementId, std::memory_order_relaxed) == elementId)
        return;

    // Cleared immediately, so the old part's reading never shows for the new one.
    inspectedLive.store (false, std::memory_order_release);
    inspectedResultElement.store (0, std::memory_order_relaxed);
    inspectedCurrent.store (0.0f, std::memory_order_relaxed);
    inspectedPower.store (0.0f, std::memory_order_relaxed);
    inspectedPeakCurrent.store (0.0f, std::memory_order_relaxed);
}

bool PluginProcessor::readInspectedCurrent (float& current, float& power,
                                            float& peak) const noexcept
{
    if (! inspectedLive.load (std::memory_order_acquire))
        return false;

    const auto wanted = inspectedElement.load (std::memory_order_relaxed);

    if (wanted == 0 || inspectedResultElement.load (std::memory_order_relaxed) != wanted)
        return false;

    current = inspectedCurrent.load (std::memory_order_relaxed);
    power = inspectedPower.load (std::memory_order_relaxed);
    peak = inspectedPeakCurrent.load (std::memory_order_relaxed);
    return true;
}

const SchematicModel::CurrentProbe* PluginProcessor::resolveInspectedProbe() noexcept
{
    const auto wanted = inspectedElement.load (std::memory_order_relaxed);

    if (wanted != lastInspectedElement)
    {
        currentAccumulator = {};
        lastInspectedElement = wanted;
    }

    if (wanted == 0)
        return nullptr;

    for (const auto& candidate : currentProbes)
        if (candidate.elementId == wanted && candidate.resistance > 0.0)
            return &candidate;

    return nullptr;
}

void PluginProcessor::sampleInspectedCurrent (Circuit& circuit,
                                              const SchematicModel::CurrentProbe& probe) noexcept
{
    // Ohm's law across the part's two nets.
    const auto volts = circuit.getNodeVoltage (probe.indexA)
                     - circuit.getNodeVoltage (probe.indexB);
    const auto amps = volts / probe.resistance;

    currentAccumulator.sumCurrent += amps;
    currentAccumulator.sumPower += volts * amps;
    currentAccumulator.peakCurrent = juce::jmax (currentAccumulator.peakCurrent, std::abs (amps));

    if (++currentAccumulator.count < samplesPerCurrentWindow)
        return;

    const auto scale = 1.0 / static_cast<double> (currentAccumulator.count);

    inspectedCurrent.store (static_cast<float> (currentAccumulator.sumCurrent * scale),
                            std::memory_order_relaxed);
    inspectedPower.store (static_cast<float> (currentAccumulator.sumPower * scale),
                          std::memory_order_relaxed);
    inspectedPeakCurrent.store (static_cast<float> (currentAccumulator.peakCurrent),
                                std::memory_order_relaxed);
    inspectedResultElement.store (probe.elementId, std::memory_order_relaxed);
    inspectedLive.store (true, std::memory_order_release);

    currentAccumulator = {};
}

const PluginProcessor::ScopeTrace* PluginProcessor::getScopeTrace (int elementId) const noexcept
{
    // Matched against the atomic ids, not `probes`, so the paint path never takes the
    // lock. Id 0 never matches.
    if (elementId == 0)
        return nullptr;

    for (int i = 0; i < maxScopes; ++i)
        if (scopeElementIds[static_cast<size_t> (i)].load (std::memory_order_relaxed) == elementId)
            return &scopeTraces[static_cast<size_t> (i)];

    return nullptr;
}

void PluginProcessor::sampleScopes (Circuit& circuit) noexcept
{
    const auto count = juce::jmin (static_cast<int> (probes.size()), maxScopes);

    for (int i = 0; i < count; ++i)
    {
        const auto& probe = probes[static_cast<size_t> (i)];

        // Differential, by node index (no name lookups per sample).
        const auto value = static_cast<float> (circuit.getNodeVoltage (probe.positiveIndex)
                                             - circuit.getNodeVoltage (probe.referenceIndex));

        auto& accumulator = scopeAccumulators[static_cast<size_t> (i)];

        if (accumulator.count == 0)
        {
            accumulator.minimum = value;
            accumulator.maximum = value;
        }
        else
        {
            accumulator.minimum = juce::jmin (accumulator.minimum, value);
            accumulator.maximum = juce::jmax (accumulator.maximum, value);
        }

        if (++accumulator.count < samplesPerScopeColumn[static_cast<size_t> (i)])
            continue;

        auto& trace = scopeTraces[static_cast<size_t> (i)];
        const int column = trace.writeColumn.load (std::memory_order_relaxed);
        const int columnCount = scopeColumnCounts[static_cast<size_t> (i)];
        const int span = columnCount / 2;
        const int next = column + 1 < columnCount ? column + 1 : 0;
        const int prevFilled = trace.filled.load (std::memory_order_relaxed);

        // The span is the newest half of the ring: once a full span has been written,
        // the column falling out of it leaves the sum as the new one joins it.
        auto& total = scopeColumnTotals[static_cast<size_t> (i)];
        total += 0.5 * ((double) accumulator.minimum + (double) accumulator.maximum);

        if (prevFilled >= span)
        {
            const int leaving = column >= span ? column - span : column - span + columnCount;
            total -= 0.5 * ((double) trace.minimum[leaving].load (std::memory_order_relaxed)
                          + (double) trace.maximum[leaving].load (std::memory_order_relaxed));
        }

        trace.minimum[column].store (accumulator.minimum, std::memory_order_relaxed);
        trace.maximum[column].store (accumulator.maximum, std::memory_order_relaxed);

        // How much of the ring is real, then the column, published after both.
        const int filled = std::min (prevFilled + 1, columnCount);
        trace.filled.store (filled, std::memory_order_relaxed);
        trace.writeColumn.store (next, std::memory_order_release);
        accumulator = {};

        // Over the span, or over what there is of it yet.
        const int real = std::min (span, filled);
        trace.dcAverage.store (static_cast<float> (total / real), std::memory_order_relaxed);

        // The swing, refreshed every sixteenth of the span rather than every column: at a
        // sample a column, a pass over the span per column would be a thousand loads per
        // sample per trace. The same pass sums the span afresh, so the running sum's
        // rounding never builds up.
        if (next % juce::jmax (1, span / 16) != 0)
            continue;

        float lowest = trace.minimum[column].load (std::memory_order_relaxed);
        float highest = trace.maximum[column].load (std::memory_order_relaxed);
        total = 0.0;

        for (int back = 0; back < real; ++back)
        {
            const int c = column >= back ? column - back : column - back + columnCount;
            const auto low = trace.minimum[c].load (std::memory_order_relaxed);
            const auto high = trace.maximum[c].load (std::memory_order_relaxed);

            lowest = juce::jmin (lowest, low);
            highest = juce::jmax (highest, high);
            total += 0.5 * ((double) low + (double) high);
        }

        trace.dcAverage.store (static_cast<float> (total / real), std::memory_order_relaxed);
        trace.peakToPeak.store (highest - lowest, std::memory_order_relaxed);
    }
}

juce::String PluginProcessor::refreshCabinet()
{
    const std::scoped_lock docLock (documentLock);

    const auto clearLoadedCabinet = [&]
    {
        loadedCabinetFile = juce::File{};
        loadedCabinetModTime = juce::Time{};
        loadedCabinetFileSize = -1;
        loadedCabinetHash = 0;
        cabinetLength.store (0, std::memory_order_relaxed);
        cabinetRevision.fetch_add (1, std::memory_order_release);
    };

    // Fast streaming FNV-1a content fingerprint (capped at 4 MiB, well past the IR loader's
    // 65536-frame read cap) so replacing a file at the same path within the filesystem's
    // timestamp granularity triggers reload without loading huge accidental WAVs into RAM.
    const auto fileFingerprint = [] (const juce::File& f) -> uint64_t
    {
        std::unique_ptr<juce::FileInputStream> stream (f.createInputStream());
        if (stream == nullptr || ! stream->openedOk())
            return 0;

        uint64_t hash = 14695981039346656037ULL;
        uint8_t chunk[16384];
        size_t remaining = 4u * 1024u * 1024u;

        while (remaining > 0)
        {
            const int toRead = static_cast<int> (std::min<size_t> (sizeof (chunk), remaining));
            const int got = stream->read (chunk, toRead);
            if (got <= 0)
                break;

            for (int i = 0; i < got; ++i)
            {
                hash ^= static_cast<uint64_t> (chunk[i]);
                hash *= 1099511628211ULL;
            }
            remaining -= static_cast<size_t> (got);
        }
        return hash;
    };

    // The first Output terminal with something set; it owns the cabinet.
    const SchematicModel::Element* output = nullptr;

    for (const auto& element : schematic.getElements())
    {
        if (element.type == SchematicModel::ElementType::Output)
        {
            output = &element;
            break;
        }
    }

    if (output == nullptr || ! output->cabEnabled || output->cabFile.isEmpty())
    {
        cabinetActive.store (false, std::memory_order_release);
        if (output == nullptr || output->cabFile.isEmpty())
            clearLoadedCabinet();
        return {};
    }

    if (! juce::File::isAbsolutePath (output->cabFile))
    {
        cabinetActive.store (false, std::memory_order_release);
        clearLoadedCabinet();
        return "Cab impulse response not found: " + output->cabFile
             + " -- the switch is still on, and audio passes through without it.";
    }

    const juce::File file (output->cabFile);

    if (! file.existsAsFile())
    {
        cabinetActive.store (false, std::memory_order_release);
        clearLoadedCabinet();

        // The setting stays on, so the cabinet is used again if the file returns.
        return "Cab impulse response not found: " + file.getFullPathName()
             + " -- the switch is still on, and audio passes through without it.";
    }

    const bool wasActive = cabinetActive.load (std::memory_order_relaxed);
    const auto modTime = file.getLastModificationTime();
    const auto fileSize = file.getSize();
    const auto contentHash = fileFingerprint (file);

    if (file == loadedCabinetFile && modTime == loadedCabinetModTime
        && fileSize == loadedCabinetFileSize && contentHash == loadedCabinetHash)
    {
        if (! wasActive)
            cabinet.requestClearHistory();

        cabinetActive.store (true, std::memory_order_release);
        return {};
    }

    auto loaded = CabinetIrLoader::loadImpulseResponse (file, currentSampleRate);
    if (! loaded.ok())
    {
        cabinetActive.store (false, std::memory_order_release);
        clearLoadedCabinet();
        return loaded.error;
    }

    cabinet.setImpulseResponse (loaded.impulse, ! wasActive);
    cabinetLength.store (loaded.impulse.getNumSamples(), std::memory_order_relaxed);

    loadedCabinetFile = file;
    loadedCabinetModTime = modTime;
    loadedCabinetFileSize = fileSize;
    loadedCabinetHash = contentHash;
    cabinetRevision.fetch_add (1, std::memory_order_release);
    cabinetActive.store (true, std::memory_order_release);
    return {};
}

void PluginProcessor::releaseResources()
{
}

bool PluginProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
  #if JucePlugin_IsMidiEffect
    juce::ignoreUnused (layouts);
    return true;
  #else
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::mono()
     && layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo())
        return false;

   #if ! JucePlugin_IsSynth
    if (layouts.getMainOutputChannelSet() != layouts.getMainInputChannelSet())
        return false;
   #endif

    return true;
  #endif
}

void PluginProcessor::runStereo (std::vector<std::unique_ptr<Circuit>>& set, bool live,
                                 float* left, float* right, int count, const BlockState& state)
{
    float* channels[2] = { left, right };

    for (int channel = 0; channel < 2; ++channel)
    {
        if (channels[channel] == nullptr || static_cast<size_t> (channel) >= set.size())
            continue;

        auto& circuit = *set[static_cast<size_t> (channel)];
        auto* samples = channels[channel];

        // Only the live circuit takes the controls and feeds the probes.
        if (live)
            applyControls (circuit, state);

        // Measured on the left channel only.
        const bool measured = live && channel == 0;
        const bool probed = measured && ! probes.empty();
        const auto* currentProbe = measured ? resolveInspectedProbe() : nullptr;
        const int heldBefore = circuit.getNonConvergenceCount();

        for (int s = 0; s < count; ++s)
        {
            const float dry = samples[s];
            const float wet = circuit.process (dry);

            if (probed)
                sampleScopes (circuit);

            if (currentProbe != nullptr)
                sampleInspectedCurrent (circuit, *currentProbe);

            // The circuit runs even when bypassed; the bypass fade decides what is heard.
            samples[s] = wet;
        }

        // Only what is being heard is reported, not a circuit fading out.
        if (live)
            addHeldSamples (circuit, heldBefore);
    }
}

void PluginProcessor::runMono (std::vector<std::unique_ptr<Circuit>>& set, bool live,
                               float* left, float* right, int count, const BlockState& state)
{
    if (set.empty() || left == nullptr)
        return;

    auto& circuit = *set[0];

    // See runStereo.
    if (live)
        applyControls (circuit, state);

    const bool haveTwoInputs = right != nullptr;
    const bool probed = live && ! probes.empty();
    const auto* currentProbe = live ? resolveInspectedProbe() : nullptr;
    const int heldBefore = circuit.getNonConvergenceCount();

    for (int s = 0; s < count; ++s)
    {
        // Read both channels before writing either.
        const float dryLeft = left[s];
        const float dryRight = haveTwoInputs ? right[s] : dryLeft;

        const float source = state.mode == ChannelMode::MonoLeft  ? dryLeft
                           : state.mode == ChannelMode::MonoRight ? dryRight
                                                                  : 0.5f * (dryLeft + dryRight);

        const float wet = circuit.process (source);

        if (probed)
            sampleScopes (circuit);

        if (currentProbe != nullptr)
            sampleInspectedCurrent (circuit, *currentProbe);

        // Written regardless of bypass; the bypass fade blends towards its own dry copy.
        left[s] = wet;

        if (right != nullptr)
            right[s] = wet;
    }

    if (live)
        addHeldSamples (circuit, heldBefore);
}

void PluginProcessor::applyRebuildFade (juce::AudioBuffer<float>& piece, bool outgoing) noexcept
{
    const auto numSamples = piece.getNumSamples();
    const auto channels = piece.getNumChannels();
    const auto length = (float) rebuildFadeLength;
    auto* const* ptrs = piece.getArrayOfWritePointers();

    if (outgoing)
    {
        // Fade down to silence; the piece was cut to end where this does.
        for (int i = 0; i < numSamples && fadeOutRemaining > 0; ++i, --fadeOutRemaining)
        {
            const auto gain = (float) fadeOutRemaining / length;

            for (int c = 0; c < channels; ++c)
                ptrs[c][i] *= gain;
        }

        // Silent: the new circuit starts from here, and the old one can be freed.
        if (fadeOutRemaining == 0)
        {
            fadeInRemaining = rebuildFadeLength;
            rebuildFadeFinished.store (true);
        }

        return;
    }

    // Fade up from silence, one gain per sample for all channels.
    for (int i = 0; i < numSamples && fadeInRemaining > 0; ++i, --fadeInRemaining)
    {
        const auto gain = 1.0f - (float) fadeInRemaining / length;

        for (int c = 0; c < channels; ++c)
            ptrs[c][i] *= gain;
    }
}

void PluginProcessor::applySmoothedGain (
    juce::AudioBuffer<float>& buffer,
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Multiplicative>& smoother) noexcept
{
    const auto numSamples = buffer.getNumSamples();
    const auto numChannels = buffer.getNumChannels();

    if (numSamples <= 0 || numChannels <= 0)
        return;

    if (! smoother.isSmoothing())
    {
        const auto gain = smoother.getCurrentValue();

        if (! juce::exactlyEqual (gain, 1.0f))
            buffer.applyGain (gain);

        return;
    }

    auto* const* ptrs = buffer.getArrayOfWritePointers();

    for (int i = 0; i < numSamples; ++i)
    {
        const auto gain = smoother.getNextValue();

        for (int c = 0; c < numChannels; ++c)
            ptrs[c][i] *= gain;
    }
}

void PluginProcessor::applyControls (Circuit& circuit, const BlockState& state)
{
    for (int i = 0; i < state.controlCount; ++i)
        controls[static_cast<size_t> (i)].apply (circuit, state.controls[i]);
}

void PluginProcessor::processBlock (juce::AudioBuffer<float>& buffer,
                                    juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused (midiMessages);
    juce::ScopedNoDenormals noDenormals;

    const auto totalNumInputChannels  = getTotalNumInputChannels();
    const auto totalNumOutputChannels = getTotalNumOutputChannels();
    const auto numSamples = buffer.getNumSamples();

    if (buffer.getNumChannels() <= 0 || numSamples <= 0)
        return;

    for (auto i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
        buffer.clear (i, 0, numSamples);

    // Design-only mode: audio engine disabled entirely (zero CPU, zero latency, silence).
    if (! audioEngineEnabled.load (std::memory_order_relaxed))
    {
        buffer.clear();
        return;
    }

    // The input file replaces the host input before anything reads it (bypass included),
    // and before the try-lock, so a missed lock passes the file through. All channels, so
    // a standalone without an input device still plays it.
    inputFile.render (buffer.getArrayOfWritePointers(), buffer.getNumChannels(), numSamples);

    // Never wait: a missed lock costs one dry block. Dry through the bypass fade, not by
    // returning early, so the latency stays consistent.
    const juce::SpinLock::ScopedTryLockType lock (circuitLock);
    const bool circuitReady = lock.isLocked() && ! circuits.empty();

    BlockState state;
    state.bypassed = bypassValue->load (std::memory_order_relaxed) > 0.5f;

    // After re-enabling the audio engine, keep output silent until the rebuilt circuit is
    // installed, then flush stale oversampler and dry-delay state before resuming cleanly.
    if (resetDspOnNextBlock.load (std::memory_order_acquire))
    {
        if (! circuitReady)
        {
            buffer.clear();
            return;
        }

        if (oversampler != nullptr)
            oversampler->reset();
        bypassFade.reset (state.bypassed);
        resetDspOnNextBlock.store (false, std::memory_order_relaxed);
    }

    if (circuitReady)
    {
        state.mode = static_cast<ChannelMode> (channelModeParameter->getIndex());
        inputGainSmoother.setTargetValue (
            juce::Decibels::decibelsToGain (inputGainValue->load (std::memory_order_relaxed)));
        outputGainSmoother.setTargetValue (
            juce::Decibels::decibelsToGain (outputGainValue->load (std::memory_order_relaxed)));

        // Applied once per block; the circuit only re-factorises when a value changes.
        // Only the controls the running circuit actually has are read.
        state.controlCount = juce::jmin (static_cast<int> (controls.size()), maxLiveControls);

        for (int i = 0; i < state.controlCount; ++i)
            state.controls[i] = controlValues[(size_t) i]->load (std::memory_order_relaxed);

        // Back to stereo: bring the idle right circuit(s) to current control settings and
        // restore their cached DC operating point in O(N) without running Newton on the
        // audio thread.
        if (state.mode != lastChannelMode)
        {
            if (state.mode == ChannelMode::Stereo)
            {
                for (size_t c = 1; c < circuits.size(); ++c)
                {
                    applyControls (*circuits[c], state);
                    circuits[c]->resetToOperatingPoint();
                }

                for (size_t c = 1; c < fadingCircuits.size(); ++c)
                    fadingCircuits[c]->resetToOperatingPoint();
            }

            lastChannelMode = state.mode;
        }
    }

    // Blocks larger than declared in prepareToPlay are processed in pieces.
    const auto activeChannels = juce::jmin (static_cast<size_t> (2), static_cast<size_t> (buffer.getNumChannels()));
    juce::dsp::AudioBlock<float> whole (buffer);
    auto activeWhole = whole.getSubsetChannelBlock (0, activeChannels);

    // The latency the host compensates for, matched by the bypass dry path.
    const auto latency = currentLatency.load (std::memory_order_relaxed);

    const int cabCap = cabinetDryScratch.getNumSamples() > 0 ? cabinetDryScratch.getNumSamples() : preparedBlockSize;
    const int maxSafeBlock = juce::jmax (1, juce::jmin (juce::jmin (preparedBlockSize, bypassFade.getMaxBlockSize()), cabCap));

    for (int start = 0, count = 0; start < numSamples; start += count)
    {
        // During a rebuild fade out: the old circuit, cut so the piece ends where silence
        // begins.
        const bool outgoing = circuitReady && fadeOutRemaining > 0;
        const bool useFadingFilters = outgoing && fadingOwnOversampler;
        const int filterBlockCap = circuitReady
                                       ? (useFadingFilters ? fadingOversamplerMaxBlockSize : oversamplerMaxBlockSize)
                                       : maxSafeBlock;

        count = juce::jmin (juce::jmin (maxSafeBlock, juce::jmax (1, filterBlockCap)), numSamples - start);

        if (outgoing)
            count = juce::jmin (count, fadeOutRemaining);

        auto piece = activeWhole.getSubBlock (static_cast<size_t> (start), static_cast<size_t> (count));

        // A view onto the piece without allocating.
        float* channels[2] = { piece.getChannelPointer (0),
                               activeChannels > 1 ? piece.getChannelPointer (1) : nullptr };

        juce::AudioBuffer<float> view (channels, (int) activeChannels, count);

        // Sanitise non-finite host input before the dry delay line and IIR oversampler so a
        // single NaN or Inf sample can never poison halfband filter state.
        for (int ch = 0; ch < view.getNumChannels(); ++ch)
        {
            auto* data = view.getWritePointer (ch);
            for (int i = 0; i < count; ++i)
                if (! CircuitComponents::Finite::isFinite (data[i]))
                    data[i] = 0.0f;
        }

        // Taken before processing: the delayed input is what bypass returns.
        const bool needDry = ! circuitReady || bypassFade.needsDryCopy (state.bypassed);
        bypassFade.pushDry (view, latency, needDry);

        if (! circuitReady)
        {
            bypassFade.substituteDry (view, state.bypassed);
            continue;
        }

        // Smooth input gain at the host rate before oversampling and circuit processing.
        applySmoothedGain (view, inputGainSmoother);

        auto& set = outgoing ? fadingCircuits : circuits;
        auto* filters = useFadingFilters ? fadingOversampler.get() : oversampler.get();
        const auto filterChannels = useFadingFilters ? fadingOversamplerChannels : oversamplerChannels;

        auto run = [&] (juce::dsp::AudioBlock<float>& block, int samples)
        {
            auto* left = block.getChannelPointer (0);
            auto* right = block.getNumChannels() > 1 ? block.getChannelPointer (1) : nullptr;

            if (state.mode == ChannelMode::Stereo)
                runStereo (set, ! outgoing, left, right, samples, state);
            else
                runMono (set, ! outgoing, left, right, samples, state);
        };

        if (filters == nullptr)
        {
            run (piece, count);
        }
        else
        {
            auto osBlock = piece.getSubsetChannelBlock (0, juce::jmin (activeChannels, filterChannels));
            auto upsampled = filters->processSamplesUp (osBlock);
            auto upsampledActive = upsampled.getSubsetChannelBlock (0, osBlock.getNumChannels());
            run (upsampledActive, static_cast<int> (upsampledActive.getNumSamples()));
            filters->processSamplesDown (osBlock);
        }

        // Smooth output gain at the host rate after downsampling and before rebuild fade / cabinet.
        applySmoothedGain (view, outputGainSmoother);

        // Before the cabinet, so its tail continues smoothly through the dip.
        if (outgoing || fadeInRemaining > 0)
            applyRebuildFade (view, outgoing);

        // The cabinet last, at the host rate, with a short wet/dry crossfade on engage and
        // disengage so toggling the cabinet during playback never clicks.
        const bool wantCab = cabinetActive.load (std::memory_order_acquire);

        if (wantCab && cabinetMix >= 1.0f)
        {
            cabinet.process (view);
        }
        else if (wantCab || cabinetMix > 0.0f)
        {
            const int chCount = juce::jmin (view.getNumChannels(), cabinetDryScratch.getNumChannels());
            for (int ch = 0; ch < chCount; ++ch)
                cabinetDryScratch.copyFrom (ch, 0, view, ch, 0, count);

            cabinet.process (view);

            const float step = 1.0f / static_cast<float> (juce::jmax (1, cabinetFadeSamples));
            const float target = wantCab ? 1.0f : 0.0f;
            float mix = cabinetMix;

            for (int i = 0; i < count; ++i)
            {
                if (wantCab)
                    mix = juce::jmin (target, mix + step);
                else
                    mix = juce::jmax (target, mix - step);

                const float dryGain = 1.0f - mix;
                for (int ch = 0; ch < chCount; ++ch)
                    view.setSample (ch, i, cabinetDryScratch.getSample (ch, i) * dryGain
                                         + view.getSample (ch, i) * mix);
            }

            cabinetMix = mix;
        }

        // Crossfade to the dry signal (cabinet included in what is bypassed).
        bypassFade.mix (view, state.bypassed);
    }
}

//==============================================================================
bool PluginProcessor::hasEditor() const
{
    return true;
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new PluginEditor (*this);
}

//==============================================================================
juce::ValueTree PluginProcessor::createDocument()
{
    const std::scoped_lock docLock (documentLock);

    // Parameters and drawing together.
    juce::ValueTree document (documentType);
    document.appendChild (apvts.copyState(), nullptr);
    document.appendChild (schematic.toValueTree(), nullptr);

    // Always written (unlike the build options, omitted at their defaults).
    document.setProperty (documentVersionProperty, getBuildVersion(), nullptr);

    if (oversamplingFactor != 1)
        document.setProperty ("oversampling", oversamplingFactor, nullptr);

    return document;
}

PluginProcessor::LastBuildOutcome PluginProcessor::getLastBuildOutcome() const
{
    const std::scoped_lock docLock (documentLock);
    return lastBuildOutcome;
}

juce::String PluginProcessor::getLastRestoreError() const
{
    const std::scoped_lock docLock (documentLock);
    return lastRestoreError;
}

bool PluginProcessor::restoreDocumentLocked (const juce::ValueTree& document, int& latencyOut)
{
    lastRestoreError.clear();

    // Every load route goes through here; anything that isn't ours is refused.
    if (! document.hasType (documentType))
        return false;

    const auto drawing = document.getChildWithName ("SCHEMATIC");

    if (! drawing.isValid())
        return false;

    // A sheet whose every element is an unrecognised/malformed type would wipe the current
    // drawing into an empty sheet; refuse it before modifying any live state or ModelLibrary.
    if (SchematicModel::Schematic::hasOnlyUnknownElements (drawing))
    {
        lastRestoreError = "contains only unknown parts (saved by a newer version?) and could not be loaded.";
        return false;
    }

    // Older sheets may carry removed options (capacitance, Early effect, Newton
    // prediction, fastMath switches); they are ignored.

    // Set before rebuilding, so the circuits are built at the right rate.
    const int documentFactor = normaliseOversamplingFactor (static_cast<int> (document.getProperty ("oversampling", 1)));
    auto documentFilters = makeOversampler (documentFactor);

    if (const auto parameters = document.getChildWithName (apvts.state.getType()); parameters.isValid())
        apvts.replaceState (parameters.createCopy());

    schematic.restoreFromValueTree (drawing);

    // Kept aside and restored after this rebuild, so the editor's next rebuild still
    // reports them.
    auto pending = schematic.takeLoadWarnings();
    auto pendingNotes = schematic.takeLoadNotes();

    // Only a document from a newer build is flagged; the editor reports it (see
    // PluginEditor::schematicChangedExternally()).
    const auto saved = document.getProperty (documentVersionProperty, "").toString();
    documentFromNewerBuild = saved.isNotEmpty() && compareVersions (saved, getBuildVersion()) > 0;

    // Through the rebuild fade, so restoring while playing doesn't pop.
    const auto built = rebuildAtLocked (documentFactor, &documentFilters, latencyOut);

    // Include load warnings and notes in lastBuildOutcome so an open editor surfaces them
    // immediately on document load, while keeping them queued on `schematic` for headless
    // callers that call rebuild() afterwards.
    if (! pending.isEmpty() || ! pendingNotes.isEmpty())
    {
        std::vector<SchematicModel::Diagnostic> combined;
        combined.reserve (static_cast<size_t> (pending.size() + pendingNotes.size()) + lastBuildOutcome.diagnostics.size());

        for (const auto& warning : pending)
        {
            SchematicModel::Diagnostic d;
            d.severity = SchematicModel::Diagnostic::Severity::Warning;
            d.text = warning;
            combined.push_back (std::move (d));
        }

        for (const auto& note : pendingNotes)
        {
            SchematicModel::Diagnostic d;
            d.severity = SchematicModel::Diagnostic::Severity::Info;
            d.text = note;
            combined.push_back (std::move (d));
        }

        for (auto& existing : lastBuildOutcome.diagnostics)
            combined.push_back (std::move (existing));

        lastBuildOutcome.diagnostics = std::move (combined);
    }

    for (const auto& warning : pending)
        schematic.addLoadWarning (warning);

    for (const auto& note : pendingNotes)
        schematic.addLoadNote (note);

    // The restored parameters are the truth; make the parts agree and keep builtSchematic in sync.
    adoptControlPositions();
    if (built.isValid())
        builtSchematic = schematic.toValueTree();

    // A bare document (without host-state preset metadata) clears the loaded preset
    // fields; setStateInformation() passes a document with "presetName" set.
    if (! document.hasProperty ("presetName"))
    {
        presetName.clear();
        presetIsFactory = false;
        presetModified = false;
        presetFile = juce::File{};
    }

    return true;
}

bool PluginProcessor::restoreDocument (const juce::ValueTree& document)
{
    int pendingLatency = -1;
    bool restored = false;
    {
        const std::scoped_lock docLock (documentLock);
        restored = restoreDocumentLocked (document, pendingLatency);
    }

    if (! restored)
        return false;

    if (pendingLatency >= 0)
        setLatencySamples (pendingLatency);

    // Tell an open editor to reload, outside documentLock so the callback cannot deadlock.
    // Copied under lock so ~PluginEditor() cannot clear the std::function concurrently with
    // a host-thread restore.
    std::function<void()> callback;
    {
        const std::scoped_lock lock (schematicReplacedLock);
        callback = onSchematicReplaced;
    }

    if (callback != nullptr)
        callback();

    return true;
}

void PluginProcessor::adoptControlPositions()
{
    const std::scoped_lock docLock (documentLock);
    const auto count = juce::jmin (static_cast<int> (messageControls.size()), maxLiveControls);

    for (int i = 0; i < count; ++i)
    {
        auto* parameter = apvts.getRawParameterValue (getControlParameterId (i));

        if (parameter == nullptr)
            continue;

        // Every part the control works, so ganged parts keep the same position.
        for (const auto elementId : messageControls[static_cast<size_t> (i)].elementIds)
            if (auto* element = schematic.findElement (elementId))
                element->setControlPosition (parameter->load (std::memory_order_relaxed));
    }
}

//==============================================================================
void PluginProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    juce::ValueTree document;
    {
        const std::scoped_lock docLock (documentLock);
        document = createDocument();
        document.setProperty ("editorWidth", editorWidth.load(), nullptr);
        document.setProperty ("editorHeight", editorHeight.load(), nullptr);

        document.setProperty ("presetName", presetName, nullptr);
        document.setProperty ("presetIsFactory", presetIsFactory, nullptr);
        document.setProperty ("presetModified", presetModified, nullptr);
        document.setProperty ("presetFile", presetFile.getFullPathName(), nullptr);
        document.setProperty ("audioEngineEnabled", audioEngineEnabled.load (std::memory_order_relaxed), nullptr);
    }

    if (auto xml = document.createXml())
        copyXmlToBinary (*xml, destData);
}

void PluginProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (const auto xml = getXmlFromBinary (data, sizeInBytes))
    {
        const auto document = juce::ValueTree::fromXml (*xml);

        if (! document.hasType (documentType) || ! document.getChildWithName ("SCHEMATIC").isValid())
            return;

        int pendingLatency = -1;
        bool restored = false;
        {
            const std::scoped_lock docLock (documentLock);

            if (document.hasProperty ("editorWidth"))
                editorWidth = juce::jlimit (640, 4096, static_cast<int> (document["editorWidth"]));
            if (document.hasProperty ("editorHeight"))
                editorHeight = juce::jlimit (480, 2160, static_cast<int> (document["editorHeight"]));

            if (document.hasProperty ("presetName"))
            {
                presetName = document["presetName"].toString();
                presetIsFactory = static_cast<bool> (document["presetIsFactory"]);
                presetModified = static_cast<bool> (document["presetModified"]);

                const auto path = document["presetFile"].toString();
                presetFile = juce::File::isAbsolutePath (path) ? juce::File (path) : juce::File{};
            }

            if (document.hasProperty ("audioEngineEnabled"))
                setAudioEngineEnabledLocked (static_cast<bool> (document["audioEngineEnabled"]), pendingLatency);
            else
                setAudioEngineEnabledLocked (true, pendingLatency);

            restored = restoreDocumentLocked (document, pendingLatency);
        }

        if (pendingLatency >= 0)
            setLatencySamples (pendingLatency);

        if (restored)
        {
            std::function<void()> callback;
            {
                const std::scoped_lock lock (schematicReplacedLock);
                callback = onSchematicReplaced;
            }
            if (callback != nullptr)
                callback();
        }
    }
}

//==============================================================================
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
