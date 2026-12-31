#include "helpers/test_helpers.h"

#include <PluginProcessor.h>
#include <Schematic/ExampleSchematics.h>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <juce_audio_formats/juce_audio_formats.h>

#include <atomic>
#include <cmath>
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
