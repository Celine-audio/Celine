#include <CelineEngine/Circuits.h>

#include "helpers/realtime_guard.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <numbers>

namespace
{
    constexpr double sampleRate = 48000.0;

    /** Runs a sine through a circuit and returns the settled peak output amplitude. */
    float measureResponse(Circuit& circuit, double frequency, float amplitude, double seconds = 0.05)
    {
        const auto numSamples = static_cast<int>(sampleRate * seconds);
        const double phaseStep = 2.0 * std::numbers::pi * frequency / sampleRate;

        // Skip the first half: measure the steady state.
        float peak = 0.0f;
        for (int i = 0; i < numSamples; ++i)
        {
            const auto in = static_cast<float>(amplitude * std::sin(phaseStep * i));
            const float out = circuit.process(in);

            if (i > numSamples / 2)
                peak = std::max(peak, std::abs(out));
        }

        return peak;
    }

    /** The clipper topology with its parts open. Tests build their own rather than using
        Circuits::makeDiodeClipper(), which is free to change. */
    Circuit makeClipperWithDiode(const Circuit::DiodeModel& model, int forwardSeriesCount, int reverseSeriesCount)
    {
        Circuit circuit;
        circuit.addResistor("in", "out", 1300.0);
        circuit.addDiode("out", "gnd", model, forwardSeriesCount);
        circuit.addDiode("gnd", "out", model, reverseSeriesCount);
        circuit.setInputNode("in");
        circuit.setOutputNode("out");
        return circuit;
    }

    /** Settles the circuit at a constant input and returns the final output. */
    float measureDC(Circuit& circuit, float vIn, double seconds = 0.5)
    {
        const auto numSamples = static_cast<int>(sampleRate * seconds);
        float out = 0.0f;

        for (int i = 0; i < numSamples; ++i)
            out = circuit.process(vIn);

        return out;
    }
} // namespace

//==============================================================================
// Linear components
//==============================================================================

TEST_CASE("RC lowpass rolls off at its cutoff", "[circuit][linear]")
{
    // 1k / 100nF -> fc = 1 / (2*pi*R*C) = 1591 Hz
    auto lowpass = Circuits::makeOnePoleLowpass(1000.0, 100.0e-9);
    lowpass.circuit.prepare(sampleRate);

    const double cutoff = 1.0 / (2.0 * std::numbers::pi * 1000.0 * 100.0e-9);

    const float atDC = measureResponse(lowpass.circuit, 20.0, 1.0f);
    const float atCutoff = measureResponse(lowpass.circuit, cutoff, 1.0f);

    CHECK(atDC == Catch::Approx(1.0f).margin(0.02));

    // -3 dB at the cutoff, within a couple of percent.
    CHECK(atCutoff == Catch::Approx(0.7071f).margin(0.02));

    // Two octaves up, |H| = 1/sqrt(1 + 4^2). The margin absorbs trapezoidal frequency
    // warping.
    const float twoOctavesUp = measureResponse(lowpass.circuit, cutoff * 4.0, 1.0f);
    CHECK(twoOctavesUp == Catch::Approx(0.2425f).margin(0.02));
}

TEST_CASE("RC highpass rolls off at its cutoff", "[circuit][linear]")
{
    auto highpass = Circuits::makeOnePoleHighpass(1000.0, 100.0e-9);
    highpass.circuit.prepare(sampleRate);

    const double cutoff = 1.0 / (2.0 * std::numbers::pi * 1000.0 * 100.0e-9);

    CHECK(measureResponse(highpass.circuit, cutoff, 1.0f) == Catch::Approx(0.7071f).margin(0.02));
    CHECK(measureResponse(highpass.circuit, cutoff * 4.0, 1.0f) == Catch::Approx(0.9701f).margin(0.02));
    CHECK(measureResponse(highpass.circuit, cutoff / 8.0, 1.0f) == Catch::Approx(0.125f).margin(0.01));
}

TEST_CASE("A resistive divider solves exactly", "[circuit][linear]")
{
    Circuit circuit;
    circuit.addResistor("in", "out", 10000.0);
    circuit.addResistor("out", "gnd", 30000.0);
    circuit.setInputNode("in");
    circuit.setOutputNode("out");
    circuit.prepare(sampleRate);

    // 30k / (10k + 30k) = 0.75
    CHECK(circuit.process(1.0f) == Catch::Approx(0.75f).epsilon(1.0e-5));
    CHECK(circuit.process(-2.0f) == Catch::Approx(-1.5f).epsilon(1.0e-5));
    CHECK(circuit.getNumUnknowns() == 1);
    CHECK_FALSE(circuit.isNonlinear());
}

TEST_CASE("An LR highpass rolls off at its cutoff", "[circuit][linear][inductor]")
{
    // 1k in series with 100 mH to ground: a highpass at fc = R / (2*pi*L) = 1591 Hz.
    Circuit circuit;
    circuit.addResistor("in", "out", 1000.0);
    circuit.addInductor("out", "gnd", 100.0e-3);
    circuit.setInputNode("in");
    circuit.setOutputNode("out");
    circuit.prepare(sampleRate);

    const double cutoff = 1000.0 / (2.0 * std::numbers::pi * 100.0e-3);

    CHECK(measureResponse(circuit, cutoff, 1.0f) == Catch::Approx(0.7071f).margin(0.02));
    CHECK(measureResponse(circuit, cutoff * 4.0, 1.0f) == Catch::Approx(0.9701f).margin(0.02));
    CHECK(measureResponse(circuit, cutoff / 16.0, 1.0f) == Catch::Approx(0.0625f).margin(0.005));
}

//==============================================================================
// Diodes
//==============================================================================

TEST_CASE("A single diode satisfies the Shockley equation", "[circuit][diode]")
{
    // in --[1k]-- out --|>|-- gnd
    // At the solution the resistor current equals the diode current: a check on the
    // Newton solve.
    constexpr double seriesR = 1000.0;

    // DC part only: the 0.7 pF against 1k is a 0.7 ns time constant that the trapezoidal
    // rule leaves ringing (see LIMITATIONS.md).
    auto model = Circuit::DiodeModel::silicon();
    model.junctionCapacitance = 0.0;
    model.transitTime = 0.0;

    Circuit circuit;
    circuit.addResistor("in", "out", seriesR);
    circuit.addDiode("out", "gnd", model);
    circuit.setInputNode("in");
    circuit.setOutputNode("out");

    circuit.prepare(sampleRate);

    REQUIRE(circuit.isNonlinear());

    for (const float vIn : {0.1f, 0.5f, 1.0f, 5.0f, 50.0f})
    {
        // In double, from the node: the float output can't resolve the 29 uV drop at 0.1 V.
        circuit.process(vIn);
        const double vOut = circuit.getNodeVoltage("out");

        // The junction sees the output less the series resistance's drop.
        const double resistorCurrent = (vIn - vOut) / seriesR;
        const double junction = vOut - resistorCurrent * model.seriesResistance;
        const double diodeCurrent = model.saturationCurrent * (std::exp(junction / model.scaleVoltage()) - 1.0)
                                  + CircuitComponents::gmin * junction;

        // Relative agreement, since currents span nanoamps to milliamps. KCL holds to
        // Newton's tolerance, worst at the lowest current.
        CHECK(diodeCurrent == Catch::Approx(resistorCurrent).epsilon(1.0e-4));
    }
}

TEST_CASE("A reverse-biased diode blocks", "[circuit][diode]")
{
    Circuit circuit;
    circuit.addResistor("in", "out", 1000.0);
    circuit.addResistor("out", "gnd", 1000000.0);
    circuit.addDiode("gnd", "out"); // cathode at the output: reverse biased for positive input
    circuit.setInputNode("in");
    circuit.setOutputNode("out");
    circuit.prepare(sampleRate);

    // Blocking: the divider is essentially untouched.
    CHECK(measureDC(circuit, 1.0f, 0.01) == Catch::Approx(1.0f).margin(0.01f));

    // Conducting: clamped near the forward voltage.
    const float clamped = measureDC(circuit, -5.0f, 0.01);
    CHECK(clamped < -0.4f);
    CHECK(clamped > -0.9f);
}

TEST_CASE("A diode clipper clamps large signals and passes small ones", "[circuit][diode]")
{
    auto clipper = makeClipperWithDiode(Circuit::DiodeModel::silicon(), 1, 1);
    clipper.prepare(sampleRate);

    // Well below the forward voltage the stage is essentially linear.
    const float small = measureResponse(clipper, 1000.0, 0.01f);
    CHECK(small == Catch::Approx(0.01f).margin(0.001f));

    // Hard driven, the output stops following the input.
    const float loud = measureResponse(clipper, 1000.0, 10.0f);
    const float louder = measureResponse(clipper, 1000.0, 100.0f);

    CHECK(loud < 1.0f);
    CHECK(louder < 1.2f);
    // A 20 dB input increase barely moves the output: a decade of current costs
    // the 1N4148 N Vt ln 10 = 0.12 V.
    CHECK(louder - loud < 0.2f);

    CHECK(clipper.getNonConvergenceCount() == 0);
}

TEST_CASE("Diode type changes the clipping threshold", "[circuit][diode]")
{
    auto measurePeak = [](const Circuit::DiodeModel& model, int seriesCount)
    {
        auto clipper = makeClipperWithDiode(model, seriesCount, seriesCount);
        clipper.prepare(sampleRate);
        return measureResponse(clipper, 1000.0, 10.0f);
    };

    const float germanium = measurePeak(Circuit::DiodeModel::germanium(), 1);
    const float silicon = measurePeak(Circuit::DiodeModel::silicon(), 1);
    const float led = measurePeak(Circuit::DiodeModel::led(), 1);
    const float twoSilicon = measurePeak(Circuit::DiodeModel::silicon(), 2);

    // Ordering follows forward voltage: Ge < Si < 2x Si < LED.
    CHECK(germanium < silicon);
    CHECK(silicon < twoSilicon);
    CHECK(twoSilicon < led);

    // And the absolute values match the datasheets.
    CHECK(silicon > 0.5f);
    CHECK(silicon < 0.9f);
    CHECK(led > 1.5f);
}

TEST_CASE("Asymmetric clipping is asymmetric", "[circuit][diode]")
{
    // Two diodes one way, one the other: asymmetric clipping.
    auto clipper = makeClipperWithDiode(Circuit::DiodeModel::silicon(), 2, 1);
    clipper.prepare(sampleRate);

    const float positive = measureDC(clipper, 10.0f, 0.01);
    const float negative = measureDC(clipper, -10.0f, 0.01);

    // The two-diode side clips later, so the positive excursion is bigger.
    CHECK(positive > std::abs(negative) + 0.2f);
}

TEST_CASE("The nonlinear solve stays converged and finite under abuse", "[circuit][diode]")
{
    auto clipper = makeClipperWithDiode(Circuit::DiodeModel::silicon(), 1, 1);
    clipper.prepare(sampleRate);

    int worstIterationCount = 0;

    // Alternating full-scale steps: each sample starts from the opposite solution.
    for (int i = 0; i < 20000; ++i)
    {
        const float in = (i % 2 == 0) ? 200.0f : -200.0f;
        const float out = clipper.process(in);

        REQUIRE(std::isfinite(out));
        worstIterationCount = std::max(worstIterationCount, clipper.getLastIterationCount());
    }

    CHECK(clipper.getNonConvergenceCount() == 0);
    INFO("worst-case Newton iterations: " << worstIterationCount);
    CHECK(worstIterationCount < 20);
}

TEST_CASE("Newton warm-starts to a low iteration count on musical signal", "[circuit][diode]")
{
    auto clipper = makeClipperWithDiode(Circuit::DiodeModel::silicon(), 1, 1);
    clipper.prepare(sampleRate);

    const double phaseStep = 2.0 * std::numbers::pi * 440.0 / sampleRate;
    long totalIterations = 0;
    constexpr int numSamples = 48000;

    for (int i = 0; i < numSamples; ++i)
    {
        clipper.process(static_cast<float>(2.0 * std::sin(phaseStep * i)));
        totalIterations += clipper.getLastIterationCount();
    }

    const double averageIterations = static_cast<double>(totalIterations) / numSamples;
    INFO("average Newton iterations: " << averageIterations);

    // The count includes the final confirming pass (about 3.5 Newton steps plus one),
    // which leaves port currents consistent for node-voltage recovery.
    CHECK(averageIterations < 5.0);
    CHECK(clipper.getNonConvergenceCount() == 0);
}

//==============================================================================
// Voltage sources
//==============================================================================

TEST_CASE("A voltage source holds its voltage and reports its current", "[circuit][source]")
{
    Circuit circuit;
    const auto supply = circuit.addVoltageSource("vcc", "gnd", 9.0);
    circuit.addResistor("vcc", "mid", 1000.0);
    circuit.addResistor("mid", "gnd", 1000.0);
    circuit.setInputNode("in"); // unused, but the engine needs one
    circuit.setOutputNode("mid");
    circuit.prepare(sampleRate);

    // One row per unknown node (vcc, mid, in is known) plus one for the source.
    CHECK(circuit.getSystemSize() == circuit.getNumUnknowns() + 1);

    CHECK(circuit.process(0.0f) == Catch::Approx(4.5f).epsilon(1.0e-5));
    CHECK(circuit.getNodeVoltage("vcc") == Catch::Approx(9.0).epsilon(1.0e-9));

    // 9 V across 2k. Negative because the source is delivering, not absorbing.
    CHECK(circuit.getSourceCurrent(supply) == Catch::Approx(-4.5e-3).epsilon(1.0e-6));
}

TEST_CASE("A voltage source can float between two nodes", "[circuit][source]")
{
    // Only solves if the source has its own branch-current unknown.
    Circuit circuit;
    circuit.addResistor("in", "a", 1000.0);
    circuit.addVoltageSource("a", "b", 2.0);
    circuit.addResistor("b", "gnd", 1000.0);
    circuit.setInputNode("in");
    circuit.setOutputNode("b");
    circuit.prepare(sampleRate);

    // Loop: (in - 2 V) split across two equal resistors, so V(b) = (in - 2)/2.
    CHECK(circuit.process(0.0f) == Catch::Approx(-1.0f).epsilon(1.0e-5));
    CHECK(circuit.process(4.0f) == Catch::Approx(1.0f).epsilon(1.0e-5));
    CHECK(circuit.getNodeVoltage("a") - circuit.getNodeVoltage("b") == Catch::Approx(2.0).epsilon(1.0e-9));
}

TEST_CASE("Supply voltage can be changed at runtime", "[circuit][source]")
{
    Circuit circuit;
    const auto supply = circuit.addVoltageSource("vcc", "gnd", 9.0);
    circuit.addResistor("vcc", "mid", 1000.0);
    circuit.addResistor("mid", "gnd", 1000.0);
    circuit.setInputNode("in");
    circuit.setOutputNode("mid");
    circuit.prepare(sampleRate);

    CHECK(circuit.process(0.0f) == Catch::Approx(4.5f).epsilon(1.0e-5));

    circuit.setVoltage(supply, 4.0); // a dying battery
    CHECK(circuit.process(0.0f) == Catch::Approx(2.0f).epsilon(1.0e-5));
}

//==============================================================================
// Transistors
//==============================================================================

TEST_CASE("A transistor stage finds a sane bias point", "[circuit][transistor]")
{
    auto booster = Circuits::makeTransistorBooster();
    booster.prepare(sampleRate);

    REQUIRE(booster.foundOperatingPoint());

    const double vBase = booster.getNodeVoltage("base");
    const double vEmitter = booster.getNodeVoltage("emitter");
    const double vCollector = booster.getNodeVoltage("collector");

    INFO("Vb = " << vBase << "  Ve = " << vEmitter << "  Vc = " << vCollector);

    // The divider sets the base near 9 * 22k/122k, a little lower from base current
    // through the Thevenin resistance.
    CHECK(vBase == Catch::Approx(1.58).margin(0.08));

    // One base-emitter drop below that -- silicon, so around 0.65 V.
    CHECK(vBase - vEmitter == Catch::Approx(0.66).margin(0.04));

    // The collector lands partway up the supply, with room to swing.
    CHECK(vCollector > 3.0);
    CHECK(vCollector < 6.0);

    // Emitter current matches collector current, within the base current.
    const double emitterCurrent = vEmitter / 1000.0;
    const double collectorCurrent = (9.0 - vCollector) / 4700.0;
    CHECK(collectorCurrent == Catch::Approx(emitterCurrent).epsilon(0.02));
}

TEST_CASE("A transistor stage amplifies", "[circuit][transistor]")
{
    auto booster = Circuits::makeTransistorBooster();
    booster.prepare(sampleRate);

    // Small enough to stay linear.
    const float out = measureResponse(booster, 1000.0, 0.01f, 0.2);
    const double gain = out / 0.01;

    INFO("gain = " << gain);

    // Av = Rc / (Re + re'), re' about 26 mV / Ie. With Rc 4.7k, Re 1k, Ie near 0.9 mA:
    // about 4.6.
    CHECK(gain == Catch::Approx(4.6).margin(0.5));
    CHECK(booster.getNonConvergenceCount() == 0);
}

TEST_CASE("A transistor stage clips when overdriven", "[circuit][transistor]")
{
    auto booster = Circuits::makeTransistorBooster();
    booster.prepare(sampleRate);

    // Far past what a 9 V rail can swing.
    const float loud = measureResponse(booster, 1000.0, 2.0f, 0.5);
    const float louder = measureResponse(booster, 1000.0, 20.0f, 0.5);

    INFO("loud = " << loud << "  louder = " << louder);

    // The collector stays between the emitter and the supply.
    CHECK(loud < 9.0f);
    CHECK(louder < 9.0f);

    // Ten times the input gives well under twice the output. Not a flat ceiling: the
    // input capacitor charges as the junction clamps (blocking distortion).
    CHECK(louder < loud * 2.0f);
    CHECK(booster.getNonConvergenceCount() == 0);
}

TEST_CASE("A PNP stage mirrors an NPN one", "[circuit][transistor]")
{
    // Same topology, every polarity flipped: the bias point mirrored about ground.
    auto build = [](Circuit::BjtModel model, double supplyVolts)
    {
        Circuit circuit;
        circuit.addVoltageSource("vcc", "gnd", supplyVolts);
        circuit.addResistor("vcc", "base", 100000.0);
        circuit.addResistor("base", "gnd", 22000.0);
        circuit.addResistor("vcc", "collector", 4700.0);
        circuit.addResistor("emitter", "gnd", 1000.0);
        circuit.addTransistor("base", "collector", "emitter", model);
        circuit.setInputNode("in");
        circuit.setOutputNode("collector");
        circuit.prepare(sampleRate);
        return circuit;
    };

    auto npn = build(Circuit::BjtModel::npnSilicon(), 9.0);
    auto pnp = build(Circuit::BjtModel::pnpSilicon(), -9.0);

    REQUIRE(npn.foundOperatingPoint());
    REQUIRE(pnp.foundOperatingPoint());

    INFO("NPN Vc = " << npn.getNodeVoltage("collector") << "  PNP Vc = " << pnp.getNodeVoltage("collector"));

    // Not an exact mirror (2N3906 vs 2N3904), but on the negative side, biased the same
    // way.
    CHECK(pnp.getNodeVoltage("collector") < 0.0);
    CHECK(pnp.getNodeVoltage("collector") > -9.0);
    CHECK(pnp.getNodeVoltage("emitter") - pnp.getNodeVoltage("base") == Catch::Approx(0.66).margin(0.06));
}

TEST_CASE("A germanium transistor turns on earlier than silicon", "[circuit][transistor]")
{
    auto vbeAt = [](Circuit::BjtModel model)
    {
        Circuit circuit;
        circuit.addVoltageSource("vcc", "gnd", 9.0);
        circuit.addResistor("vcc", "base", 470000.0); // roughly 20 uA of base current
        circuit.addResistor("vcc", "collector", 4700.0);
        circuit.addTransistor("base", "collector", "gnd", model);
        circuit.setInputNode("in");
        circuit.setOutputNode("collector");
        circuit.prepare(sampleRate);
        return circuit.getNodeVoltage("base");
    };

    const double silicon = vbeAt(Circuit::BjtModel::npnSilicon());
    const double germanium = vbeAt(Circuit::BjtModel::npnGermanium());

    INFO("silicon Vbe = " << silicon << "  germanium Vbe = " << germanium);

    CHECK(silicon > 0.55);
    CHECK(silicon < 0.85);
    CHECK(germanium < silicon - 0.2); // germanium conducts a few hundred mV earlier
    CHECK(germanium > 0.05);
}

//==============================================================================
// Engine behaviour
//==============================================================================

TEST_CASE("reset() makes processing repeatable", "[circuit]")
{
    auto clipper = makeClipperWithDiode(Circuit::DiodeModel::silicon(), 1, 1);
    clipper.prepare(sampleRate);

    std::vector<float> first, second;
    const double phaseStep = 2.0 * std::numbers::pi * 220.0 / sampleRate;

    for (int pass = 0; pass < 2; ++pass)
    {
        clipper.reset();
        auto& target = pass == 0 ? first : second;

        for (int i = 0; i < 512; ++i)
            target.push_back(clipper.process(static_cast<float>(3.0 * std::sin(phaseStep * i))));
    }

    REQUIRE(first.size() == second.size());
    for (size_t i = 0; i < first.size(); ++i)
        REQUIRE(first[i] == Catch::Approx(second[i]));
}

TEST_CASE("The tone stack still responds to its controls", "[circuit][tonestack]")
{
    auto toneStack = Circuits::makeClassicToneStack();
    toneStack.circuit.prepare(sampleRate);

    toneStack.setControls(1.0f, 0.0f, 0.0f);
    const float bassUpAtLowFreq = measureResponse(toneStack.circuit, 100.0, 1.0f);

    toneStack.setControls(0.0f, 0.0f, 0.0f);
    const float bassDownAtLowFreq = measureResponse(toneStack.circuit, 100.0, 1.0f);

    CHECK(bassUpAtLowFreq > bassDownAtLowFreq);

    toneStack.setControls(0.0f, 0.0f, 1.0f);
    const float trebleUpAtHighFreq = measureResponse(toneStack.circuit, 5000.0, 1.0f);

    toneStack.setControls(0.0f, 0.0f, 0.0f);
    const float trebleDownAtHighFreq = measureResponse(toneStack.circuit, 5000.0, 1.0f);

    CHECK(trebleUpAtHighFreq > trebleDownAtHighFreq);
}

TEST_CASE("process() does not allocate", "[circuit][realtime]")
{
    // Nothing allocates on the audio thread, including after a knob move and on the
    // Newton path.
    auto clipper = makeClipperWithDiode(Circuit::DiodeModel::silicon(), 1, 1);
    clipper.prepare(sampleRate);

    auto toneStack = Circuits::makeClassicToneStack();
    toneStack.circuit.prepare(sampleRate);

    // Sources and transistors add per-sample code too.
    auto booster = Circuits::makeTransistorBooster();
    booster.prepare(sampleRate);

    std::vector<float> block(512);
    const double phaseStep = 2.0 * std::numbers::pi * 440.0 / sampleRate;
    for (size_t i = 0; i < block.size(); ++i)
        block[i] = static_cast<float>(5.0 * std::sin(phaseStep * static_cast<double>(i)));

    // The counter is thread-local and covers the aligned forms (see
    // helpers/realtime_guard.h).
    RealtimeGuard guard;

    for (int pass = 0; pass < 8; ++pass)
    {
        const float knob = static_cast<float>(pass) / 8.0f;
        toneStack.setControls(knob, knob, knob);

        for (float sample : block)
        {
            toneStack.circuit.process(sample);
            clipper.process(sample);
            booster.process(sample);
        }
    }

    CHECK(guard.allocations() == 0);
}

TEST_CASE("Block processing matches sample-by-sample processing", "[circuit]")
{
    auto makeClipper = []
    {
        auto c = makeClipperWithDiode(Circuit::DiodeModel::silicon(), 1, 1);
        c.prepare(sampleRate);
        return c;
    };

    auto perSample = makeClipper();
    auto perBlock = makeClipper();

    std::vector<float> input(1024);
    const double phaseStep = 2.0 * std::numbers::pi * 330.0 / sampleRate;
    for (size_t i = 0; i < input.size(); ++i)
        input[i] = static_cast<float>(4.0 * std::sin(phaseStep * static_cast<double>(i)));

    std::vector<float> blockOutput = input;
    perBlock.process(blockOutput.data(), static_cast<int>(blockOutput.size()));

    for (size_t i = 0; i < input.size(); ++i)
        REQUIRE(perSample.process(input[i]) == Catch::Approx(blockOutput[i]));
}

//==============================================================================
// Valves
//==============================================================================

TEST_CASE("A 12AX7 stage biases and amplifies like the textbook", "[circuit][valve]")
{
    auto triode = Circuits::makeTriodeStage();
    auto& stage = triode.circuit;
    stage.prepare(sampleRate);

    REQUIRE(stage.foundOperatingPoint());

    const double vPlate = stage.getNodeVoltage("plate");
    const double vCathode = stage.getNodeVoltage("cathode");

    INFO("Vplate = " << vPlate << "  Vcathode = " << vCathode);

    // Cathode bias: plate current through Rk lifts the cathode a volt or two for a 12AX7
    // on 1k5.
    CHECK(vCathode > 0.8);
    CHECK(vCathode < 2.5);

    // The plate sits at B+ minus Ik*Ra.
    const double cathodeCurrent = vCathode / 1500.0;
    CHECK(vPlate == Catch::Approx(300.0 - cathodeCurrent * 100000.0).epsilon(0.02));

    // Gain is mu*Ra/(Ra+rp); rp about 62k near 1 mA, so about 60 with a 100k load.
    const double gain = measureResponse(stage, 1000.0, 0.01f, 0.5) / 0.01;
    INFO("gain = " << gain);
    CHECK(gain > 45.0);
    CHECK(gain < 75.0);
    CHECK(stage.getNonConvergenceCount() == 0);
}

TEST_CASE("A triode compresses and clips asymmetrically", "[circuit][valve]")
{
    auto triode = Circuits::makeTriodeStage();
    auto& stage = triode.circuit;
    stage.prepare(sampleRate);

    // Positive and negative peaks separately, to see the asymmetry.
    auto drive = [&stage](float amplitude)
    {
        const double phaseStep = 2.0 * std::numbers::pi * 1000.0 / sampleRate;
        double high = -1.0e9, low = 1.0e9;

        for (int i = 0; i < 24000; ++i)
        {
            const double v = stage.process(static_cast<float>(amplitude * std::sin(phaseStep * i)));

            if (i > 12000)
            {
                high = std::max(high, v);
                low = std::min(low, v);
            }
        }

        return std::pair{high, low};
    };

    const auto [quietHigh, quietLow] = drive(0.1f);
    const auto [loudHigh, loudLow] = drive(5.0f);

    INFO("quiet +" << quietHigh << " / " << quietLow << "   loud +" << loudHigh << " / " << loudLow);

    // Small signal: symmetric, and at the stage's full gain.
    CHECK(quietHigh / -quietLow == Catch::Approx(1.0).margin(0.05));

    // Fifty times the input gives about twenty-five times the output: gain halves.
    const double quietGain = std::max(quietHigh, -quietLow) / 0.1;
    const double loudGain = std::max(loudHigh, -loudLow) / 5.0;

    INFO("small-signal gain " << quietGain << " -> large-signal gain " << loudGain);
    CHECK(loudGain < 0.6 * quietGain);

    // The halves no longer match: grid current charges the input capacitor towards
    // cutoff (blocking distortion), so the positive peak shrinks.
    CHECK(loudHigh < -loudLow * 0.6);

    // Nothing may leave the supply rails.
    CHECK(-loudLow < 300.0);
    CHECK(stage.getNonConvergenceCount() == 0);
}

TEST_CASE("A gain stage driving a loaded cathode follower converges on every sample", "[circuit][valve]")
{
    // A 12AX7 stage DC-coupled into a cathode follower driving a 4.7k load through a
    // coupling capacitor. Driven hard, the follower's grid conducts; continuation in
    // solveWithDk() is needed to converge.
    Circuit c;
    c.addVoltageSource("bplus", "gnd", 370.0);
    c.addTriode("plate", "in", "cathode", Circuit::TriodeModel::ecc83());
    c.addResistor("bplus", "plate", 120e3);
    c.addResistor("cathode", "gnd", 640.0);
    c.addTriode("bplus", "plate", "follower", Circuit::TriodeModel::ecc83());
    c.addResistor("follower", "gnd", 120e3);
    c.addCapacitor("follower", "out", 220e-9);
    c.addResistor("out", "gnd", 4.7e3);
    c.setInputNode("in");
    c.setOutputNode("out");
    c.prepare(sampleRate);

    REQUIRE(c.foundOperatingPoint());

    const auto plate = c.getNodeIndex("plate");
    const auto follower = c.getNodeIndex("follower");
    double worstGridToCathode = -1.0e9;

    // Notes as they reach a high-gain preamp's last stage: nearly square, with edges a
    // sample or two long, decaying.
    for (const double frequency : {82.41, 110.0, 146.83, 196.0, 329.63, 659.26})
    {
        for (int i = 0; i < static_cast<int>(sampleRate); ++i)
        {
            const double t = i / sampleRate;
            const double note = std::tanh(12.0 * std::sin(2.0 * std::numbers::pi * frequency * t));

            REQUIRE(std::isfinite(c.process(static_cast<float>(60.0 * std::exp(-2.0 * t) * note))));
            worstGridToCathode = std::max(worstGridToCathode, c.getNodeVoltage(plate) - c.getNodeVoltage(follower));
        }
    }

    CHECK(c.getNonConvergenceCount() == 0);

    // The follower's grid did conduct, and stayed where a grid can be.
    INFO("follower grid above its cathode, at most " << worstGridToCathode << " V");
    CHECK(worstGridToCathode > 0.5);
    CHECK(worstGridToCathode < 3.0);
}

TEST_CASE("A pentode stage's currents add up", "[circuit][valve]")
{
    auto stage = Circuits::makePentodeStage();
    stage.prepare(sampleRate);

    REQUIRE(stage.foundOperatingPoint());
    REQUIRE(stage.getPortCount() == 3); // grid, screen, plate

    const double vPlate = stage.getNodeVoltage("plate");
    const double vScreen = stage.getNodeVoltage("screen");
    const double vCathode = stage.getNodeVoltage("cathode");

    INFO("Vplate = " << vPlate << "  Vscreen = " << vScreen << "  Vcathode = " << vCathode);

    const double plateCurrent = (400.0 - vPlate) / 4000.0;
    const double screenCurrent = (400.0 - vScreen) / 1000.0;
    const double cathodeCurrent = vCathode / 680.0;

    // Plate plus screen current equals cathode current: catches Jacobian sign errors.
    CHECK(cathodeCurrent == Catch::Approx(plateCurrent + screenCurrent).epsilon(0.01));

    // Screen current is a small fraction of plate current.
    CHECK(screenCurrent > 0.02 * plateCurrent);
    CHECK(screenCurrent < 0.25 * plateCurrent);

    CHECK(stage.getNonConvergenceCount() == 0);
}

TEST_CASE("A pentode strapped as a triode still solves", "[circuit][valve]")
{
    // Screen tied to plate (triode mode): two ports share a node pair, so the DK port
    // matrix is singular. The Newton Jacobian must still invert.
    Circuit circuit;
    circuit.addVoltageSource("b+", "gnd", 300.0);
    circuit.addResistor("b+", "plate", 10000.0);
    circuit.addResistor("grid", "gnd", 220000.0);
    circuit.addResistor("cathode", "gnd", 680.0);
    circuit.addCapacitor("in", "grid", 22.0e-9);
    circuit.addPentode("plate", "plate", "grid", "cathode", Circuit::PentodeModel::el34());
    circuit.setInputNode("in");
    circuit.setOutputNode("plate");
    circuit.prepare(sampleRate);

    INFO("Vplate = " << circuit.getNodeVoltage("plate")
                     << "  Vcathode = " << circuit.getNodeVoltage("cathode"));

    CHECK(circuit.foundOperatingPoint());
    CHECK(circuit.getNodeVoltage("plate") > 0.0);
    CHECK(circuit.getNodeVoltage("plate") < 300.0);

    for (int i = 0; i < 4800; ++i)
        REQUIRE(std::isfinite(circuit.process(0.05f * std::sin(0.1f * static_cast<float>(i)))));

    CHECK(circuit.getNonConvergenceCount() == 0);
}

TEST_CASE("A valve rectifier sags under load", "[circuit][valve][rectifier]")
{
    auto measureRail = [](double loadOhms)
    {
        auto psu = Circuits::makeValveRectifierSupply(loadOhms);
        psu.prepare(sampleRate);

        double rail = 0.0;
        for (int i = 0; i < 24000; ++i)
            rail = psu.process(0.0f);

        CHECK(psu.getNonConvergenceCount() == 0);
        return rail;
    };

    const double light = measureRail(100000.0);
    const double medium = measureRail(20000.0);
    const double heavy = measureRail(5000.0);

    INFO("B+ light = " << light << "  medium = " << medium << "  heavy = " << heavy);

    // The harder the load, the lower the rail. A silicon rectifier would sag far less.
    CHECK(light > medium);
    CHECK(medium > heavy);
    CHECK(light - heavy > 50.0);

    // It still rectifies: the rail is near the winding's peak.
    CHECK(light > 350.0);
    CHECK(light < 460.0);
}

//==============================================================================
// Switches
//==============================================================================

TEST_CASE("A switch shorts and opens convincingly", "[circuit][switch]")
{
    // A switch across the lower leg of a divider: closed shorts it, open is absent. Both
    // checked against the exact answer.
    Circuit circuit;
    circuit.addResistor("in", "out", 10000.0);
    circuit.addResistor("out", "gnd", 10000.0);
    const auto bypass = circuit.addSwitch("out", "gnd", false);
    circuit.setInputNode("in");
    circuit.setOutputNode("out");
    circuit.prepare(sampleRate);

    // Open: an ordinary 10k/10k divider.
    CHECK(circuit.process(1.0f) == Catch::Approx(0.5f).epsilon(1.0e-4));

    // Closed: the lower leg is shorted, so the output is pinned near ground.
    bypass.setClosed(circuit, true);
    CHECK(circuit.process(1.0f) == Catch::Approx(0.0f).margin(1.0e-5));

    // And back again: re-stamped and re-factorised via the dirty flag.
    bypass.setClosed(circuit, false);
    CHECK(circuit.process(1.0f) == Catch::Approx(0.5f).epsilon(1.0e-4));
}

TEST_CASE("A series switch makes and breaks a connection", "[circuit][switch]")
{
    // A cathode-bypass capacitor switched in and out.
    Circuit circuit;
    circuit.addResistor("in", "out", 10000.0);
    circuit.addResistor("out", "gnd", 10000.0);
    circuit.addCapacitor("out", "capBottom", 1.0e-6);
    const auto engage = circuit.addSwitch("capBottom", "gnd", false);
    circuit.setInputNode("in");
    circuit.setOutputNode("out");
    circuit.prepare(sampleRate);

    // Open: the capacitor is stranded, so this is a flat divider at any frequency.
    CHECK(measureResponse(circuit, 5000.0, 1.0f) == Catch::Approx(0.5f).margin(0.01));

    // Closed: the capacitor now shunts the lower leg and the top end rolls off.
    engage.setClosed(circuit, true);
    CHECK(measureResponse(circuit, 5000.0, 1.0f) < 0.2f);

    // Far below the 16 Hz corner the capacitor is open again.
    CHECK(measureResponse(circuit, 2.0, 1.0f, 3.0) == Catch::Approx(0.5f).margin(0.02));
}

TEST_CASE("A changeover switch connects one throw at a time", "[circuit][switch]")
{
    // Common fed from the input; two throws to different resistances to ground.
    Circuit circuit;
    circuit.addResistor("in", "common", 10000.0);
    const auto selector = circuit.addChangeoverSwitch("common", "a", "b");
    circuit.addResistor("a", "gnd", 10000.0);
    circuit.addResistor("b", "gnd", 90000.0);
    circuit.setInputNode("in");
    circuit.setOutputNode("common");
    circuit.prepare(sampleRate);

    // Throw A: 10k/10k.
    selector.select(circuit, false);
    CHECK(circuit.process(1.0f) == Catch::Approx(0.5f).epsilon(1.0e-3));

    // Throw B: 10k/90k. A still connected would give about 0.47.
    selector.select(circuit, true);
    CHECK(circuit.process(1.0f) == Catch::Approx(0.9f).epsilon(1.0e-3));

    selector.select(circuit, false);
    CHECK(circuit.process(1.0f) == Catch::Approx(0.5f).epsilon(1.0e-3));
}

TEST_CASE("A switch works alongside nonlinear devices", "[circuit][switch]")
{
    // Switching clipping diodes in and out: a linear switch in a nonlinear circuit, so the
    // DK precomputation is redone on toggle.
    Circuit circuit;
    circuit.addResistor("in", "out", 1300.0);
    circuit.addResistor("out", "gnd", 100000.0);
    circuit.addDiode("out", "clipBottom", Circuit::DiodeModel::silicon());
    circuit.addDiode("clipBottom", "out", Circuit::DiodeModel::silicon());
    const auto clipping = circuit.addSwitch("clipBottom", "gnd", false);
    circuit.setInputNode("in");
    circuit.setOutputNode("out");
    circuit.prepare(sampleRate);

    // Open: no clipping path, so a big signal passes almost untouched.
    const float clean = measureResponse(circuit, 1000.0, 5.0f, 0.2);
    CHECK(clean > 4.5f);

    // Closed: the diodes clamp it.
    clipping.setClosed(circuit, true);
    const float dirty = measureResponse(circuit, 1000.0, 5.0f, 0.2);

    INFO("clean = " << clean << "  dirty = " << dirty);
    CHECK(dirty < 1.0f);
    CHECK(circuit.getNonConvergenceCount() == 0);
}

TEST_CASE("The triode stage's fat switch changes its gain", "[circuit][switch][valve]")
{
    auto triode = Circuits::makeTriodeStage();
    auto& stage = triode.circuit;
    stage.prepare(sampleRate);

    // Closed: Ck bypasses the cathode resistor, so the stage runs at full gain.
    triode.cathodeBypass.setClosed(stage, true);
    const double bypassed = measureResponse(stage, 1000.0, 0.01f, 0.5) / 0.01;

    // Open: Rk is left unbypassed and degenerates the stage badly.
    triode.cathodeBypass.setClosed(stage, false);
    const double degenerated = measureResponse(stage, 1000.0, 0.01f, 0.5) / 0.01;

    INFO("bypassed gain " << bypassed << ", unbypassed " << degenerated);

    CHECK(bypassed > 45.0);
    CHECK(degenerated < bypassed * 0.6);
    CHECK(stage.getNonConvergenceCount() == 0);
}

//==============================================================================
// Three-stage valve preamp
//==============================================================================

TEST_CASE("The three-stage preamp biases all its valves", "[circuit][preamp]")
{
    auto amp = Circuits::makeThreeStagePreamp();
    auto& circuit = amp.circuit;
    circuit.prepare(sampleRate);

    REQUIRE(circuit.foundOperatingPoint());
    CHECK(circuit.getReversedCapacitorCount() == 0);

    const double v1Plate = circuit.getNodeVoltage("v1plate");
    const double v1Cathode = circuit.getNodeVoltage("v1cathode");
    const double v2Plate = circuit.getNodeVoltage("v2plate");
    const double v2Cathode = circuit.getNodeVoltage("v2cathode");
    const double v3Cathode = circuit.getNodeVoltage("v3cathode");

    INFO("V1 " << v1Plate << "/" << v1Cathode << "  V2 " << v2Plate << "/" << v2Cathode
                << "  V3 cathode " << v3Cathode);

    // Each plate sits at B+ minus Ik * Ra, Ik from its cathode resistor.
    CHECK(v1Plate == Catch::Approx(325.0 - (v1Cathode / 820.0) * 100000.0).epsilon(0.02));
    CHECK(v2Plate == Catch::Approx(325.0 - (v2Cathode / 820.0) * 100000.0).epsilon(0.02));

    // The direct-coupled follower's cathode is within a volt of V2's plate.
    CHECK(v3Cathode == Catch::Approx(v2Plate).margin(2.0));

    // And well up the rail.
    CHECK(v3Cathode > 100.0);
    CHECK(v3Cathode < 300.0);
    CHECK(circuit.getNonConvergenceCount() == 0);
}

TEST_CASE("The classic tone stack scoops the mids", "[circuit][preamp]")
{
    auto amp = Circuits::makeThreeStagePreamp();
    auto& circuit = amp.circuit;
    circuit.prepare(sampleRate);

    amp.setControls(1.0f, 0.5f, 0.5f, 0.5f);

    const double low = measureResponse(circuit, 100.0, 0.01f, 0.4) / 0.01;
    const double middle = measureResponse(circuit, 1000.0, 0.01f, 0.4) / 0.01;
    const double high = measureResponse(circuit, 5000.0, 0.01f, 0.4) / 0.01;

    INFO("100 Hz " << low << ", 1 kHz " << middle << ", 5 kHz " << high);

    // At noon the stack has its deep mid notch.
    CHECK(middle < low * 0.7);
    CHECK(middle < high * 0.7);

    // Each control moves its own band.
    auto at = [&](double f, float bass, float mid, float treble)
    {
        amp.setControls(1.0f, bass, mid, treble);
        return measureResponse(circuit, f, 0.01f, 0.4) / 0.01;
    };

    CHECK(at(100.0, 1.0f, 0.5f, 0.5f) > at(100.0, 0.0f, 0.5f, 0.5f));
    CHECK(at(5000.0, 0.5f, 0.5f, 1.0f) > at(5000.0, 0.5f, 0.5f, 0.0f));
    CHECK(circuit.getNonConvergenceCount() == 0);
}

TEST_CASE("The bright cap only works with the volume down", "[circuit][preamp][switch]")
{
    auto amp = Circuits::makeThreeStagePreamp();
    auto& circuit = amp.circuit;
    circuit.prepare(sampleRate);

    auto highEndGain = [&](float volume, bool bright)
    {
        amp.setControls(volume, 0.5f, 0.5f, 0.5f);
        amp.brightSwitch.setClosed(circuit, bright);
        return measureResponse(circuit, 5000.0, 0.01f, 0.4) / 0.01;
    };

    const double quietDull = highEndGain(0.2f, false);
    const double quietBright = highEndGain(0.2f, true);
    const double loudDull = highEndGain(1.0f, false);
    const double loudBright = highEndGain(1.0f, true);

    INFO("volume 0.2: " << quietDull << " -> " << quietBright
                        << "   volume 1.0: " << loudDull << " -> " << loudBright);

    // Turned down, the cap bypasses most of the track and lifts the treble.
    CHECK(quietBright > quietDull * 1.5);

    // Turned fully up there is no track to bypass, so the switch does nothing.
    CHECK(loudBright == Catch::Approx(loudDull).epsilon(1.0e-3));
}

//==============================================================================
// Zener diodes, JFETs and op-amps
//==============================================================================

TEST_CASE("A Zener clamps at its breakdown voltage", "[circuit][zener]")
{
    for (double vz : {3.3, 5.1, 9.1})
    {
        Circuit circuit;
        circuit.addResistor("in", "out", 1000.0);
        circuit.addDiode("out", "gnd", Circuit::DiodeModel::zener(vz));
        circuit.setInputNode("in");
        circuit.setOutputNode("out");
        circuit.prepare(sampleRate);

        const double forward = measureDC(circuit, 20.0f, 0.02);
        const double reverse = measureDC(circuit, -20.0f, 0.02);

        INFO("Vz = " << vz << ": forward " << forward << ", reverse " << reverse);

        // Forwards it is an ordinary silicon diode.
        CHECK(forward == Catch::Approx(0.72).margin(0.15));

        // Backwards it holds a little above Vz (series resistor current).
        CHECK(-reverse > vz);
        CHECK(-reverse < vz + 0.6);

        // Clipping at 0.7 V one way and Vz the other.
        CHECK(-reverse > forward * 3.0);
        CHECK(circuit.getNonConvergenceCount() == 0);
    }
}

TEST_CASE("A stack of Zeners breaks down at the stack's voltage", "[circuit][zener]")
{
    // seriesCount scales both directions: a stack of Zeners clips at n Vz in reverse too.
    constexpr double vz = 5.1;

    auto clampAt = [] (int seriesCount)
    {
        Circuit circuit;
        circuit.addResistor("in", "out", 1000.0);
        circuit.addDiode("out", "gnd", Circuit::DiodeModel::zener(vz), seriesCount);
        circuit.setInputNode("in");
        circuit.setOutputNode("out");
        circuit.prepare(sampleRate);

        const double reverse = -measureDC(circuit, -40.0f, 0.02);
        CHECK(circuit.getNonConvergenceCount() == 0);
        return reverse;
    };

    const double one = clampAt(1);
    const double two = clampAt(2);
    const double three = clampAt(3);

    INFO("1x " << one << ", 2x " << two << ", 3x " << three);

    // Each holds a little above n*Vz.
    CHECK(one > vz);
    CHECK(one < vz + 0.6);

    CHECK(two > 2.0 * vz);
    CHECK(two < 2.0 * vz + 1.2);

    CHECK(three > 3.0 * vz);
    CHECK(three < 3.0 * vz + 1.8);

    // The knee widens with the stack: the steps are even.
    CHECK((two - one) == Catch::Approx(three - two).margin(0.35));
}

TEST_CASE("A JFET stage biases and amplifies", "[circuit][jfet]")
{
    Circuit circuit;
    circuit.addVoltageSource("vcc", "gnd", 9.0);
    circuit.addResistor("vcc", "drain", 22000.0);
    circuit.addResistor("source", "gnd", 2200.0);
    circuit.addResistor("gate", "gnd", 1000000.0);
    circuit.addCapacitor("in", "gate", 100.0e-9);
    circuit.addPolarisedCapacitor("source", "gnd", 47.0e-6, 0.2);
    circuit.addJfet("drain", "gate", "source", Circuit::JfetModel::j201());
    circuit.addCapacitor("drain", "out", 100.0e-9);
    circuit.addResistor("out", "gnd", 1000000.0);
    circuit.setInputNode("in");
    circuit.setOutputNode("out");
    circuit.prepare(sampleRate);

    REQUIRE(circuit.foundOperatingPoint());

    const double vDrain = circuit.getNodeVoltage("drain");
    const double vSource = circuit.getNodeVoltage("source");

    INFO("Vd = " << vDrain << "  Vs = " << vSource);

    // Self-biased via the source resistor; depletion mode needs no divider.
    CHECK(vSource > 0.1);
    CHECK(vSource < 1.0);
    CHECK(vDrain == Catch::Approx(9.0 - (vSource / 2200.0) * 22000.0).epsilon(0.03));

    // Gain is gm*Rd, with gm = 2*beta*(Vgs - Vto) for a square law.
    const double gain = measureResponse(circuit, 1000.0, 0.01f, 0.3) / 0.01;
    INFO("gain = " << gain);
    CHECK(gain > 10.0);
    CHECK(gain < 30.0);
    CHECK(circuit.getNonConvergenceCount() == 0);
}

TEST_CASE("An op-amp gives its textbook closed-loop gain", "[circuit][opamp]")
{
    // Non-inverting gain should be 1 + Rf/Rg, essentially independent of the op-amp.
    auto gainOf = [](double rf, double rg)
    {
        Circuit circuit;
        circuit.addVoltageSource("bias", "gnd", 4.5);
        circuit.addCapacitor("in", "inp", 1.0e-6);
        circuit.addResistor("bias", "inp", 1.0e6);
        circuit.addResistor("out", "inm", rf);
        circuit.addCapacitor("inm", "rgTop", 100.0e-6);
        circuit.addResistor("rgTop", "bias", rg);
        circuit.addOpAmp("U1", "inp", "inm", "out", Circuit::OpAmpModel::tl072());
        circuit.addResistor("out", "gnd", 1.0e6);
        circuit.setInputNode("in");
        circuit.setOutputNode("out");
        circuit.prepare(sampleRate);
        circuit.setOutputOffsetToOperatingPoint(); // it rests at the 4.5 V bias

        CHECK(circuit.getNonConvergenceCount() == 0);
        return measureResponse(circuit, 1000.0, 0.02f, 0.5) / 0.02;
    };

    CHECK(gainOf(10000.0, 10000.0) == Catch::Approx(2.0).epsilon(0.02));
    CHECK(gainOf(90000.0, 10000.0) == Catch::Approx(10.0).epsilon(0.02));
    CHECK(gainOf(990000.0, 10000.0) == Catch::Approx(100.0).epsilon(0.02));
}

TEST_CASE("An op-amp clips at its supply rails", "[circuit][opamp]")
{
    Circuit circuit;
    circuit.addVoltageSource("bias", "gnd", 4.5);
    circuit.addCapacitor("in", "inp", 1.0e-6);
    circuit.addResistor("bias", "inp", 1.0e6);
    circuit.addResistor("out", "inm", 90000.0);
    circuit.addCapacitor("inm", "rgTop", 100.0e-6);
    circuit.addResistor("rgTop", "bias", 10000.0);
    circuit.addOpAmp("U1", "inp", "inm", "out", Circuit::OpAmpModel::tl072());
    circuit.addResistor("out", "gnd", 1.0e6);
    circuit.setInputNode("in");
    circuit.setOutputNode("out");
    circuit.prepare(sampleRate);

    // Built from primitives, the op-amp's only nonlinearity is its clamp diodes, so DK
    // handles it.
    REQUIRE(circuit.getSolverStrategy() == Circuit::SolverStrategy::DiscreteK);

    const double phaseStep = 2.0 * std::numbers::pi * 1000.0 / sampleRate;
    double lowest = 1.0e30;
    double highest = -1.0e30;

    for (int i = 0; i < 19200; ++i)
    {
        circuit.process(static_cast<float>(0.5 * std::sin(phaseStep * i)));

        if (i > 9600)
        {
            const double v = circuit.getNodeVoltage("out");
            lowest = std::min(lowest, v);
            highest = std::max(highest, v);
        }
    }

    INFO("V(out) spans " << lowest << " to " << highest);

    // Rails 0 and 9 with 1.5 V headroom: output about 1.5 to 7.5 V. The diode clamp is
    // soft, but must not approach the rails.
    CHECK(lowest > 0.6);
    CHECK(lowest < 2.2);
    CHECK(highest > 6.8);
    CHECK(highest < 8.4);
    CHECK(highest - lowest > 4.0); // and it uses the range
}

//==============================================================================
// Diode models
//==============================================================================

TEST_CASE("Diode models hit their forward voltages", "[circuit][diode]")
{
    // Drive through a resistor large enough to set the current, then read the drop.
    auto forwardVoltage = [](const Circuit::DiodeModel& model, double milliamps)
    {
        constexpr double supply = 100.0;

        Circuit circuit;
        circuit.addResistor("in", "out", supply / (milliamps * 1.0e-3));
        circuit.addDiode("out", "gnd", model);
        circuit.setInputNode("in");
        circuit.setOutputNode("out");
        circuit.prepare(sampleRate);

        return static_cast<double>(measureDC(circuit, static_cast<float>(supply), 0.05));
    };

    // Makers' typical curves at 1 mA: Vishay 1N4148 (Fig. 2), Kingbright WP7113 red,
    // green and blue. The 1N5817 is held to its fit (extrapolated below Vishay's 10 mA).
    CHECK(forwardVoltage(Circuit::DiodeModel::d1n4148(), 1.0) == Catch::Approx(0.609).margin(0.006));
    CHECK(forwardVoltage(Circuit::DiodeModel::germanium(), 1.0) == Catch::Approx(0.33).margin(0.03));
    CHECK(forwardVoltage(Circuit::DiodeModel::schottky(), 1.0) == Catch::Approx(0.098).margin(0.005));
    CHECK(forwardVoltage(Circuit::DiodeModel::redLed(), 1.0) == Catch::Approx(1.645).margin(0.02));
    CHECK(forwardVoltage(Circuit::DiodeModel::greenLed(), 1.0) == Catch::Approx(1.857).margin(0.02));
    CHECK(forwardVoltage(Circuit::DiodeModel::blueLed(), 1.0) == Catch::Approx(2.571).margin(0.02));

    // The emission coefficient shows as voltage per decade of current: an LED's is 1.5x
    // (red) to over 2x (blue) silicon's.
    auto knee = [&forwardVoltage](const Circuit::DiodeModel& model)
    {
        return forwardVoltage(model, 1.0) - forwardVoltage(model, 0.1);
    };

    const double siliconKnee = knee(Circuit::DiodeModel::d1n4148());
    INFO("silicon knee " << siliconKnee << " V/decade");

    CHECK(siliconKnee == Catch::Approx(0.116).margin(0.005));
    CHECK(knee(Circuit::DiodeModel::redLed()) > siliconKnee * 1.3);
    CHECK(knee(Circuit::DiodeModel::blueLed()) > siliconKnee * 2.0);
}

TEST_CASE("Swapping the overdrive's clipping diodes changes its ceiling", "[circuit][diode]")
{
    auto peakWith = [](const Circuit::DiodeModel& model)
    {
        // Built with the pair in place: an LED's series resistance needs addDiode().
        auto ts = Circuits::makeMidHumpOverdrive(model);
        ts.circuit.prepare(sampleRate);
        ts.setControls(0.5f, 0.7f, 1.0f);

        CHECK(ts.circuit.getNonConvergenceCount() == 0);
        return measureResponse(ts.circuit, 1000.0, 0.5f, 0.4);
    };

    const float silicon = peakWith(Circuit::DiodeModel::d1n4148());
    const float red = peakWith(Circuit::DiodeModel::redLed());
    const float blue = peakWith(Circuit::DiodeModel::blueLed());

    INFO("silicon " << silicon << ", red LED " << red << ", blue LED " << blue);

    // Higher forward voltage means the loop clips later, so more gets through.
    CHECK(red > silicon * 1.5f);
    CHECK(blue > red * 1.3f);

    // addOpAmp() takes diode ids 0 and 1 for its rail clamps, so the clipping pair is 2
    // and 3. The handles avoid relying on that.
    auto ts = Circuits::makeMidHumpOverdrive();
    CHECK(ts.clipperUp == 2);
    CHECK(ts.clipperDown == 3);
}

//==============================================================================
// Ideal op-amps and transformers
//==============================================================================

namespace
{
    /** A follower on +/-4.5 V hit with a +/-2 V square: the fastest output slope, in V/us.
        At four times 48 kHz, to resolve a few tenths of a V/us. */
    double followerSlewRate(const Circuit::OpAmpModel& model)
    {
        constexpr double rate = 4.0 * sampleRate;
        Circuit circuit;
        circuit.addResistor("in", "p", 1000.0);
        circuit.addOpAmp("U", "p", "out", "out", model.withRails(4.5, -4.5));
        circuit.addResistor("out", "gnd", 10000.0);
        circuit.setInputNode("in");
        circuit.setOutputNode("out");
        circuit.prepare(rate);

        double fastest = 0.0;
        float last = 0.0f;

        for (int i = 0; i < 16000; ++i)
        {
            const float out = circuit.process((i / 800) % 2 ? 2.0f : -2.0f);

            if (i > 0)
                fastest = std::max(fastest, std::abs(out - last) * rate / 1.0e6);

            last = out;
        }

        CHECK(circuit.getNonConvergenceCount() == 0);
        return fastest;
    }

    /** The Rat's gain stage without filters: non-inverting, gain 1000, 9 V rail biased at
        4.5. */
    std::vector<float> ratStage(const Circuit::OpAmpModel& model, Circuit::SolverStrategy strategy,
                                float drive, int& nonConverged)
    {
        Circuit circuit;
        circuit.addVoltageSource("vb", "gnd", 4.5);
        circuit.addCapacitor("in", "p", 1.0e-6);
        circuit.addResistor("p", "vb", 1.0e6);
        circuit.addOpAmp("U", "p", "n", "out", model);
        circuit.addResistor("out", "n", 1.0e6);
        circuit.addResistor("n", "m", 1000.0);
        circuit.addCapacitor("m", "vb", 4.7e-6);
        circuit.addCapacitor("out", "o2", 1.0e-6);
        circuit.addResistor("o2", "gnd", 100000.0);
        circuit.setInputNode("in");
        circuit.setOutputNode("o2");
        circuit.setSolverStrategy(strategy);

        // Tighter than default, so the two solvers' answers are compared rather than their
        // stopping points.
        circuit.setConvergenceTolerance(1.0e-7, 1.0e-6);
        circuit.prepare(sampleRate);

        std::vector<float> out;
        const double step = 2.0 * std::numbers::pi * 1000.0 / sampleRate;

        for (int i = 0; i < 9600; ++i)
            out.push_back(circuit.process(drive * static_cast<float>(std::sin(step * i))));

        nonConverged = circuit.getNonConvergenceCount();
        return out;
    }
}

TEST_CASE("A slow op-amp slews at its datasheet rate", "[circuit][opamp]")
{
    // Tail current over compensation capacitor: the datasheet's figure.
    CHECK(followerSlewRate(Circuit::OpAmpModel::lm308()) == Catch::Approx(0.3).epsilon(0.05));
    CHECK(followerSlewRate(Circuit::OpAmpModel::lm741()) == Catch::Approx(0.5).epsilon(0.05));

    // Without the pair the edge follows the bandwidth, far faster.
    auto unlimited = Circuit::OpAmpModel::lm308();
    unlimited.slewRate = 0.0;
    CHECK(followerSlewRate(unlimited) > 0.6);
}

TEST_CASE("A slewing op-amp gives one answer under both solvers", "[circuit][opamp]")
{
    // The input pair is a nonlinear element on the differential input. Slewing every
    // cycle, both strategies must agree.
    for (const float drive : {0.01f, 0.1f, 1.0f})
    {
        int dk = -1, full = -1;
        const auto a = ratStage(Circuit::OpAmpModel::lm308(), Circuit::SolverStrategy::DiscreteK, drive, dk);
        const auto b = ratStage(Circuit::OpAmpModel::lm308(), Circuit::SolverStrategy::FullNewton, drive, full);

        double worst = 0.0;

        for (size_t i = 0; i < a.size(); ++i)
            worst = std::max(worst, static_cast<double>(std::abs(a[i] - b[i])));

        INFO("drive " << drive << " V: largest difference " << worst << " V");
        CHECK(worst < 1.0e-4);
        CHECK(dk == 0);
        CHECK(full == 0);
    }

    // Slewing is audible: a hard-driven Rat differs by a fifth with the 308's slew rate.
    int unused = 0;
    auto unlimited = Circuit::OpAmpModel::lm308();
    unlimited.slewRate = 0.0;
    const auto slewing = ratStage(Circuit::OpAmpModel::lm308(), Circuit::SolverStrategy::Auto, 1.0f, unused);
    const auto linear = ratStage(unlimited, Circuit::SolverStrategy::Auto, 1.0f, unused);

    double difference = 0.0, level = 0.0;

    for (size_t i = 4800; i < slewing.size(); ++i)
    {
        difference += std::pow(slewing[i] - linear[i], 2.0);
        level += std::pow(linear[i], 2.0);
    }

    CHECK(std::sqrt(difference / level) > 0.1);
}

TEST_CASE("The TL072 and LM741 follow TI's own macromodels", "[circuit][opamp]")
{
    // Non-inverting, gain 101, +/-15 V into 10k, 0.1 V in (10 V out: a 741 slews above
    // about 8 kHz, a TL072 never). References: TI's TL072 and uA741 Boyle cards in
    // ngspice-47, fundamental amplitude and phase over 5 ms at 192 kHz.
    struct Reference
    {
        const char* name;
        Circuit::OpAmpModel model;
        double frequency, amplitude, phaseDegrees;
    };

    const Reference references[] = {
        {"TL072", Circuit::OpAmpModel::tl072(), 10000.0, 9.678, -106.59},
        {"TL072", Circuit::OpAmpModel::tl072(), 20000.0, 8.680, -120.85},
        {"LM741", Circuit::OpAmpModel::lm741(), 10000.0, 6.519, -139.97},
        {"LM741", Circuit::OpAmpModel::lm741(), 20000.0, 3.702, -159.01},
    };

    constexpr double rate = 4.0 * sampleRate;

    for (const auto& r : references)
    {
        Circuit circuit;
        circuit.addOpAmp("U", "in", "n", "o", r.model.withRails(15.0, -15.0));
        circuit.addResistor("o", "n", 100000.0);
        circuit.addResistor("n", "gnd", 1000.0);
        circuit.addResistor("o", "gnd", 10000.0);
        circuit.setInputNode("in");
        circuit.setOutputNode("o");
        circuit.prepare(rate);

        std::vector<double> out;
        const double step = 2.0 * std::numbers::pi * r.frequency / rate;

        for (int i = 0; i < 1920; ++i)
            out.push_back(circuit.process(0.1f * static_cast<float>(std::sin(step * i))));

        // The fundamental over the second half (whole cycles at both frequencies).
        double mean = 0.0;

        for (int i = 960; i < 1920; ++i)
            mean += out[static_cast<size_t>(i)] / 960.0;

        double re = 0.0, im = 0.0;

        for (int i = 960; i < 1920; ++i)
        {
            const double v = out[static_cast<size_t>(i)] - mean;
            const double angle = step * (i - 960);
            re += 2.0 * v * std::cos(angle) / 960.0;
            im -= 2.0 * v * std::sin(angle) / 960.0;
        }

        const double amplitude = std::hypot(re, im);
        const double phase = std::atan2(im, re) * 180.0 / std::numbers::pi;

        INFO(r.name << " at " << r.frequency << " Hz: " << amplitude << " V at " << phase
                    << " degrees, TI's card " << r.amplitude << " V at " << r.phaseDegrees);
        CHECK(amplitude == Catch::Approx(r.amplitude).epsilon(r.frequency < 15000.0 ? 0.015 : 0.045));
        CHECK(phase == Catch::Approx(r.phaseDegrees).margin(2.5));
    }
}

namespace
{
    /** Gain 11 on a 9 V battery: input biased to 4.5 V through 1M, feedback 100k over 10k
        with the gain leg AC-coupled, 10k load to half supply. 30 ms of 1 kHz at 192 kHz,
        the same deck as the references. */
    std::vector<double> nineVoltStage(const Circuit::OpAmpModel& model, double drive, double supply = 9.0)
    {
        Circuit circuit;
        circuit.addVoltageSource("vref", "gnd", 0.5 * supply);
        circuit.addCapacitor("in", "p", 1.0e-6);
        circuit.addResistor("p", "vref", 1.0e6);
        circuit.addOpAmp("U", "p", "n", "o", model.withRails(supply, 0.0));
        circuit.addResistor("o", "n", 100000.0);
        circuit.addResistor("n", "g", 10000.0);
        circuit.addCapacitor("g", "vref", 10.0e-6);
        circuit.addResistor("o", "vref", 10000.0);
        circuit.setInputNode("in");
        circuit.setOutputNode("o");
        circuit.prepare(192000.0);

        std::vector<double> out;
        const double step = 2.0 * std::numbers::pi * 1000.0 / 192000.0;

        for (int i = 0; i < 5760; ++i)
            out.push_back(circuit.process(static_cast<float>(drive * std::sin(step * i))));

        return out;
    }
}

TEST_CASE("On 9 V an op-amp clips the way TI's own macromodels do", "[circuit][opamp]")
{
    // The stage above at 0.6 V in (clipping on both rails) through TI's TL072, uA741 and
    // NE5534 + 22 pF (5532) cards in ngspice-47: every fourth sample of the 21st ms.
    //
    // Holds the shape (knee, flat, recovery). Each model is given its card's clip level,
    // since the cards' clamps differ from the sheets' swing; the real levels are the next
    // test's.
    struct Reference
    {
        const char* name;
        Circuit::OpAmpModel model;
        double cardHeadroom;
        std::array<double, 48> card;
    };

    const Reference references[] = {
        {"TL072", Circuit::OpAmpModel::tl072(), 1.523,
         {4.479, 5.341, 6.188, 7.006, 7.400, 7.429, 7.441, 7.448, 7.453, 7.456, 7.459, 7.460, 7.460, 7.460, 7.459, 7.457,
          7.454, 7.449, 7.442, 7.431, 7.406, 7.033, 6.216, 5.370, 4.508, 3.647, 2.800, 1.982, 1.599, 1.571, 1.559, 1.551,
          1.547, 1.543, 1.541, 1.540, 1.540, 1.540, 1.541, 1.543, 1.546, 1.551, 1.558, 1.569, 1.593, 1.955, 2.772, 3.618}},
        {"LM741", Circuit::OpAmpModel::lm741(), 0.387,
         {4.419, 5.281, 6.129, 6.949, 7.727, 8.447, 8.595, 8.610, 8.613, 8.613, 8.613, 8.613, 8.613, 8.613, 8.613, 8.613,
          8.613, 8.611, 8.602, 8.538, 7.840, 7.070, 6.255, 5.410, 4.549, 3.688, 2.839, 2.019, 1.241, 0.525, 0.403, 0.390,
          0.387, 0.387, 0.387, 0.387, 0.387, 0.387, 0.387, 0.387, 0.387, 0.389, 0.397, 0.452, 1.127, 1.898, 2.713, 3.558}},
        {"NE5532", Circuit::OpAmpModel::ne5532(), 2.033,
         {4.443, 5.304, 6.151, 6.885, 6.954, 6.965, 6.967, 6.967, 6.967, 6.967, 6.967, 6.967, 6.967, 6.967, 6.967, 6.967,
          6.967, 6.967, 6.967, 6.966, 6.958, 6.911, 6.150, 5.304, 4.442, 3.581, 2.734, 2.091, 2.043, 2.034, 2.033, 2.033,
          2.033, 2.033, 2.033, 2.033, 2.033, 2.033, 2.033, 2.033, 2.033, 2.033, 2.033, 2.034, 2.040, 2.074, 2.730, 3.577}},
    };

    for (const auto& r : references)
    {
        auto model = r.model;
        model.railHeadroom = r.cardHeadroom;
        model.headroomPerSupplyVolt = 0.0;
        model.negativeRailHeadroom = -1.0;
        model.headroomLoad = 10000.0;

        // The cards' open-loop gain doesn't follow the supply; neither does this.
        model.openLoopGainSupplyExponent = 0.0;

        // No bias current: the deck's input never settles in 30 ms, while Céline solves the
        // bias point first.
        model.inputBiasCurrent = 0.0;

        const auto out = nineVoltStage(model, 0.6);

        double sum = 0.0, squares = 0.0, error = 0.0, worst = 0.0;

        for (size_t k = 0; k < r.card.size(); ++k)
        {
            const double card = r.card[k];
            const double ours = out[3840 + 4 * k];
            sum += card;
            squares += card * card;
            error += (ours - card) * (ours - card);
            worst = std::max(worst, std::abs(ours - card));
        }

        const double n = static_cast<double>(r.card.size());
        const double spread = std::sqrt(squares / n - (sum / n) * (sum / n));
        const double rms = std::sqrt(error / n);

        // 1.6%, 0.3% and 1.3% of the swing; the TL072 card has a slightly rounder knee.
        INFO(r.name << ": " << 100.0 * rms / spread << "% rms of the swing, worst " << worst << " V");
        CHECK(rms < 0.025 * spread);
        CHECK(worst < 0.12);
    }
}

TEST_CASE("An op-amp clips where its sheet says, however hard it is driven", "[circuit][opamp]")
{
    // A sheet's swing is at the pin into a stated load, driven hard. The level must match
    // the sheet (scaled to this 10k by output resistance) and move only tens of mV with
    // 2.5x the drive, on 9 V and +/-15 V.
    using M = Circuit::OpAmpModel;

    for (const double supply : {9.0, 30.0})
    for (const auto& model : {M::tl072(), M::jrc4558(), M::ne5532(), M::lm308(), M::lm741()})
    {
        const auto railed = model.withRails(supply, 0.0);
        const double load = 10000.0 / (10000.0 + railed.outputResistance);
        const double expectedUp = railed.positiveExcursion() * load;
        const double expectedDown = railed.negativeExcursion() * load;

        const auto peaks = [&](double drive)
        {
            const auto out = nineVoltStage(model, drive * supply / 9.0, supply);
            const auto [low, high] = std::minmax_element(out.begin() + 3840, out.end());
            return std::pair{*high - 0.5 * supply, 0.5 * supply - *low};
        };

        const auto hard = peaks(1.5);
        const auto harder = peaks(0.6);

        INFO(supply << " V: expected +" << expectedUp << " / -" << expectedDown << " V, got +" << hard.first << " / -" << hard.second
                           << " at 1.5 V in, +" << harder.first << " / -" << harder.second << " at 0.6");
        CHECK(hard.first == Catch::Approx(expectedUp).margin(0.03));
        CHECK(hard.second == Catch::Approx(expectedDown).margin(0.03));
        CHECK(std::abs(hard.first - harder.first) < 0.03);
        CHECK(std::abs(hard.second - harder.second) < 0.03);
    }

    // Sheets plotting swing against supply: TL071 Fig. 10 reads 1.11 V headroom on
    // +/-4.5 V and 1.40 on +/-15; NJR's NJM4558 is 1 V everywhere; Motorola's MC4741C
    // gives 0.69 / 1.44 on +/-15 and 0.81-0.99 / 1.67-1.85 from +/-6 to +/-9 (held within
    // 0.12 V).
    const auto nineVolt = [](M m) { return m.withRails(9.0, 0.0); };
    const auto fifteenVolt = [](M m) { return m.withRails(15.0, -15.0); };

    CHECK(nineVolt(M::tl072()).positiveHeadroom() == Catch::Approx(1.1165).margin(0.01));
    CHECK(fifteenVolt(M::tl072()).positiveHeadroom() == Catch::Approx(1.40));
    CHECK(nineVolt(M::jrc4558()).negativeHeadroom() == Catch::Approx(1.0));
    CHECK(fifteenVolt(M::lm741()).positiveHeadroom() == Catch::Approx(0.69).margin(0.12));
    CHECK(fifteenVolt(M::lm741()).negativeHeadroom() == Catch::Approx(1.44).margin(0.12));
    CHECK(nineVolt(M::lm741()).positiveHeadroom() == Catch::Approx(0.94).margin(0.01));
    CHECK(nineVolt(M::lm741()).negativeHeadroom() == Catch::Approx(1.83).margin(0.01));

    // The 741's open-loop gain: 200 V/mV on +/-15, 53 on +/-4.5 (TI uA741 Fig. 5-6).
    CHECK(fifteenVolt(M::lm741()).openLoopGainOnRails() == Catch::Approx(2.0e5));
    CHECK(nineVolt(M::lm741()).openLoopGainOnRails() == Catch::Approx(53.0e3).epsilon(0.02));
}

TEST_CASE("Input bias current flows the way the input pair says", "[circuit][opamp]")
{
    // A follower with 1M to ground: the output sits at -I x 1M. An NPN pair (741) pulls
    // it negative, a PNP pair (4558) positive.
    using M = Circuit::OpAmpModel;

    const auto follower = [](const M& model)
    {
        Circuit circuit;
        circuit.addResistor("in", "p", 1.0e6);
        circuit.addOpAmp("U", "p", "o", "o", model.withRails(15.0, -15.0));
        circuit.setInputNode("in");
        circuit.setOutputNode("o");
        circuit.prepare(sampleRate);

        float out = 0.0f;

        for (int i = 0; i < 4800; ++i)
            out = circuit.process(0.0f);

        return static_cast<double>(out);
    };

    CHECK(follower(M::lm741()) == Catch::Approx(-0.080).margin(1.0e-4));
    CHECK(follower(M::ne5532()) == Catch::Approx(-0.200).margin(1.0e-3));
    CHECK(follower(M::jrc4558()) == Catch::Approx(0.025).margin(1.0e-4));
    CHECK(follower(M::lm308()) == Catch::Approx(-0.0015).margin(1.0e-5));
    CHECK(std::abs(follower(M::tl072())) < 1.0e-4);

    // A model without bias current costs nothing.
    auto none = M::lm741();
    none.inputBiasCurrent = 0.0;
    CHECK(std::abs(follower(none)) < 1.0e-6);
}

TEST_CASE("A second pole leaves the gain crossing unity where the datasheet says", "[circuit][opamp]")
{
    // The datasheet's unity-gain bandwidth is where the gain crosses one; the lag there is
    // 180 degrees less the phase margin.
    for (const auto& model : {Circuit::OpAmpModel::tl072(), Circuit::OpAmpModel::lm741(),
                              Circuit::OpAmpModel::jrc4558(), Circuit::OpAmpModel::lm308()})
    {
        REQUIRE(model.hasSecondPole());

        const double f = model.gainBandwidth;
        const double dominant = model.lowFrequencyGainBandwidth() / model.openLoopGainOnRails();
        const double second = model.secondPoleFrequency();
        const double magnitude = model.openLoopGainOnRails() / std::hypot(1.0, f / dominant) / std::hypot(1.0, f / second);
        const double lag = (std::atan(f / dominant) + std::atan(f / second)) * 180.0 / std::numbers::pi;

        INFO("GBW " << f << " Hz, second pole " << second << " Hz");
        CHECK(magnitude == Catch::Approx(1.0).epsilon(1.0e-3));
        CHECK(180.0 - lag == Catch::Approx(model.phaseMargin).margin(0.1));
    }

    // A model without a second pole is the plain single pole.
    auto single = Circuit::OpAmpModel::tl072();
    single.phaseMargin = 0.0;
    CHECK(single.lowFrequencyGainBandwidth() == Catch::Approx(single.gainBandwidth).epsilon(1.0e-15));
}

TEST_CASE("A degenerated input pair solves its own transfer curve", "[opamp][model]")
{
    // u = (1 - d) atanh(x) + d x, solved by Newton in the device: tanh when bare; when
    // degenerated, the same slope and limit reached later and more abruptly.
    for (const double d : {0.0, 0.35, 0.8})
    {
        for (const double u : {-60.0, -6.0, -1.5, -0.2, 0.0, 0.3, 1.0, 2.5, 8.0, 400.0})
        {
            double x = 0.0, slope = 0.0;
            CircuitComponents::steerTail(u, d, x, slope);

            INFO("d " << d << ", u " << u << ": x " << x);
            CHECK(std::abs(x) <= 1.0);
            CHECK(std::isfinite(slope));

            // Saturated: nothing left to check.
            if (1.0 - std::abs(x) < 1.0e-9)
                continue;

            CHECK((1.0 - d) * std::atanh(x) + d * x == Catch::Approx(u).margin(1.0e-9));

            double xp = 0.0, xm = 0.0, unused = 0.0;
            CircuitComponents::steerTail(u + 1.0e-6, d, xp, unused);
            CircuitComponents::steerTail(u - 1.0e-6, d, xm, unused);
            CHECK(slope == Catch::Approx((xp - xm) / 2.0e-6).epsilon(1.0e-4).margin(1.0e-9));
        }
    }

    double bare = 0.0, degenerated = 0.0, unused = 0.0;
    CircuitComponents::steerTail(1.0, 0.0, bare, unused);
    CircuitComponents::steerTail(1.0, 0.35, degenerated, unused);
    CHECK(bare == Catch::Approx(std::tanh(1.0)));
    CHECK(degenerated > bare);
}

TEST_CASE("Only a part that can slew at the circuit's rate gets the input pair", "[circuit][opamp]")
{
    // A part whose slew rate covers swing x rate never slews and needs no pair.
    using M = Circuit::OpAmpModel;
    const auto nineVolt = [](M m) { return m.withRails(9.0, 0.0); };

    CHECK(nineVolt(M::lm308()).slewsAt(48000.0));
    CHECK_FALSE(nineVolt(M::lm741()).slewsAt(48000.0));
    CHECK(nineVolt(M::lm741()).slewsAt(4.0 * 48000.0));
    CHECK_FALSE(nineVolt(M::jrc4558()).slewsAt(2.0 * 48000.0));
    CHECK(nineVolt(M::jrc4558()).slewsAt(4.0 * 48000.0));
    CHECK_FALSE(nineVolt(M::ne5532()).slewsAt(16.0 * 48000.0));
    CHECK_FALSE(nineVolt(M::tl072()).slewsAt(16.0 * 48000.0));

    // The pair adds two Newton ports beside the clamps' two.
    const auto ports = [](M model)
    {
        Circuit circuit;
        circuit.addResistor("in", "p", 1000.0);
        circuit.addOpAmp("U", "p", "out", "out", model);
        circuit.setInputNode("in");
        circuit.setOutputNode("out");
        circuit.prepare(sampleRate);
        return circuit.getPortCount();
    };

    auto linear = M::lm308();
    linear.slewRate = 0.0;
    CHECK(ports(M::lm308()) == 4);
    CHECK(ports(linear) == 2);
}

TEST_CASE("An ideal op-amp gives exactly the textbook gain", "[circuit][nullor]")
{
    // Exact: an ideal nullor has no error term.
    auto invertingGain = [](double rin, double rf)
    {
        Circuit circuit;
        circuit.addResistor("in", "sum", rin);
        circuit.addResistor("sum", "out", rf);
        circuit.addIdealOpAmp("gnd", "sum", "out");
        circuit.setInputNode("in");
        circuit.setOutputNode("out");
        circuit.prepare(sampleRate);

        const double out = circuit.process(1.0f);

        // The inverting input is a virtual ground.
        CHECK(circuit.getNodeVoltage("sum") == Catch::Approx(0.0).margin(1.0e-9));

        // No nonlinear devices: one constraint row, nothing for Newton.
        CHECK(circuit.getPortCount() == 0);
        CHECK_FALSE(circuit.isNonlinear());

        return out;
    };

    // To float resolution (-4.7 isn't representable in a float).
    CHECK(invertingGain(10000.0, 10000.0) == Catch::Approx(-1.0).epsilon(1.0e-6));
    CHECK(invertingGain(10000.0, 47000.0) == Catch::Approx(-4.7).epsilon(1.0e-6));
    CHECK(invertingGain(1000.0, 100000.0) == Catch::Approx(-100.0).epsilon(1.0e-6));

    // Non-inverting: 1 + Rf/Rg.
    Circuit circuit;
    circuit.addResistor("out", "inm", 90000.0);
    circuit.addResistor("inm", "gnd", 10000.0);
    circuit.addIdealOpAmp("in", "inm", "out");
    circuit.setInputNode("in");
    circuit.setOutputNode("out");
    circuit.prepare(sampleRate);

    CHECK(circuit.process(1.0f) == Catch::Approx(10.0).epsilon(1.0e-6));
}

TEST_CASE("A transformer transforms voltage, current and impedance", "[circuit][transformer]")
{
    // Impedance reflection (n^2) isn't stated in the model, so it tests the two equations.
    for (const double turns : {1.0, 2.0, 10.0})
    {
        constexpr double load = 1000.0;

        Circuit circuit;
        circuit.addResistor("in", "pa", 1.0); // small series resistor to sense with
        const auto transformer = circuit.addTransformer({{"pa", "gnd", turns},
                                                         {"sa", "gnd", 1.0}});
        circuit.addResistor("sa", "gnd", load);
        circuit.setInputNode("in");
        circuit.setOutputNode("sa");
        circuit.prepare(sampleRate);

        const double secondary = circuit.process(10.0f);
        const double primary = circuit.getNodeVoltage("pa");
        const double primaryCurrent = circuit.getWindingCurrent(transformer, 0);
        const double secondaryCurrent = circuit.getWindingCurrent(transformer, 1);

        INFO("turns " << turns << ": Vp " << primary << ", Vs " << secondary);

        // Voltage divides by the turns ratio...
        CHECK(primary / secondary == Catch::Approx(turns).epsilon(1.0e-6));

        // ...current multiplies by it, in the opposite direction...
        CHECK(secondaryCurrent == Catch::Approx(-turns * primaryCurrent).epsilon(1.0e-6));

        // ...so power is conserved and the primary sees the load times n^2.
        CHECK(primary / primaryCurrent == Catch::Approx(load * turns * turns).epsilon(1.0e-6));
    }
}

TEST_CASE("A centre tap splits the secondary evenly", "[circuit][transformer]")
{
    // One core: a single three-winding transformer.
    Circuit circuit;
    circuit.addResistor("in", "pa", 1.0);
    circuit.addCenterTapTransformer("pa", "gnd", "sa", "tap", "sb", 1.0, 1.0);
    circuit.addResistor("tap", "gnd", 0.001); // tap grounded, as a rectifier wires it
    circuit.addResistor("sa", "gnd", 10000.0);
    circuit.addResistor("sb", "gnd", 10000.0);
    circuit.setInputNode("in");
    circuit.setOutputNode("sa");
    circuit.prepare(sampleRate);

    circuit.process(10.0f);

    const double upper = circuit.getNodeVoltage("sa");
    const double lower = circuit.getNodeVoltage("sb");

    INFO("sa " << upper << ", tap " << circuit.getNodeVoltage("tap") << ", sb " << lower);

    // Half the primary each, in opposition (as a full-wave rectifier needs).
    CHECK(upper == Catch::Approx(5.0).margin(0.01));
    CHECK(lower == Catch::Approx(-5.0).margin(0.01));
}

TEST_CASE("A magnetising inductance turns an ideal transformer into a real one",
          "[circuit][transformer]")
{
    // Primary inductance composed with the ideal transformer gives the low-frequency
    // limit.
    Circuit circuit;
    circuit.addCapacitor("in", "pa", 10.0e-6);
    circuit.addResistor("pa", "gnd", 1.0e6);
    circuit.addTransformer({{"pa", "gnd", 10.0}, {"sa", "gnd", 1.0}});
    circuit.addInductor("pa", "gnd", 10.0); // magnetising inductance
    circuit.addResistor("sa", "gnd", 8.0);
    circuit.setInputNode("in");
    circuit.setOutputNode("sa");
    circuit.prepare(sampleRate);

    // 10:1 into 8 ohms reflects to 800 ohms; 10 H corners at 800/(2*pi*10) = 12.7 Hz.
    const float atLow = measureResponse(circuit, 20.0, 1.0f, 0.5);
    const float inBand = measureResponse(circuit, 1000.0, 1.0f, 0.5);

    INFO("20 Hz " << atLow << ", 1 kHz " << inBand);

    CHECK(inBand == Catch::Approx(0.1).epsilon(0.01)); // exactly the turns ratio
    CHECK(atLow < inBand);                             // and the bass is going
    CHECK(atLow > inBand * 0.8);                       // but only just, at 20 Hz
}

// Hidden (".") measurement harness behind LIMITATIONS.md's capacitance figures; prints
// a table. Run with ./Tests [scratch].
TEST_CASE ("Miller sweep: response against drive, with and without capacitance", "[.][scratch]")
{
    using namespace CircuitComponents;
    constexpr double fs = 96000.0;

    auto stage = [] (TriodeModel m, double sourceOhms)
    {
        auto c = std::make_unique<Circuit>();
        c->addVoltageSource ("hv", "gnd", 300.0);
        c->addResistor ("hv", "plate", 100000.0);
        c->addTriode ("plate", "grid", "cathode", m);
        c->addResistor ("cathode", "gnd", 1500.0);
        c->addCapacitor ("cathode", "gnd", 22.0e-6);
        c->addResistor ("in", "grid", sourceOhms);
        c->addResistor ("grid", "gnd", 1.0e6);
        c->addCapacitor ("plate", "out", 22.0e-9);
        c->addResistor ("out", "gnd", 1.0e6);
        c->setInputNode ("in"); c->setOutputNode ("out"); c->prepare (fs);
        return c;
    };

    auto probeGain = [&] (Circuit& c, double drive, double probeHz, double probeAmp)
    {
        constexpr int n = 96000;
        for (int i = 0; i < n; ++i)
        {
            const double t = i / fs;
            c.process (static_cast<float> (drive * std::sin (2.0 * std::numbers::pi * 100.0 * t)
                                         + probeAmp * std::sin (2.0 * std::numbers::pi * probeHz * t)));
        }
        double re = 0.0, im = 0.0;
        for (int i = 0; i < n; ++i)
        {
            const double t = (i + n) / fs;
            const double v = c.process (static_cast<float> (drive * std::sin (2.0 * std::numbers::pi * 100.0 * t)
                                                          + probeAmp * std::sin (2.0 * std::numbers::pi * probeHz * t)));
            const double w = 2.0 * std::numbers::pi * probeHz * i / fs;
            re += v * std::cos (w); im += v * std::sin (w);
        }
        return 2.0 * std::sqrt (re * re + im * im) / n / probeAmp;
    };

    auto zeroCaps = [] (TriodeModel m) { m.capGridCathode = m.capGridPlate = m.capPlateCathode = 0.0; return m; };
    const double freqs[] = { 1150.0, 2150.0, 5150.0, 10150.0, 15150.0, 20150.0 };

    printf ("\n  Incremental response, normalised to 1150 Hz. 470k source.\n");
    printf ("  %-28s", "Hz:");
    for (double f : freqs) printf ("%8.0f", f);
    printf ("\n");

    struct Row { const char* label; TriodeModel m; double drive; };
    for (const auto& row : { Row{"capacitance, clean",      TriodeModel::ecc83(),            0.01},
                             Row{"capacitance, driven hard", TriodeModel::ecc83(),            6.00},
                             Row{"no capacitance (control)", zeroCaps (TriodeModel::ecc83()), 0.01} })
    {
        double ref = 0.0;
        printf ("  %-28s", row.label);
        for (double f : freqs)
        {
            auto c = stage (row.m, 470000.0);
            const double g = probeGain (*c, row.drive, f, 0.002);
            if (ref == 0.0) ref = g;
            printf ("%8.2f", 20.0 * std::log10 (g / ref));
        }
        printf ("  dB\n");
    }
}

TEST_CASE("A node held up only by semiconductors still solves", "[circuit][dk]")
{
    // A node touching only semiconductor terminals has no linear conductance after DK
    // lifts the devices out, so the factorisation was singular (silent output). A
    // direct-coupled pair is exactly that.
    Circuit circuit;
    circuit.setInputNode("in");
    circuit.addVoltageSource("vcc", "gnd", 9.0);

    circuit.addResistor("in", "b1", 100000.0);
    circuit.addResistor("b1", "gnd", 1.0e6);
    circuit.addResistor("e1", "gnd", 4700.0);
    circuit.addTransistor("b1", "c1", "e1", Circuit::BjtModel::npnSilicon());

    // "c1" carries only the NPN's collector and the PNP's base.
    circuit.addTransistor("c1", "e1", "vcc", Circuit::BjtModel::pnpSilicon());

    circuit.setOutputNode("e1");
    circuit.prepare(48000.0);

    REQUIRE(circuit.foundOperatingPoint());

    // A singular matrix returns zero forever, so a finite non-zero response proves it
    // solves.
    double phase = 0.0;
    const auto step = 2.0 * juce::MathConstants<double>::pi * 220.0 / 48000.0;

    for (int i = 0; i < 20000; ++i)
    {
        circuit.process(0.2f * static_cast<float>(std::sin(phase)));
        phase += step;
    }

    double lowest = 1.0e30, highest = -1.0e30;

    for (int i = 0; i < 2000; ++i)
    {
        const double out = circuit.process(0.2f * static_cast<float>(std::sin(phase)));
        phase += step;
        REQUIRE(std::isfinite(out));
        lowest = std::min(lowest, out);
        highest = std::max(highest, out);
    }

    CHECK(highest - lowest > 0.0);
}

//==============================================================================
TEST_CASE("The 2N5952 reproduces its datasheet", "[jfet][model]")
{
    // The fitted parameters must land inside every published limit (Fairchild gives no
    // typicals). The three figures are tied by the square law.
    const auto m = CircuitComponents::JfetModel::n2n5952();

    // Fairchild 2N5952 Rev A1, at VDS = 15 V, VGS = 0.
    constexpr double vds = 15.0;
    const double overdrive = -m.threshold;
    const double modulation = 1.0 + m.lambda * vds;

    const double idss = m.beta * modulation * overdrive * overdrive;
    const double gfs = m.beta * modulation * 2.0 * overdrive;
    const double gos = m.beta * m.lambda * overdrive * overdrive;

    INFO("Vgs(off) " << m.threshold << " V, IDSS " << idss * 1e3 << " mA, gfs "
                     << gfs * 1e3 << " mA/V, gos " << gos * 1e6 << " umho");

    CHECK(m.threshold <= -1.3);          // VGS(off) -1.3 V min
    CHECK(m.threshold >= -3.5);          //          -3.5 V max
    CHECK(idss >= 4.0e-3);               // IDSS 4.0 mA min
    CHECK(idss <= 8.0e-3);               //      8.0 mA max
    CHECK(gfs >= 2.0e-3);                // gfs 2000 umho min
    CHECK(gfs <= 6.5e-3);                //     6500 umho max
    CHECK(gos <= 75.0e-6);               // gos 75 umho max

    // N-channel, with the gate junction present (a Phase 90 drives gates positive).
    CHECK(m.channel == CircuitComponents::JfetModel::Channel::N);
    CHECK(m.gateSaturationCurrent > 0.0);
}

TEST_CASE("The 2N5952 works as a voltage-controlled resistor", "[jfet][model]")
{
    // Near Vds = 0 the channel is a gate-controlled resistor (a phaser uses four). Checked
    // through linearise(), so it tests the device itself.
    CircuitComponents::Jfet jfet{};
    jfet.model = CircuitComponents::JfetModel::n2n5952();
    CircuitComponents::DeviceLinearisation out{};

    // Slope resistance just off the origin: the conductance the solver stamps.
    const auto channelOhms = [&](double vgs)
    {
        double v[2] = {vgs, 1.0e-6};
        linearise(jfet, v, out);
        return 1.0 / out.jacobian[3];
    };

    const double wideOpen = channelOhms(0.0);
    const double halfOff = channelOhms(-1.2);
    const double pinched = channelOhms(-2.3);

    INFO("Rds(on): " << wideOpen << " / " << halfOff << " / " << pinched << " ohm");

    // A few hundred ohms wide open, rising more than a decade before pinch-off.
    CHECK(wideOpen > 100.0);
    CHECK(wideOpen < 1000.0);
    CHECK(halfOff > wideOpen * 1.5);
    CHECK(pinched > wideOpen * 10.0);
}

TEST_CASE("A JFET channel conducts both ways", "[jfet][model]")
{
    // A JFET is symmetric: whichever end is lower is the source. It must conduct for
    // negative Vds (phasers swing through zero).
    CircuitComponents::Jfet jfet{};
    jfet.model = CircuitComponents::JfetModel::n2n5952();
    CircuitComponents::DeviceLinearisation out{};

    const auto drainCurrent = [&](double vgs, double vds)
    {
        double v[2] = {vgs, vds};
        linearise(jfet, v, out);
        return out.current[1];
    };

    const auto slope = [&](double vgs, double vds)
    {
        double v[2] = {vgs, vds};
        linearise(jfet, v, out);
        return out.jacobian[3];
    };

    // It conducts in the reverse direction.
    const double forward = drainCurrent(-1.0, 0.4);
    const double reverse = drainCurrent(-1.0, -0.4);

    INFO("Id(+0.4) = " << forward << " A, Id(-0.4) = " << reverse << " A");
    CHECK(forward > 1.0e-6);
    CHECK(reverse < -1.0e-6);

    // Measured from the source, a reversed channel sees Vgd, so it passes more. The
    // asymmetry is real and must be the right way round.
    CHECK(std::abs(reverse) > std::abs(forward));

    // With the gate referred to the midpoint, both ends see the same: antisymmetric.
    const double a = drainCurrent(-1.0, 0.4);
    double v[2] = {-1.0 - 0.4, -0.4};
    linearise(jfet, v, out);
    // To within gate-junction leakage (picoamps against milliamps).
    CHECK(out.current[1] == Catch::Approx(-a).margin(1.0e-11));

    // Smooth across the crossing.
    const double justAbove = slope(-1.0, 1.0e-9);
    const double justBelow = slope(-1.0, -1.0e-9);

    INFO("gds just above zero " << justAbove << ", just below " << justBelow);
    CHECK(justBelow == Catch::Approx(justAbove).epsilon(1.0e-6));
}

//==============================================================================
TEST_CASE("The 2N5133 reproduces its datasheet", "[bjt][model]")
{
    // The fitted card must reproduce the manufacturer's figures at their currents,
    // through the engine's own forward-active equations (see linearise in Transistor.h).
    const auto m = CircuitComponents::BjtModel::npn2N5133();

    const auto forwardActive = [&m](double ic)
    {
        // Ic = IS*(ef - 1) with the collector junction off; ef from the current, Vbe from ef.
        const double ef = ic / m.saturationCurrent + 1.0;
        const double vbe = m.forwardScaleVoltage() * std::log(ef);

        double ib = (m.saturationCurrent / m.forwardBeta) * (ef - 1.0);
        ib += m.baseEmitterLeakage
            * (std::exp(vbe / (m.baseEmitterLeakageEmission * m.thermalVoltage)) - 1.0);

        return std::pair { ic / ib, vbe };
    };

    const auto [hfe1mA, vbe1mA] = forwardActive(1.0e-3);
    const auto [hfe50uA, vbe50uA] = forwardActive(50.0e-6);

    INFO("hFE " << hfe1mA << " at 1 mA, " << hfe50uA << " at 50 uA, Vbe "
                << vbe1mA << " V at 1 mA");

    // NJ Semi 2N5133: hFE 220 typ at 1.0 mA (60 min, 1000 max), 50 typ at 50 uA.
    CHECK(hfe1mA == Catch::Approx(220.0).epsilon(0.01));
    CHECK(hfe50uA == Catch::Approx(50.0).epsilon(0.01));

    // Inside the graded window.
    CHECK(hfe1mA >= 60.0);
    CHECK(hfe1mA <= 1000.0);

    // Vbe(on) 0.75 V max at 1 mA.
    CHECK(vbe1mA <= 0.75);
    CHECK(vbe1mA > 0.55);
    CHECK(vbe50uA < vbe1mA);

    // BF is the asymptote, so it should sit under the hFE maximum.
    CHECK(m.forwardBeta < 1000.0);
    CHECK(m.forwardBeta > hfe1mA);

    CHECK(m.polarity == CircuitComponents::BjtModel::Polarity::NPN);
}

TEST_CASE("The 2N5133's gain sags at low current", "[bjt][model]")
{
    // This part loses three quarters of its gain over one decade; plain Ebers-Moll holds
    // BF flat.
    const auto m = CircuitComponents::BjtModel::npn2N5133();
    const auto plain = CircuitComponents::BjtModel::npnSilicon();

    const auto gainAt = [](const CircuitComponents::BjtModel& model, double ic)
    {
        const double ef = ic / model.saturationCurrent + 1.0;
        const double vbe = model.forwardScaleVoltage() * std::log(ef);
        double ib = (model.saturationCurrent / model.forwardBeta) * (ef - 1.0);

        if (model.baseEmitterLeakage > 0.0)
            ib += model.baseEmitterLeakage
                * (std::exp(vbe / (model.baseEmitterLeakageEmission * model.thermalVoltage)) - 1.0);

        return ic / ib;
    };

    const double hot = gainAt(m, 1.0e-3);
    const double cold = gainAt(m, 50.0e-6);

    CHECK(cold < hot * 0.3);   // 50 against 220 is a factor of 4.4

    // The generic silicon model barely moves.
    CHECK(gainAt(plain, 50.0e-6) > gainAt(plain, 1.0e-3) * 0.9);
}

//==============================================================================
TEST_CASE("Node names resolve to indices that read the same voltage", "[circuit][metering]")
{
    // The index form must read exactly what the name form reads.
    Circuit circuit;
    circuit.addResistor("in", "mid", 1000.0);
    circuit.addResistor("mid", "gnd", 3000.0);
    circuit.setInputNode("in");
    circuit.setOutputNode("mid");
    circuit.prepare(sampleRate);

    const auto mid = circuit.getNodeIndex("mid");
    const auto ground = circuit.getNodeIndex("gnd");

    CHECK(mid >= 0);
    CHECK(ground == 0); // ground is always node 0

    // An unknown name resolves to -1 and reads 0 V.
    CHECK(circuit.getNodeIndex("nowhere") == -1);
    CHECK(circuit.getNodeVoltage(Circuit::NodeIndex{-1}) == Catch::Approx(0.0));

    circuit.process(1.0f);

    // The divider puts 3/4 of the input on `mid`, and both lookups say so.
    CHECK(circuit.getNodeVoltage(mid) == Catch::Approx(0.75).margin(1.0e-9));
    CHECK(circuit.getNodeVoltage(mid) == Catch::Approx(circuit.getNodeVoltage("mid")));

    // Indices survive processing (nodes are only appended).
    for (int i = 0; i < 64; ++i)
        circuit.process(0.5f);

    CHECK(circuit.getNodeIndex("mid") == mid);
    CHECK(circuit.getNodeVoltage(mid) == Catch::Approx(circuit.getNodeVoltage("mid")));
}

//==============================================================================
TEST_CASE("A singular netlist stays quiet instead of re-factorising forever", "[circuit]")
{
    // A dangling output node makes the matrix singular. process() must report it once and
    // not re-stamp and re-factorise every sample.
    Circuit circuit;
    circuit.addResistor("in", "a", 1000.0);
    circuit.addResistor("a", "gnd", 1000.0);
    circuit.setInputNode("in");
    circuit.setOutputNode("dangling"); // nothing is wired to it
    circuit.prepare(sampleRate);

    REQUIRE(circuit.getSystemSize() > 0);
    REQUIRE(! circuit.hasUsableFactorisation());

    for (int i = 0; i < 512; ++i)
    {
        const float out = circuit.process(1.0f);
        REQUIRE(std::isfinite(out));
        REQUIRE(out == 0.0f);
    }

    // Still singular: nothing marks it usable again.
    CHECK(! circuit.hasUsableFactorisation());
}

//==============================================================================
TEST_CASE("A value change still re-stamps after prepare", "[circuit]")
{
    // Rebuilds are gated on linearDirty, so a knob move must still set it.
    Circuit circuit;
    const auto top = circuit.addResistor("in", "out", 1000.0);
    circuit.addResistor("out", "gnd", 1000.0);
    circuit.setInputNode("in");
    circuit.setOutputNode("out");
    circuit.prepare(sampleRate);

    CHECK(circuit.process(1.0f) == Catch::Approx(0.5).margin(1.0e-6));

    circuit.setResistance(top, 3000.0);
    CHECK(circuit.process(1.0f) == Catch::Approx(0.25).margin(1.0e-6));

    circuit.setResistance(top, 1000.0);
    CHECK(circuit.process(1.0f) == Catch::Approx(0.5).margin(1.0e-6));
}

//==============================================================================
TEST_CASE("A valve plate never sources current", "[valve][model]")
{
    // A plate can't emit electrons, so its current must never go negative (inductive
    // kick and Newton's search both visit that region).
    CircuitComponents::DeviceLinearisation out{};

    SECTION("Koren pentode, past the arctangent's useful range")
    {
        // Koren's atan(Vp/KVB) goes negative below zero (an EL34 read -285 mA at
        // Vpk = -100 V).
        CircuitComponents::Pentode pentode{};

        for (const auto& model : {CircuitComponents::PentodeModel::el34(),
                                  CircuitComponents::PentodeModel::el84(),
                                  CircuitComponents::PentodeModel::kt77(),
                                  CircuitComponents::PentodeModel::u6v6(),
                                  CircuitComponents::PentodeModel::kt88(),
                                  CircuitComponents::PentodeModel::ef806s(),
                                  CircuitComponents::PentodeModel::ef86()})
        {
            pentode.model = model;
            CircuitComponents::deriveConstants(pentode);

            for (double grid : {-30.0, -10.0, 0.0, 5.0})
                for (double plate : {-300.0, -100.0, -20.0, 0.0, 20.0, 250.0})
                {
                    double v[3] = {grid, 265.0, plate};
                    linearise(pentode, v, out);

                    INFO("Vg1 = " << grid << ", Vpk = " << plate
                                  << ", Ia = " << out.current[2] << " A");

                    // gmin rides on every port, so the floor is that, not zero.
                    REQUIRE(out.current[2] >= CircuitComponents::gmin * plate - 1.0e-15);
                }
        }

        // The screen keeps conducting regardless of the plate.
        double v[3] = {-13.5, 265.0, -100.0};
        linearise(pentode, v, out);
        CHECK(out.current[1] > 0.0);
    }

    SECTION("Dempwolf-Zolzer triode, where Ig overtakes Ik")
    {
        // These compute Ia = Ik - Ig, and Ig has no plate term, so deep plate undershoot or
        // cutoff (Ik below Ig0) made it negative.
        CircuitComponents::Triode triode{};

        for (const auto& model : {CircuitComponents::TriodeModel::measured12ax7RSD(),
                                  CircuitComponents::TriodeModel::measured12ax7RSD2(),
                                  CircuitComponents::TriodeModel::measured12ax7EHX()})
        {
            triode.model = model;

            for (double grid : {-6.0, -2.0, 0.0, 3.0})
                for (double plate : {-300.0, -133.0, -50.0, 0.0, 5.0, 100.0, 250.0})
                {
                    double v[2] = {grid, plate};
                    linearise(triode, v, out);

                    INFO("Vgk = " << grid << ", Vpk = " << plate
                                  << ", Ia = " << out.current[1] << " A");
                    REQUIRE(out.current[1] >= CircuitComponents::gmin * plate - 1.0e-15);
                }
        }
    }

    SECTION("Koren triode, which was already guarded")
    {
        // Koren computes plate current independently; checked against the same standard.
        CircuitComponents::Triode triode{};
        triode.model = CircuitComponents::TriodeModel::ecc83();
        CircuitComponents::deriveConstants(triode);

        for (double grid : {-5.0, 0.0, 3.0})
            for (double plate : {-300.0, -50.0, 0.0, 250.0})
            {
                double v[2] = {grid, plate};
                linearise(triode, v, out);

                INFO("Vgk = " << grid << ", Vpk = " << plate);
                REQUIRE(out.current[1] >= CircuitComponents::gmin * plate - 1.0e-15);
            }
    }
}

//==============================================================================
TEST_CASE("A starved pentode finds its bias a fraction of a volt above the cathode", "[valve][model]")
{
    // A pentode behind 100k on 300 V, screen on the rail: the plate starved into the knee.
    // 100k is an EF86's ordinary load, so those get 1M.
    // Newton must not overshoot below the cathode (see limitPortVoltages()).
    using M = Circuit::PentodeModel;

    for (const auto& model : {M::el34(), M::u6l6gc(), M::el84(), M::kt66(), M::kt77(), M::u6v6(), M::kt88(), M::ef806s(), M::ef86()})
    {
        const bool smallSignal = model.capGridPlate < 0.1e-12; // the EF86s
        Circuit circuit;
        circuit.addVoltageSource("rail", "gnd", 300.0);
        circuit.addResistor("rail", "plate", smallSignal ? 1.0e6 : 100000.0);
        circuit.addResistor("cathode", "gnd", 1500.0);
        circuit.addResistor("grid", "gnd", 1.0e6);
        circuit.addResistor("in", "grid", 1.0);
        circuit.addPentode("plate", "rail", "grid", "cathode", model);
        circuit.setInputNode("in");
        circuit.setOutputNode("plate");
        circuit.prepare(sampleRate);

        const double vpk = circuit.getNodeVoltage("plate") - circuit.getNodeVoltage("cathode");
        INFO("MU " << model.mu << ": Vpk = " << vpk << " V");
        CHECK(circuit.foundOperatingPoint());
        CHECK(vpk > 0.0);
        CHECK(vpk < 3.0);
    }
}

TEST_CASE("A pentode conducts smoothly as its screen comes up", "[valve][model]")
{
    // Below a positive grid the model is continuous through zero screen voltage: no step
    // between neighbouring screen voltages.
    CircuitComponents::Pentode pentode{};
    CircuitComponents::DeviceLinearisation out{};

    for (const auto& model : {CircuitComponents::PentodeModel::el34(),
                              CircuitComponents::PentodeModel::el84(),
                              CircuitComponents::PentodeModel::u6v6(),
                              CircuitComponents::PentodeModel::kt88(),
                              CircuitComponents::PentodeModel::ef806s(),
                              CircuitComponents::PentodeModel::ef86()})
    {
        pentode.model = model;
        CircuitComponents::deriveConstants(pentode);

        double previous = 0.0;

        for (int step = 0; step <= 40; ++step)
        {
            const double screen = 0.05 * step; // 0 V to 2 V
            double v[3] = {0.0, screen, 250.0};
            linearise(pentode, v, out);

            const double ik = out.current[1] + out.current[2];

            INFO("Ug2 = " << screen << ": Ik = " << ik * 1e3 << " mA");

            // Monotone, and at most 0.2 mA between screen voltages 0.05 V apart.
            CHECK(ik >= previous - 1.0e-12);
            CHECK(ik - previous < 0.2e-3);
            previous = ik;
        }
    }
}

TEST_CASE("A Koren triode conserves cathode current", "[valve][model]")
{
    // Koren's curve past a positive grid is cathode emission; the grid's share comes out
    // of the plate.
    CircuitComponents::Triode triode{};
    CircuitComponents::DeviceLinearisation out{};

    for (const auto& model : {CircuitComponents::TriodeModel::ecc83(),
                              CircuitComponents::TriodeModel::ecc81(),
                              CircuitComponents::TriodeModel::ecc82(),
                              CircuitComponents::TriodeModel::ecc12ay7()})
    {
        triode.model = model;
        CircuitComponents::deriveConstants(triode);

        for (const double grid : {0.5, 1.0, 2.0, 5.0})
        {
            double v[2] = {grid, 250.0};
            linearise(triode, v, out);

            const double ig = out.current[0];
            const double ia = out.current[1];

            // Ik recomputed independently, so this measures the split.
            const double root = std::sqrt(model.kvb + 250.0 * 250.0);
            const double a = 1.0 / model.mu + grid / root;
            const double e1 = (250.0 / model.kp) * std::log1p(std::exp(model.kp * a));
            const double ik = 2.0 * std::pow(e1, model.ex) / model.kg1;

            INFO("Vgk = " << grid << ": Ia " << ia * 1e3 << " mA + Ig " << ig * 1e3
                          << " mA vs Ik " << ik * 1e3 << " mA");
            CHECK(ia + ig == Catch::Approx(ik).epsilon(1.0e-6));
        }

        // A grid below the cathode leaves Koren's current on the plate.
        double v[2] = {-2.0, 250.0};
        linearise(triode, v, out);

        const double root = std::sqrt(model.kvb + 250.0 * 250.0);
        const double a = 1.0 / model.mu - 2.0 / root;
        const double e1 = (250.0 / model.kp) * std::log1p(std::exp(model.kp * a));
        const double ik = 2.0 * std::pow(e1, model.ex) / model.kg1;

        // The plate carries gmin*Vpk and the subtraction returns the grid's gmin*Vgk: 2.5e-10 A
        // here.
        const double leakage = CircuitComponents::gmin * 250.0 - CircuitComponents::gmin * -2.0;

        INFO("cold grid: Ia = " << out.current[1] * 1e3 << " mA vs Ik " << ik * 1e3 << " mA");
        CHECK(out.current[1] - leakage == Catch::Approx(ik).epsilon(1.0e-12));
    }
}

TEST_CASE("The plate-current floor leaves working valves alone", "[valve][model]")
{
    // The floor must not fire at the datasheet operating points.
    CircuitComponents::DeviceLinearisation out{};

    CircuitComponents::Triode triode{};
    triode.model = CircuitComponents::TriodeModel::measured12ax7RSD();
    double t[2] = {-2.0, 250.0};
    linearise(triode, t, out);
    INFO("12AX7 RSD at Va 250, Vg -2: Ia = " << out.current[1] * 1e3 << " mA");
    CHECK(out.current[1] == Catch::Approx(0.901322239e-3).epsilon(1.0e-6));

    CircuitComponents::Pentode pentode{};
    pentode.model = CircuitComponents::PentodeModel::el34();
    CircuitComponents::deriveConstants(pentode);
    double p[3] = {-13.5, 265.0, 250.0};
    linearise(pentode, p, out);
    INFO("EL34 at Ua 250, Ug2 265, Ug1 -13.5: Ia = " << out.current[2] * 1e3
         << " mA, Ig2 = " << out.current[1] * 1e3 << " mA");
    CHECK(out.current[2] == Catch::Approx(100.0e-3).epsilon(0.02));  // datasheet 100 mA
    CHECK(out.current[1] == Catch::Approx(14.9e-3).epsilon(0.02));   // datasheet 14.9 mA
}

//==============================================================================
TEST_CASE("A transistor and a JFET run as ngspice runs them", "[bjt][jfet][model]")
{
    // The same circuits and parameters in ngspice-47 at the engine's thermal voltage: a
    // BJT with an Early voltage, and a JFET with its drain pulled under its gate.
    struct BjtCase { double rb, rc, vin, vb, vc; };
    const BjtCase bjtCases[] = { { 1.0e6, 10.0e3, 3.0, 0.651197349, 3.689222270 },
                                 { 100.0e3, 1.0e3, 2.0, 0.695649053, 5.982498490 } };

    for (const auto& c : bjtCases)
    {
        Circuit::BjtModel m {Circuit::BjtModel::Polarity::NPN, 5.874e-15, 220.3, 0.7371, 1.0, 1.0, 0.025852};
        m.baseEmitterLeakage = 1.398e-15;
        m.baseEmitterLeakageEmission = 1.5;
        m.forwardKneeCurrent = 0.2083;
        m.forwardEarlyVoltage = 74.03;

        Circuit circuit;
        circuit.addVoltageSource("vin", "gnd", c.vin);
        circuit.addVoltageSource("vcc", "gnd", 9.0);
        circuit.addResistor("vin", "b", c.rb);
        circuit.addResistor("vcc", "col", c.rc);
        circuit.addTransistor("b", "col", "gnd", m);
        circuit.addResistor("in", "gnd", 1000.0);
        circuit.setInputNode("in");
        circuit.setOutputNode("col");
        circuit.setConvergenceTolerance(1.0e-12, 1.0e-10);
        circuit.prepare(sampleRate);

        INFO("Rb " << c.rb << ": Vb " << circuit.getNodeVoltage("b") << ", Vc " << circuit.getNodeVoltage("col"));
        CHECK(circuit.getNodeVoltage("b") == Catch::Approx(c.vb).margin(1.0e-4));
        CHECK(circuit.getNodeVoltage("col") == Catch::Approx(c.vc).margin(1.0e-4));
    }

    // J201 parameters, gate at -0.2 V, drain through 100 ohms from vin.
    for (const auto& [vin, vd] : { std::pair { -2.0, -0.884905782 }, std::pair { 5.0, 4.980605470 } })
    {
        Circuit::JfetModel j;
        j.channel = Circuit::JfetModel::Channel::N;
        j.threshold = -0.691;
        j.beta = 787.0e-6;
        j.lambda = 4.46e-3;
        j.gateSaturationCurrent = 30.7e-15;

        Circuit circuit;
        circuit.addVoltageSource("vin", "gnd", vin);
        circuit.addVoltageSource("g", "gnd", -0.2);
        circuit.addResistor("vin", "d", 100.0);
        circuit.addJfet("d", "g", "gnd", j);
        circuit.addResistor("in", "gnd", 1000.0);
        circuit.setInputNode("in");
        circuit.setOutputNode("d");
        circuit.setConvergenceTolerance(1.0e-12, 1.0e-10);
        circuit.prepare(sampleRate);

        INFO("vin " << vin << ": Vd " << circuit.getNodeVoltage("d"));
        CHECK(circuit.getNodeVoltage("d") == Catch::Approx(vd).margin(1.0e-4));
    }
}

TEST_CASE("The Early effect scales the transport current with collector voltage", "[bjt][model]")
{
    // Gummel-Poon's Early effect: transport current divided by q1 = 1 / (1 - Vbc/VAF), a
    // factor 1 + Vcb/VAF (ro = VAF/Ic). At Vbe 0.65 V, Vcb 5 V: scale 1.0675, ro =
    // 74.03/Ic.
    CircuitComponents::DeviceLinearisation on{};
    CircuitComponents::DeviceLinearisation off{};

    const auto lineariseWith = [](double vaf, double vBe, double vBc, CircuitComponents::DeviceLinearisation& out)
    {
        CircuitComponents::Bjt bjt{};
        bjt.model = CircuitComponents::BjtModel::npnSilicon();
        bjt.model.forwardEarlyVoltage = vaf;
        CircuitComponents::deriveConstants(bjt);
        double v[2] = {vBe, vBc};
        linearise(bjt, v, out);
    };

    lineariseWith(74.03, 0.65, -5.0, on);
    lineariseWith(0.0, 0.65, -5.0, off);

    // Port 1 is (base, collector); negated, its current is essentially the collector
    // current.
    const double icOn = -on.current[1];
    const double icOff = -off.current[1];

    INFO("Ic = " << icOff * 1e3 << " mA without, " << icOn * 1e3 << " mA with");
    CHECK(icOn / icOff == Catch::Approx(1.0 + 5.0 / 74.03).epsilon(1.0e-3));

    // The output conductance is the change in the collector port's slope: 1/ro.
    const double go = on.jacobian[3] - off.jacobian[3];
    INFO("go = " << go * 1e6 << " uS, so ro = " << 1.0 / go / 1e3 << " kohm");
    CHECK(go > 0.0);
    CHECK(1.0 / go == Catch::Approx(74.03 / icOff).epsilon(0.01));

    // The cross term mirrors it with opposite sign; the factor depends on Vbc alone.
    CHECK(on.jacobian[1] == Catch::Approx(-go).epsilon(0.01));
    CHECK(std::abs(off.jacobian[1]) < 1.0e-12);

    // PNP mirrors it exactly.
    CircuitComponents::DeviceLinearisation pnpOut{};
    CircuitComponents::Bjt pnp{};
    pnp.model = CircuitComponents::BjtModel::pnpSilicon();
    CircuitComponents::deriveConstants(pnp);
    double v[2] = {-0.65, 5.0};
    linearise(pnp, v, pnpOut);

    // Without its high-injection knee.
    const auto pnpModel = CircuitComponents::BjtModel::pnpSilicon();
    const double scale = 1.0 + 5.0 / pnpModel.forwardEarlyVoltage;
    const double forward = pnpModel.saturationCurrent * (std::exp(0.65 / 0.025852) - 1.0);
    const double qb = 0.5 * (1.0 + std::sqrt(1.0 + 4.0 * forward / pnpModel.forwardKneeCurrent));
    CHECK(std::abs(pnpOut.current[1]) == Catch::Approx(forward * scale / qb).epsilon(1.0e-3));
}

namespace
{
    /** A grounded-emitter stage with high gain and a high-impedance drive. Biased near
        0.13 mA through 15M, so the transistor's input resistance (~46k) is comparable to
        the 100k source. */
    Circuit makeGroundedEmitterStage(Circuit::BjtModel model)
    {
        Circuit circuit;
        circuit.addVoltageSource("vcc", "gnd", 9.0);
        circuit.addResistor("vcc", "base", 15.0e6);
        circuit.addCapacitor("in", "src", 100.0e-6);  // blocks DC
        circuit.addResistor("src", "base", 100000.0); // the source the Miller cap works against
        circuit.addResistor("vcc", "collector", 22000.0);
        circuit.addTransistor("base", "collector", "gnd", model);
        circuit.addCapacitor("collector", "out", 100.0e-6);
        circuit.addResistor("out", "gnd", 1000000.0);
        circuit.setInputNode("in");
        circuit.setOutputNode("out");
        return circuit;
    }

    double stageGainAt(Circuit& circuit, double frequency)
    {
        // 1 mV in, ~110 out: small-signal.
        return measureResponse(circuit, frequency, 0.001f, 0.3) / 0.001;
    }
}

TEST_CASE("The Early effect moves a stage's gain by a few percent", "[circuit][transistor]")
{
    // The Early effect changes the gain by a few percent here; with this bias the gain
    // rises slightly.
    auto model = Circuit::BjtModel::npnSilicon();
    model.capBaseEmitter = model.capBaseCollector = 0.0; // DC effect only

    auto withoutEarly = model;
    withoutEarly.forwardEarlyVoltage = 0.0;

    auto on = makeGroundedEmitterStage(model);
    auto off = makeGroundedEmitterStage(withoutEarly);
    on.prepare(sampleRate);
    off.prepare(sampleRate);

    REQUIRE(on.foundOperatingPoint());
    REQUIRE(off.foundOperatingPoint());

    const double gainOn = stageGainAt(on, 1000.0);
    const double gainOff = stageGainAt(off, 1000.0);
    const double change = gainOn / gainOff - 1.0;

    INFO("gain " << gainOff << " without, " << gainOn << " with: "
         << change * 100.0 << "%");

    CHECK(std::abs(change) > 0.005);
    CHECK(std::abs(change) < 0.10);
    CHECK(on.getNonConvergenceCount() == 0);

    // Both solvers read the same device.
    auto fullNewtonStage = makeGroundedEmitterStage(model);
    fullNewtonStage.setSolverStrategy(Circuit::SolverStrategy::FullNewton);
    fullNewtonStage.prepare(sampleRate);

    const double gainFN = stageGainAt(fullNewtonStage, 1000.0);
    INFO("full-Newton gain = " << gainFN);
    CHECK(gainFN == Catch::Approx(gainOn).epsilon(1.0e-3));
    CHECK(fullNewtonStage.getNonConvergenceCount() == 0);
}

TEST_CASE("Junction capacitance puts a pole on a transistor stage", "[circuit][transistor]")
{
    // Av ~ gm * Rc ~ 108, so Cin = Cbe + Cbc*(1+Av) ~ 400 pF against
    // 100k || 15M || r_pi ~ 31k: a pole near 12.7 kHz. Low-frequency gain is Av times the
    // source divider, about a third.
    const auto gainAt = stageGainAt;

    auto model = Circuit::BjtModel::npnSilicon();
    auto stage = makeGroundedEmitterStage(model);
    stage.prepare(sampleRate);
    REQUIRE(stage.foundOperatingPoint());

    const double vCollector = stage.getNodeVoltage("collector");
    INFO("Vc = " << vCollector);
    REQUIRE(vCollector > 2.0);
    REQUIRE(vCollector < 8.0);

    const double g0 = gainAt(stage, 100.0);
    INFO("low-frequency gain = " << g0);
    REQUIRE(g0 > 25.0);

    // Find the -3 dB point by scanning, then compare to the estimate.
    double poleFrequency = 0.0;
    double previousGain = g0;
    double previousFrequency = 100.0;

    for (const double f : {2000.0, 3000.0, 4500.0, 6500.0, 9000.0, 13000.0, 18000.0, 24000.0})
    {
        const double g = gainAt(stage, f);
        INFO("gain at " << f << " Hz = " << g);

        if (g <= g0 * 0.7071 && poleFrequency == 0.0)
        {
            // Interpolate on log frequency, where a one-pole rolloff is straight.
            const double t = (std::log10(g0 * 0.7071) - std::log10(previousGain))
                           / (std::log10(g) - std::log10(previousGain));
            poleFrequency = previousFrequency * std::pow(f / previousFrequency, t);
        }

        previousGain = g;
        previousFrequency = f;
    }

    INFO("measured -3 dB at " << poleFrequency << " Hz, estimate 12.7 kHz");
    REQUIRE(poleFrequency > 0.0);
    CHECK(poleFrequency > 4000.0);
    CHECK(poleFrequency < 16000.0);

    // Well past the pole, more than 6 dB down.
    CHECK(previousGain < g0 * 0.5);
    CHECK(stage.getNonConvergenceCount() == 0);

    // Without the capacitances the stage is flat to 20 kHz.
    auto noCaps = model;
    noCaps.capBaseEmitter = noCaps.capBaseCollector = 0.0;
    auto flatStage = makeGroundedEmitterStage(noCaps);
    flatStage.prepare(sampleRate);
    REQUIRE(flatStage.foundOperatingPoint());

    const double flat0 = gainAt(flatStage, 100.0);
    const double flat20k = gainAt(flatStage, 20000.0);
    INFO("without caps: " << flat0 << " at 100 Hz, " << flat20k << " at 20 kHz");
    CHECK(flat0 == Catch::Approx(g0).epsilon(0.01));
    CHECK(flat20k == Catch::Approx(flat0).epsilon(0.03));

    // The Miller path sets it: Cbe alone puts the pole near 800 kHz.
    auto emitterOnly = model;
    emitterOnly.capBaseCollector = 0.0;
    auto beOnlyStage = makeGroundedEmitterStage(emitterOnly);
    beOnlyStage.prepare(sampleRate);
    REQUIRE(beOnlyStage.foundOperatingPoint());

    const double beOnly20k = gainAt(beOnlyStage, 20000.0);
    INFO("Cbe only, 20 kHz gain = " << beOnly20k);
    CHECK(beOnly20k == Catch::Approx(g0).epsilon(0.03));
}

// ==============================================================================
// SCRATCH: GE ET-T509B resistance-coupled amplifier table, 12AX7.
// Measures the ECC83 model against a real circuit table.
namespace
{
    struct GeRow { double rp, rs, rg1, rk; int gain; double eo; double ebb; };

    // Page 2 of ET-T509B (6-53), the Rg1 = 0.1 Meg (cathode-biased) rows.
    // Rp/Rs/Rg1 in megohms, Rk in ohms, Gain measured at 2.0 V RMS out,
    // Eo = max RMS out for 5% THD.
    const GeRow geRows[] = {
        {0.10, 0.10, 0.1, 1700, 31, 5.0,  90}, {0.10, 0.10, 0.1, 1000, 40, 15, 180}, {0.10, 0.10, 0.1,  760, 43, 30, 300},
        {0.10, 0.24, 0.1, 2000, 38, 6.9,  90}, {0.10, 0.24, 0.1, 1100, 46, 20, 180}, {0.10, 0.24, 0.1,  900, 50, 40, 300},
        {0.24, 0.24, 0.1, 3500, 43, 6.5,  90}, {0.24, 0.24, 0.1, 2000, 54, 18, 180}, {0.24, 0.24, 0.1, 1600, 58, 37, 300},
        {0.24, 0.51, 0.1, 3900, 49, 8.6,  90}, {0.24, 0.51, 0.1, 2300, 59, 24, 180}, {0.24, 0.51, 0.1, 1800, 64, 47, 300},
        {0.51, 0.51, 0.1, 7100, 50, 7.4,  90}, {0.51, 0.51, 0.1, 4300, 62, 19, 180}, {0.51, 0.51, 0.1, 3100, 66, 39, 300},
        {0.51, 1.00, 0.1, 7800, 53, 9.1,  90}, {0.51, 1.00, 0.1, 4800, 64, 24, 180}, {0.51, 1.00, 0.1, 3600, 69, 46, 300},
    };

    /** The GE figure, built exactly as ge_circuit.celsch draws it. */
    std::unique_ptr<Circuit> makeGeStage(const GeRow& r, const CircuitComponents::TriodeModel& model)
    {
        auto c = std::make_unique<Circuit>();
        c->addVoltageSource("ebb", "gnd", r.ebb);
        c->addCapacitor("in", "grid", 0.1e-6);           // C, large: midband only
        c->addResistor("grid", "gnd", r.rg1 * 1e6);      // Rg1
        c->addResistor("ebb", "plate", r.rp * 1e6);      // Rp
        c->addTriode("plate", "grid", "cathode", model);
        c->addResistor("cathode", "gnd", r.rk);          // Rk
        c->addCapacitor("cathode", "gnd", 100.0e-6);     // Ck, "adequately by-passed"
        c->addCapacitor("plate", "out", 0.1e-6);         // C
        c->addResistor("out", "gnd", r.rs * 1e6);        // Rs
        c->setInputNode("in");
        c->setOutputNode("out");
        return c;
    }

    /** RMS output for a 1 kHz sine of the given amplitude, after settling. */
    double geOutputRms(Circuit& c, double amplitudeVolts, double rate = 48000.0)
    {
        const double w = 2.0 * std::numbers::pi * 1000.0 / rate;
        const int settle = static_cast<int>(rate * 0.2);
        for (int i = 0; i < settle; ++i)
            c.process(static_cast<float>(amplitudeVolts * std::sin(w * i)));

        double sum = 0.0;
        const int n = static_cast<int>(rate / 1000.0) * 20;          // 20 cycles
        for (int i = 0; i < n; ++i)
        {
            const double v = c.process(static_cast<float>(amplitudeVolts
                                       * std::sin(w * (settle + i))));
            sum += v * v;
        }
        return std::sqrt(sum / n);
    }
}

namespace
{
    /** Gain as GE measured it: drive to 2.0 V RMS out (note 2), divided by the input. */
    double geGain(const GeRow& r, const CircuitComponents::TriodeModel& model)
    {
        auto build = [&]
        {
            auto c = makeGeStage(r, model);
            c->prepare(96000.0);
            c->setOutputOffsetToOperatingPoint();
            return c;
        };
        // Fixed-point iteration: the stage is nearly linear, so scaling the drive by the miss
        // converges in a couple of passes.
        double drive = 2.0 * std::numbers::sqrt2 / 50.0;
        double got = 0.0;
        for (int it = 0; it < 4; ++it)
        {
            auto probe = build();
            const double rms = geOutputRms(*probe, drive);
            got = rms / (drive / std::numbers::sqrt2);
            if (std::abs(rms - 2.0) < 1e-4)
                break;
            drive *= 2.0 / rms;
        }
        return got;
    }
}

namespace
{
    /** A plucked note every half second, twelve harmonics decaying at different
        rates: enough edges and level changes to walk a clipper across every knee. */
    double pluckedNotes(int n)
    {
        constexpr double notes[] = {82.4, 110.0, 146.8, 196.0, 246.9, 329.6, 98.0, 123.5};
        const double t = static_cast<double>(n % 24000) / sampleRate;
        const double f = notes[(n / 24000) % 8];
        double x = 0.0;

        for (int h = 1; h <= 12; ++h)
            x += std::sin(2.0 * std::numbers::pi * f * h * t) / h * std::exp(-t * (2.0 + h));

        return x;
    }

    /** Two inverting stages, each clipped by a 5.1 V and a 9.1 V Zener back to back
        in its feedback, with a silicon diode beside them: channel A of an Ampeg
        VH140C, the circuit GitHub issue 5 was filed on, op-amps made ideal. The
        Zeners are 1.3.0's, a 1N4148 with a breakdown, stored charge and all. */
    Circuit makeZenerClippedStages()
    {
        // The Zener as 1.3.0 built it, so this keeps reproducing the failure
        // whatever zener() becomes: a 1N4148 with a breakdown.
        const auto zener130 = [](double vz)
        {
            auto z = Circuit::DiodeModel::d1n4148();
            z.breakdownVoltage = vz;
            z.breakdownCurrent = 5.0e-3;
            z.breakdownEmission = 1.5;
            return z;
        };

        Circuit c;
        const auto z51 = zener130(5.1);
        const auto z91 = zener130(9.1);
        const auto silicon = Circuit::DiodeModel::d1n4148();

        c.addResistor("in", "a1", 4700.0);
        c.addCapacitor("a1", "m1", 1.0e-6);
        c.addIdealOpAmp("gnd", "m1", "o1");
        c.addDiode("z1", "m1", z51);
        c.addDiode("z1", "o1", z91);
        c.addDiode("s1", "o1", silicon);
        c.addResistor("t1", "s1", 10000.0);
        c.addResistor("t1", "m1", 10000.0);
        c.addCapacitor("t1", "gnd", 22.0e-6);
        c.addResistor("g1", "o1", 4000.0);
        c.addResistor("o1", "m1", 96000.0);

        c.addResistor("a2", "g1", 10000.0);
        c.addCapacitor("m2", "a2", 1.0e-6);
        c.addIdealOpAmp("gnd", "m2", "out");
        c.addDiode("z2", "m2", z51);
        c.addDiode("z2", "out", z91);
        c.addDiode("s2", "out", silicon);
        c.addResistor("t2", "m2", 10000.0);
        c.addResistor("s2", "t2", 10000.0);
        c.addCapacitor("t2", "gnd", 22.0e-6);
        c.addResistor("out", "m2", 100000.0);
        c.addResistor("out", "gnd", 47000.0);

        c.setInputNode("in");
        c.setOutputNode("out");
        c.prepare(sampleRate);
        return c;
    }
}

TEST_CASE("Newton stops on the circuit's equations, not on a small step", "[circuit][solver]")
{
    // Newton used to stop when its last step was small. Its step is the residual
    // over I + K di/dv, and behind the megohms at an ideal op-amp's input that is a
    // million: a step inside tolerance left the equations out by 6 V, so the node
    // voltages written back sat volts from the ports Newton solved. The Zeners'
    // stored charge, read from those nodes, came out at 3e26 A and the next sample
    // read 1e38 V -- at 4x drive here, 71263 of 144000 samples failed.
    for (const double drive : {1.0, 4.0, 16.0})
    {
        auto stages = makeZenerClippedStages();
        float peak = 0.0f;

        for (int n = 0; n < static_cast<int>(sampleRate * 3.0); ++n)
            peak = std::max(peak, std::abs(stages.process(static_cast<float>(drive * pluckedNotes(n)))));

        INFO("drive " << drive);
        CHECK(stages.getNonConvergenceCount() == 0);
        // The 9.1 V Zener and a forward drop: what the clip should be.
        CHECK(peak < 11.0f);
        CHECK(peak > 9.0f);
    }
}

TEST_CASE("A sample that does not converge is held, not written back", "[circuit][solver]")
{
    // An op-amp astable: the comparator's flip is a fold that continuation cannot
    // walk across, so Newton fails at every edge -- a problem of its own. What it had
    // when it gave up used to be written back into the nodes and the capacitor --
    // 180 V out of a part on +/-15 V. Held, the output repeats the last sample that
    // converged and never leaves the rails. Not asked to oscillate: it does not,
    // yet, and that is the fold's problem, not the hold's.
    Circuit astable;
    astable.addOpAmp("U1", "p", "n", "out", Circuit::OpAmpModel::tl072().withRails(15, -15));
    astable.addResistor("out", "p", 10000.0);
    astable.addResistor("p", "gnd", 10000.0);
    astable.addResistor("out", "n", 10000.0);
    astable.addCapacitor("n", "gnd", 100.0e-9);
    astable.addResistor("in", "p", 1.0e6);
    astable.setInputNode("in");
    astable.setOutputNode("out");
    astable.prepare(sampleRate);

    RealtimeGuard guard;
    float peak = 0.0f;
    bool finite = true;
    long long iterations = 0;

    for (int n = 0; n < static_cast<int>(sampleRate); ++n)
    {
        const float out = astable.process(n < 10 ? 1.0f : 0.0f);
        finite = finite && std::isfinite(out);
        peak = std::max(peak, std::abs(out));
        iterations += astable.getLastIterationCount();
    }

    CHECK(guard.allocations() == 0);
    CHECK(astable.getNonConvergenceCount() > 0); // the hold was exercised
    CHECK(finite);
    CHECK(peak <= 15.0f);

    // What a run of held samples costs. Spending the whole continuation budget on each
    // was about 990 iterations a sample -- 3.9 s per second of audio in Release, an
    // overrun in any host. Continuation is retried only every heldRetryInterval held
    // samples in a row now, which averages about 55.
    const double perSample = static_cast<double>(iterations) / sampleRate;
    INFO(perSample << " iterations a sample");
    CHECK(perSample < 100.0);
}

TEST_CASE("SCRATCH GE resistance-coupled table", "[.][ge]")
{
    // Candidate models, confirmed through the DK engine (the scratch fitter only solves
    // the load line).
    struct Candidate { const char* name; CircuitComponents::TriodeModel model; };
    std::vector<Candidate> candidates;
    candidates.push_back({"JJ", CircuitComponents::TriodeModel::ecc83()});
    candidates.push_back({"GE", CircuitComponents::TriodeModel::ecc83ge()});

    if (const char* env = std::getenv("CELINE_TRIODE_FIT"))
    {
        auto m = CircuitComponents::TriodeModel::ecc83();
        if (std::sscanf(env, "%lf,%lf,%lf,%lf,%lf", &m.mu, &m.ex, &m.kg1, &m.kp, &m.kvb) == 5)
            candidates.push_back({"candidate", m});
        else
            FAIL("CELINE_TRIODE_FIT must be mu,ex,kg1,kp,kvb");
    }

    printf("\n  GE ET-T509B resistance-coupled amplifier, 12AX7 -- gain at 2 V RMS out\n");
    printf("  %5s %5s %6s %6s | %6s", "Ebb", "Rp", "Rs", "Rk", "GE");
    for (const auto& c : candidates) printf(" %10s %8s", c.name, "error");
    printf("\n");

    std::vector<double> sumsq(candidates.size(), 0.0);
    int n = 0;
    for (const auto& r : geRows)
    {
        printf("  %5.0f %5.2f %6.2f %6.0f | %6d", r.ebb, r.rp, r.rs, r.rk, r.gain);
        for (size_t i = 0; i < candidates.size(); ++i)
        {
            const double got = geGain(r, candidates[i].model);
            const double err = 100.0 * (got / r.gain - 1.0);
            sumsq[i] += err * err;
            printf(" %10.1f %+7.1f%%", got, err);
        }
        printf("\n");
        ++n;
    }
    printf("\n  rms error across %d points:", n);
    for (size_t i = 0; i < candidates.size(); ++i)
        printf("   %s %.1f%%", candidates[i].name, std::sqrt(sumsq[i] / n));
    printf("\n\n");
}

TEST_CASE("SCRATCH GE bias diagnostics", "[.][gebias]")
{
    auto model = CircuitComponents::TriodeModel::ecc83();
    printf("\n  Operating point Celine settles on, and small-signal gain\n");
    printf("  %5s %5s %6s %6s | %7s %7s %8s | %7s %7s %7s\n",
           "Ebb","Rp","Rs","Rk","Va","Vk","Ia(mA)","gm","ra(k)","A_ss");
    for (const auto& r : geRows)
    {
        auto c = makeGeStage(r, model);
        c->prepare(96000.0);
        const double va = c->getNodeVoltage("plate"), vk = c->getNodeVoltage("cathode");
        const double ia = (r.ebb - va) / (r.rp * 1e6);

        // Small-signal gain: a tiny sine.
        c->setOutputOffsetToOperatingPoint();
        const double a = geOutputRms(*c, 1.0e-4) / (1.0e-4 / std::numbers::sqrt2);

        // The model's own gm and ra at that bias.
        CircuitComponents::Triode t{}; t.model = model;
        CircuitComponents::deriveConstants(t);
        CircuitComponents::DeviceLinearisation o{};
        double v[2] = {-(vk - 0.0) , va - vk};
        linearise(t, v, o);
        printf("  %5.0f %5.2f %6.2f %6.0f | %7.1f %7.3f %8.3f | %7.2f %7.1f %7.1f\n",
               r.ebb, r.rp, r.rs, r.rk, va, vk, ia*1e3,
               o.jacobian[2]*1e3, 1.0/o.jacobian[3]/1e3, a);
    }
    printf("\n");
}

TEST_CASE("A circuit with no reactive parts is exactly its resistive divider", "[circuit][solver]")
{
    // The degenerate term list: one input coupling and nothing else. If the
    // per-sample solve were ever left with no terms at all this would read
    // zero, and a sheet made of resistors would be silent.
    Circuit circuit;
    circuit.addResistor("in", "mid", 10000.0);
    circuit.addResistor("mid", "gnd", 10000.0);
    circuit.setInputNode("in");
    circuit.setOutputNode("mid");
    circuit.prepare(sampleRate);

    for (float v : {0.0f, 0.25f, 1.0f, -2.0f, 7.5f})
        CHECK(circuit.process(v) == Catch::Approx(v * 0.5f).margin(1.0e-6f));
}

TEST_CASE("A settled sample does not remember how the circuit got there", "[circuit][solver]")
{
    // Newton is stopped by a residual test, not by landing exactly on the root,
    // so every sample is a point *near* the solution, and the next sample
    // starts from it. Such an error could in principle accumulate rather than
    // decay, and a circuit whose answer depended on how long it had been
    // running would be wrong in a way no single-sample test could see. Nothing
    // in the suite held that down directly.
    //
    // The measurement: drive a hard, nonlinear preamp to a constant input from
    // two different histories and check that it ends in the same place. History
    // A is fresh from prepare(); history B has just played a loud passage and
    // is sitting on a different set of capacitor voltages and device memories.
    // Once the same DC input has been held long enough, the state a sample
    // depends on has to be the same, and the outputs have to meet.
    //
    // What this does *not* do, measured rather than assumed: it does not catch a
    // weakened convergence test. Replacing the residual test in newtonOnPorts()
    // with nothing at all -- leaving only "the step was small" -- still passes
    // this test, because the circuit's own DC feedback repairs the per-sample
    // error within a few samples and the fixed point comes out the same. That
    // weakening *is* caught, by "Newton stops on the circuit's equations, not on
    // a small step" (the Zener-clipped stages), which then fails. So this holds
    // history-independence, which is the property that makes the loop's
    // three-iteration structure safe; it is not a second guard on the exit test,
    // and it should not be read as one.
    //
    // Held DC is also the case that converges hardest: every port sits still,
    // so the limiter has nothing to damp and the residual test has to do the
    // whole job on its own.
    auto render = [](bool loudPassageFirst)
    {
        auto preamp = Circuits::makeThreeStagePreamp();
        preamp.circuit.prepare(sampleRate);

        if (loudPassageFirst)
        {
            const double step = 2.0 * std::numbers::pi * 220.0 / sampleRate;
            for (int i = 0; i < 8000; ++i)
                preamp.circuit.process(0.9f * static_cast<float>(std::sin(step * i)));
        }

        std::vector<float> settled;

        for (int i = 0; i < 40000; ++i)
        {
            const float out = preamp.circuit.process(0.2f);

            // Keep the tail only: the first samples are still settling through
            // the coupling and cathode capacitors, which is a real difference
            // and not one the solver is being asked about.
            if (i >= 39000)
                settled.push_back(out);
        }

        return settled;
    };

    const auto fromSilence = render(false);
    const auto fromAPassage = render(true);

    REQUIRE(fromSilence.size() == fromAPassage.size());

    float worst = 0.0f;
    for (size_t i = 0; i < fromSilence.size(); ++i)
        worst = std::max(worst, std::abs(fromSilence[i] - fromAPassage[i]));

    // Both ends are the same fixed point of the same equations, so the
    // difference is whatever the solver's tolerance leaves behind on a node of
    // a few hundred volts. Measured: 5.9e-06 V, which is the residual test's
    // 1e-5 V showing through and nothing else -- incomplete settling through a
    // cathode capacitor would be millivolts, three orders above this. The bound
    // is ten times what was measured, so it holds the property rather than the
    // arithmetic.
    INFO("worst settled difference: " << worst);
    CHECK(worst < 1.0e-4f);
}

TEST_CASE("The precomputed right-hand side matches the one full Newton builds", "[circuit][solver]")
{
    // The per-sample right-hand side is solved as a weighted sum of columns
    // precomputed at rebuildLinearSystem() -- but only on the DK and purely
    // linear paths. Full Newton with ports still builds the vector itself
    // (buildRightHandSide()) and solves it, so a circuit with one port, forced
    // down each path, compares the two statements of the right-hand side.
    // A passive sheet cannot do that: with no ports both strategies take the
    // same precomputed path.
    //
    // Every kind of term is here: the input coupling, capacitors, an inductor,
    // and a supply with an AC part (the only term whose coefficient moves on
    // its own). The diode is reverse-biased throughout, so Newton lands on the
    // same root to far below its tolerance either way, and what is left to
    // differ is the right-hand side. A knob move halfway exercises the rebuild.
    auto renderWith = [](Circuit::SolverStrategy strategy)
    {
        Circuit circuit;
        circuit.addResistor("in", "a", 10000.0);
        circuit.addCapacitor("a", "gnd", 47.0e-9);
        circuit.addInductor("a", "b", 0.1);
        const auto load = circuit.addResistor("b", "out", 1000.0);
        circuit.addCapacitor("out", "gnd", 10.0e-9);
        circuit.addAcVoltageSource("sup", "gnd", 2.0, 120.0, 5.0);
        circuit.addResistor("sup", "b", 22000.0);
        circuit.addResistor("out", "gnd", 47000.0);
        circuit.addDiode("gnd", "out");
        circuit.setInputNode("in");
        circuit.setOutputNode("out");
        circuit.setSolverStrategy(strategy);
        circuit.prepare(sampleRate);

        std::vector<float> out;
        const double step = 2.0 * std::numbers::pi * 440.0 / sampleRate;

        for (int i = 0; i < 9600; ++i)
        {
            if (i == 4800)
                circuit.setResistance(load, 2200.0);

            out.push_back(circuit.process(0.5f * static_cast<float>(std::sin(step * i))));
        }

        return std::pair{out, circuit.getNonConvergenceCount()};
    };

    const auto [byDiscreteK, heldDk] = renderWith(Circuit::SolverStrategy::DiscreteK);
    const auto [byFullNewton, heldFull] = renderWith(Circuit::SolverStrategy::FullNewton);

    REQUIRE(heldDk == 0);
    REQUIRE(heldFull == 0);

    float worst = 0.0f;
    float peak = 0.0f;
    for (size_t i = 0; i < byDiscreteK.size(); ++i)
    {
        worst = std::max(worst, std::abs(byDiscreteK[i] - byFullNewton[i]));
        peak = std::max(peak, std::abs(byFullNewton[i]));
    }

    INFO("worst difference " << worst << " V on a peak of " << peak << " V");
    CHECK(peak > 1.0f);
    CHECK(worst < 1.0e-6f);
}

TEST_CASE("A model swapped mid-run is not met with a linearisation of the old one", "[circuit]")
{
    // setDiodeModel() changes what a diode's linearise() returns without touching the
    // linear system, so it must forget the linearisation the last sample ended on itself.
    // Held to a circuit that never reuses one, to the bit, across the swap.
    const auto germanium = Circuit::DiodeModel::germanium();
    auto leakier = germanium;
    leakier.saturationCurrent *= 10.0;

    struct Clipper
    {
        std::unique_ptr<Circuit> circuit;
        Circuit::ComponentId diode = -1;
    };

    const auto make = [&germanium](bool reuse)
    {
        Clipper c{std::make_unique<Circuit>()};
        c.circuit->addResistor("in", "out", 1300.0);
        c.circuit->addCapacitor("out", "gnd", 10.0e-9);
        c.diode = c.circuit->addDiode("out", "gnd", germanium, 1);
        c.circuit->addDiode("gnd", "out", germanium, 1);
        c.circuit->setInputNode("in");
        c.circuit->setOutputNode("out");
        c.circuit->setSolverStrategy(Circuit::SolverStrategy::DiscreteK);
        c.circuit->prepare(48000.0);
        c.circuit->setLinearisationCache(reuse);
        return c;
    };

    auto cached = make(true);
    auto fresh = make(false);
    int different = 0;

    for (int i = 0; i < 4800; ++i)
    {
        if (i == 2400)
        {
            cached.circuit->setDiodeModel(cached.diode, leakier, 1);
            fresh.circuit->setDiodeModel(fresh.diode, leakier, 1);
        }

        const auto x = static_cast<float>(std::sin(juce::MathConstants<double>::twoPi * 440.0 * i / 48000.0));
        const float a = cached.circuit->process(x);
        const float b = fresh.circuit->process(x);
        different += std::memcmp(&a, &b, sizeof a) != 0 ? 1 : 0;
    }

    CHECK(different == 0);
}

TEST_CASE("The Newton elimination is the same whichever way it keeps its pivots", "[circuit][solver]")
{
    // factoriseAndSolve() keeps 1/U(k,k) on the matrix's own diagonal, which is what lets
    // the small sizes take the unrolled eliminate<N>(); stored apart they take the general
    // one. The arithmetic is the same either way, so where the build keeps floating-point
    // operations as written (Debug) the answers are the same to the bit. Release is built
    // with /fp:fast or -Ofast, which may fold x * (1/p) into x / p in one instantiation and
    // not the other, so there they need only agree to rounding.
#if defined(_M_FP_FAST) || defined(__FAST_MATH__)
    constexpr bool strictFloatingPoint = false;
#else
    constexpr bool strictFloatingPoint = true;
#endif

    juce::Random random(41);

    for (int n = 1; n <= 12; ++n)
        for (int trial = 0; trial < 50; ++trial)
        {
            std::vector<double> a(static_cast<size_t>(n * n)), rhs(static_cast<size_t>(n));

            for (auto& x : a)
                x = random.nextDouble() * 2.0 - 1.0;

            for (auto& x : rhs)
                x = random.nextDouble() * 2.0 - 1.0;

            auto aApart = a, rhsApart = rhs, aOnDiagonal = a, rhsOnDiagonal = rhs;
            std::vector<double> inverses(static_cast<size_t>(n));

            INFO("n = " << n << ", trial " << trial);
            REQUIRE(CelineEngine::DenseSolver::eliminateAndSolve(aApart.data(), rhsApart.data(), n, inverses.data()));
            REQUIRE(CelineEngine::DenseSolver::eliminateAndSolve(aOnDiagonal.data(), rhsOnDiagonal.data(), n));

            for (size_t i = 0; i < rhs.size(); ++i)
            {
                const double apart = rhsApart[i];
                const double onDiagonal = rhsOnDiagonal[i];

                if constexpr (strictFloatingPoint)
                    CHECK(std::memcmp(&apart, &onDiagonal, sizeof apart) == 0);
                else
                    CHECK(std::abs(apart - onDiagonal) <= 1.0e-9 * std::max(1.0, std::abs(apart)));
            }
        }
}

TEST_CASE("Non-finite input does not wipe the DC operating point", "[circuit][safety]")
{
    // Release is built with fast math (on Windows; on macOS and Linux a trailing -O3
    // currently turns it off), under which std::isfinite folds to true and a NaN or
    // infinity literal is something the compiler may assume never happens. So the
    // inputs are made at run time from their bit patterns, through a volatile the
    // optimiser cannot see into, and every check uses the engine's own test
    // (Components/Finite.h): written with std::isfinite, this case passed under fast
    // math with the guard compiled out.
    using CircuitComponents::Finite::isFinite;

    const auto floatFromBits = [](std::uint32_t pattern)
    {
        volatile std::uint32_t bits = pattern;
        return std::bit_cast<float>(static_cast<std::uint32_t>(bits));
    };

    const float quietNaN = floatFromBits(0x7fc00000u);
    const float positiveInfinity = floatFromBits(0x7f800000u);
    const float negativeInfinity = floatFromBits(0xff800000u);
    REQUIRE(! isFinite(quietNaN));
    REQUIRE(! isFinite(positiveInfinity));
    REQUIRE(! isFinite(negativeInfinity));

    auto booster = Circuits::makeTransistorBooster();
    booster.prepare(sampleRate);
    booster.setOutputOffsetToOperatingPoint();

    // Feed a NaN and both infinities; the output must remain finite and the
    // collector bias intact.
    const double biasBefore = booster.getNodeVoltage("collector");
    REQUIRE(biasBefore > 1.0);

    for (const float bad : { quietNaN, positiveInfinity, negativeInfinity })
    {
        const float out = booster.process(bad);
        CHECK(isFinite(out));
    }

    const double biasAfter = booster.getNodeVoltage("collector");
    REQUIRE(isFinite(biasAfter));
    CHECK(std::abs(biasAfter - biasBefore) < 0.05);

    // And it goes on running: the ordinary signal after them comes out finite.
    for (int i = 0; i < 64; ++i)
        CHECK(isFinite(booster.process(0.1f * std::sin(0.05f * static_cast<float>(i)))));

    // The booster alone cannot tell whether the input guard works: a NaN keeps its
    // Newton loop from converging, so the engine holds the sample before the NaN
    // reaches any state. A linear circuit has no Newton loop to hold anything, and a
    // NaN through it would sit in the capacitor for the rest of the session.
    Circuit lowPass;
    lowPass.addResistor("in", "out", 10000.0);
    lowPass.addCapacitor("out", "gnd", 1.0e-6);
    lowPass.setInputNode("in");
    lowPass.setOutputNode("out");
    lowPass.prepare(sampleRate);

    for (const float bad : { quietNaN, positiveInfinity, negativeInfinity })
    {
        const float out = lowPass.process(bad);
        CHECK(isFinite(out));
    }

    float settled = 0.0f;

    for (int i = 0; i < static_cast<int>(sampleRate); ++i)
        settled = lowPass.process(0.5f);

    REQUIRE(isFinite(settled));
    CHECK(settled == Catch::Approx(0.5f).margin(1.0e-3));
}

TEST_CASE("resetToOperatingPoint restores resting bias without allocating", "[circuit][realtime]")
{
    auto booster = Circuits::makeTransistorBooster();
    booster.prepare(sampleRate);

    const double restingCollector = booster.getNodeVoltage("collector");

    // Drive the circuit hard so reactive state moves away from rest.
    for (int i = 0; i < 256; ++i)
        booster.process(1.5f);

    RealtimeGuard guard;
    booster.resetToOperatingPoint();

    CHECK(guard.allocations() == 0);
    CHECK(booster.getNodeVoltage("collector") == Catch::Approx(restingCollector).margin(1.0e-12));
}

TEST_CASE("Per-circuit FastMath does not clobber the global flag", "[circuit]")
{
    CircuitComponents::FastMath::setEnabled(false);

    auto a = makeClipperWithDiode(Circuit::DiodeModel::silicon(), 1, 1);
    auto b = makeClipperWithDiode(Circuit::DiodeModel::silicon(), 1, 1);
    a.setFastMath(true);
    b.setFastMath(false);

    a.prepare(sampleRate);
    b.prepare(sampleRate);

    CHECK_FALSE(CircuitComponents::FastMath::isEnabled());

    for (int i = 0; i < 64; ++i)
    {
        const float in = 0.5f * std::sin(0.1f * static_cast<float>(i));
        CHECK(std::abs(a.process(in) - b.process(in)) < 1.0e-5f);
    }

    CHECK_FALSE(CircuitComponents::FastMath::isEnabled());
}
