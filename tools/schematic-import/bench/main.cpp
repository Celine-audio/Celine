// celine-bench: what Céline itself makes of a .celsch, as JSON, with nobody at the window.
//
//   celine-bench sheet.celsch [--png picture.png] [--set "Drive=0.8"]... [--wav in.wav out.wav]
//
// The sheet goes through the plugin's own restoreDocument(), rebuild() and processBlock(),
// and the picture is the one Quick Look shows. Exit codes: 0 built, 1 did not build, 2 usage.

#include "PluginProcessor.h"
#include "PresetLibrary.h"
#include "Schematic/Schematic.h"
#include "Schematic/SchematicBuilder.h"
#include "ui/SheetPicture.h"

#include <CelineUI/ThemePalette.h>
#include <juce_audio_formats/juce_audio_formats.h>

#include <cmath>
#include <iostream>

using namespace SchematicModel;

namespace
{
    // SheetPicture::previewPng is sized for Quick Look: a sheet too big for it at the canvas's
    // smallest zoom has its edges cut off. This gives every grid square room instead.
    bool writePicture (const juce::File& sheetFile, const juce::File& png)
    {
        SchematicModel::Schematic sheet;
        if (! Celine::SheetPicture::readDrawing (sheetFile, sheet))
            return false;

        juce::Rectangle<int> extent;
        for (const auto& element : sheet.getElements())
            extent = extent.isEmpty() ? sheet.getElementBounds (element) : extent.getUnion (sheet.getElementBounds (element));

        for (const auto& wire : sheet.getWires())
            extent = extent.getUnion (juce::Rectangle<int> (wire.a, wire.b).expanded (1));

        constexpr int pointsPerSquare = 8, margin = 20;
        const auto needed = (juce::jmax (extent.getWidth(), extent.getHeight()) + margin) * pointsPerSquare;
        const auto size = Celine::SheetPicture::sizeFor (sheet, juce::jlimit (1200, 5000, needed));
        // The frame's margin is a fixed number of squares, so the short side needs its own.
        const auto height = juce::jmax (size.y, juce::jmin (5000, (extent.getHeight() + margin) * pointsPerSquare));
        const auto width = juce::jmax (size.x, juce::jmin (5000, (extent.getWidth() + margin) * pointsPerSquare));
        const auto image = Celine::SheetPicture::draw (sheet, width, height, needed > 2500 ? 1.0f : 2.0f);

        juce::MemoryOutputStream out;
        return juce::PNGImageFormat().writeImageToStream (image, out) && png.replaceWithData (out.getData(), out.getDataSize());
    }

    constexpr double rate = 48000.0;
    constexpr int blockSize = 512;

    juce::var object() { return juce::var (new juce::DynamicObject()); }
    void put (juce::var& o, const char* key, const juce::var& v) { o.getDynamicObject()->setProperty (key, v); }

    double toDb (double x) { return 20.0 * std::log10 (std::max (x, 1.0e-12)); }

    /** Amplitude of the `f` Hz component, over a whole number of cycles. */
    template <typename Next>
    double amplitudeAt (Next&& next, double f, int samples)
    {
        double re = 0.0, im = 0.0;
        for (int i = 0; i < samples; ++i)
        {
            const double phase = juce::MathConstants<double>::twoPi * f * i / rate;
            const double y = next (i);
            re += y * std::cos (phase);
            im += y * std::sin (phase);
        }
        return 2.0 * std::sqrt (re * re + im * im) / samples;
    }

    /** Small-signal gain in dB, from the bias point: 1 mV in, so nothing clips. */
    double smallSignalGain (Circuit& circuit, double f)
    {
        constexpr double level = 1.0e-3;
        circuit.resetToOperatingPoint();

        const int settle = (int) (rate * 0.1);
        for (int i = 0; i < settle; ++i)
            circuit.process ((float) (level * std::sin (juce::MathConstants<double>::twoPi * f * (i - settle) / rate)));

        const int cycles = juce::jmax (2, (int) std::ceil (f * 0.05));
        const int count = juce::roundToInt (cycles * rate / f);
        return toDb (amplitudeAt ([&] (int i)
                                  { return (double) circuit.process ((float) (level * std::sin (juce::MathConstants<double>::twoPi * f * i / rate))); },
                                  f, count) / level);
    }

    juce::var driveTest (const juce::ValueTree& document, double volts)
    {
        PluginProcessor plugin;
        plugin.prepareToPlay (rate, blockSize);
        plugin.restoreDocument (document);
        plugin.prepareToPlay (rate, blockSize); // straight in, with no rebuild fade

        // The knobs, but not the levels a sheet was saved with.
        for (const auto* id : { "input", "output" })
            if (auto* p = plugin.apvts.getParameter (id))
                p->setValueNotifyingHost (p->convertTo0to1 (0.0f));

        const auto heldBefore = plugin.getHeldSampleTotal();
        juce::AudioBuffer<float> buffer (2, blockSize);
        juce::MidiBuffer midi;
        std::vector<double> tail;
        double peak = 0.0;
        bool finite = true;
        constexpr double f = 200.0; // 240 samples a cycle
        const int blocks = (int) (rate / blockSize);

        for (int b = 0, n = 0; b < blocks; ++b)
        {
            for (int i = 0; i < blockSize; ++i, ++n)
            {
                const auto x = (float) (volts * std::sin (juce::MathConstants<double>::twoPi * f * n / rate));
                buffer.setSample (0, i, x);
                buffer.setSample (1, i, x);
            }

            plugin.processBlock (buffer, midi);

            for (int i = 0; i < blockSize; ++i)
            {
                const double y = buffer.getSample (0, i);
                finite = finite && std::isfinite (y);
                peak = std::max (peak, std::abs (y));
                if (b >= blocks / 2)
                    tail.push_back (y);
            }
        }

        const int count = (int) (tail.size() / 240) * 240;
        const auto harmonic = [&] (int k) { return amplitudeAt ([&] (int i) { return tail[(size_t) i]; }, f * k, count); };
        double sum = 0.0;
        for (int k = 2; k <= 15; ++k)
            sum += juce::square (harmonic (k));

        auto o = object();
        put (o, "inputPeakV", volts);
        put (o, "outputPeakV", peak);
        put (o, "thdPercent", 100.0 * std::sqrt (sum) / std::max (harmonic (1), 1.0e-12));
        put (o, "heldSamples", plugin.getHeldSampleTotal() - heldBefore);
        put (o, "finite", finite);
        return o;
    }

    bool renderWav (const juce::ValueTree& document, const juce::File& in, const juce::File& out)
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        const std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (in));
        if (reader == nullptr)
            return false;

        const auto length = (int) reader->lengthInSamples;
        juce::AudioBuffer<float> audio (2, length);
        reader->read (&audio, 0, length, 0, true, true);

        PluginProcessor plugin;
        plugin.prepareToPlay (reader->sampleRate, blockSize);
        plugin.restoreDocument (document);
        plugin.prepareToPlay (reader->sampleRate, blockSize);

        juce::MidiBuffer midi;
        for (int at = 0; at < length; at += blockSize)
        {
            juce::AudioBuffer<float> block (audio.getArrayOfWritePointers(), 2, at, juce::jmin (blockSize, length - at));
            plugin.processBlock (block, midi);
        }

        out.deleteFile();
        std::unique_ptr<juce::OutputStream> stream (out.createOutputStream().release());
        if (stream == nullptr)
            return false;

        juce::WavAudioFormat wav;
        const auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions{}
                                                             .withSampleRate (reader->sampleRate)
                                                             .withNumChannels (2)
                                                             .withBitsPerSample (24));
        return writer != nullptr && writer->writeFromAudioSampleBuffer (audio, 0, length);
    }

    int run (const juce::StringArray& args)
    {
        juce::File sheetFile, png, wavIn, wavOut;
        juce::StringPairArray settings;
        const auto fileAt = [] (const juce::String& path) { return juce::File::getCurrentWorkingDirectory().getChildFile (path); };

        for (int i = 0; i < args.size(); ++i)
        {
            if (args[i] == "--png" && i + 1 < args.size())
                png = fileAt (args[++i]);
            else if (args[i] == "--set" && i + 1 < args.size())
            {
                const auto s = args[++i];
                settings.set (s.upToLastOccurrenceOf ("=", false, false), s.fromLastOccurrenceOf ("=", false, false));
            }
            else if (args[i] == "--wav" && i + 2 < args.size())
            {
                wavIn = fileAt (args[++i]);
                wavOut = fileAt (args[++i]);
            }
            else if (! args[i].startsWith ("--") && sheetFile == juce::File())
                sheetFile = fileAt (args[i]);
            else
            {
                std::cerr << "celine-bench: did not understand " << args[i] << "\n";
                return 2;
            }
        }

        const auto xml = juce::parseXML (sheetFile);
        const auto document = xml != nullptr ? juce::ValueTree::fromXml (*xml) : juce::ValueTree();
        Schematic sheet;
        if (! document.hasType (PluginProcessor::documentType))
        {
            std::cerr << "celine-bench: not a .celsch: " << sheetFile.getFullPathName() << "\n";
            return 2;
        }

        // Knob positions are changed in the document, where the plugin reads them.
        auto edited = document.createCopy();
        sheet.restoreFromValueTree (edited.getChildWithName ("SCHEMATIC"));

        auto report = object();
        juce::Array<juce::var> messages;
        for (const auto& text : sheet.getLoadWarnings())
        {
            auto m = object();
            put (m, "severity", "warning");
            put (m, "text", text);
            messages.add (m);
        }

        auto built = buildCircuits (sheet, rate, 1);
        for (const auto& d : built.diagnostics)
        {
            auto m = object();
            put (m, "severity", d.isError() ? "error" : d.severity == Diagnostic::Severity::Warning ? "warning" : "info");
            put (m, "text", d.text);
            put (m, "part", d.subject);
            messages.add (m);
        }

        put (report, "version", PluginProcessor::getBuildVersion());
        put (report, "built", built.isValid());
        put (report, "messages", messages);

        // Connectivity as Céline reads the drawing, with the bias voltage of every pin.
        const auto nets = sheet.extractNets();
        juce::Array<juce::var> parts;
        for (size_t e = 0; e < sheet.getElements().size(); ++e)
        {
            const auto& element = sheet.getElements()[e];
            juce::Array<juce::var> pins, volts;
            for (int p = 0; p < element.getPinCount(); ++p)
            {
                const auto& net = nets.netNames[(size_t) nets.netOfPin[e][(size_t) p]];
                pins.add (net);
                if (built.isValid() && ! built.circuits.empty())
                    volts.add (built.circuits[0]->getNodeVoltage (net));
            }

            auto o = object();
            put (o, "id", element.id);
            put (o, "type", getElementInfo (element.type).name);
            put (o, "label", element.label);
            put (o, "nets", pins);
            put (o, "bias", volts);
            parts.add (o);
        }
        put (report, "parts", parts);

        if (built.isValid() && ! built.circuits.empty())
        {
            auto& circuit = *built.circuits[0];
            std::vector<float> positions;
            for (const auto& control : built.controls)
            {
                auto position = 0.5f;
                if (const auto* part = sheet.findElement (control.primaryElementId()))
                    position = part->getControlPosition();
                if (const auto& s = settings.getValue (control.name, {}); s.isNotEmpty())
                {
                    position = juce::jlimit (0.0f, 1.0f, s.getFloatValue());
                    settings.remove (juce::StringRef (control.name));
                }
                positions.push_back (position);
            }

            if (settings.size() > 0)
            {
                std::cerr << "celine-bench: no control called " << settings.getAllKeys().joinIntoString (", ") << "\n";
                return 2;
            }

            auto parameters = edited.getOrCreateChildWithName ("PARAMETERS", nullptr);
            for (size_t c = 0; c < positions.size() && c < (size_t) PluginProcessor::maxLiveControls; ++c)
            {
                const auto id = PluginProcessor::getControlParameterId ((int) c);
                auto param = parameters.getChildWithProperty ("id", id);
                if (! param.isValid())
                {
                    param = juce::ValueTree ("PARAM");
                    param.setProperty ("id", id, nullptr);
                    parameters.appendChild (param, nullptr);
                }
                param.setProperty ("value", positions[c], nullptr);
            }

            const auto applyAll = [&] { for (size_t c = 0; c < positions.size(); ++c) built.controls[c].apply (circuit, positions[c]); };
            applyAll();

            put (report, "foundBias", circuit.foundOperatingPoint());
            put (report, "nonlinear", circuit.isNonlinear());

            juce::Array<juce::var> response;
            for (const double f : { 50.0, 100.0, 200.0, 400.0, 800.0, 1600.0, 3200.0, 6400.0, 12000.0 })
                response.add (juce::Array<juce::var> { f, smallSignalGain (circuit, f) });
            put (report, "responseDb", response);

            // Each control end to end, the others left alone. One that moves nothing is wired
            // wrong or misread.
            juce::Array<juce::var> controls;
            for (size_t c = 0; c < built.controls.size(); ++c)
            {
                auto o = object();
                put (o, "name", built.controls[c].name);
                put (o, "position", positions[c]);
                juce::Array<juce::var> sweep;
                // A 6-way at every stop; anything else at its ends and middle.
                const int stops = juce::jmax (3, built.controls[c].positions);
                for (int stop = 0; stop < stops; ++stop)
                {
                    const auto at = (float) stop / (float) (stops - 1);
                    built.controls[c].apply (circuit, at);
                    juce::Array<juce::var> gains;
                    for (const double f : { 100.0, 1000.0, 5000.0 })
                        gains.add (smallSignalGain (circuit, f));
                    sweep.add (gains);
                }
                applyAll();
                put (o, "gainDbAt100_1k_5k", sweep);
                controls.add (o);
            }
            put (report, "controls", controls);

            juce::Array<juce::var> drive;
            for (const double volts : { 0.05, 0.5 })
                drive.add (driveTest (edited, volts));
            put (report, "drive200Hz", drive);
        }

        if (png != juce::File())
        {
            put (report, "picture", writePicture (sheetFile, png));
        }

        if (wavIn != juce::File())
            put (report, "rendered", built.isValid() && renderWav (edited, wavIn, wavOut));

        std::cout << juce::JSON::toString (report) << std::endl;
        return built.isValid() ? 0 : 1;
    }
} // namespace

int main (int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI gui;

    // Off the real settings and theme, as tests/Catch2Main.cpp does.
    const auto temp = juce::File::getSpecialLocation (juce::File::tempDirectory);
    const auto tag = juce::Uuid().toString();
    const auto settingsFile = temp.getChildFile ("celine-bench-" + tag + ".settings");
    const auto themeFile = temp.getChildFile ("celine-bench-" + tag + ".celthm");
    PresetLibrary::redirectSettingsForTesting (settingsFile);
    Celine::Theme::Palette::useFileForTesting (themeFile);

    juce::StringArray args;
    for (int i = 1; i < argc; ++i)
        args.add (juce::String::fromUTF8 (argv[i]));

    const int code = args.isEmpty() ? 2 : run (args);
    if (args.isEmpty())
        std::cerr << "usage: celine-bench sheet.celsch [--png out.png] [--set Name=0.5]... [--wav in.wav out.wav]\n";

    settingsFile.deleteFile();
    themeFile.deleteFile();
    return code;
}
