#include "helpers/test_helpers.h"

#include <PluginEditor.h>
#include <PluginProcessor.h>
#include <Schematic/ExampleSchematics.h>
#include <ui/EditorPanels.h>
#include <ui/PlayPage.h>
#include <ui/WorkflowTabs.h>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <juce_audio_formats/juce_audio_formats.h>

#include <atomic>
#include <cmath>
#include <functional>
#include <numbers>
#include <thread>

namespace
{
    /** A one-pole lowpass impulse as a real .wav: an obvious effect on a bright signal, so
        the convolution is easy to detect. */
    juce::File writeImpulse (const juce::File& folder, const juce::String& name,
                             int length, double sampleRate = 48000.0)
    {
        const auto file = folder.getChildFile (name);

        juce::AudioBuffer<float> ir (1, length);
        float state = 0.0f;

        for (int i = 0; i < length; ++i)
        {
            const float in = i == 0 ? 1.0f : 0.0f;
            state += 0.15f * (in - state);
            ir.setSample (0, i, state);
        }

        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());

        const auto options = juce::AudioFormatWriterOptions{}
                                 .withSampleRate (sampleRate)
                                 .withNumChannels (1)
                                 .withBitsPerSample (24);

        auto writer = wav.createWriterFor (stream, options);
        REQUIRE (writer != nullptr);
        writer->writeFromAudioSampleBuffer (ir, 0, length);
        writer.reset();

        return file;
    }

    SchematicModel::Element* findOutput (SchematicModel::Schematic& schematic)
    {
        for (auto& element : schematic.getElements())
            if (element.type == SchematicModel::ElementType::Output)
                return &element;

        return nullptr;
    }

    /** Whether the cabinet is loaded. The response is set synchronously by
        refreshCabinet, so there is nothing to wait for. */
    bool waitForCabinet (PluginProcessor& plugin)
    {
        return plugin.getCabinetLength() > 1;
    }

    /** One block of the same noise through a fresh instance, cabinet in or out. Fresh, so
        capacitor charge from earlier blocks doesn't differ between captures. */
    juce::AudioBuffer<float> capture (const juce::File& ir, bool cabOn)
    {
        PluginProcessor plugin;
        plugin.prepareToPlay (48000.0, 512);

        for (auto& element : plugin.getSchematic().getElements())
        {
            if (element.type == SchematicModel::ElementType::Output)
            {
                element.cabEnabled = cabOn;
                element.cabFile = ir.getFullPathName();
            }
        }

        plugin.refreshCabinet();

        if (cabOn && ! waitForCabinet (plugin))
            return {};

        juce::AudioBuffer<float> buffer (2, 512);
        juce::MidiBuffer midi;
        juce::Random random (1234);

        // Two blocks: the first primes the convolution tail and the circuit.
        for (int pass = 0; pass < 2; ++pass)
        {
            for (int c = 0; c < 2; ++c)
                for (int s = 0; s < 512; ++s)
                    buffer.setSample (c, s, random.nextFloat() * 2.0f - 1.0f);

            plugin.processBlock (buffer, midi);
        }

        juce::AudioBuffer<float> out (1, 512);
        out.copyFrom (0, 0, buffer, 0, 0, 512);
        return out;
    }

    /** Mean absolute difference between two captures. */
    double difference (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
    {
        double total = 0.0;

        for (int s = 0; s < a.getNumSamples(); ++s)
            total += std::abs (a.getSample (0, s) - b.getSample (0, s));

        return total / a.getNumSamples();
    }
}

TEST_CASE ("The Output terminal's cabinet is in the signal path", "[cab]")
{
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getChildFile ("celine-cab-" + juce::Uuid().toString());
    REQUIRE (folder.createDirectory());

    const auto ir = writeImpulse (folder, "cab.wav", PluginProcessor::cabinetImpulseSamples);

    const auto off = capture (ir, false);
    const auto on = capture (ir, true);

    REQUIRE (on.getNumSamples() == 512);
    REQUIRE (off.getNumSamples() == 512);

    // Only checks the convolution reaches the output; how it sounds depends on the IR.
    const auto changed = difference (on, off);
    const auto level = off.getRMSLevel (0, 0, 512);

    INFO ("mean |on - off| " << changed << " against a dry RMS of " << level);
    CHECK (changed > level * 0.2);

    // Switching it out gives back exactly what was there before.
    const auto offAgain = capture (ir, false);
    CHECK (difference (off, offAgain) == Catch::Approx (0.0).margin (1.0e-7));

    folder.deleteRecursively();
}

TEST_CASE ("A missing impulse response is a warning, not silence", "[cab]")
{
    PluginProcessor plugin;
    plugin.prepareToPlay (48000.0, 512);

    auto* output = findOutput (plugin.getSchematic());
    REQUIRE (output != nullptr);

    output->cabEnabled = true;
    output->cabFile = "/nowhere/at/all/missing-cab.wav";

    // A missing file is reported, doesn't stop the build, and the setting survives.
    const auto problem = plugin.refreshCabinet();
    CHECK (problem.isNotEmpty());
    CHECK (problem.contains ("missing-cab.wav"));
    CHECK (output->cabEnabled);

    // Audio still arrives.
    juce::AudioBuffer<float> buffer (2, 512);
    juce::MidiBuffer midi;

    for (int c = 0; c < 2; ++c)
        for (int s = 0; s < 512; ++s)
            buffer.setSample (c, s, 0.25f);

    plugin.processBlock (buffer, midi);

    CHECK (buffer.getMagnitude (0, 512) > 0.0f);
}

TEST_CASE ("A file that isn't audio is refused by name", "[cab]")
{
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getChildFile ("celine-cab-" + juce::Uuid().toString());
    REQUIRE (folder.createDirectory());

    const auto notAudio = folder.getChildFile ("lies.wav");
    notAudio.replaceWithText ("this is not a wav file");

    PluginProcessor plugin;
    plugin.prepareToPlay (48000.0, 512);

    auto* output = findOutput (plugin.getSchematic());
    REQUIRE (output != nullptr);

    output->cabEnabled = true;
    output->cabFile = notAudio.getFullPathName();

    const auto problem = plugin.refreshCabinet();
    INFO (problem);
    CHECK (problem.contains ("lies.wav"));

    folder.deleteRecursively();
}

TEST_CASE ("The cabinet is capped at 2048 samples at 48 kHz", "[cab]")
{
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getChildFile ("celine-cab-" + juce::Uuid().toString());
    REQUIRE (folder.createDirectory());

    // Four times the cap, so truncation is unmistakable.
    const auto ir = writeImpulse (folder, "long.wav", PluginProcessor::cabinetImpulseSamples * 4);

    PluginProcessor plugin;
    plugin.prepareToPlay (48000.0, 512);

    auto* output = findOutput (plugin.getSchematic());
    REQUIRE (output != nullptr);

    output->cabEnabled = true;
    output->cabFile = ir.getFullPathName();
    CHECK (plugin.refreshCabinet().isEmpty());
    REQUIRE (waitForCabinet (plugin));

    INFO ("loaded length " << plugin.getCabinetLength());
    CHECK (plugin.getCabinetLength() == PluginProcessor::cabinetImpulseSamples);

    folder.deleteRecursively();
}

TEST_CASE ("A cabinet survives a save and load", "[cab]")
{
    PluginProcessor source;
    source.prepareToPlay (48000.0, 512);

    auto* output = findOutput (source.getSchematic());
    REQUIRE (output != nullptr);

    output->cabEnabled = true;
    output->cabFile = "/some/where/vintage30.wav";

    const auto document = source.createDocument();

    PluginProcessor restored;
    restored.prepareToPlay (48000.0, 512);
    REQUIRE (restored.restoreDocument (document));

    auto* restoredOutput = findOutput (restored.getSchematic());
    REQUIRE (restoredOutput != nullptr);

    CHECK (restoredOutput->cabEnabled);
    CHECK (restoredOutput->cabFile == "/some/where/vintage30.wav");

    // Switched off survives too.
    output->cabEnabled = false;
    const auto offDocument = source.createDocument();

    PluginProcessor second;
    second.prepareToPlay (48000.0, 512);
    REQUIRE (second.restoreDocument (offDocument));

    auto* secondOutput = findOutput (second.getSchematic());
    REQUIRE (secondOutput != nullptr);
    CHECK (! secondOutput->cabEnabled);
    CHECK (secondOutput->cabFile == "/some/where/vintage30.wav");
}

TEST_CASE ("The cabinet is the same duration at every sample rate", "[cab]")
{
    // The cap is a duration (42.7 ms), applied after resampling, so it holds at every
    // session rate.
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getChildFile ("celine-cab-rates");
    folder.createDirectory();

    // A 48 kHz file longer than the cap, so every rate truncates it.
    const auto ir = writeImpulse (folder, "rates.wav", PluginProcessor::cabinetImpulseSamples * 4);

    for (const double rate : { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 })
    {
        PluginProcessor plugin;
        plugin.prepareToPlay (rate, 512);

        auto* output = findOutput (plugin.getSchematic());
        REQUIRE (output != nullptr);

        output->cabEnabled = true;
        output->cabFile = ir.getFullPathName();
        REQUIRE (plugin.refreshCabinet().isEmpty());
        REQUIRE (waitForCabinet (plugin));

        const auto expected = juce::roundToInt (PluginProcessor::cabinetImpulseSamples
                                                * rate / PluginProcessor::cabinetReferenceRate);

        const auto seconds = (double) plugin.getCabinetLength() / rate;

        INFO ("at " << rate << " Hz: " << plugin.getCabinetLength() << " taps, "
                    << seconds * 1000.0 << " ms");

        CHECK (plugin.getCabinetLength() == expected);

        // And the duration itself.
        CHECK (std::abs (seconds - PluginProcessor::cabinetImpulseSamples
                                       / PluginProcessor::cabinetReferenceRate) < 1.0e-4);
    }

    folder.deleteRecursively();
}

TEST_CASE ("A cabinet is audible in the block after it is loaded", "[cab]")
{
    // The response is built on the calling thread and picked up at the next frame
    // boundary, so one block is enough.
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getChildFile ("celine-cab-prompt");
    folder.createDirectory();

    const auto ir = writeImpulse (folder, "prompt.wav", PluginProcessor::cabinetImpulseSamples);

    PluginProcessor plugin;
    plugin.prepareToPlay (48000.0, 512);

    auto* output = findOutput (plugin.getSchematic());
    REQUIRE (output != nullptr);

    output->cabEnabled = true;
    output->cabFile = ir.getFullPathName();

    REQUIRE (plugin.refreshCabinet().isEmpty());

    // Right as soon as the call returns.
    CHECK (plugin.getCabinetLength() == PluginProcessor::cabinetImpulseSamples);

    folder.deleteRecursively();
}

TEST_CASE ("Swapping the cabinet under a running audio thread", "[cab]")
{
    // Loading from the message thread while audio runs must be race-free (juce::dsp::
    // Convolution isn't). Run under ThreadSanitizer, this must stay quiet.
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getChildFile ("celine-cab-swap");
    folder.createDirectory();

    juce::Array<juce::File> cabs;
    for (int i = 0; i < 4; ++i)
        cabs.add (writeImpulse (folder, "swap" + juce::String (i) + ".wav",
                                256 + 256 * i));

    PluginProcessor plugin;
    plugin.prepareToPlay (48000.0, 256);

    auto* output = findOutput (plugin.getSchematic());
    REQUIRE (output != nullptr);

    output->cabEnabled = true;
    output->cabFile = cabs[0].getFullPathName();
    REQUIRE (plugin.refreshCabinet().isEmpty());

    std::atomic<bool> stopping { false }, sawNonFinite { false };
    std::atomic<std::int64_t> blocks { 0 };

    std::thread audio ([&]
    {
        juce::AudioBuffer<float> buffer (2, 256);
        juce::MidiBuffer midi;
        juce::Random random { 55 };

        while (! stopping.load())
        {
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < buffer.getNumSamples(); ++i)
                    buffer.setSample (ch, i, (random.nextFloat() * 2.0f - 1.0f) * 0.25f);

            plugin.processBlock (buffer, midi);

            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < buffer.getNumSamples(); ++i)
                    if (! std::isfinite (buffer.getSample (ch, i)))
                        sawNonFinite.store (true);

            blocks.fetch_add (1);
        }
    });

    for (int round = 0; round < 40; ++round)
    {
        output->cabFile = cabs[round % cabs.size()].getFullPathName();
        plugin.refreshCabinet();
        juce::Thread::sleep (10);
    }

    stopping.store (true);
    audio.join();

    CHECK (blocks.load() > 100);
    CHECK_FALSE (sawNonFinite.load());

    folder.deleteRecursively();
}

TEST_CASE ("PartitionedConvolver mid-frame discardHistory clears pending history immediately", "[cab]")
{
    PartitionedConvolver convolver;
    convolver.prepare (1, 128);

    // Delay IR (impulse at sample 64): feeding an impulse in the first 32 samples leaves
    // energy sitting inside the current FFT frame / overlap-add buffer.
    juce::AudioBuffer<float> delayIr (1, 128);
    delayIr.clear();
    delayIr.setSample (0, 64, 1.0f);
    convolver.setImpulseResponse (delayIr, true);

    juce::AudioBuffer<float> first (1, 32);
    first.clear();
    first.setSample (0, 0, 1.0f);
    convolver.process (first);

    // Swap IR mid-frame with discardHistory = true (e.g., silent IR or fresh unit impulse).
    juce::AudioBuffer<float> unitIr (1, 128);
    unitIr.clear();
    unitIr.setSample (0, 0, 1.0f);
    convolver.setImpulseResponse (unitIr, true);

    // Process 256 samples of silence: zero stale energy from the pre-swap impulse should leak.
    juce::AudioBuffer<float> silence (1, 256);
    silence.clear();
    convolver.process (silence);
    CHECK (silence.getMagnitude (0, 256) == 0.0f);
}

TEST_CASE ("Replacing a loaded cabinet at the same path with invalid data clears the old IR and reports an error", "[cab]")
{
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getChildFile ("celine-cab-samepath-" + juce::Uuid().toString());
    REQUIRE (folder.createDirectory());

    const auto ir = writeImpulse (folder, "cab.wav", 2048);
    const auto origSize = ir.getSize();
    REQUIRE (origSize > 0);

    PluginProcessor plugin;
    plugin.prepareToPlay (48000.0, 512);

    auto* output = findOutput (plugin.getSchematic());
    REQUIRE (output != nullptr);

    output->cabEnabled = true;
    output->cabFile = ir.getFullPathName();
    REQUIRE (plugin.refreshCabinet().isEmpty());
    REQUIRE (plugin.getCabinetLength() == 2048);

    // Overwrite the exact same file path with invalid data of the exact same byte length.
    juce::MemoryBlock garbage (static_cast<size_t> (origSize), true);
    std::memset (garbage.getData(), 'X', garbage.getSize());
    REQUIRE (ir.replaceWithData (garbage.getData(), garbage.getSize()));

    const auto problem = plugin.refreshCabinet();
    CHECK (problem.isNotEmpty());
    CHECK (plugin.getCabinetLength() == 0);

    folder.deleteRecursively();
}

TEST_CASE ("Invalid cabinet selected through PLAY surfaces an error in the console and on return to DESIGN", "[cab][ui][plugin]")
{
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getChildFile ("celine-cab-play-err-" + juce::Uuid().toString());
    REQUIRE (folder.createDirectory());
    const auto badIr = folder.getChildFile ("corrupt.wav");
    REQUIRE (badIr.replaceWithText ("definitely not a wav file"));

    runWithinPluginEditor ([&] (PluginProcessor& plugin)
    {
        auto* editor = plugin.getActiveEditor();
        REQUIRE (editor != nullptr);
        editor->setSize (1280, 840);

        Celine::WorkflowTabs* tabs = nullptr;
        Celine::PlayPage* playPage = nullptr;
        Celine::MessageConsole* console = nullptr;
        std::function<void (juce::Component&)> walk = [&] (juce::Component& c)
        {
            if (auto* t = dynamic_cast<Celine::WorkflowTabs*> (&c)) tabs = t;
            if (auto* p = dynamic_cast<Celine::PlayPage*> (&c)) playPage = p;
            if (auto* cn = dynamic_cast<Celine::MessageConsole*> (&c)) console = cn;
            for (auto* child : c.getChildren()) walk (*child);
        };
        walk (*editor);

        REQUIRE (tabs != nullptr);
        REQUIRE (playPage != nullptr);
        REQUIRE (console != nullptr);

        tabs->setWorkflow (Celine::Workflow::play, juce::sendNotificationSync);
        REQUIRE (playPage->isVisible());

        auto* output = findOutput (plugin.getSchematic());
        REQUIRE (output != nullptr);
        output->cabFile = badIr.getFullPathName();
        output->cabEnabled = true;

        REQUIRE (playPage->onCabinetChanged != nullptr);
        playPage->onCabinetChanged();

        CHECK (console->hasProblems());

        // Returning to DESIGN must show the error console instead of leaving it hidden.
        tabs->setWorkflow (Celine::Workflow::design, juce::sendNotificationSync);
        CHECK (console->isVisible());
        CHECK (console->hasProblems());
    });

    folder.deleteRecursively();
}

TEST_CASE ("Toggling the PLAY cabinet on and off crossfades cleanly without clicks", "[cab]")
{
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getChildFile ("celine-cab-click-" + juce::Uuid().toString());
    REQUIRE (folder.createDirectory());

    // Build an inverting unity-gain delta IR (-1.0 at sample 0) so dry and wet have identical
    // steady-state amplitude & slope, while an uncrossfaded switch between +s and -s would
    // jump by 2*s (>50x normal 100 Hz step) without a fade.
    const auto irFile = folder.getChildFile ("invert.wav");
    {
        juce::AudioBuffer<float> ir (1, 1024);
        ir.clear();
        ir.setSample (0, 0, -1.0f);
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> stream (irFile.createOutputStream());
        REQUIRE (stream != nullptr);
        auto writer = wav.createWriterFor (stream,
                                           juce::AudioFormatWriterOptions{}
                                               .withSampleRate (48000.0)
                                               .withNumChannels (1)
                                               .withBitsPerSample (32)
                                               .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
        REQUIRE (writer != nullptr);
        REQUIRE (writer->writeFromAudioSampleBuffer (ir, 0, ir.getNumSamples()));
    }

    PluginProcessor plugin;
    constexpr double rate = 48000.0;
    constexpr int blockSize = 512;
    plugin.prepareToPlay (rate, blockSize);

    auto* output = findOutput (plugin.getSchematic());
    REQUIRE (output != nullptr);
    output->cabFile = irFile.getFullPathName();
    output->cabEnabled = true;
    REQUIRE (plugin.refreshCabinet().isEmpty());

    juce::MidiBuffer midi;
    int phase = 0;
    auto runSineBlock = [&] ()
    {
        juce::AudioBuffer<float> buf (2, blockSize);
        for (int i = 0; i < blockSize; ++i)
        {
            const float s = 0.25f * std::sin (2.0f * std::numbers::pi_v<float> * 100.0f
                                              * static_cast<float> (phase++) / static_cast<float> (rate));
            buf.setSample (0, i, s);
            buf.setSample (1, i, s);
        }
        plugin.processBlock (buf, midi);
        return buf;
    };

    // Prime steady state with cabinet OFF first to measure the full-scale dry step,
    // since CabinetIrLoader RMS-normalises a delta IR to 0.125x gain.
    output->cabEnabled = false;
    REQUIRE (plugin.refreshCabinet().isEmpty());
    juce::AudioBuffer<float> steadyDry;
    for (int b = 0; b < 4; ++b)
        steadyDry = runSineBlock();

    float dryMaxStep = 0.0f;
    for (int i = 1; i < blockSize; ++i)
        dryMaxStep = juce::jmax (dryMaxStep, std::abs (steadyDry.getSample (0, i) - steadyDry.getSample (0, i - 1)));
    REQUIRE (dryMaxStep > 1.0e-4f);

    // Engage cabinet and prime steady state with cabinet ON.
    output->cabEnabled = true;
    REQUIRE (plugin.refreshCabinet().isEmpty());
    juce::AudioBuffer<float> steady;
    for (int b = 0; b < 4; ++b)
        steady = runSineBlock();

    float wetMaxStep = 0.0f;
    for (int i = 1; i < blockSize; ++i)
        wetMaxStep = juce::jmax (wetMaxStep, std::abs (steady.getSample (0, i) - steady.getSample (0, i - 1)));
    const float baselineMaxStep = juce::jmax (dryMaxStep, wetMaxStep);

    // Disengage cabinet mid-stream and check transition smoothness.
    float prev = steady.getSample (0, blockSize - 1);
    output->cabEnabled = false;
    REQUIRE (plugin.refreshCabinet().isEmpty());

    float offMaxStep = 0.0f;
    for (int b = 0; b < 2; ++b)
    {
        const auto blk = runSineBlock();
        for (int i = 0; i < blockSize; ++i)
        {
            const float cur = blk.getSample (0, i);
            offMaxStep = juce::jmax (offMaxStep, std::abs (cur - prev));
            prev = cur;
        }
    }
    CHECK (offMaxStep < baselineMaxStep * 2.0f);

    // Re-engage cabinet mid-stream and check transition smoothness.
    output->cabEnabled = true;
    REQUIRE (plugin.refreshCabinet().isEmpty());

    float onMaxStep = 0.0f;
    for (int b = 0; b < 2; ++b)
    {
        const auto blk = runSineBlock();
        for (int i = 0; i < blockSize; ++i)
        {
            const float cur = blk.getSample (0, i);
            onMaxStep = juce::jmax (onMaxStep, std::abs (cur - prev));
            prev = cur;
        }
    }
    CHECK (onMaxStep < baselineMaxStep * 2.0f);

    folder.deleteRecursively();
}

TEST_CASE ("Narrow-band IR smoothing preserves low-frequency energy below one FFT bin width", "[cab][ui]")
{
    constexpr double rate = 48000.0;
    constexpr int numSamples = 4096;
    std::vector<float> tone (numSamples, 0.0f);

    // 50 Hz sine tone: at 50 Hz a 1/12-octave band is ~2.9 Hz wide, narrower than the ~5.86 Hz
    // FFT bin spacing of an 8192-point FFT. Fractional-bin integration must preserve the tone's
    // energy instead of collapsing to -300+ dB.
    for (int i = 0; i < numSamples; ++i)
        tone[static_cast<size_t> (i)] = std::sin (2.0f * std::numbers::pi_v<float> * 50.0f
                                                  * static_cast<float> (i) / static_cast<float> (rate));

    const auto analysis = Celine::PlayPage::analyseImpulseResponse (tone.data(), numSamples, rate);
    REQUIRE_FALSE (analysis.silent);
    REQUIRE (analysis.frequencies.size() == analysis.levelsDb.size());
    REQUIRE (! analysis.frequencies.empty());

    // Find the display point closest to 50 Hz.
    size_t nearest = 0;
    float bestDiff = std::abs (analysis.frequencies[0] - 50.0f);
    for (size_t i = 1; i < analysis.frequencies.size(); ++i)
    {
        const float d = std::abs (analysis.frequencies[i] - 50.0f);
        if (d < bestDiff)
        {
            bestDiff = d;
            nearest = i;
        }
    }

    CHECK (analysis.levelsDb[nearest] > -6.0f);
    CHECK (analysis.peakHz == Catch::Approx (50.0f).margin (8.0f));
}

TEST_CASE ("PLAY IR analysis handles FLT_MAX and DC-only impulses safely and tracks same-path revision", "[cab][ui]")
{
    // 1. FLT_MAX / non-finite samples in a 32-bit float IR must never overflow FFT to Inf/NaN.
    {
        std::vector<float> extreme (2048, 0.0f);
        extreme[0] = std::numeric_limits<float>::max();
        extreme[1] = std::numeric_limits<float>::quiet_NaN();
        extreme[2] = std::numeric_limits<float>::infinity();
        extreme[3] = -std::numeric_limits<float>::max() * 0.5f;

        const auto analysis = Celine::PlayPage::analyseImpulseResponse (extreme.data(), static_cast<int> (extreme.size()), 48000.0);
        CHECK_FALSE (analysis.silent);
        REQUIRE_FALSE (analysis.levelsDb.empty());
        for (const float db : analysis.levelsDb)
            REQUIRE (std::isfinite (db));
    }

    // 2. A pure DC IR spanning the full FFT window has zero AC energy in 20 Hz - 20 kHz and
    //    must be marked silent instead of normalising -240 dB to a flat 0 dB curve.
    {
        std::vector<float> dc (32768, 0.5f);
        const auto analysis = Celine::PlayPage::analyseImpulseResponse (dc.data(), static_cast<int> (dc.size()), 48000.0);
        CHECK (analysis.silent);
        CHECK (analysis.levelsDb.empty());
    }

    // 3. Replacing a valid IR at the same path increments getCabinetRevision() even at identical size.
    {
        const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                .getChildFile ("celine-cab-rev-" + juce::Uuid().toString());
        REQUIRE (folder.createDirectory());

        const auto ir = writeImpulse (folder, "same.wav", 1024);
        PluginProcessor plugin;
        plugin.prepareToPlay (48000.0, 512);
        auto* output = findOutput (plugin.getSchematic());
        REQUIRE (output != nullptr);
        output->cabEnabled = true;
        output->cabFile = ir.getFullPathName();
        REQUIRE (plugin.refreshCabinet().isEmpty());
        const auto rev1 = plugin.getCabinetRevision();

        // Overwrite with a different valid IR of the exact same length (1024 samples).
        juce::AudioBuffer<float> alt (1, 1024);
        alt.clear();
        alt.setSample (0, 0, 1.0f);
        alt.setSample (0, 16, -0.5f);
        {
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> stream (ir.createOutputStream());
            REQUIRE (stream != nullptr);
            auto writer = wav.createWriterFor (stream,
                                               juce::AudioFormatWriterOptions{}
                                                   .withSampleRate (48000.0)
                                                   .withNumChannels (1)
                                                   .withBitsPerSample (24));
            REQUIRE (writer != nullptr);
            REQUIRE (writer->writeFromAudioSampleBuffer (alt, 0, alt.getNumSamples()));
        }

        REQUIRE (plugin.refreshCabinet().isEmpty());
        CHECK (plugin.getCabinetRevision() > rev1);
        folder.deleteRecursively();
    }
}
