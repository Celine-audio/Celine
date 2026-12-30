#include "helpers/test_helpers.h"

#include <PluginEditor.h>
#include <PluginProcessor.h>
#include <Schematic/ExampleSchematics.h>
#include <dsp/OfflineRenderer.h>
#include <ui/RenderPage.h>

#include <juce_audio_formats/juce_audio_formats.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <numbers>

namespace
{
    struct ScopedTempDir
    {
        juce::File dir;

        ScopedTempDir()
        {
            dir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                      .getChildFile ("celine-render-test-" + juce::Uuid().toString());
            dir.createDirectory();
        }

        ~ScopedTempDir() { dir.deleteRecursively(); }
    };

    /** Builds a clean 1/2 voltage divider (in -> 10k -> out -> 10k -> gnd): predictable
        exact 0.5x linear transfer with zero DC offset or nonlinearity. */
    SchematicModel::Schematic makeHalfDivider()
    {
        using namespace SchematicModel;
        Schematic sheet;

        const int inId = sheet.addElement (ElementType::Input, 0, 0);
        const int r1Id = sheet.addElement (ElementType::Resistor, 6, 0);
        const int r2Id = sheet.addElement (ElementType::Resistor, 10, 4);
        const int outId = sheet.addElement (ElementType::Output, 16, 0);
        const int gndId = sheet.addElement (ElementType::Ground, 10, 10);

        auto* r1 = sheet.findElement (r1Id);
        auto* r2 = sheet.findElement (r2Id);
        r1->orientation = 3; // horizontal: pin 0 at (4, 0), pin 1 at (8, 0)
        r1->value = 10000.0;
        r2->value = 10000.0;

        sheet.addWire (sheet.findElement (inId)->getPinPosition (0), r1->getPinPosition (0));
        sheet.addWire (r1->getPinPosition (1), { 10, 0 });
        sheet.addWire ({ 10, 0 }, sheet.findElement (outId)->getPinPosition (0));
        sheet.addWire ({ 10, 0 }, r2->getPinPosition (0));
        sheet.addWire (r2->getPinPosition (1), sheet.findElement (gndId)->getPinPosition (0));

        return sheet;
    }

    juce::File writeWav (const juce::File& file, const juce::AudioBuffer<float>& buffer, double sampleRate)
    {
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
        REQUIRE (stream != nullptr);

        auto writer = wav.createWriterFor (stream,
                                           juce::AudioFormatWriterOptions{}
                                               .withSampleRate (sampleRate)
                                               .withNumChannels (buffer.getNumChannels())
                                               .withBitsPerSample (32)
                                               .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
        REQUIRE (writer != nullptr);
        REQUIRE (writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples()));
        writer->flush();
        return file;
    }

    juce::AudioBuffer<float> readAudio (const juce::File& file, double& rateOut, int& bitsOut)
    {
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (file));
        REQUIRE (reader != nullptr);

        rateOut = reader->sampleRate;
        bitsOut = static_cast<int> (reader->bitsPerSample);
        juce::AudioBuffer<float> buf (static_cast<int> (reader->numChannels),
                                      static_cast<int> (reader->lengthInSamples));
        REQUIRE (reader->read (&buf, 0, buf.getNumSamples(), 0, true, buf.getNumChannels() > 1));
        return buf;
    }

    float rmsOf (const juce::AudioBuffer<float>& buf, int channel, int start, int count)
    {
        const auto* p = buf.getReadPointer (channel);
        double sum = 0.0;
        for (int i = start; i < start + count; ++i)
            sum += static_cast<double> (p[i]) * static_cast<double> (p[i]);
        return static_cast<float> (std::sqrt (sum / static_cast<double> (count)));
    }
} // namespace

//==============================================================================
TEST_CASE ("OfflineRender inspects audio files and rejects invalid paths", "[render]")
{
    ScopedTempDir tmp;
    constexpr double rate = 48000.0;
    constexpr int frames = 4800;

    juce::AudioBuffer<float> buf (2, frames);
    for (int i = 0; i < frames; ++i)
    {
        const float t = static_cast<float> (i) / static_cast<float> (rate);
        buf.setSample (0, i, 0.5f * std::sin (2.0f * std::numbers::pi_v<float> * 440.0f * t));
        buf.setSample (1, i, 0.25f * std::sin (2.0f * std::numbers::pi_v<float> * 880.0f * t));
    }

    const auto wav = writeWav (tmp.dir.getChildFile ("input.wav"), buf, rate);
    const auto info = OfflineRender::inspectAudioFile (wav);

    REQUIRE (info.ok());
    CHECK (info.sampleRate == Catch::Approx (rate));
    CHECK (info.numChannels == 2);
    CHECK (info.lengthInSamples == frames);
    CHECK (info.durationSeconds == Catch::Approx (0.1));
    CHECK (! info.overview.empty());
    CHECK (info.overview.channels == 2);
    CHECK (info.overview.peakLinear == Catch::Approx (0.5f).margin (0.01f));

    const auto missing = OfflineRender::inspectAudioFile (tmp.dir.getChildFile ("does-not-exist.wav"));
    CHECK_FALSE (missing.ok());
    CHECK (missing.error.isNotEmpty());
}

//==============================================================================
TEST_CASE ("OfflineRender handles L, R, L+R sum, and Stereo channel layouts accurately", "[render]")
{
    ScopedTempDir tmp;
    const auto sheet = makeHalfDivider();

    constexpr double rate = 48000.0;
    constexpr int frames = 2400; // 50 ms

    // Distinct amplitudes on L (0.8 peak) vs R (0.2 peak), orthogonal frequencies (400 Hz vs 1200 Hz).
    juce::AudioBuffer<float> stereoIn (2, frames);
    for (int i = 0; i < frames; ++i)
    {
        const double t = static_cast<double> (i) / rate;
        stereoIn.setSample (0, i, static_cast<float> (0.8 * std::sin (2.0 * std::numbers::pi * 400.0 * t)));
        stereoIn.setSample (1, i, static_cast<float> (0.2 * std::sin (2.0 * std::numbers::pi * 1200.0 * t)));
    }
    const auto stereoFile = writeWav (tmp.dir.getChildFile ("stereo.wav"), stereoIn, rate);

    const float rmsL = rmsOf (stereoIn, 0, 0, frames);
    const float rmsR = rmsOf (stereoIn, 1, 0, frames);

    OfflineRender::Settings base;
    base.format = OfflineRender::OutputFormat::wav32f;
    base.oversamplingFactor = 1;
    base.tailSeconds = 0.0;
    base.applyGains = false;
    base.includeCabinet = false;

    // 1. Left only -> 1-channel mono with 0.5 * L
    {
        auto s = base;
        s.channelLayout = OfflineRender::ChannelLayout::left;
        const auto out = tmp.dir.getChildFile ("out-left.wav");
        const auto res = OfflineRender::render (sheet, {}, stereoFile, out, s);
        INFO ("error: " << res.error);
        REQUIRE (res.ok());
        CHECK (res.outputChannels == 1);
        CHECK (res.framesWritten == frames);

        double r = 0.0;
        int bits = 0;
        const auto buf = readAudio (out, r, bits);
        REQUIRE (buf.getNumChannels() == 1);
        REQUIRE (buf.getNumSamples() == frames);
        CHECK (rmsOf (buf, 0, 0, frames) == Catch::Approx (0.5f * rmsL).margin (0.002f));
    }

    // 2. Right only -> 1-channel mono with 0.5 * R
    {
        auto s = base;
        s.channelLayout = OfflineRender::ChannelLayout::right;
        const auto out = tmp.dir.getChildFile ("out-right.wav");
        const auto res = OfflineRender::render (sheet, {}, stereoFile, out, s);
        INFO ("error: " << res.error);
        REQUIRE (res.ok());
        CHECK (res.outputChannels == 1);

        double r = 0.0;
        int bits = 0;
        const auto buf = readAudio (out, r, bits);
        REQUIRE (buf.getNumChannels() == 1);
        CHECK (rmsOf (buf, 0, 0, frames) == Catch::Approx (0.5f * rmsR).margin (0.002f));
    }

    // 3. L+R sum -> 1-channel mono with 0.5 * (L + R) / 2
    {
        auto s = base;
        s.channelLayout = OfflineRender::ChannelLayout::monoSum;
        const auto out = tmp.dir.getChildFile ("out-sum.wav");
        const auto res = OfflineRender::render (sheet, {}, stereoFile, out, s);
        INFO ("error: " << res.error);
        REQUIRE (res.ok());
        CHECK (res.outputChannels == 1);

        double r = 0.0;
        int bits = 0;
        const auto buf = readAudio (out, r, bits);
        REQUIRE (buf.getNumChannels() == 1);
        const float expectedRms = 0.25f * std::sqrt (rmsL * rmsL + rmsR * rmsR);
        CHECK (rmsOf (buf, 0, 0, frames) == Catch::Approx (expectedRms).margin (0.003f));
    }

    // 4. Stereo -> 2-channel file keeping L and R independent
    {
        auto s = base;
        s.channelLayout = OfflineRender::ChannelLayout::stereo;
        const auto out = tmp.dir.getChildFile ("out-stereo.wav");
        const auto res = OfflineRender::render (sheet, {}, stereoFile, out, s);
        INFO ("error: " << res.error);
        REQUIRE (res.ok());
        CHECK (res.outputChannels == 2);

        double r = 0.0;
        int bits = 0;
        const auto buf = readAudio (out, r, bits);
        REQUIRE (buf.getNumChannels() == 2);
        CHECK (rmsOf (buf, 0, 0, frames) == Catch::Approx (0.5f * rmsL).margin (0.002f));
        CHECK (rmsOf (buf, 1, 0, frames) == Catch::Approx (0.5f * rmsR).margin (0.002f));
    }

    // 5. Mono input rendered to Stereo duplicates ch 0 to both L and R; Right falls back to ch 0.
    juce::AudioBuffer<float> monoIn (1, frames);
    monoIn.copyFrom (0, 0, stereoIn, 0, 0, frames);
    const auto monoFile = writeWav (tmp.dir.getChildFile ("mono.wav"), monoIn, rate);

    {
        auto s = base;
        s.channelLayout = OfflineRender::ChannelLayout::stereo;
        const auto out = tmp.dir.getChildFile ("mono-to-stereo.wav");
        const auto res = OfflineRender::render (sheet, {}, monoFile, out, s);
        REQUIRE (res.ok());

        double r = 0.0;
        int bits = 0;
        const auto buf = readAudio (out, r, bits);
        REQUIRE (buf.getNumChannels() == 2);
        CHECK (rmsOf (buf, 0, 0, frames) == Catch::Approx (0.5f * rmsL).margin (0.002f));
        CHECK (rmsOf (buf, 1, 0, frames) == Catch::Approx (0.5f * rmsL).margin (0.002f));
    }
    {
        auto s = base;
        s.channelLayout = OfflineRender::ChannelLayout::right;
        const auto out = tmp.dir.getChildFile ("mono-right-fallback.wav");
        const auto res = OfflineRender::render (sheet, {}, monoFile, out, s);
        REQUIRE (res.ok());

        double r = 0.0;
        int bits = 0;
        const auto buf = readAudio (out, r, bits);
        REQUIRE (buf.getNumChannels() == 1);
        CHECK (rmsOf (buf, 0, 0, frames) == Catch::Approx (0.5f * rmsL).margin (0.002f));
    }
}

//==============================================================================
TEST_CASE ("OfflineRender exports all supported formats with expected specs", "[render]")
{
    ScopedTempDir tmp;

    SchematicModel::Schematic sheet;
    SchematicModel::Examples::load (sheet, 0);

    constexpr double rate = 44100.0;
    constexpr int frames = 4410; // 100 ms
    juce::AudioBuffer<float> inBuf (2, frames);
    for (int i = 0; i < frames; ++i)
    {
        const double t = static_cast<double> (i) / rate;
        const float v = static_cast<float> (0.3 * std::sin (2.0 * std::numbers::pi * 330.0 * t));
        inBuf.setSample (0, i, v);
        inBuf.setSample (1, i, v);
    }
    const auto inFile = writeWav (tmp.dir.getChildFile ("guitar.wav"), inBuf, rate);

    for (const auto& spec : OfflineRender::allFormats())
    {
        INFO ("format: " << spec.label);
        OfflineRender::Settings s;
        s.format = spec.format;
        s.channelLayout = OfflineRender::ChannelLayout::stereo;
        s.oversamplingFactor = 2;
        s.tailSeconds = 0.05;
        s.includeCabinet = false;

        const auto outFile = tmp.dir.getChildFile (juce::String ("out_") + spec.shortLabel + spec.extension);
        const auto res = OfflineRender::render (sheet, {}, inFile, outFile, s);
        REQUIRE (res.ok());
        REQUIRE (outFile.existsAsFile());
        CHECK (outFile.getSize() > 0);

        double readRate = 0.0;
        int readBits = 0;
        const auto decoded = readAudio (outFile, readRate, readBits);
        CHECK (readRate == Catch::Approx (rate));
        CHECK (decoded.getNumChannels() == 2);
        CHECK (decoded.getNumSamples() > frames);
        CHECK (rmsOf (decoded, 0, 0, frames) > 1.0e-3f);
    }
}

//==============================================================================
TEST_CASE ("OfflineRender oversampling, latency alignment, resampling, gains, and atomic safety", "[render]")
{
    ScopedTempDir tmp;
    const auto sheet = makeHalfDivider();

    // 1. Oversampling latency alignment across 1x, 2x, 4x, 8x, 16x.
    constexpr double rate = 48000.0;
    constexpr int frames = 2048;
    constexpr int pulseIndex = 512;

    juce::AudioBuffer<float> pulse (1, frames);
    pulse.clear();
    // Smooth narrow Hann pulse centred at pulseIndex so all halfband stages preserve peak location.
    for (int k = -16; k <= 16; ++k)
    {
        const double w = 0.5 * (1.0 + std::cos (std::numbers::pi * static_cast<double> (k) / 16.0));
        pulse.setSample (0, pulseIndex + k, static_cast<float> (0.8 * w));
    }
    const auto pulseFile = writeWav (tmp.dir.getChildFile ("pulse.wav"), pulse, rate);

    for (const int os : OfflineRender::oversamplingFactors)
    {
        INFO ("oversampling: " << os << "x");
        OfflineRender::Settings s;
        s.format = OfflineRender::OutputFormat::wav32f;
        s.channelLayout = OfflineRender::ChannelLayout::left;
        s.oversamplingFactor = os;
        s.tailSeconds = 0.0;
        s.applyGains = false;
        s.includeCabinet = false;

        const auto out = tmp.dir.getChildFile ("pulse_" + juce::String (os) + "x.wav");
        std::atomic<float> prog { 0.0f };
        const auto res = OfflineRender::render (sheet, {}, pulseFile, out, s, &prog);
        INFO ("error: " << res.error);
        REQUIRE (res.ok());
        CHECK (prog.load() == Catch::Approx (1.0f));
        CHECK (res.framesWritten == frames);

        double r = 0.0;
        int bits = 0;
        const auto decoded = readAudio (out, r, bits);
        REQUIRE (decoded.getNumSamples() == frames);

        int peakIdx = 0;
        float peakVal = 0.0f;
        for (int i = 0; i < frames; ++i)
        {
            if (decoded.getSample (0, i) > peakVal)
            {
                peakVal = decoded.getSample (0, i);
                peakIdx = i;
            }
        }
        CHECK (std::abs (peakIdx - pulseIndex) <= 1);
        CHECK (peakVal == Catch::Approx (0.4f).margin (0.03f));
    }

    // 2. Resampling 44.1 kHz -> 96 kHz + input/output gain (+6 dB => ~2x amplitude).
    {
        constexpr double inRate = 44100.0;
        constexpr int inFrames = 2205; // 50 ms
        juce::AudioBuffer<float> sine (1, inFrames);
        for (int i = 0; i < inFrames; ++i)
            sine.setSample (0, i, static_cast<float> (0.4 * std::sin (2.0 * std::numbers::pi * 440.0 * static_cast<double> (i) / inRate)));
        const auto sineFile = writeWav (tmp.dir.getChildFile ("sine44.wav"), sine, inRate);

        OfflineRender::Settings s;
        s.format = OfflineRender::OutputFormat::wav32f;
        s.channelLayout = OfflineRender::ChannelLayout::left;
        s.oversamplingFactor = 1;
        s.targetSampleRate = 96000.0;
        s.applyGains = true;
        s.inputGainDb = 6.0206; // +6 dB (~2x) cancels the 0.5x divider -> ~0.4 peak
        s.outputGainDb = 0.0;
        s.tailSeconds = 0.0;
        s.includeCabinet = false;

        const auto out = tmp.dir.getChildFile ("sine96.wav");
        const auto res = OfflineRender::render (sheet, {}, sineFile, out, s);
        REQUIRE (res.ok());

        double r = 0.0;
        int bits = 0;
        const auto decoded = readAudio (out, r, bits);
        CHECK (r == Catch::Approx (96000.0));
        CHECK (decoded.getNumSamples() == Catch::Approx (4800).margin (4));
        CHECK (rmsOf (decoded, 0, 400, 3600) == Catch::Approx (0.4f / std::sqrt (2.0f)).margin (0.015f));
    }

    // 3. Cancellation leaves an existing destination file completely intact.
    {
        const auto protectedFile = tmp.dir.getChildFile ("keep-me.wav");
        protectedFile.replaceWithText ("ORIGINAL_SENTINEL");

        OfflineRender::Settings s;
        s.channelLayout = OfflineRender::ChannelLayout::left;
        s.oversamplingFactor = 1;

        const auto res = OfflineRender::render (sheet, {}, pulseFile, protectedFile, s, nullptr, [] { return true; });
        CHECK (res.cancelled);
        CHECK_FALSE (res.ok());
        CHECK (protectedFile.loadFileAsString() == "ORIGINAL_SENTINEL");
    }

    // 4. In-place overwrite (outputFile == inputFile) succeeds cleanly.
    {
        const auto inPlace = writeWav (tmp.dir.getChildFile ("inplace.wav"), pulse, rate);
        OfflineRender::Settings s;
        s.format = OfflineRender::OutputFormat::wav24;
        s.channelLayout = OfflineRender::ChannelLayout::left;
        s.oversamplingFactor = 1;
        s.tailSeconds = 0.0;
        s.applyGains = false;
        s.includeCabinet = false;

        const auto res = OfflineRender::render (sheet, {}, inPlace, inPlace, s);
        REQUIRE (res.ok());
        CHECK (inPlace.existsAsFile());
        CHECK_FALSE (res.peakOverZero);
    }

    // 5. Peak above 0 dBFS is flagged even on 32-bit float so the UI highlights it in red.
    {
        OfflineRender::Settings s;
        s.format = OfflineRender::OutputFormat::wav32f;
        s.channelLayout = OfflineRender::ChannelLayout::left;
        s.oversamplingFactor = 1;
        s.tailSeconds = 0.0;
        s.applyGains = true;
        s.inputGainDb = 18.0; // drives 0.8 * 0.5 * ~8 -> > 1.0 linear (> 0 dBFS)
        s.outputGainDb = 0.0;
        s.includeCabinet = false;

        const auto hotOut = tmp.dir.getChildFile ("hot32f.wav");
        const auto res = OfflineRender::render (sheet, {}, pulseFile, hotOut, s);
        REQUIRE (res.ok());
        CHECK (res.peakDb > 0.0f);
        CHECK (res.peakOverZero);
    }
}

//==============================================================================
TEST_CASE ("RENDER tab integrates into PluginEditor beside the schematic pane", "[render][plugin][ui]")
{
    runWithinPluginEditor ([] (PluginProcessor& plugin)
    {
        auto* editor = plugin.getActiveEditor();
        REQUIRE (editor != nullptr);
        editor->setSize (1280, 840);

        Celine::WorkflowTabs* tabs = nullptr;
        Celine::RenderPage* renderPage = nullptr;
        Celine::TestPage* testPage = nullptr;
        Celine::SchematicCanvas* canvas = nullptr;
        Celine::ControlStrip* strip = nullptr;

        std::function<void (juce::Component&)> walk = [&] (juce::Component& c)
        {
            if (auto* t = dynamic_cast<Celine::WorkflowTabs*> (&c)) tabs = t;
            if (auto* r = dynamic_cast<Celine::RenderPage*> (&c)) renderPage = r;
            if (auto* b = dynamic_cast<Celine::TestPage*> (&c)) testPage = b;
            if (auto* s = dynamic_cast<Celine::SchematicCanvas*> (&c)) canvas = s;
            if (auto* k = dynamic_cast<Celine::ControlStrip*> (&c); k != nullptr && strip == nullptr) strip = k;

            for (auto* child : c.getChildren())
                walk (*child);
        };
        walk (*editor);

        REQUIRE (tabs != nullptr);
        REQUIRE (renderPage != nullptr);
        REQUIRE (testPage != nullptr);
        REQUIRE (canvas != nullptr);

        // Start on DESIGN: RenderPage hidden.
        tabs->setWorkflow (Celine::Workflow::design, juce::sendNotificationSync);
        CHECK_FALSE (renderPage->isVisible());
        CHECK_FALSE (testPage->isVisible());

        // Default Render settings: tail off, empty initial status, alphabetical format dropdown.
        CHECK (renderPage->getSettings().tailSeconds == Catch::Approx (0.0));
        CHECK (renderPage->getStatusText().isEmpty());

        juce::ComboBox* formatBox = nullptr;
        for (auto* child : renderPage->getChildren())
            if (auto* box = dynamic_cast<juce::ComboBox*> (child); box != nullptr && box->getNumItems() == OfflineRender::numOutputFormats)
                formatBox = box;
        REQUIRE (formatBox != nullptr);
        CHECK (formatBox->getText() == "WAV 24-bit");
        CHECK (formatBox->getItemText (0) == "AIFF 16-bit");
        CHECK (formatBox->getItemText (1) == "AIFF 24-bit");
        CHECK (formatBox->getItemText (2) == "FLAC 16-bit");
        CHECK (formatBox->getItemText (3) == "FLAC 24-bit");
        CHECK (formatBox->getItemText (4) == "OGG Vorbis");
        CHECK (formatBox->getItemText (5) == "WAV 16-bit");
        CHECK (formatBox->getItemText (6) == "WAV 24-bit");
        CHECK (formatBox->getItemText (7) == "WAV 32-bit float");

        // Switch to RENDER: RenderPage visible beside canvas, TestPage hidden.
        tabs->setWorkflow (Celine::Workflow::render, juce::sendNotificationSync);
        CHECK (plugin.workflow == static_cast<int> (Celine::Workflow::render));
        CHECK (renderPage->isVisible());
        CHECK_FALSE (testPage->isVisible());
        CHECK (canvas->isVisible());
        CHECK (renderPage->getWidth() >= 600);
        CHECK (renderPage->getHeight() >= 400);

        // Switch directly RENDER -> BENCH -> RENDER -> PLAY -> DESIGN.
        tabs->setWorkflow (Celine::Workflow::bench, juce::sendNotificationSync);
        CHECK (testPage->isVisible());
        CHECK_FALSE (renderPage->isVisible());

        tabs->setWorkflow (Celine::Workflow::render, juce::sendNotificationSync);
        CHECK (renderPage->isVisible());
        CHECK_FALSE (testPage->isVisible());

        tabs->setWorkflow (Celine::Workflow::play, juce::sendNotificationSync);
        CHECK_FALSE (renderPage->isVisible());
        CHECK_FALSE (canvas->isVisible());

        tabs->setWorkflow (Celine::Workflow::design, juce::sendNotificationSync);
        CHECK_FALSE (renderPage->isVisible());
        CHECK (canvas->isVisible());

        // Bottom-right build warning console appears on BENCH and RENDER when the circuit
        // is modified since last build or when the last build failed.
        Celine::RebuildButton* rebuildBtn = nullptr;
        std::function<void (juce::Component&)> findRebuild = [&] (juce::Component& c)
        {
            if (auto* b = dynamic_cast<Celine::RebuildButton*> (&c)) rebuildBtn = b;
            for (auto* child : c.getChildren()) findRebuild (*child);
        };
        findRebuild (*editor);
        REQUIRE (rebuildBtn != nullptr);

        // Add an unfilled 0-ohm resistor to mark pendingRebuild.
        plugin.getSchematic().addElement (SchematicModel::ElementType::Resistor, 20, 20);
        if (canvas->onSchematicChanged)
            canvas->onSchematicChanged();

        tabs->setWorkflow (Celine::Workflow::render, juce::sendNotificationSync);
        CHECK (rebuildBtn->isPending());

        // Trigger Rebuild on an invalid sheet (remove Output) -> red failed build notice.
        for (const auto& el : plugin.getSchematic().getElements())
        {
            if (el.type == SchematicModel::ElementType::Output)
            {
                plugin.getSchematic().removeElement (el.id);
                break;
            }
        }
        REQUIRE (rebuildBtn->onClick != nullptr);
        rebuildBtn->onClick();
        CHECK (plugin.didLastBuildFail());
        CHECK (rebuildBtn->isFailed());

        tabs->setWorkflow (Celine::Workflow::bench, juce::sendNotificationSync);
        CHECK (testPage->isVisible());
        CHECK (plugin.didLastBuildFail());
    });
}

//==============================================================================
TEST_CASE ("RENDER tab visual snapshot", "[.renderpicture]")
{
    ScopedTempDir tmp;

    runWithinPluginEditor ([&] (PluginProcessor& plugin)
    {
        auto* editor = plugin.getActiveEditor();
        REQUIRE (editor != nullptr);
        editor->setSize (1280, 840);

        Celine::WorkflowTabs* tabs = nullptr;
        Celine::RenderPage* renderPage = nullptr;
        std::function<void (juce::Component&)> walk = [&] (juce::Component& c)
        {
            if (auto* t = dynamic_cast<Celine::WorkflowTabs*> (&c)) tabs = t;
            if (auto* r = dynamic_cast<Celine::RenderPage*> (&c)) renderPage = r;
            for (auto* child : c.getChildren()) walk (*child);
        };
        walk (*editor);
        REQUIRE (tabs != nullptr);
        REQUIRE (renderPage != nullptr);

        tabs->setWorkflow (Celine::Workflow::render, juce::sendNotificationSync);
        editor->resized();

        const auto snap = [&] (const juce::String& name)
        {
            const auto img = editor->createComponentSnapshot (editor->getLocalBounds());
            const auto out = juce::File ("/tmp").getChildFile (name);
            out.deleteFile();
            if (auto stream = out.createOutputStream())
            {
                juce::PNGImageFormat png;
                png.writeImageToStream (img, *stream);
            }
        };

        snap ("render-tab-empty.png");

        // Load a dynamic guitar-like decaying stereo audio file and render it through the circuit.
        constexpr double rate = 48000.0;
        constexpr int frames = 48000; // 1 s
        juce::AudioBuffer<float> buf (2, frames);
        for (int i = 0; i < frames; ++i)
        {
            const double t = static_cast<double> (i) / rate;
            const double envL = std::exp (-3.0 * std::fmod (t, 0.25)) * (0.45 + 0.35 * std::sin (2.0 * std::numbers::pi * 1.5 * t));
            const double envR = std::exp (-2.5 * std::fmod (t + 0.125, 0.25)) * (0.35 + 0.25 * std::cos (2.0 * std::numbers::pi * 1.5 * t));
            buf.setSample (0, i, static_cast<float> (envL * (0.7 * std::sin (2.0 * std::numbers::pi * 110.0 * t)
                                                             + 0.3 * std::sin (2.0 * std::numbers::pi * 330.0 * t))));
            buf.setSample (1, i, static_cast<float> (envR * (0.7 * std::sin (2.0 * std::numbers::pi * 165.0 * t)
                                                             + 0.3 * std::sin (2.0 * std::numbers::pi * 495.0 * t))));
        }
        const auto inFile = writeWav (tmp.dir.getChildFile ("riff_take04.wav"), buf, rate);
        const auto outFile = tmp.dir.getChildFile ("riff_take04_celine.wav");

        plugin.renderState.source = std::make_shared<const OfflineRender::SourceInfo> (
            OfflineRender::inspectAudioFile (inFile));
        auto hotSettings = plugin.renderState.settings;
        hotSettings.format = OfflineRender::OutputFormat::wav32f;
        hotSettings.applyGains = true;
        hotSettings.outputGainDb = 18.0;
        plugin.renderState.settings = hotSettings;
        plugin.renderState.lastResult = std::make_shared<const OfflineRender::Result> (
            OfflineRender::render (plugin.getSchematic(), {}, inFile, outFile, hotSettings));

        // Modify the circuit without rebuilding so the bottom-right warning console appears.
        plugin.getSchematic().addElement (SchematicModel::ElementType::Resistor, 20, 20);
        if (auto* canvas = [&]() -> Celine::SchematicCanvas* {
                Celine::SchematicCanvas* found = nullptr;
                std::function<void (juce::Component&)> findC = [&] (juce::Component& c) {
                    if (auto* sc = dynamic_cast<Celine::SchematicCanvas*> (&c)) found = sc;
                    for (auto* child : c.getChildren()) findC (*child);
                };
                findC (*editor);
                return found;
            }(); canvas != nullptr && canvas->onSchematicChanged)
            canvas->onSchematicChanged();

        renderPage->sheetChanged();
        renderPage->resized();
        tabs->setWorkflow (Celine::Workflow::design, juce::sendNotificationSync);
        tabs->setWorkflow (Celine::Workflow::render, juce::sendNotificationSync);
        snap ("render-tab-rendered.png");

        // Trigger a build failure (remove Output terminal) and capture BENCH's red warning console.
        for (const auto& el : plugin.getSchematic().getElements())
        {
            if (el.type == SchematicModel::ElementType::Output)
            {
                plugin.getSchematic().removeElement (el.id);
                break;
            }
        }
        tabs->setWorkflow (Celine::Workflow::bench, juce::sendNotificationSync);
        editor->resized();
        if (auto* rebuildBtn = [&]() -> Celine::RebuildButton* {
                Celine::RebuildButton* found = nullptr;
                std::function<void (juce::Component&)> findB = [&] (juce::Component& c) {
                    if (auto* b = dynamic_cast<Celine::RebuildButton*> (&c)) found = b;
                    for (auto* child : c.getChildren()) findB (*child);
                };
                findB (*editor);
                return found;
            }(); rebuildBtn != nullptr && rebuildBtn->onClick != nullptr)
            rebuildBtn->onClick();
        snap ("bench-tab-failed.png");

        // Switch back to DESIGN to inspect the matching console styling on the main window.
        tabs->setWorkflow (Celine::Workflow::design, juce::sendNotificationSync);
        editor->resized();
        snap ("design-console.png");

        // Render an 8-scope TraceWindow to visually verify column alignment.
        std::vector<Celine::TraceWindow::Trace> eightScopes;
        for (int i = 1; i <= 8; ++i)
            eightScopes.push_back ({ i, "Scope " + juce::String (i) });
        Celine::TraceWindow tw;
        tw.setTraces ({}, eightScopes);
        tw.setSize (700, tw.getPreferredHeight (700));
        const auto twImg = tw.createComponentSnapshot (tw.getLocalBounds());
        const auto twFile = juce::File ("/tmp/trace-legend.png");
        twFile.deleteFile();
        if (auto s = twFile.createOutputStream())
        {
            juce::PNGImageFormat png;
            png.writeImageToStream (twImg, *s);
        }
    });
}
