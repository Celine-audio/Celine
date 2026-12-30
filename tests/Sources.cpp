#include "helpers/test_helpers.h"

#include <PluginEditor.h>
#include <Schematic/SchematicBuilder.h>
#include <interchange/KiCadSchematic.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <numbers>

// The one Voltage source in the palette and what it can be: a voltage source, an LFO or a
// current source.

using namespace SchematicModel;

namespace
{
    using Waveform = Circuit::Waveform;

    /** The wave the engine should run, written out independently of it: `turn` in [0, 1). */
    double expectedWave(Waveform waveform, double turn)
    {
        switch (waveform)
        {
            case Waveform::Triangle:
                return turn < 0.25 ? 4.0 * turn : turn < 0.75 ? 2.0 - 4.0 * turn : 4.0 * turn - 4.0;
            case Waveform::Saw:
                return turn < 0.5 ? 2.0 * turn : 2.0 * turn - 2.0;
            case Waveform::Square:
                return turn < 0.5 ? 1.0 : -1.0;
            case Waveform::Sine:
                break;
        }

        return std::sin(2.0 * std::numbers::pi * turn);
    }

    /** An LFO across a 1k load, read at its positive side. */
    std::unique_ptr<Circuit> lfoCircuit(double amplitude, double frequency, Waveform waveform, double sampleRate)
    {
        auto circuit = std::make_unique<Circuit>();
        circuit->addResistor("in", "gnd", 10000.0);
        circuit->addLfoSource("lfo", "gnd", amplitude, frequency, waveform);
        circuit->addResistor("lfo", "gnd", 1000.0);
        circuit->setInputNode("in");
        circuit->setOutputNode("lfo");
        circuit->prepare(sampleRate);
        return circuit;
    }

    /** Input through 1k to ground, a source at (10, 2) with its negative side grounded and
        its positive side (10, 0) on the Output and a load of `loadOhms` to ground. */
    Schematic sourceSheet(ElementType type, double loadOhms = 1000.0)
    {
        Schematic sheet;
        sheet.addElement(ElementType::Input, -6, 0);                          // pin (-4, 0)
        const auto input = sheet.addElement(ElementType::Resistor, -4, 2);    // (-4, 0) - (-4, 4)
        sheet.addElement(ElementType::Ground, -4, 6);                         // pin (-4, 4)
        sheet.findElement(input)->value = 1000.0;

        sheet.addElement(type, 10, 2);                                        // (10, 0) - (10, 4)
        sheet.addElement(ElementType::Ground, 10, 6);                         // pin (10, 4)
        const auto load = sheet.addElement(ElementType::Resistor, 14, 2);     // (14, 0) - (14, 4)
        sheet.addElement(ElementType::Ground, 14, 6);                         // pin (14, 4)
        sheet.findElement(load)->value = loadOhms;
        sheet.addWire({10, 0}, {14, 0});
        sheet.addElement(ElementType::Output, 12, 0);                         // pin (10, 0)
        return sheet;
    }

    /** The output net's voltage after a sample: the builder takes the output's bias level off
        what process() returns, as the plugin hears it, so a DC answer reads there as zero. */
    double outputAfterSample(Circuit& circuit)
    {
        circuit.process(0.0f);
        return circuit.getNodeVoltage(circuit.getNodeIndex("out"));
    }

    Element& sourceOf(Schematic& sheet)
    {
        for (auto& e : sheet.getElements())
            if (isSourcePart(e.type))
                return *sheet.findElement(e.id);

        FAIL("no source on the sheet");
        return *sheet.findElement(0);
    }

    /** Upward zero crossings, interpolated, in samples. */
    std::vector<double> risingCrossings(const std::vector<float>& signal)
    {
        std::vector<double> at;

        for (size_t i = 1; i < signal.size(); ++i)
            if (signal[i - 1] < 0.0f && signal[i] >= 0.0f)
                at.push_back(static_cast<double>(i - 1) + signal[i - 1] / (signal[i - 1] - signal[i]));

        return at;
    }
} // namespace

//==============================================================================
TEST_CASE("An LFO runs its waveform at its amplitude and frequency", "[sources][lfo]")
{
    // Oversampling runs the circuit at a multiple of the host's rate, so the rates here are
    // the host's at 1x and at 2x and 4x.
    constexpr double amplitude = 1.5, frequency = 2.7;

    for (const double sampleRate : {44100.0, 2.0 * 96000.0, 4.0 * 48000.0})
        for (const auto waveform : {Waveform::Sine, Waveform::Triangle, Waveform::Saw, Waveform::Square})
        {
            INFO("at " << sampleRate << " Hz, waveform " << static_cast<int>(waveform));
            auto circuit = lfoCircuit(amplitude, frequency, waveform, sampleRate);

            const int length = static_cast<int>(sampleRate * 1.2);
            double worst = 0.0, highest = -1.0e9, lowest = 1.0e9, previous = 0.0;
            int rises = 0;

            for (int n = 0; n < length; ++n)
            {
                circuit->process(0.0f);

                // In double, at the node: what the engine solved, not the float it returns.
                const double out = circuit->getNodeVoltage(circuit->getNodeIndex("lfo"));
                const double turn = std::fmod(static_cast<double>(n) * frequency / sampleRate, 1.0);

                // A square's or saw's edge falls between samples; on the sample at it, rounding
                // may put the wave on either side.
                const bool onAnEdge = (waveform == Waveform::Square
                                       && (std::abs(turn - 0.5) < 1.0e-6 || turn < 1.0e-6 || turn > 1.0 - 1.0e-6))
                                   || (waveform == Waveform::Saw && std::abs(turn - 0.5) < 1.0e-6);

                if (! onAnEdge)
                    worst = std::max(worst, std::abs(out - amplitude * expectedWave(waveform, turn)));

                highest = std::max(highest, out);
                lowest = std::min(lowest, out);

                if (previous < 0.0 && out >= 0.0)
                    ++rises;

                previous = out;
            }

            // Counted in turns, the wave is the one written out above to rounding.
            CHECK(worst < 1.0e-9);
            CHECK(highest == Catch::Approx(amplitude).epsilon(1.0e-4));
            CHECK(lowest == Catch::Approx(-amplitude).epsilon(1.0e-4));

            // 1.2 s of 2.7 Hz rises through zero three times.
            CHECK(rises == 3);
            CHECK(circuit->getNonConvergenceCount() == 0);
        }
}

TEST_CASE("An LFO's samples are its waveform, sample for sample", "[sources][lfo]")
{
    constexpr double amplitude = 0.8, frequency = 7.3;

    for (const double sampleRate : {48000.0, 4.0 * 48000.0})
        for (const auto waveform : {Waveform::Sine, Waveform::Triangle, Waveform::Saw, Waveform::Square})
        {
            INFO("at " << sampleRate << " Hz, waveform " << static_cast<int>(waveform));
            auto circuit = lfoCircuit(amplitude, frequency, waveform, sampleRate);

            double worst = 0.0;

            for (int n = 0; n < static_cast<int>(sampleRate); ++n)
            {
                const double out = circuit->process(0.0f);
                const double turn = std::fmod(static_cast<double>(n) * frequency / sampleRate, 1.0);
                const bool onAnEdge = (waveform == Waveform::Square
                                       && (std::abs(turn - 0.5) < 1.0e-6 || turn < 1.0e-6 || turn > 1.0 - 1.0e-6))
                                   || (waveform == Waveform::Saw && std::abs(turn - 0.5) < 1.0e-6);

                if (! onAnEdge)
                    worst = std::max(worst, std::abs(out - amplitude * expectedWave(waveform, turn)));
            }

            // The output is a float: a few parts in ten million of a volt.
            CHECK(worst < 1.0e-6);
        }
}

TEST_CASE("A varying source starts where its bias point was solved", "[sources][lfo]")
{
    constexpr double sampleRate = 48000.0;

    SECTION("a square LFO starts high, with the capacitor behind it already charged")
    {
        Circuit circuit;
        circuit.addResistor("in", "gnd", 10000.0);
        circuit.addLfoSource("lfo", "gnd", 2.0, 5.0, Waveform::Square);
        circuit.addResistor("lfo", "out", 1000.0);
        circuit.addCapacitor("out", "gnd", 1.0e-6);
        circuit.setInputNode("in");
        circuit.setOutputNode("out");
        circuit.prepare(sampleRate);

        // Started anywhere but where it was solved, the RC would be charging from 0 V.
        CHECK(circuit.process(0.0f) == Catch::Approx(2.0).margin(1.0e-6));
    }

    SECTION("a sine, triangle or saw LFO starts at 0 V, rising")
    {
        for (const auto waveform : {Waveform::Sine, Waveform::Triangle, Waveform::Saw})
        {
            auto circuit = lfoCircuit(1.0, 10.0, waveform, sampleRate);
            CHECK(circuit->process(0.0f) == Catch::Approx(0.0).margin(1.0e-9));
            CHECK(circuit->process(0.0f) > 0.0f);
        }
    }

    SECTION("a mains winding starts at its peak, where the rectifier's bias is solved")
    {
        Circuit circuit;
        circuit.addResistor("in", "gnd", 10000.0);
        circuit.addAcVoltageSource("ac", "gnd", 10.0, 50.0);
        circuit.addResistor("ac", "gnd", 1000.0);
        circuit.setInputNode("in");
        circuit.setOutputNode("ac");
        circuit.prepare(sampleRate);

        // It used to be solved at its peak and start at zero: a 10 V step on sample one.
        CHECK(circuit.process(0.0f) == Catch::Approx(10.0).margin(1.0e-6));
        CHECK(circuit.process(0.0f) == Catch::Approx(10.0 * std::cos(2.0 * std::numbers::pi * 50.0 / sampleRate)).margin(1.0e-5));

        // And after a reset, starts there again.
        for (int i = 0; i < 1234; ++i)
            circuit.process(0.0f);

        circuit.reset();
        CHECK(circuit.process(0.0f) == Catch::Approx(10.0).margin(1.0e-6));
    }
}

TEST_CASE("A source above the sample rate is its alias and a bad frequency holds still", "[sources][lfo]")
{
    constexpr double sampleRate = 48000.0;
    auto slow = lfoCircuit(1.0, 3.0, Waveform::Sine, sampleRate);
    auto aliased = lfoCircuit(1.0, sampleRate + 3.0, Waveform::Sine, sampleRate);

    double worst = 0.0;
    for (int n = 0; n < 4800; ++n)
        worst = std::max(worst, (double) std::abs(slow->process(0.0f) - aliased->process(0.0f)));

    CHECK(worst < 1.0e-6);

    for (const double bad : {0.0, -5.0, std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()})
    {
        auto still = lfoCircuit(1.0, bad, Waveform::Square, sampleRate);

        for (int n = 0; n < 100; ++n)
            REQUIRE(still->process(0.0f) == Catch::Approx(1.0).margin(1.0e-9));
    }
}

//==============================================================================
TEST_CASE("A current source into a resistor gives V = I R", "[sources][current]")
{
    for (const auto strategy : {Circuit::SolverStrategy::DiscreteK, Circuit::SolverStrategy::FullNewton})
    {
        INFO("strategy " << static_cast<int>(strategy));

        Circuit circuit;
        circuit.addResistor("in", "gnd", 10000.0);
        circuit.addCurrentSource("gnd", "a", 1.0e-3);
        circuit.addResistor("a", "gnd", 4700.0);

        // And through a resistor into a second node, to see it is the current that is held.
        circuit.addCurrentSource("gnd", "b", 2.5e-3);
        circuit.addResistor("b", "c", 1000.0);
        circuit.addResistor("c", "gnd", 3000.0);

        circuit.setInputNode("in");
        circuit.setOutputNode("a");
        circuit.setSolverStrategy(strategy);
        circuit.prepare(48000.0);

        // At the bias point and every sample after it.
        for (int n = 0; n < 100; ++n)
        {
            circuit.process(0.0f);
            REQUIRE(circuit.getNodeVoltage(circuit.getNodeIndex("a")) == Catch::Approx(4.7).epsilon(1.0e-9));
            REQUIRE(circuit.getNodeVoltage(circuit.getNodeIndex("b")) == Catch::Approx(10.0).epsilon(1.0e-9));
            REQUIRE(circuit.getNodeVoltage(circuit.getNodeIndex("c")) == Catch::Approx(7.5).epsilon(1.0e-9));
        }
    }
}

TEST_CASE("A current source's right-hand side is the same precomputed as built", "[sources][current]")
{
    // DK takes the precomputed columns; full Newton builds b. A diode makes it Newton's
    // business on both, and a capacitor and the input give the other terms.
    auto render = [](Circuit::SolverStrategy strategy)
    {
        Circuit circuit;
        circuit.addResistor("in", "x", 10000.0);
        circuit.addCapacitor("x", "a", 100.0e-9);
        circuit.addCurrentSource("gnd", "a", 0.5e-3);
        circuit.addResistor("a", "gnd", 2200.0);
        circuit.addDiode("a", "out");
        circuit.addResistor("out", "gnd", 10000.0);
        circuit.setInputNode("in");
        circuit.setOutputNode("out");
        circuit.setSolverStrategy(strategy);
        circuit.prepare(48000.0);

        std::vector<float> out;
        for (int i = 0; i < 4800; ++i)
            out.push_back(circuit.process(0.5f * static_cast<float>(std::sin(2.0 * std::numbers::pi * 220.0 * i / 48000.0))));

        CHECK(circuit.getNonConvergenceCount() == 0);
        return out;
    };

    const auto dk = render(Circuit::SolverStrategy::DiscreteK);
    const auto full = render(Circuit::SolverStrategy::FullNewton);

    float worst = 0.0f, peak = 0.0f;
    for (size_t i = 0; i < dk.size(); ++i)
    {
        worst = std::max(worst, std::abs(dk[i] - full[i]));
        peak = std::max(peak, std::abs(full[i]));
    }

    INFO("worst " << worst << " on a peak of " << peak);
    CHECK(peak > 0.1f);
    CHECK(worst < 1.0e-5f);
}

//==============================================================================
TEST_CASE("Drawn sources build: the current source's arrow and every LFO waveform", "[sources]")
{
    SECTION("the current comes out where the arrow points")
    {
        auto sheet = sourceSheet(ElementType::CurrentSource, 4700.0);
        sourceOf(sheet).value = 1.0e-3;

        auto built = buildCircuits(sheet, 48000.0, 1);
        REQUIRE(built.isValid());
        CHECK(outputAfterSample(*built.circuits[0]) == Catch::Approx(4.7).epsilon(1.0e-9));

        // Turned over, it pulls the current the other way.
        sourceOf(sheet).orientation = 2;
        built = buildCircuits(sheet, 48000.0, 1);
        REQUIRE(built.isValid());
        CHECK(outputAfterSample(*built.circuits[0]) == Catch::Approx(-4.7).epsilon(1.0e-9));
    }

    SECTION("a source still at zero refuses to build, naming the part")
    {
        for (const auto type : {ElementType::CurrentSource, ElementType::LfoSource})
        {
            auto sheet = sourceSheet(type);
            const auto built = buildCircuits(sheet, 48000.0, 1);
            CHECK_FALSE(built.isValid());
        }

        // An LFO with its amplitude but no frequency is still unfinished.
        auto sheet = sourceSheet(ElementType::LfoSource);
        sourceOf(sheet).value = 1.0;
        CHECK_FALSE(buildCircuits(sheet, 48000.0, 1).isValid());
    }

    SECTION("every LFO model reaches the engine as its own waveform in SINE TRI SAW SQUARE order")
    {
        // Order shown in the inspector: Sine, Triangle, Saw, Square.
        const auto names = getModelChoices(ElementType::LfoSource);
        REQUIRE(names == juce::StringArray{"Sine", "Triangle", "Saw", "Square"});

        // An eighth of a turn in: the sine at 0.707, the triangle at 0.5, the saw at 0.25, the square at 1.
        constexpr double sampleRate = 48000.0, frequency = 6000.0;
        std::set<long> seen;

        for (int m = 0; m < getModelRecords(ElementType::LfoSource).size(); ++m)
        {
            auto sheet = sourceSheet(ElementType::LfoSource);
            auto& lfo = sourceOf(sheet);
            lfo.value = 1.0;
            lfo.valueB = frequency;
            lfo.modelIndex = m;

            auto built = buildCircuits(sheet, sampleRate, 1);
            REQUIRE(built.isValid());

            built.circuits[0]->process(0.0f);
            const double eighth = outputAfterSample(*built.circuits[0]);

            const auto id = getModelId(ElementType::LfoSource, m);
            const auto expected = id == "celine:lfo-triangle" ? 0.5
                                : id == "celine:lfo-saw"      ? 0.25
                                : id == "celine:lfo-square"   ? 1.0
                                                              : std::sqrt(0.5);

            INFO(id);
            CHECK(eighth == Catch::Approx(expected).margin(1.0e-6));
            seen.insert(std::lround(eighth * 1000.0));
        }

        CHECK(seen.size() == static_cast<size_t>(getModelRecords(ElementType::LfoSource).size()));
    }
}

TEST_CASE("An LFO through the plugin keeps its amplitude and frequency at every rate and factor", "[sources][lfo][plugin]")
{
    // Through the halfbands and back: a 5 Hz sine is far below any of them.
    constexpr double amplitude = 0.5, frequency = 5.0;

    for (const double sampleRate : {44100.0, 96000.0})
        for (const int factor : {1, 2, 4})
        {
            INFO(sampleRate << " Hz, " << factor << "x");

            PluginProcessor plugin;
            plugin.prepareToPlay(sampleRate, 512);
            auto sheet = sourceSheet(ElementType::LfoSource);
            auto& lfo = sourceOf(sheet);
            lfo.value = amplitude;
            lfo.valueB = frequency;
            plugin.getSchematic() = sheet;
            REQUIRE(plugin.setOversamplingFactor(factor).isValid());

            juce::AudioBuffer<float> buffer(2, 512);
            juce::MidiBuffer midi;
            std::vector<float> left;

            const int blocks = static_cast<int>(sampleRate * 1.5 / 512.0);
            for (int b = 0; b < blocks; ++b)
            {
                buffer.clear();
                plugin.processBlock(buffer, midi);

                // Past the rebuild's dip.
                if (b * 512 > sampleRate * 0.3)
                    for (int i = 0; i < 512; ++i)
                        left.push_back(buffer.getSample(0, i));

                for (int i = 0; i < 512; ++i)
                    REQUIRE(juce::exactlyEqual(buffer.getSample(0, i), buffer.getSample(1, i)));
            }

            const auto peak = *std::max_element(left.begin(), left.end());
            const auto trough = *std::min_element(left.begin(), left.end());
            CHECK(peak == Catch::Approx(amplitude).epsilon(0.005));
            CHECK(trough == Catch::Approx(-amplitude).epsilon(0.005));

            const auto rises = risingCrossings(left);
            REQUIRE(rises.size() >= 4);
            const double measured = (static_cast<double>(rises.size()) - 1.0) * sampleRate / (rises.back() - rises.front());
            CHECK(measured == Catch::Approx(frequency).epsilon(1.0e-4));
        }
}

//==============================================================================
TEST_CASE("One Voltage source in the palette; the inspector makes it an LFO or a current source", "[sources][controls][ui]")
{
    runWithinPluginEditor([](PluginProcessor& plugin) {
        auto* editor = plugin.getActiveEditor();
        editor->setSize(1400, 900);

        auto& sheet = plugin.getSchematic();
        const int sourceId = sheet.addElement(ElementType::VoltageSource, 40, 40);
        const int resistorId = sheet.addElement(ElementType::Resistor, 60, 40);
        sheet.findElement(sourceId)->value = 9.0;

        Celine::ElementInspector* inspector = nullptr;
        std::function<void(juce::Component&)> search = [&](juce::Component& c)
        {
            if (auto* found = dynamic_cast<Celine::ElementInspector*>(&c))
                inspector = found;

            for (auto* child : c.getChildren())
                search(*child);
        };
        search(*editor);
        REQUIRE(inspector != nullptr);

        juce::ComboBox* kind = nullptr;
        std::function<void(juce::Component&)> findKind = [&](juce::Component& c)
        {
            if (auto* box = dynamic_cast<juce::ComboBox*>(&c);
                box != nullptr && box->getNumItems() == 3 && box->getItemText(0) == "Voltage source"
                && box->getItemText(1) == "LFO" && box->getItemText(2) == "Current source")
                kind = box;

            for (auto* child : c.getChildren())
                findKind(*child);
        };
        findKind(*inspector);
        REQUIRE(kind != nullptr);

        // Not offered for anything else.
        inspector->setElement(sheet.findElement(resistorId));
        CHECK_FALSE(kind->isVisible());

        auto* part = sheet.findElement(sourceId);
        inspector->setElement(part);
        CHECK(kind->isVisible());
        CHECK(kind->getSelectedId() == 1);

        // The palette entry is named "Source", not "Voltage source".
        bool foundSourceEntry = false, foundVoltageSourceEntry = false;
        std::function<void(juce::Component&)> findPaletteEntry = [&](juce::Component& c)
        {
            if (auto* b = dynamic_cast<juce::Button*>(&c))
            {
                if (b->getName() == "Source") foundSourceEntry = true;
                if (b->getName() == "Voltage source") foundVoltageSourceEntry = true;
            }
            for (auto* child : c.getChildren())
                findPaletteEntry(*child);
        };
        findPaletteEntry(*editor);
        CHECK(foundSourceEntry);
        CHECK_FALSE(foundVoltageSourceEntry);

        // The Type selector sits at the top, directly below Label and above Value.
        juce::TextEditor* labelField = nullptr;
        juce::TextEditor* valueField = nullptr;
        std::function<void(juce::Component&)> findEditors = [&](juce::Component& c)
        {
            if (auto* ed = dynamic_cast<juce::TextEditor*>(&c); ed != nullptr && ed->isVisible())
            {
                if (labelField == nullptr || ed->getY() < labelField->getY())
                    labelField = ed;
                if (valueField == nullptr || ed->getY() > valueField->getY())
                    valueField = ed;
            }
            for (auto* child : c.getChildren())
                findEditors(*child);
        };
        findEditors(*inspector);
        REQUIRE(labelField != nullptr);
        REQUIRE(valueField != nullptr);
        CHECK(kind->getY() > labelField->getBottom());
        CHECK(kind->getBottom() < valueField->getY());

        for (int orientation = 0; orientation < 4; ++orientation)
        {
            INFO("orientation " << orientation);
            part = sheet.findElement(sourceId);
            part->type = ElementType::VoltageSource;
            part->value = 9.0;
            part->orientation = orientation;
            inspector->setElement(part);
            const auto top = part->getPinPosition(0), bottom = part->getPinPosition(1);

            // To an LFO: the volts are its amplitude, its frequency is still to be given.
            kind->setSelectedId(2, juce::sendNotificationSync);
            part = sheet.findElement(sourceId);
            CHECK(part->type == ElementType::LfoSource);
            CHECK(juce::exactlyEqual(part->value, 9.0));
            CHECK(juce::exactlyEqual(part->valueB, 0.0));
            CHECK(part->modelIndex == 0);
            CHECK(part->getPinPosition(0) == top);
            CHECK(part->getPinPosition(1) == bottom);

            // To a current source: amps are another quantity, so the value starts again.
            kind->setSelectedId(3, juce::sendNotificationSync);
            part = sheet.findElement(sourceId);
            CHECK(part->type == ElementType::CurrentSource);
            CHECK(juce::exactlyEqual(part->value, 0.0));
            CHECK(part->getPinPosition(0) == top);

            // And back.
            kind->setSelectedId(1, juce::sendNotificationSync);
            part = sheet.findElement(sourceId);
            CHECK(part->type == ElementType::VoltageSource);
            CHECK(part->getPinPosition(1) == bottom);
        }

        // LFO waveform dropdown keeps Sine, Triangle, Saw, Square order (not alphabetical).
        kind->setSelectedId(2, juce::sendNotificationSync);
        juce::ComboBox* waveformBox = nullptr;
        std::function<void(juce::Component&)> findWaveform = [&](juce::Component& c)
        {
            if (auto* box = dynamic_cast<juce::ComboBox*>(&c);
                box != nullptr && box != kind && box->isVisible())
                waveformBox = box;

            for (auto* child : c.getChildren())
                findWaveform(*child);
        };
        findWaveform(*inspector);
        REQUIRE(waveformBox != nullptr);
        REQUIRE(waveformBox->getNumItems() == 4);
        CHECK(waveformBox->getItemText(0) == "Sine");
        CHECK(waveformBox->getItemText(1) == "Triangle");
        CHECK(waveformBox->getItemText(2) == "Saw");
        CHECK(waveformBox->getItemText(3) == "Square");

        waveformBox->setSelectedItemIndex(2, juce::sendNotificationSync);
        CHECK(getModelId(ElementType::LfoSource, sheet.findElement(sourceId)->modelIndex)
              == "celine:lfo-saw");
    });
}

TEST_CASE("Sources save and load and an old voltage source is still one", "[sources]")
{
    Schematic sheet = sourceSheet(ElementType::VoltageSource);
    sourceOf(sheet).value = 9.0;

    const auto lfoId = sheet.addElement(ElementType::LfoSource, 30, 2);
    auto& lfo = *sheet.findElement(lfoId);
    lfo.value = 1.5;
    lfo.valueB = 3.25;
    lfo.label = "Wobble";
    lfo.modelIndex = findModelById(ElementType::LfoSource, "celine:lfo-triangle");
    REQUIRE(lfo.modelIndex >= 0);

    const auto currentId = sheet.addElement(ElementType::CurrentSource, 40, 2);
    sheet.findElement(currentId)->value = 2.0e-3;
    sheet.findElement(currentId)->mirrored = true;

    const auto tree = sheet.toValueTree();

    // The waveform is saved by its id, never its position.
    CHECK(tree.toXmlString().contains("modelId=\"celine:lfo-triangle\""));

    Schematic loaded;
    loaded.restoreFromValueTree(juce::ValueTree::fromXml(*tree.createXml()));
    CHECK(loaded.getLoadWarnings().isEmpty());

    const auto* voltage = loaded.findElement(sourceOf(sheet).id);
    REQUIRE(voltage != nullptr);
    CHECK(voltage->type == ElementType::VoltageSource);
    CHECK(juce::exactlyEqual(voltage->value, 9.0));

    const auto* lfoBack = loaded.findElement(lfoId);
    REQUIRE(lfoBack != nullptr);
    CHECK(lfoBack->type == ElementType::LfoSource);
    CHECK(juce::exactlyEqual(lfoBack->value, 1.5));
    CHECK(juce::exactlyEqual(lfoBack->valueB, 3.25));
    CHECK(lfoBack->label == "Wobble");
    CHECK(getModelId(ElementType::LfoSource, lfoBack->modelIndex) == "celine:lfo-triangle");

    const auto* currentBack = loaded.findElement(currentId);
    REQUIRE(currentBack != nullptr);
    CHECK(currentBack->type == ElementType::CurrentSource);
    CHECK(juce::exactlyEqual(currentBack->value, 2.0e-3));
    CHECK(currentBack->mirrored);

    // And through the plugin's own document, the host's and the Save button's route.
    PluginProcessor saving;
    saving.getSchematic() = sheet;
    const auto xml = saving.createDocument().createXml();
    REQUIRE(xml != nullptr);

    PluginProcessor opening;
    REQUIRE(opening.restoreDocument(juce::ValueTree::fromXml(*xml)));
    CHECK(opening.getSchematic().findElement(lfoId)->type == ElementType::LfoSource);
    CHECK(juce::exactlyEqual(opening.getSchematic().findElement(lfoId)->valueB, 3.25));
    CHECK(opening.getSchematic().findElement(currentId)->type == ElementType::CurrentSource);
}

TEST_CASE("An LFO and a current source export to KiCad as pads to wire one to", "[sources][kicad]")
{
    auto sheet = sourceSheet(ElementType::LfoSource);
    sourceOf(sheet).value = 1.0;
    sourceOf(sheet).valueB = 2.0;

    const auto current = sheet.addElement(ElementType::CurrentSource, 30, 2);
    sheet.findElement(current)->value = 1.0e-3;

    const auto project = Interchange::toKiCadProject(sheet, "sources");
    CHECK(project.schematic.contains("LFO 1V 2Hz sine"));
    CHECK(project.schematic.contains("1mA current source"));

    int notBoardParts = 0;
    for (const auto& warning : project.warnings)
        if (warning.contains("not a board part"))
            ++notBoardParts;

    CHECK(notBoardParts == 2);

    // Neither names a supply: only ground does.
    CHECK_FALSE(project.schematic.contains("+1V"));
}
