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

        // Switch to RENDER: full-page workflow (covers page like PLAY; hides canvas, TestPage, ControlStrip).
        tabs->setWorkflow (Celine::Workflow::render, juce::sendNotificationSync);
        CHECK (plugin.workflow == static_cast<int> (Celine::Workflow::render));
        CHECK (renderPage->isVisible());
        CHECK_FALSE (testPage->isVisible());
        CHECK_FALSE (canvas->isVisible());
        if (strip != nullptr)
            CHECK_FALSE (strip->isVisible());
        CHECK (renderPage->getWidth() >= 1100);
        CHECK (renderPage->getHeight() >= 650);

        // Switch directly RENDER -> BENCH -> RENDER -> PLAY -> DESIGN.
        tabs->setWorkflow (Celine::Workflow::bench, juce::sendNotificationSync);
        CHECK (testPage->isVisible());
        CHECK_FALSE (renderPage->isVisible());
        CHECK (canvas->isVisible());

        tabs->setWorkflow (Celine::Workflow::render, juce::sendNotificationSync);
        CHECK (renderPage->isVisible());
        CHECK_FALSE (testPage->isVisible());
        CHECK_FALSE (canvas->isVisible());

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
TEST_CASE ("OfflineRender batch naming, deduplication, and multi-setting rendering", "[render]")
{
    ScopedTempDir tmp;

    // 1. formatControlSnapshot disambiguates colliding initials and formats pots & switches.
    {
        auto makeCtrl = [] (SchematicModel::LiveControl::Kind kind, const char* name, int id, int positions)
        {
            SchematicModel::LiveControl c;
            c.kind = kind;
            c.name = name;
            c.elementIds = { id };
            c.positions = positions;
            return c;
        };

        std::vector<SchematicModel::LiveControl> controls {
            makeCtrl (SchematicModel::LiveControl::Kind::Pot, "Drive", 1, 2),
            makeCtrl (SchematicModel::LiveControl::Kind::Pot, "Depth", 2, 2),
            makeCtrl (SchematicModel::LiveControl::Kind::Pot, "Volume", 3, 2),
            makeCtrl (SchematicModel::LiveControl::Kind::Switch, "Boost", 4, 2),
            makeCtrl (SchematicModel::LiveControl::Kind::Switch, "Mode", 5, 3)
        };

        const auto snap = OfflineRender::formatControlSnapshot (controls, { 0.73f, 0.5f, 1.0f, 1.0f, 0.5f });
        CHECK (snap == "DR7.3 DE5 V10 B:ON M:2");
    }

    // 2. uniqueBatchOutputFile keeps decimal dots and deduplicates case-insensitively.
    {
        std::set<juce::String> used;
        const auto in = tmp.dir.getChildFile ("riff.wav");
        const auto f1 = OfflineRender::uniqueBatchOutputFile (in, tmp.dir, "V5 T2 D7.3", OfflineRender::OutputFormat::wav24, used);
        const auto f2 = OfflineRender::uniqueBatchOutputFile (in, tmp.dir, "v5 t2 d7.3", OfflineRender::OutputFormat::wav24, used);
        const auto f3 = OfflineRender::uniqueBatchOutputFile (in, tmp.dir, "V5 T2 D7.3", OfflineRender::OutputFormat::wav24, used);
        CHECK (f1.getFileName() == "riff_V5_T2_D7.3.wav");
        CHECK (f2.getFileName() == "riff_v5_t2_d7.3_2.wav");
        CHECK (f3.getFileName() == "riff_V5_T2_D7.3_3.wav");
    }

    // 3. End-to-end batch rendering on a potentiometer divider: 3 distinct positions + duplicate name + >0 dBFS.
    SchematicModel::Schematic sheet;
    {
        using namespace SchematicModel;
        const int inId = sheet.addElement (ElementType::Input, 0, 2);
        const int potId = sheet.addElement (ElementType::Potentiometer, 8, 4);
        const int outId = sheet.addElement (ElementType::Output, 18, 4);
        const int gndId = sheet.addElement (ElementType::Ground, 8, 10);

        auto* pot = sheet.findElement (potId);
        REQUIRE (pot != nullptr);
        pot->label = "Level";
        pot->value = 10000.0;
        pot->setControlPosition (0.5f);

        // Pot pins: 0 = pin 1 (top, {0,-2}), 1 = wiper ({3,0}), 2 = pin 3 (bottom, {0,2}).
        sheet.addWire (sheet.findElement (inId)->getPinPosition (0), pot->getPinPosition (0));
        sheet.addWire (pot->getPinPosition (1), sheet.findElement (outId)->getPinPosition (0));
        sheet.addWire (pot->getPinPosition (2), sheet.findElement (gndId)->getPinPosition (0));
    }

    const int potId = [&]
    {
        for (const auto& el : sheet.getElements())
            if (el.type == SchematicModel::ElementType::Potentiometer)
                return el.id;
        return -1;
    }();
    REQUIRE (potId >= 0);

    constexpr double rate = 48000.0;
    constexpr int frames = 2400;
    juce::AudioBuffer<float> sine (1, frames);
    for (int i = 0; i < frames; ++i)
        sine.setSample (0, i, static_cast<float> (0.5 * std::sin (2.0 * std::numbers::pi * 440.0 * static_cast<double> (i) / rate)));
    const auto inFile = writeWav (tmp.dir.getChildFile ("take.wav"), sine, rate);

    const auto outDir = tmp.dir.getChildFile ("batch-out");

    OfflineRender::Settings baseSettings;
    baseSettings.format = OfflineRender::OutputFormat::wav32f;
    baseSettings.channelLayout = OfflineRender::ChannelLayout::left;
    baseSettings.oversamplingFactor = 1;
    baseSettings.tailSeconds = 0.0;
    baseSettings.applyGains = true;
    baseSettings.includeCabinet = false;

    std::vector<OfflineRender::BatchEntry> entries (4);
    entries[0].name = "Low";
    entries[0].controlValues = { { potId, 0.2f } };
    entries[1].name = "Mid";
    entries[1].controlValues = { { potId, 0.6f } };
    entries[2].name = "Mid"; // deliberate duplicate name -> must not overwrite entries[1]
    entries[2].controlValues = { { potId, 1.0f } };
    entries[3].name = "Hot";
    entries[3].controlValues = { { potId, 1.0f } };
    entries[3].outputGainDb = 12.0; // 0.5 * 4.0 = 2.0 linear -> > 0 dBFS

    std::atomic<int> activeIdx { -1 };
    std::atomic<float> itemProg { 0.0f };
    int callbackCount = 0;

    const auto batch = OfflineRender::renderBatch (
        sheet, inFile, outDir, baseSettings, entries, &activeIdx, &itemProg,
        [&] (size_t idx, const OfflineRender::Result& r)
        {
            CHECK (idx == static_cast<size_t> (callbackCount));
            CHECK (r.ok());
            ++callbackCount;
        });

    INFO ("batch error: " << batch.error);
    REQUIRE (batch.ok());
    CHECK (callbackCount == 4);
    CHECK (batch.succeeded == 4);
    CHECK (batch.failed == 0);
    CHECK (batch.overZeroCount == 1);
    CHECK (activeIdx.load() == -1);
    REQUIRE (batch.itemResults.size() == 4);

    // Every entry got a distinct file and monotonically increasing RMS matching pot & gain.
    CHECK (batch.itemResults[0].outputFile.getFileName() == "take_Low.wav");
    CHECK (batch.itemResults[1].outputFile.getFileName() == "take_Mid.wav");
    CHECK (batch.itemResults[2].outputFile.getFileName() == "take_Mid_2.wav");
    CHECK (batch.itemResults[3].outputFile.getFileName() == "take_Hot.wav");
    CHECK (batch.itemResults[3].peakOverZero);

    std::array<float, 4> rms {};
    for (size_t i = 0; i < 4; ++i)
    {
        REQUIRE (batch.itemResults[i].outputFile.existsAsFile());
        double r = 0.0;
        int bits = 0;
        const auto decoded = readAudio (batch.itemResults[i].outputFile, r, bits);
        REQUIRE (decoded.getNumSamples() == frames);
        rms[i] = rmsOf (decoded, 0, 0, frames);
    }

    CHECK (rms[0] < rms[1]);
    CHECK (rms[1] < rms[2]);
    CHECK (rms[2] < rms[3]);
    CHECK (rms[1] / rms[0] == Catch::Approx (3.0f).margin (0.08f));
    CHECK (rms[2] / rms[0] == Catch::Approx (5.0f).margin (0.12f));

    // 4. Cancellation after the first item stops early without rendering remaining entries.
    const auto cancelDir = tmp.dir.getChildFile ("batch-cancel");
    int doneBeforeCancel = 0;
    const auto cancelled = OfflineRender::renderBatch (
        sheet, inFile, cancelDir, baseSettings, entries, nullptr, nullptr,
        [&] (size_t, const OfflineRender::Result& r)
        {
            if (r.ok())
                ++doneBeforeCancel;
        },
        [&] { return doneBeforeCancel >= 1; });

    CHECK (cancelled.cancelled);
    CHECK_FALSE (cancelled.ok());
    CHECK (cancelled.succeeded == 1);
}

//==============================================================================
TEST_CASE ("OfflineRender parses numeric ranges, switch specs, and matrix Cartesian products", "[render]")
{
    // 1. User's canonical stepped range syntax: 5-9-.5 -> 5, 5.5, 6, ..., 9
    {
        const auto r = OfflineRender::parseNumericRangeSpec ("5-9-.5", 0.0, 10.0, 5.0, 1.0, true);
        REQUIRE (r.ok());
        REQUIRE (r.values.size() == 9);
        for (size_t i = 0; i < 9; ++i)
            CHECK (r.values[i] == Catch::Approx (5.0 + 0.5 * static_cast<double> (i)));
    }

    // 2. Default step, descending ranges, non-exact end, mixed list + range, percentages, empty default.
    {
        const auto defStep = OfflineRender::parseNumericRangeSpec ("5-9", 0.0, 10.0, 5.0);
        REQUIRE (defStep.ok());
        CHECK (defStep.values == std::vector<double> { 5, 6, 7, 8, 9 });

        const auto desc = OfflineRender::parseNumericRangeSpec ("9-5-2", 0.0, 10.0, 5.0);
        REQUIRE (desc.ok());
        CHECK (desc.values == std::vector<double> { 9, 7, 5 });

        const auto nonExact = OfflineRender::parseNumericRangeSpec ("5-9-1.5", 0.0, 10.0, 5.0);
        REQUIRE (nonExact.ok());
        CHECK (nonExact.values == std::vector<double> { 5.0, 6.5, 8.0 });

        const auto mixed = OfflineRender::parseNumericRangeSpec ("0, 5-7-1, 10", 0.0, 10.0, 5.0);
        REQUIRE (mixed.ok());
        CHECK (mixed.values == std::vector<double> { 0, 5, 6, 7, 10 });

        const auto pct = OfflineRender::parseNumericRangeSpec ("50%-100%-25%", 0.0, 10.0, 5.0, 1.0, true);
        REQUIRE (pct.ok());
        CHECK (pct.values == std::vector<double> { 5.0, 7.5, 10.0 });

        const auto wordForm = OfflineRender::parseNumericRangeSpec ("2 to 6 step 2", 0.0, 10.0, 5.0);
        REQUIRE (wordForm.ok());
        CHECK (wordForm.values == std::vector<double> { 2, 4, 6 });

        const auto emptyDefault = OfflineRender::parseNumericRangeSpec ("   ", 0.0, 10.0, 7.3);
        REQUIRE (emptyDefault.ok());
        CHECK (emptyDefault.values == std::vector<double> { 7.3 });
    }

    // 3. Negative dB gain ranges (-12-12-6, -12--6-3, -12..12:6, single -6).
    {
        const auto g1 = OfflineRender::parseNumericRangeSpec ("-12-12-6", -40.0, 40.0, 0.0, 3.0);
        REQUIRE (g1.ok());
        CHECK (g1.values == std::vector<double> { -12, -6, 0, 6, 12 });

        const auto g2 = OfflineRender::parseNumericRangeSpec ("-12--6-3", -40.0, 40.0, 0.0, 3.0);
        REQUIRE (g2.ok());
        CHECK (g2.values == std::vector<double> { -12, -9, -6 });

        const auto g3 = OfflineRender::parseNumericRangeSpec ("-12..12:6", -40.0, 40.0, 0.0, 3.0);
        REQUIRE (g3.ok());
        CHECK (g3.values == std::vector<double> { -12, -6, 0, 6, 12 });

        const auto g4 = OfflineRender::parseNumericRangeSpec ("-6", -40.0, 40.0, 0.0, 3.0);
        REQUIRE (g4.ok());
        CHECK (g4.values == std::vector<double> { -6 });
    }

    // 4. Error handling: zero/negative step, out of bounds, garbage, >101 steps.
    {
        CHECK_FALSE (OfflineRender::parseNumericRangeSpec ("5-9-0", 0.0, 10.0, 5.0).ok());
        CHECK_FALSE (OfflineRender::parseNumericRangeSpec ("5-9--1", 0.0, 10.0, 5.0).ok());
        CHECK_FALSE (OfflineRender::parseNumericRangeSpec ("5-12", 0.0, 10.0, 5.0).ok());
        CHECK_FALSE (OfflineRender::parseNumericRangeSpec ("abc", 0.0, 10.0, 5.0).ok());
        CHECK_FALSE (OfflineRender::parseNumericRangeSpec ("5-9-", 0.0, 10.0, 5.0).ok());
        CHECK_FALSE (OfflineRender::parseNumericRangeSpec ("0-10-.01", 0.0, 10.0, 5.0).ok());
    }

    // 5. Switch spec parsing (2-position and 3-position).
    {
        const auto s2 = OfflineRender::parseSwitchSpec ("OFF, ON", 2, 0);
        REQUIRE (s2.ok());
        CHECK (s2.values == std::vector<double> { 0, 1 });

        const auto sAll = OfflineRender::parseSwitchSpec ("ALL", 2, 0);
        REQUIRE (sAll.ok());
        CHECK (sAll.values == std::vector<double> { 0, 1 });

        const auto s3 = OfflineRender::parseSwitchSpec ("1-3", 3, 0);
        REQUIRE (s3.ok());
        CHECK (s3.values == std::vector<double> { 0, 1, 2 });

        const auto s3Off = OfflineRender::parseSwitchSpec ("OFF", 3, 0, 1);
        REQUIRE (s3Off.ok());
        CHECK (s3Off.values == std::vector<double> { 1 });

        CHECK_FALSE (OfflineRender::parseSwitchSpec ("4", 3, 0).ok());
        CHECK_FALSE (OfflineRender::parseSwitchSpec ("MAYBE", 2, 0).ok());
    }

    // 6. TableRow Cartesian expansion & smart naming.
    {
        auto makeCtrl = [] (SchematicModel::LiveControl::Kind kind, const char* name, int id, int positions)
        {
            SchematicModel::LiveControl c;
            c.kind = kind;
            c.name = name;
            c.elementIds = { id };
            c.positions = positions;
            return c;
        };

        std::vector<SchematicModel::LiveControl> controls {
            makeCtrl (SchematicModel::LiveControl::Kind::Pot, "Volume", 10, 2),
            makeCtrl (SchematicModel::LiveControl::Kind::Pot, "Tone", 20, 2),
            makeCtrl (SchematicModel::LiveControl::Kind::Switch, "Boost", 30, 2)
        };

        OfflineRender::TableRow row;
        row.label = "Lead";
        row.controlSpecs[10] = "7";
        row.controlSpecs[20] = "5-9-2"; // 5, 7, 9 (3)
        row.controlSpecs[30] = "ALL";   // OFF, ON (2)
        row.inputGainSpec = "0";
        row.outputGainSpec = "-6";

        const auto exp = OfflineRender::expandTableRow (
            row, 0, controls, { 0.5f, 0.5f, 0.0f }, 0.0, 0.0, true, 256,
            OfflineRender::LevelUnit::dbfs, "Diode Clipper");
        REQUIRE (exp.ok());
        REQUIRE (exp.entries.size() == 6);
        CHECK (exp.entries[0].name == "Lead T5 B:OFF");
        CHECK (exp.entries[0].fileStem == "Lead - V7 T5 B_OFF - IN0dBFS OUT-6dBFS");
        CHECK (exp.entries[5].fileStem == "Lead - V7 T9 B_ON - IN0dBFS OUT-6dBFS");
        CHECK (exp.entries[0].sourceRowIndex == 0);

        // Blank label defaults to schematic name: "<Schematic> - <All knobs> - <IN/OUT>" always.
        OfflineRender::TableRow defaultLabelRow;
        defaultLabelRow.controlSpecs[10] = "7";
        defaultLabelRow.controlSpecs[20] = "5";
        defaultLabelRow.controlSpecs[30] = "OFF";
        defaultLabelRow.inputGainSpec = "0";
        defaultLabelRow.outputGainSpec = "-6";
        const auto expDef = OfflineRender::expandTableRow (
            defaultLabelRow, 0, controls, { 0.5f, 0.5f, 0.0f }, 0.0, 0.0, true, 256,
            OfflineRender::LevelUnit::dbfs, "EVH 5150 III");
        REQUIRE (expDef.ok());
        REQUIRE (expDef.entries.size() == 1);
        CHECK (expDef.entries[0].fileStem == "EVH 5150 III - V7 T5 B_OFF - IN0dBFS OUT-6dBFS");

        // dBu conversions match PluginProcessor's calibration and appear at the end of filenames.
        CHECK (OfflineRender::gainDbToUnit (0.0, true, OfflineRender::LevelUnit::dbu) == Catch::Approx (PluginProcessor::inputGainToDbu (0.0)));
        CHECK (OfflineRender::gainDbToUnit (-6.0, false, OfflineRender::LevelUnit::dbu) == Catch::Approx (PluginProcessor::outputGainToDbu (-6.0)));
        CHECK (OfflineRender::unitToGainDb (12.0, true, OfflineRender::LevelUnit::dbu) == Catch::Approx (12.0 - PluginProcessor::fullScaleSineDbu()));
        CHECK (OfflineRender::unitToGainDb (12.0, false, OfflineRender::LevelUnit::dbu) == Catch::Approx (PluginProcessor::fullScaleSineDbu() - 12.0));

        OfflineRender::TableRow dbuRow = defaultLabelRow;
        dbuRow.label = "Clean";
        dbuRow.inputGainSpec = "+12";
        dbuRow.outputGainSpec = "+6";
        const auto expDbu = OfflineRender::expandTableRow (
            dbuRow, 0, controls, { 0.5f, 0.5f, 0.0f }, 0.0, 0.0, true, 256,
            OfflineRender::LevelUnit::dbu, "EVH 5150 III");
        REQUIRE (expDbu.ok());
        CHECK (expDbu.entries[0].fileStem == "Clean - V7 T5 B_OFF - IN+12dBu OUT+6dBu");

        // appendSettingsToFile always appends " - <Knobs> - <IN/OUT>" without duplicating.
        const auto customOut = juce::File ("/tmp/My Custom Take.wav");
        const auto withTag = OfflineRender::appendSettingsToFile (customOut, expDbu.entries[0].settingsTag, OfflineRender::OutputFormat::wav24);
        CHECK (withTag.getFileName() == "My Custom Take - V7 T5 B_OFF - IN+12dBu OUT+6dBu.wav");
        const auto noDup = OfflineRender::appendSettingsToFile (withTag, expDbu.entries[0].settingsTag, OfflineRender::OutputFormat::wav24);
        CHECK (noDup.getFileName() == "My Custom Take - V7 T5 B_OFF - IN+12dBu OUT+6dBu.wav");

        // Guard against combinatorial blow-up.
        OfflineRender::TableRow huge;
        huge.controlSpecs[10] = "0-10-.5"; // 21
        huge.controlSpecs[20] = "0-10-.5"; // 21 -> 441 > 256 cap
        const auto capped = OfflineRender::expandTableRow (huge, 0, controls, { 0.5f, 0.5f, 0.0f }, 0.0, 0.0, true, 256);
        CHECK_FALSE (capped.ok());
    }
}

//==============================================================================
TEST_CASE ("OfflineRender regressions: post-control DC settle, batch input protection, long stems, NaN input, parser limits", "[render]")
{
    ScopedTempDir tmp;
    constexpr double rate = 48000.0;
    constexpr int frames = 1024;

    // 1. Potentiometer on a DC rail (9 V -> pot -> gnd, wiper -> Output): changing the pot
    //    away from 0.5 must re-solve DC operating point & output offset so silence renders at 0 V.
    {
        using namespace SchematicModel;
        Schematic dcSheet;
        const int inId = dcSheet.addElement (ElementType::Input, 0, 0);
        const int rInId = dcSheet.addElement (ElementType::Resistor, 4, 0);
        const int gnd1Id = dcSheet.addElement (ElementType::Ground, 6, 4);
        const int vId = dcSheet.addElement (ElementType::VoltageSource, 12, 4);
        const int gnd2Id = dcSheet.addElement (ElementType::Ground, 12, 10);
        const int potId = dcSheet.addElement (ElementType::Potentiometer, 18, 4);
        const int gnd3Id = dcSheet.addElement (ElementType::Ground, 18, 10);
        const int outId = dcSheet.addElement (ElementType::Output, 24, 4);

        auto* rIn = dcSheet.findElement (rInId);
        rIn->value = 100000.0;
        rIn->orientation = 3;
        auto* v = dcSheet.findElement (vId);
        v->value = 9.0;
        auto* pot = dcSheet.findElement (potId);
        pot->value = 10000.0;
        pot->setControlPosition (0.5f);

        dcSheet.addWire (dcSheet.findElement (inId)->getPinPosition (0), rIn->getPinPosition (0));
        dcSheet.addWire (rIn->getPinPosition (1), dcSheet.findElement (gnd1Id)->getPinPosition (0));
        dcSheet.addWire (v->getPinPosition (0), pot->getPinPosition (0));
        dcSheet.addWire (v->getPinPosition (1), dcSheet.findElement (gnd2Id)->getPinPosition (0));
        dcSheet.addWire (pot->getPinPosition (1), dcSheet.findElement (outId)->getPinPosition (0));
        dcSheet.addWire (pot->getPinPosition (2), dcSheet.findElement (gnd3Id)->getPinPosition (0));

        juce::AudioBuffer<float> silence (1, frames);
        silence.clear();
        const auto silentWav = writeWav (tmp.dir.getChildFile ("silence.wav"), silence, rate);
        const auto outWav = tmp.dir.getChildFile ("dc_settled.wav");

        OfflineRender::Settings s;
        s.format = OfflineRender::OutputFormat::wav32f;
        s.channelLayout = OfflineRender::ChannelLayout::left;
        s.oversamplingFactor = 1;
        s.applyGains = false;
        s.includeCabinet = false;

        // Pass pot position 0.2 (different from initial 0.5 used during buildCircuits):
        const auto res = OfflineRender::render (dcSheet, { 0.2f }, silentWav, outWav, s);
        INFO ("error: " << res.error);
        REQUIRE (res.ok());
        double r = 0.0;
        int bits = 0;
        const auto decoded = readAudio (outWav, r, bits);
        CHECK (decoded.getMagnitude (0, frames) < 1.0e-4f);
    }

    // 2. Batch render targeting inputFile's own folder must never overwrite inputFile.
    {
        const auto sheet = makeHalfDivider();
        juce::AudioBuffer<float> buf (1, frames);
        for (int i = 0; i < frames; ++i)
            buf.setSample (0, i, 0.25f * std::sin (2.0f * std::numbers::pi_v<float> * 440.0f * static_cast<float> (i) / static_cast<float> (rate)));

        const auto stem = juce::String ("Take - IN0dBFS OUT0dBFS");
        const auto inFile = writeWav (tmp.dir.getChildFile (stem + ".wav"), buf, rate);
        const auto origSize = inFile.getSize();

        OfflineRender::Settings s;
        s.format = OfflineRender::OutputFormat::wav32f;
        s.channelLayout = OfflineRender::ChannelLayout::left;
        s.oversamplingFactor = 1;
        s.includeCabinet = false;

        OfflineRender::BatchEntry entry;
        entry.name = "Take";
        entry.fileStem = stem;
        const auto batch = OfflineRender::renderBatch (sheet, inFile, tmp.dir, s, { entry });
        REQUIRE (batch.ok());
        REQUIRE (batch.itemResults.size() == 1);
        CHECK (batch.itemResults[0].outputFile != inFile);
        CHECK (batch.itemResults[0].outputFile.getFileName() == stem + " (2).wav");
        CHECK (inFile.getSize() == origSize);
    }

    // 3. Long stems are safely truncated under filesystem component limits and never start with '.'.
    {
        const juce::String hugeLabel = "." + juce::String::repeatedString ("A", 300);
        const auto formatted = OfflineRender::formatOutputFileName (hugeLabel, OfflineRender::OutputFormat::wav24);
        CHECK_FALSE (formatted.startsWithChar ('.'));
        CHECK (formatted.endsWith (".wav"));
        CHECK (formatted.getNumBytesAsUTF8() <= 215);

        std::set<juce::String> used;
        const auto uniq = OfflineRender::uniqueOutputFileFromStem (tmp.dir, hugeLabel, OfflineRender::OutputFormat::aiff24, used);
        CHECK_FALSE (uniq.getFileName().startsWithChar ('.'));
        CHECK (uniq.getFileName().getNumBytesAsUTF8() <= 220);
    }

    // 4. Non-finite samples in float input WAV are sanitised cleanly without poisoning output.
    {
        const auto sheet = makeHalfDivider();
        juce::AudioBuffer<float> bad (1, frames);
        bad.clear();
        bad.setSample (0, 10, std::numeric_limits<float>::quiet_NaN());
        bad.setSample (0, 20, std::numeric_limits<float>::infinity());
        bad.setSample (0, 30, 0.5f);
        const auto badWav = writeWav (tmp.dir.getChildFile ("nan_in.wav"), bad, rate);
        const auto outWav = tmp.dir.getChildFile ("nan_out.wav");

        OfflineRender::Settings s;
        s.format = OfflineRender::OutputFormat::wav32f;
        s.channelLayout = OfflineRender::ChannelLayout::left;
        s.oversamplingFactor = 1;
        s.applyGains = false;
        s.includeCabinet = false;

        const auto res = OfflineRender::render (sheet, {}, badWav, outWav, s);
        REQUIRE (res.ok());
        double r = 0.0;
        int bits = 0;
        const auto decoded = readAudio (outWav, r, bits);
        bool allFinite = true;
        for (int i = 0; i < decoded.getNumSamples(); ++i)
            if (! std::isfinite (decoded.getSample (0, i)))
                allFinite = false;
        CHECK (allFinite);
        CHECK (decoded.getSample (0, 30) == Catch::Approx (0.25f).margin (0.01f));
    }

    // 5. Parser caps: huge step count, tiny steps collapsing to duplicates, and repeated switch ALL fail cleanly.
    {
        CHECK_FALSE (OfflineRender::parseNumericRangeSpec ("0-10-0.00000001", 0.0, 10.0, 5.0).ok());
        CHECK_FALSE (OfflineRender::parseNumericRangeSpec ("0-0.0000001-0.00000001", 0.0, 10.0, 5.0).ok());
        const juce::String spam = juce::String::repeatedString ("ALL,", 80);
        CHECK_FALSE (OfflineRender::parseSwitchSpec (spam, 2, 0).ok());
    }

    // 6. Batch render never overwrites pre-existing unrelated files in the output folder.
    {
        const auto sheet = makeHalfDivider();
        juce::AudioBuffer<float> buf (1, frames);
        for (int i = 0; i < frames; ++i)
            buf.setSample (0, i, 0.25f * std::sin (2.0f * std::numbers::pi_v<float> * 440.0f
                                                   * static_cast<float> (i) / static_cast<float> (rate)));
        const auto inFile = writeWav (tmp.dir.getChildFile ("source_input.wav"), buf, rate);
        const auto outDir = tmp.dir.getChildFile ("existing-batch-dir");
        REQUIRE (outDir.createDirectory());

        const auto stem = juce::String ("Amp - IN0dBFS OUT0dBFS");
        const auto existingSentinel = outDir.getChildFile (stem + ".wav");
        REQUIRE (existingSentinel.replaceWithText ("PREEXISTING_SENTINEL_CONTENT"));

        OfflineRender::Settings s;
        s.format = OfflineRender::OutputFormat::wav32f;
        s.channelLayout = OfflineRender::ChannelLayout::left;
        s.oversamplingFactor = 1;
        s.includeCabinet = false;

        OfflineRender::BatchEntry entry;
        entry.name = "Amp";
        entry.fileStem = stem;

        const auto batch = OfflineRender::renderBatch (sheet, inFile, outDir, s, { entry });
        REQUIRE (batch.ok());
        REQUIRE (batch.itemResults.size() == 1);
        CHECK (existingSentinel.loadFileAsString() == "PREEXISTING_SENTINEL_CONTENT");
        CHECK (batch.itemResults[0].outputFile != existingSentinel);
        CHECK (batch.itemResults[0].outputFile.getFileName() == stem + " (2).wav");
        CHECK (batch.itemResults[0].outputFile.existsAsFile());
    }

    // 7. Unit conversion preserves invalid gain input verbatim instead of substituting fallback.
    {
        CHECK (OfflineRender::convertGainSpecBetweenUnits (
                   "not-a-number", true,
                   OfflineRender::LevelUnit::dbfs, OfflineRender::LevelUnit::dbu, 0.0)
               == "not-a-number");
        CHECK (OfflineRender::convertGainSpecBetweenUnits (
                   "not-a-number", false,
                   OfflineRender::LevelUnit::dbu, OfflineRender::LevelUnit::dbfs, 0.0)
               == "not-a-number");
    }

    // 8. Negative or non-finite targetSampleRate is rejected cleanly rather than treated as match-input.
    {
        const auto sheet = makeHalfDivider();
        juce::AudioBuffer<float> buf (1, frames);
        buf.clear();
        const auto inFile = writeWav (tmp.dir.getChildFile ("neg_rate_in.wav"), buf, rate);

        OfflineRender::Settings badSettings;
        badSettings.targetSampleRate = -48000.0;
        const auto singleRes = OfflineRender::render (sheet, {}, inFile, tmp.dir.getChildFile ("neg_out.wav"), badSettings);
        CHECK_FALSE (singleRes.ok());
        CHECK (singleRes.error.isNotEmpty());

        OfflineRender::BatchEntry e;
        e.name = "NegRate";
        const auto batchRes = OfflineRender::renderBatch (sheet, inFile, tmp.dir.getChildFile ("neg-batch"), badSettings, { e });
        CHECK_FALSE (batchRes.ok());
        CHECK (batchRes.error.isNotEmpty());
    }
}

TEST_CASE ("RenderPage preserves invalid gains on unit switch and hides preview for unrendered outputs", "[render][plugin][ui]")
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

        // 1. Invalid gain input must stay invalid and unchanged across DBFS -> DBU switch.
        const int inGainCol = static_cast<int> (plugin.getLiveControls().size());
        renderPage->setCellText (0, inGainCol, "not-a-number");
        REQUIRE (renderPage->hasInvalidRows());

        renderPage->setLevelUnit (OfflineRender::LevelUnit::dbu);
        CHECK (plugin.renderState.tableRows[0].inputGainSpec == "not-a-number");
        CHECK (renderPage->hasInvalidRows());

        renderPage->resetTableToLive();
        renderPage->setLevelUnit (OfflineRender::LevelUnit::dbfs);
        REQUIRE_FALSE (renderPage->hasInvalidRows());

        // 2. Selecting an unrendered capture after a partial batch must NOT reveal or display
        //    an earlier rendered capture.
        renderPage->setCellText (0, 0, "2, 5, 8");
        REQUIRE (renderPage->getOutputsCount() == 3);

        const auto renderedFile = tmp.dir.getChildFile ("step0.wav");
        REQUIRE (renderedFile.replaceWithText ("rendered"));
        auto fakeDone = std::make_shared<OfflineRender::Result>();
        fakeDone->outputFile = renderedFile;
        fakeDone->framesWritten = 1024;
        fakeDone->sampleRate = 48000.0;
        fakeDone->outputChannels = 1;
        plugin.renderState.lastResult = fakeDone;
        plugin.renderState.tableRows[0].runResults = { fakeDone }; // only output 0 rendered
        renderPage->refreshFromCircuit();

        juce::TextButton* revealBtn = nullptr;
        for (auto* child : renderPage->getChildren())
            if (auto* btn = dynamic_cast<juce::TextButton*> (child); btn != nullptr && btn->getButtonText() == "REVEAL")
                revealBtn = btn;
        REQUIRE (revealBtn != nullptr);

        renderPage->selectOutput (0, false);
        CHECK (revealBtn->isVisible());

        // Select unrendered output 1 -> REVEAL must hide instead of pointing to output 0.
        renderPage->selectOutput (1, false);
        CHECK_FALSE (revealBtn->isVisible());

        // 3. Input and output waveform geometry stays horizontally aligned across channel layouts
        //    (stereo input -> mono output and mono input -> stereo output) and non-zero tails.
        {
            const auto stToMono = Celine::RenderPage::computeWaveformAlignment (true, false, 4.0, 4.0);
            CHECK (stToMono.labelWidth == Catch::Approx (18.0f));
            CHECK (stToMono.inputWidthFraction == Catch::Approx (1.0f));
            CHECK (stToMono.outputWidthFraction == Catch::Approx (1.0f));

            const auto monoToSt = Celine::RenderPage::computeWaveformAlignment (false, true, 4.0, 4.0);
            CHECK (monoToSt.labelWidth == Catch::Approx (18.0f));
            CHECK (monoToSt.inputWidthFraction == Catch::Approx (1.0f));
            CHECK (monoToSt.outputWidthFraction == Catch::Approx (1.0f));

            const auto monoBoth = Celine::RenderPage::computeWaveformAlignment (false, false, 4.0, 4.0);
            CHECK (monoBoth.labelWidth == Catch::Approx (0.0f));

            const auto withTail = Celine::RenderPage::computeWaveformAlignment (true, true, 4.0, 6.0);
            CHECK (withTail.labelWidth == Catch::Approx (18.0f));
            CHECK (withTail.inputWidthFraction == Catch::Approx (4.0f / 6.0f));
            CHECK (withTail.outputWidthFraction == Catch::Approx (1.0f));
        }
    });
}

//==============================================================================
TEST_CASE ("RenderPage parameter matrix edits, expands ranges, validates, and resets on sheet load", "[render][plugin][ui]")
{
    runWithinPluginEditor ([] (PluginProcessor& plugin)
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

        // Dial sheet INPUT = +12 dB and OUTPUT = -6 dB BEFORE opening RENDER -> Row 01 defaults to sheet values!
        if (auto* inP = plugin.apvts.getParameter ("input"))
            inP->setValueNotifyingHost (inP->convertTo0to1 (12.0f));
        if (auto* outP = plugin.apvts.getParameter ("output"))
            outP->setValueNotifyingHost (outP->convertTo0to1 (-6.0f));

        tabs->setWorkflow (Celine::Workflow::render, juce::sendNotificationSync);
        REQUIRE (plugin.renderState.tableRows.size() == 1);
        CHECK (plugin.renderState.tableRows[0].inputGainSpec == "+12");
        CHECK (plugin.renderState.tableRows[0].outputGainSpec == "-6");
        CHECK (renderPage->getTotalPlannedRuns() == 1);
        CHECK_FALSE (renderPage->hasInvalidRows());
        CHECK (renderPage->getOutputFileColumnWidth() >= 200);
        CHECK (renderPage->getResultColumnWidth() >= 70);
        CHECK (renderPage->getResultColumnWidth() <= 85);

        // Switching IN/OUT unit between dBFS and dBu converts existing row values cleanly.
        renderPage->setLevelUnit (OfflineRender::LevelUnit::dbu);
        CHECK (plugin.renderState.settings.levelUnit == OfflineRender::LevelUnit::dbu);
        CHECK (plugin.renderState.tableRows[0].inputGainSpec == "+11.2");
        CHECK (plugin.renderState.tableRows[0].outputGainSpec == "+5.2");

        renderPage->setLevelUnit (OfflineRender::LevelUnit::dbfs);
        CHECK (plugin.renderState.settings.levelUnit == OfflineRender::LevelUnit::dbfs);
        CHECK (plugin.renderState.tableRows[0].inputGainSpec == "+12");
        CHECK (plugin.renderState.tableRows[0].outputGainSpec == "-6");

        // Once the user edits Row 0's IN/OUT, changing the sheet's INPUT knob does not overwrite it.
        renderPage->setCellText (0, static_cast<int> (plugin.getLiveControls().size()), "+3");
        if (auto* inP = plugin.apvts.getParameter ("input"))
            inP->setValueNotifyingHost (inP->convertTo0to1 (-9.0f));
        renderPage->refreshFromCircuit();
        CHECK (plugin.renderState.tableRows[0].inputGainSpec == "+3");

        // Reset restores live sheet values (-9 dB / -6 dB).
        renderPage->resetTableToLive();
        CHECK (plugin.renderState.tableRows[0].inputGainSpec == "-9");
        CHECK (plugin.renderState.tableRows[0].outputGainSpec == "-6");
        if (auto* inP = plugin.apvts.getParameter ("input"))
            inP->setValueNotifyingHost (inP->convertTo0to1 (0.0f));
        if (auto* outP = plugin.apvts.getParameter ("output"))
            outP->setValueNotifyingHost (outP->convertTo0to1 (0.0f));
        renderPage->resetTableToLive();

        const auto controls = plugin.getLiveControls();
        REQUIRE (! controls.empty());

        // Type "5-9-.5" into row 0's first control -> immediately expands to 9 planned outputs.
        renderPage->setCellText (0, -1, "Sweep");
        renderPage->setCellText (0, 0, "5-9-.5");
        CHECK (renderPage->getTotalPlannedRuns() == 9);
        CHECK (renderPage->getOutputsCount() == 9);
        CHECK_FALSE (renderPage->hasInvalidRows());

        // Test user's 5-10-.8 example: 5, 5.8, 6.6, 7.4, 8.2, 9, 9.8 -> 7 outputs.
        renderPage->setCellText (0, 0, "5-10-.8");
        CHECK (renderPage->getTotalPlannedRuns() == 7);
        CHECK (renderPage->getOutputsCount() == 7);

        // Add a second row -> 8 total outputs.
        renderPage->addLiveRow ("Clean");
        REQUIRE (plugin.renderState.tableRows.size() == 2);
        CHECK (renderPage->getTotalPlannedRuns() == 8);
        CHECK (renderPage->getOutputsCount() == 8);

        // Selecting output 7 (row 1) updates both selectedOutputIndex and selectedRowIndex.
        renderPage->selectOutput (7);
        CHECK (renderPage->getSelectedOutputIndex() == 7);
        CHECK (plugin.renderState.selectedRowIndex == 1);

        // Duplicate row 1 -> 3 rows, 9 outputs.
        renderPage->duplicateRow (1);
        REQUIRE (plugin.renderState.tableRows.size() == 3);
        CHECK (renderPage->getTotalPlannedRuns() == 9);

        // Invalid syntax in row 2 flags hasInvalidRows().
        renderPage->setCellText (2, 0, "5-9-0");
        CHECK (renderPage->hasInvalidRows());

        // Removing the invalid row restores valid state (8 outputs).
        renderPage->removeRow (2);
        CHECK_FALSE (renderPage->hasInvalidRows());
        CHECK (renderPage->getTotalPlannedRuns() == 8);

        // Rebuild (sheetChanged(false)) preserves rows and expressions.
        renderPage->sheetChanged (false);
        CHECK (plugin.renderState.tableRows.size() == 2);
        CHECK (renderPage->getTotalPlannedRuns() == 8);

        // Loading a new sheet (sheetChanged(true)) resets matrix to 1 fresh row.
        renderPage->sheetChanged (true);
        CHECK (plugin.renderState.tableRows.size() == 1);
        CHECK (renderPage->getTotalPlannedRuns() == 1);
        CHECK (renderPage->getOutputsCount() == 1);

        // Even on a wide multi-knob circuit that requires horizontal scrolling, OUTPUT FILE stays visible.
        {
            auto& s = plugin.getSchematic();
            for (int k = 0; k < 5; ++k)
            {
                const int x = 26 + k * 6;
                const int pid = s.addElement (SchematicModel::ElementType::Potentiometer, x, -8);
                auto* pot = s.findElement (pid);
                REQUIRE (pot != nullptr);
                pot->label = "Control " + juce::String (k + 1);
                pot->value = 100000.0;
                const int gid = s.addElement (SchematicModel::ElementType::Ground, x, -2);
                s.addWire ({ 10, 0 }, { 10, -10 });
                s.addWire ({ 10, -10 }, { pot->getPinPosition (0).x, -10 });
                s.addWire ({ pot->getPinPosition (0).x, -10 }, pot->getPinPosition (0));
                s.addWire (pot->getPinPosition (1), pot->getPinPosition (2));
                s.addWire (pot->getPinPosition (2), s.findElement (gid)->getPinPosition (0));
            }
            plugin.rebuild();
            renderPage->sheetChanged (false);
            editor->resized();
            CHECK (plugin.getLiveControls().size() >= 6);
            CHECK (renderPage->getOutputFileColumnWidth() >= 200);
            CHECK (renderPage->getResultColumnWidth() <= 85);
        }

        // Verify the OUTPUT FILE cell is its own child TooltipClient sized to the column
        // (not the full-width MatrixRow), so Celine's TooltipWindow positions its tooltip right beside it.
        {
            std::vector<juce::Viewport*> vps;
            for (auto* child : renderPage->getChildren())
                if (auto* vp = dynamic_cast<juce::Viewport*> (child))
                    vps.push_back (vp);
            REQUIRE (vps.size() == 2);
            auto* matrixVp = vps[0]->getWidth() > vps[1]->getWidth() ? vps[0] : vps[1];
            auto* content = matrixVp->getViewedComponent();
            REQUIRE (content != nullptr);
            REQUIRE (content->getNumChildComponents() >= 1);
            auto* firstRow = content->getChildComponent (0);
            REQUIRE (firstRow != nullptr);

            const int previewW = renderPage->getOutputFileColumnWidth();
            bool foundPreviewTooltipTarget = false;
            for (auto* child : firstRow->getChildren())
            {
                if (auto* tc = dynamic_cast<juce::TooltipClient*> (child))
                {
                    if (child->getWidth() == previewW && tc->getTooltip().contains (".wav"))
                    {
                        foundPreviewTooltipTarget = true;
                        CHECK (child->getWidth() < firstRow->getWidth());
                    }
                }
            }
            CHECK (foundPreviewTooltipTarget);
        }

        // Scrolling anywhere inside the parameter matrix or outputs subwindow (not just on a row)
        // must scroll the corresponding viewport.
        for (int i = 0; i < 12; ++i)
            renderPage->addLiveRow ("Row " + juce::String (i + 2));
        renderPage->setCellText (0, 0, "0-10-1"); // 11 outputs -> outputs panel also overflows
        editor->resized();

        std::vector<juce::Viewport*> viewports;
        for (auto* child : renderPage->getChildren())
            if (auto* vp = dynamic_cast<juce::Viewport*> (child))
                viewports.push_back (vp);
        REQUIRE (viewports.size() == 2);

        juce::MouseWheelDetails downWheel {};
        downWheel.deltaY = -0.5f;
        const auto fakeSource = juce::Desktop::getInstance().getMainMouseSource();

        // Scroll while hovering the header bar just above each viewport AND directly over a
        // TextEditor cell inside the matrix (dispatched via getComponentAt, matching real mouse routing).
        for (auto* vp : viewports)
        {
            REQUIRE (vp->getViewedComponent() != nullptr);
            CHECK (vp->getViewedComponent()->getHeight() > vp->getHeight());

            for (const auto pt : {
                     juce::Point<int> (vp->getBounds().getCentreX(), vp->getY() - 10),
                     juce::Point<int> (vp->getBounds().getX() + 120, vp->getBounds().getY() + 16) })
            {
                vp->setViewPosition (0, 0);
                auto* hit = renderPage->getComponentAt (pt);
                REQUIRE (hit != nullptr);
                const auto localPt = hit->getLocalPoint (renderPage, pt).toFloat();
                const juce::MouseEvent wheelEvent (
                    fakeSource, localPt, juce::ModifierKeys(), 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                    hit, hit, juce::Time::getCurrentTime(), localPt,
                    juce::Time::getCurrentTime(), 0, false);

                hit->mouseWheelMove (wheelEvent, downWheel);
                CHECK (vp->getViewPositionY() > 0);
            }
        }
    });
}

//==============================================================================
TEST_CASE ("RenderPage matrix focus survives DBU switch without crashing and unfocuses on click-away", "[render][plugin][ui]")
{
    PluginProcessor plugin;
    Celine::RenderPage page (plugin);
    page.setSize (1280, 800);
    page.addToDesktop (juce::ComponentPeer::windowIsTemporary);
    page.setVisible (true);
    page.toFront (true);

    struct DesktopCleanup
    {
        juce::Component* comp;
        ~DesktopCleanup()
        {
            juce::Component::unfocusAllComponents();
            if (comp != nullptr)
                comp->removeFromDesktop();
        }
    } cleanup { &page };

    juce::MessageManager::getInstance()->runDispatchLoopUntil (30);

    // Tail defaults to 0.0 s.
    CHECK (page.getSettings().tailSeconds == Catch::Approx (0.0));

    // Add a second row so multiple CellEditors exist (reproducing sibling focus transfer
    // during MatrixContent::rebuild when clicking DBU while editing a cell).
    page.addLiveRow ("Row 2");
    page.resized();

    auto collectTextEditors = [] (juce::Component& root)
    {
        std::vector<juce::TextEditor*> found;
        std::function<void (juce::Component&)> find = [&] (juce::Component& c)
        {
            if (auto* te = dynamic_cast<juce::TextEditor*> (&c))
                found.push_back (te);
            for (auto* child : c.getChildren())
                find (*child);
        };
        find (root);
        return found;
    };

    const auto fakeSource = juce::Desktop::getInstance().getMainMouseSource();
    const auto clickAt = [&] (juce::Component& target, juce::Point<int> localPos)
    {
        const juce::MouseEvent ev (
            fakeSource, localPos.toFloat(), juce::ModifierKeys::leftButtonModifier,
            0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &target, &target,
            juce::Time::getCurrentTime(), localPos.toFloat(),
            juce::Time::getCurrentTime(), 1, false);
        target.mouseDown (ev);
    };

    // Verify DBFS / DBU option tooltips are clean and free of ugly range dumps.
    std::vector<Ui::Segments*> segments;
    for (auto* child : page.getChildren())
        if (auto* seg = dynamic_cast<Ui::Segments*> (child))
            segments.push_back (seg);
    REQUIRE (segments.size() == 3);

    std::sort (segments.begin(), segments.end(), [] (const Ui::Segments* a, const Ui::Segments* b)
    {
        return a->getY() < b->getY();
    });
    Ui::Segments* unitSeg = segments.back();
    REQUIRE (unitSeg != nullptr);

    const auto hoverAt = [&] (Ui::Segments& seg, float fracX)
    {
        const juce::Point<float> pt (static_cast<float> (seg.getWidth()) * fracX,
                                     static_cast<float> (seg.getHeight()) * 0.5f);
        const juce::MouseEvent mv (
            fakeSource, pt, juce::ModifierKeys(),
            0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &seg, &seg,
            juce::Time::getCurrentTime(), pt, juce::Time::getCurrentTime(), 0, false);
        seg.mouseMove (mv);
        return seg.getTooltip();
    };

    const auto dbfsTip = hoverAt (*unitSeg, 0.25f);
    const auto dbuTip = hoverAt (*unitSeg, 0.75f);
    CHECK (dbfsTip.containsIgnoreCase ("dBFS"));
    CHECK (dbuTip.containsIgnoreCase ("dBu"));
    CHECK_FALSE (dbfsTip.contains ("-40"));
    CHECK_FALSE (dbuTip.contains ("-0.8"));

    // Focus-dependent assertions require a desktop peer that accepts focus (always true on
    // macOS/Windows desktop; gracefully skipped on headless CI without a display manager).
    auto editors = collectTextEditors (page);
    REQUIRE (editors.size() >= 4);
    editors[0]->grabKeyboardFocus();
    if (! editors[0]->hasKeyboardFocus (true))
        return;

    // 1. Regression test for EXC_BAD_ACCESS in RenderPage::selectOutput when switching DBFS -> DBU
    //    while a matrix CellEditor holds keyboard focus.
    page.setLevelUnit (OfflineRender::LevelUnit::dbu);
    CHECK (plugin.renderState.settings.levelUnit == OfflineRender::LevelUnit::dbu);
    CHECK_FALSE (page.hasKeyboardFocus (true));

    // Switch back DBU -> DBFS while another cell holds keyboard focus, plus duplicate/remove/reset.
    editors = collectTextEditors (page);
    REQUIRE (editors.size() >= 4);
    editors[1]->grabKeyboardFocus();
    REQUIRE (editors[1]->hasKeyboardFocus (true));
    page.setLevelUnit (OfflineRender::LevelUnit::dbfs);
    CHECK (plugin.renderState.settings.levelUnit == OfflineRender::LevelUnit::dbfs);
    CHECK_FALSE (page.hasKeyboardFocus (true));

    editors = collectTextEditors (page);
    editors.back()->grabKeyboardFocus();
    page.duplicateRow (0);
    CHECK_FALSE (page.hasKeyboardFocus (true));

    editors = collectTextEditors (page);
    editors.front()->grabKeyboardFocus();
    page.removeRow (0);
    CHECK_FALSE (page.hasKeyboardFocus (true));

    editors = collectTextEditors (page);
    editors.front()->grabKeyboardFocus();
    page.resetTableToLive();
    CHECK_FALSE (page.hasKeyboardFocus (true));

    // 2. Clicking empty space inside MatrixContent, on MatrixHeader, in OutputsListContent, or
    //    on RenderPage background must unfocus the active CellEditor.
    std::vector<juce::Viewport*> viewports;
    for (auto* child : page.getChildren())
        if (auto* vp = dynamic_cast<juce::Viewport*> (child))
            viewports.push_back (vp);
    REQUIRE (viewports.size() == 2);

    juce::Viewport* matrixVp = viewports[0]->getWidth() > viewports[1]->getWidth() ? viewports[0] : viewports[1];
    juce::Viewport* outputsVp = matrixVp == viewports[0] ? viewports[1] : viewports[0];
    REQUIRE (matrixVp->getViewedComponent() != nullptr);
    REQUIRE (outputsVp->getViewedComponent() != nullptr);

    editors = collectTextEditors (page);
    REQUIRE (! editors.empty());
    editors[0]->grabKeyboardFocus();
    REQUIRE (editors[0]->hasKeyboardFocus (true));

    auto* matrixContent = matrixVp->getViewedComponent();
    const int emptyY = matrixContent->getHeight() - 10;
    REQUIRE (emptyY > 40);
    clickAt (*matrixContent, { 40, emptyY });
    CHECK_FALSE (editors[0]->hasKeyboardFocus (true));

    editors[0]->grabKeyboardFocus();
    REQUIRE (editors[0]->hasKeyboardFocus (true));
    auto* headerHit = page.getComponentAt (matrixVp->getBounds().getCentreX(), matrixVp->getY() - 10);
    REQUIRE (headerHit != nullptr);
    clickAt (*headerHit, { 20, 10 });
    CHECK_FALSE (editors[0]->hasKeyboardFocus (true));

    editors[0]->grabKeyboardFocus();
    REQUIRE (editors[0]->hasKeyboardFocus (true));
    auto* outputsContent = outputsVp->getViewedComponent();
    clickAt (*outputsContent, { 20, outputsContent->getHeight() - 10 });
    CHECK_FALSE (editors[0]->hasKeyboardFocus (true));

    editors[0]->grabKeyboardFocus();
    REQUIRE (editors[0]->hasKeyboardFocus (true));
    clickAt (page, { 8, 8 });
    CHECK_FALSE (editors[0]->hasKeyboardFocus (true));

    // 3. Real mouse click on the DBU segment while a CellEditor holds focus (exact crash repro).
    page.addLiveRow ("Second");
    page.resized();
    editors = collectTextEditors (page);
    REQUIRE (editors.size() >= 4);
    editors[0]->grabKeyboardFocus();
    REQUIRE (editors[0]->hasKeyboardFocus (true));

    const auto dbuPos = juce::Point<float> (static_cast<float> (unitSeg->getWidth()) * 0.75f,
                                            static_cast<float> (unitSeg->getHeight()) * 0.5f);
    const juce::MouseEvent dbuDown (
        fakeSource, dbuPos, juce::ModifierKeys::leftButtonModifier,
        0.0f, 0.0f, 0.0f, 0.0f, 0.0f, unitSeg, unitSeg,
        juce::Time::getCurrentTime(), dbuPos, juce::Time::getCurrentTime(), 1, false);
    const juce::MouseEvent dbuUp (
        fakeSource, dbuPos, juce::ModifierKeys(),
        0.0f, 0.0f, 0.0f, 0.0f, 0.0f, unitSeg, unitSeg,
        juce::Time::getCurrentTime(), dbuPos, juce::Time::getCurrentTime(), 1, false);
    unitSeg->mouseDown (dbuDown);
    unitSeg->mouseUp (dbuUp);
    juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    CHECK (plugin.renderState.settings.levelUnit == OfflineRender::LevelUnit::dbu);
    CHECK_FALSE (page.hasKeyboardFocus (true));

    // 4. Moving focus directly from one CellEditor to another keeps focus on the second cell.
    editors = collectTextEditors (page);
    REQUIRE (editors.size() >= 2);
    editors[0]->grabKeyboardFocus();
    REQUIRE (editors[0]->hasKeyboardFocus (true));
    editors[1]->grabKeyboardFocus();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    CHECK_FALSE (editors[0]->hasKeyboardFocus (true));
    CHECK (editors[1]->hasKeyboardFocus (true));
}

//==============================================================================
TEST_CASE ("Switching from a user preset to a factory preset updates RenderPage labels and output filenames", "[plugin][render][ui]")
{
    ScopedTempDir tmp;

    runWithinPluginEditor ([&] (PluginProcessor& plugin)
    {
        auto* editor = dynamic_cast<PluginEditor*> (plugin.getActiveEditor());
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

        // Save and load a user preset file first.
        const auto userFile = tmp.dir.getChildFile ("My Custom Pedal.celsch");
        {
            SchematicModel::Examples::load (plugin.getSchematic(), 0);
            const auto xml = plugin.createDocument().createXml();
            REQUIRE (xml != nullptr);
            REQUIRE (xml->writeTo (userFile));
        }

        REQUIRE (editor->loadPresetFile (userFile));
        juce::MessageManager::getInstance()->runDispatchLoopUntil (40);

        const auto findFirstLabelPlaceholder = [&] () -> juce::String
        {
            juce::TextEditor* found = nullptr;
            std::function<void (juce::Component&)> findEd = [&] (juce::Component& c)
            {
                if (found != nullptr) return;
                if (auto* ed = dynamic_cast<juce::TextEditor*> (&c)) { found = ed; return; }
                for (auto* child : c.getChildren()) findEd (*child);
            };
            findEd (*renderPage);
            return found != nullptr ? found->getTextToShowWhenEmpty() : juce::String();
        };

        const auto findOutputFileTooltip = [&] () -> juce::String
        {
            juce::String found;
            std::function<void (juce::Component&)> findTip = [&] (juce::Component& c)
            {
                if (found.isNotEmpty()) return;
                if (auto* tc = dynamic_cast<juce::TooltipClient*> (&c))
                {
                    const auto tip = tc->getTooltip();
                    if (tip.endsWithIgnoreCase (".wav"))
                    {
                        found = tip;
                        return;
                    }
                }
                for (auto* child : c.getChildren()) findTip (*child);
            };
            findTip (*renderPage);
            return found;
        };

        CHECK (plugin.presetName == "My Custom Pedal");
        CHECK (findFirstLabelPlaceholder() == "My Custom Pedal");
        CHECK (findOutputFileTooltip().startsWith ("My Custom Pedal - "));

        // Now switch directly to a factory preset while on RENDER.
        const auto factoryNames = SchematicModel::Examples::getNames();
        REQUIRE (factoryNames.size() >= 2);
        const int targetIndex = 1;
        const auto expectedFactory = factoryNames[targetIndex];

        editor->loadFactoryPreset (targetIndex);

        CHECK (plugin.presetName == expectedFactory);
        CHECK (editor->getLoadedPresetName() == expectedFactory);
        CHECK (editor->isFactoryPresetLoaded());
        CHECK (findFirstLabelPlaceholder() == expectedFactory);
        CHECK (findOutputFileTooltip().startsWith (expectedFactory + " - "));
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

        // Build a 3-control diode clipper (Volume pot, Tone pot, Clip switch) so the matrix
        // showcases multiple control columns, stepped ranges (5-9-2), switch sweeps (ALL),
        // clean purple output, hot red >0 dBFS output, and the < > output stepper!
        {
            using namespace SchematicModel;
            auto& s = plugin.getSchematic();
            Examples::load (s, 0); // Diode clipper with Volume pot
            // Rename Volume to a longer realistic label ("Master Volume") to verify zero column header cut-off.
            for (auto& el : s.getElements())
                if (el.type == ElementType::Potentiometer)
                    el.label = "Master Volume";

            const int driveId = s.addElement (ElementType::Potentiometer, 14, -8);
            auto* drive = s.findElement (driveId);
            drive->label = "Overdrive";
            drive->value = 50000.0;
            drive->setControlPosition (0.6f);
            const int dGnd = s.addElement (ElementType::Ground, 14, -2);
            s.addWire ({ 10, 0 }, { 10, -10 });
            s.addWire ({ 10, -10 }, drive->getPinPosition (0));
            s.addWire (drive->getPinPosition (1), drive->getPinPosition (2));
            s.addWire (drive->getPinPosition (2), s.findElement (dGnd)->getPinPosition (0));

            const int swId = s.addElement (ElementType::Switch, 22, 6);
            auto* sw = s.findElement (swId);
            sw->label = "Boost";
            sw->setControlPosition (1.0f);
            const int rBoostId = s.addElement (ElementType::Resistor, 22, 12);
            auto* rBoost = s.findElement (rBoostId);
            rBoost->value = 47000.0;
            const int swGnd = s.addElement (ElementType::Ground, 22, 18);
            s.addWire ({ 22, 0 }, sw->getPinPosition (0));
            s.addWire (sw->getPinPosition (1), rBoost->getPinPosition (0));
            s.addWire (rBoost->getPinPosition (1), s.findElement (swGnd)->getPinPosition (0));

            plugin.presetName = "Diode Clipper";
            plugin.rebuild();
        }
        renderPage->sheetChanged (true);
        tabs->setWorkflow (Celine::Workflow::render, juce::sendNotificationSync);
        editor->resized();

        snap ("render-full-empty.png");

        // Load a dynamic guitar-like decaying stereo audio file and render a 3-row matrix
        // (clean fixed row, stepped 5-9-.5 range row, and hot >0 dBFS row).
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

        plugin.renderState.source = std::make_shared<const OfflineRender::SourceInfo> (
            OfflineRender::inspectAudioFile (inFile));
        auto renderSettings = plugin.renderState.settings;
        renderSettings.format = OfflineRender::OutputFormat::wav32f;
        renderSettings.applyGains = true;
        plugin.renderState.settings = renderSettings;

        const auto controls = plugin.getLiveControls();
        const int numCtrl = static_cast<int> (controls.size());
        REQUIRE (numCtrl == 3);

        // Row 0: Clean baseline
        renderPage->setCellText (0, -1, "Clean");
        renderPage->setCellText (0, 0, "5");
        renderPage->setCellText (0, 1, "6");
        renderPage->setCellText (0, 2, "OFF");

        // Row 1: User's 5-10-.8 Volume sweep with +14 dB output so the highest steps clip (>0 dBFS)
        // while the lower steps stay clean — demonstrating instant per-capture clip visibility!
        renderPage->addLiveRow ("Sweep");
        renderPage->setCellText (1, 0, "5-10-.8");
        renderPage->setCellText (1, 1, "7.5");
        renderPage->setCellText (1, 2, "ON");
        renderPage->setCellText (1, numCtrl + 1, "+14");

        // Row 2: Hot > 0 dBFS single row (+18 dB output)
        renderPage->addLiveRow ("Hot");
        renderPage->setCellText (2, 0, "10");
        renderPage->setCellText (2, 1, "8");
        renderPage->setCellText (2, 2, "ON");
        renderPage->setCellText (2, numCtrl + 1, "+18");

        // Switch to dBu to visually inspect dBu headers, converted cells, and dBu filenames!
        renderPage->setLevelUnit (OfflineRender::LevelUnit::dbu);
        renderSettings.levelUnit = OfflineRender::LevelUnit::dbu;

        // Expand and render all runs into batchDir.
        std::vector<OfflineRender::BatchEntry> allEntries;
        const std::vector<float> livePos (controls.size(), 0.5f);
        for (size_t r = 0; r < plugin.renderState.tableRows.size(); ++r)
        {
            const auto exp = OfflineRender::expandTableRow (
                plugin.renderState.tableRows[r], r, controls, livePos, 0.0, 0.0, true, 256,
                OfflineRender::LevelUnit::dbu, plugin.presetName);
            REQUIRE (exp.ok());
            for (const auto& e : exp.entries)
                allEntries.push_back (e);
        }

        const auto batchDir = tmp.dir.getChildFile ("render-full-out");
        const auto summary = OfflineRender::renderBatch (plugin.getSchematic(), inFile, batchDir, renderSettings, allEntries);
        REQUIRE (summary.ok());
        plugin.renderState.batchOutputDirectory = batchDir;
        plugin.renderState.lastBatchResult = std::make_shared<const OfflineRender::BatchResult> (summary);
        for (size_t i = 0; i < allEntries.size() && i < summary.itemResults.size(); ++i)
        {
            const auto rowIdx = allEntries[i].sourceRowIndex;
            plugin.renderState.tableRows[rowIdx].runResults.push_back (
                std::make_shared<const OfflineRender::Result> (summary.itemResults[i]));
        }

        // Verify clipped detection and jump-to-clipped navigation.
        renderPage->setBuildNotice (false, true, "Click Rebuild to apply edits before rendering.");
        renderPage->refreshFromCircuit();
        CHECK (renderPage->getOutputsCount() == 9);
        CHECK (renderPage->getClippedOutputsCount() >= 2);
        CHECK (renderPage->getOutputFileColumnWidth() >= 200);
        CHECK (renderPage->getResultColumnWidth() <= 108);

        // Select a clean step in the sweep first, then jump to the first clipped capture in the sweep!
        renderPage->selectOutput (2, true);
        snap ("render-full-populated.png");

        renderPage->selectNextClippedOutput();
        snap ("render-full-hot.png");

        // Verify minimum window width (1180x796) with clipped output selected.
        editor->setSize (1180, 796);
        editor->resized();
        snap ("render-full-minwidth.png");
        editor->setSize (1280, 840);
        editor->resized();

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
