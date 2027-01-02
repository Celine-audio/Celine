#include "helpers/test_helpers.h"

#include <Schematic/ExampleSchematics.h>
#include <interchange/KiCadFootprints.h>
#include <interchange/KiCadSchematic.h>
#include <interchange/SExpression.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <map>
#include <set>

// The KiCad export, held to KiCad itself: every sheet is written as a project, kicad-cli
// reads it back as a netlist, and that netlist must join exactly the pins Céline joins, on
// footprints that exist and have a pad for every pin. Without KiCad installed (KICAD_CLI
// names kicad-cli, KICAD_FOOTPRINTS the footprint folder) only the file's own checks run.

using namespace SchematicModel;
using namespace Interchange;

namespace
{
    juce::File kicadCli()
    {
        if (const auto env = juce::SystemStats::getEnvironmentVariable("KICAD_CLI", {}); env.isNotEmpty())
            return juce::File(env);

        for (const auto* path : {"/Applications/KiCad/KiCad.app/Contents/MacOS/kicad-cli", "/usr/bin/kicad-cli",
                                 "/usr/local/bin/kicad-cli", "C:\\Program Files\\KiCad\\9.0\\bin\\kicad-cli.exe"})
            if (juce::File(path).existsAsFile())
                return juce::File(path);

        return {};
    }

    juce::File footprintFolder()
    {
        if (const auto env = juce::SystemStats::getEnvironmentVariable("KICAD_FOOTPRINTS", {}); env.isNotEmpty())
            return juce::File(env);

        for (const auto* path : {"/Applications/KiCad/KiCad.app/Contents/SharedSupport/footprints", "/usr/share/kicad/footprints"})
            if (juce::File(path).isDirectory())
                return juce::File(path);

        return {};
    }

    /** A footprint's pad names, or nothing if the library has no such footprint. Céline's own
        are read from Céline, KiCad's from KiCad's library. */
    std::optional<std::set<juce::String>> padsOf(const juce::String& id)
    {
        auto text = celineFootprint(id);

        if (text.isEmpty())
        {
            const auto file = footprintFolder()
                                  .getChildFile(id.upToFirstOccurrenceOf(":", false, false) + ".pretty")
                                  .getChildFile(id.fromFirstOccurrenceOf(":", false, false) + ".kicad_mod");

            if (! file.existsAsFile())
                return std::nullopt;

            text = file.loadFileAsString();
        }

        std::set<juce::String> pads;

        for (int at = text.indexOf("(pad \""); at >= 0; at = text.indexOf(at + 1, "(pad \""))
            pads.insert(text.substring(at + 6).upToFirstOccurrenceOf("\"", false, false));

        return pads;
    }

    juce::String run(const juce::StringArray& command, int& exitCode)
    {
        juce::ChildProcess process;

        if (! process.start(command, juce::ChildProcess::wantStdOut | juce::ChildProcess::wantStdErr))
        {
            exitCode = -1;
            return {};
        }

        const auto output = process.readAllProcessOutput();
        process.waitForProcessToFinish(60000);
        exitCode = (int) process.getExitCode();
        return output;
    }

    struct Netlist
    {
        std::map<juce::String, juce::String> footprintOf;              // reference -> footprint
        std::map<std::pair<juce::String, juce::String>, juce::String> netOf; // (reference, pin) -> net
    };

    /** Exports the sheet, has kicad-cli read it back, and checks KiCad's own ERC. */
    std::optional<Netlist> exportAndRead(const Schematic& sheet, const juce::String& name, Interchange::KiCadProject& project,
                                         bool requireCleanErc = true)
    {
        project = Interchange::toKiCadProject(sheet, name);

        const auto cli = kicadCli();
        if (! cli.existsAsFile())
            return std::nullopt;

        const auto folder = juce::File::createTempFile("kicad-export");
        folder.createDirectory();
        juce::StringArray ignored;
        REQUIRE(Interchange::writeKiCadProject(sheet, folder, name, ignored).wasOk());
        const auto schematic = folder.getChildFile(name + ".kicad_sch");

        // Céline's own footprints must load in KiCad.
        if (const auto library = folder.getChildFile(Interchange::celineFootprintLibrary + ".pretty"); library.isDirectory())
        {
            int code = 0;
            const auto log = run({cli.getFullPathName(), "fp", "export", "svg", "-o", folder.getChildFile("svg").getFullPathName(),
                                  library.getFullPathName()},
                                 code);
            INFO(log);
            CHECK(code == 0);
            CHECK(folder.getChildFile("fp-lib-table").loadFileAsString().contains("${KIPRJMOD}/Celine.pretty"));
        }

        const auto xml = folder.getChildFile("netlist.xml");
        int code = 0;
        const auto log = run({cli.getFullPathName(), "sch", "export", "netlist", "--format", "kicadxml", "-o", xml.getFullPathName(),
                              schematic.getFullPathName()},
                             code);
        INFO(log);
        REQUIRE(code == 0);

        // ERC: no errors (warnings are KiCad's style advice).
        const auto report = folder.getChildFile("erc.rpt");
        const auto ercLog = run({cli.getFullPathName(), "sch", "erc", "--severity-error", "--exit-code-violations", "-o",
                                 report.getFullPathName(), schematic.getFullPathName()},
                                code);
        INFO(name << ": " << report.loadFileAsString());
        if (requireCleanErc)
            CHECK(code == 0);

        Netlist netlist;
        const auto doc = juce::XmlDocument::parse(xml);
        REQUIRE(doc != nullptr);

        if (const auto* components = doc->getChildByName("components"))
            for (const auto* comp : components->getChildIterator())
                netlist.footprintOf[comp->getStringAttribute("ref")] = comp->getChildElementAllSubText("footprint", {});

        if (const auto* nets = doc->getChildByName("nets"))
            for (const auto* net : nets->getChildIterator())
                for (const auto* node : net->getChildIterator())
                    netlist.netOf[{node->getStringAttribute("ref"), node->getStringAttribute("pin")}] = net->getStringAttribute("name");

        // KICAD_KEEP names a folder to keep each export in, to open it in KiCad.
        if (const auto keep = juce::SystemStats::getEnvironmentVariable("KICAD_KEEP", {}); keep.isNotEmpty())
            folder.copyDirectoryTo(juce::File(keep).getChildFile(name));

        folder.deleteRecursively();
        return netlist;
    }

    /** KiCad must join exactly the pins Céline joins, on footprints with a pad for each. */
    void checkAgainstCeline(const Schematic& sheet, const juce::String& name, bool requireCleanErc = true)
    {
        Interchange::KiCadProject project;
        const auto netlist = exportAndRead(sheet, name, project, requireCleanErc);

        INFO(name);
        CHECK(project.schematic.startsWith("(kicad_sch"));
        CHECK(Interchange::SExpr::parse(project.schematic).has_value());

        if (! netlist)
            return;

        const auto nets = sheet.extractNets();
        std::map<juce::String, std::set<juce::String>> kicadOfCeline;
        std::map<juce::String, std::set<juce::String>> celineOfKicad;

        for (const auto& pin : project.pins)
        {
            const auto celine = nets.netNames[(size_t) nets.netOfPin[(size_t) pin.element][(size_t) pin.pin]];
            const auto it = netlist->netOf.find({pin.reference, pin.number});
            INFO(pin.reference << "." << pin.number << " for element " << pin.element << " pin " << pin.pin);
            REQUIRE(it != netlist->netOf.end());

            kicadOfCeline[celine].insert(it->second);
            celineOfKicad[it->second].insert(celine);

            if (celine == "gnd")
                CHECK(it->second == "GND");
        }

        for (const auto& [celine, kicad] : kicadOfCeline)
        {
            juce::StringArray names;
            for (const auto& k : kicad)
                names.add(k);

            INFO("Céline net " << celine << " became " << kicad.size() << " KiCad nets: " << names.joinIntoString(", "));
            CHECK(kicad.size() == 1);
        }

        // A supply is one net per voltage: two ideal 9 V sources on ground are one +9V rail
        // on a board, however many nets they drive on the sheet.
        for (const auto& [kicad, celine] : celineOfKicad)
        {
            const auto bare = kicad.fromLastOccurrenceOf("/", false, false);
            const bool supply = bare == "GND" || ((bare.startsWith("+") || bare.startsWith("-")) && bare.endsWith("V"));

            INFO("KiCad net " << kicad << " joins " << celine.size() << " Céline nets");
            CHECK((celine.size() == 1 || supply));
        }

        // Every part with a footprint on one KiCad has, with a pad for every pin it uses (the
        // parts of no pedal board have none: "The footprints are a pedal board's").
        if (footprintFolder().isDirectory())
            for (const auto& [key, net] : netlist->netOf)
            {
                const auto& [reference, pin] = key;
                const auto found = netlist->footprintOf.find(reference);
                const auto footprint = found != netlist->footprintOf.end() ? found->second : juce::String();
                INFO(reference << " pin " << pin << " on " << footprint);

                if (footprint.isEmpty())
                    continue;

                const auto pads = padsOf(footprint);
                REQUIRE(pads.has_value());
                CHECK(pads->count(pin) == 1);
            }
    }

    Element& add(Schematic& sheet, ElementType type, int x, int y, int orientation = 0, bool mirrored = false)
    {
        auto& e = *sheet.findElement(sheet.addElement(type, x, y));
        e.orientation = orientation;
        e.mirrored = mirrored;
        e.value = getElementInfo(type).valueLabel[0] != 0 ? 1000.0 : 0.0;
        if (type == ElementType::Capacitor)
            e.value = 1.0e-7;
        if (type == ElementType::OpAmp || type == ElementType::PowerAmp)
            e.value = 9.0, e.valueB = 0.0;
        if (type == ElementType::Transformer || type == ElementType::CenterTapTransformer)
            e.value = 20.0, e.valueB = 1.0;
        if (type == ElementType::VoltageSource)
            e.value = 9.0;
        return e;
    }
} // namespace

TEST_CASE("The footprints are a pedal board's", "[kicad]")
{
    // Every part a pedal board holds has a footprint KiCad's library (or Céline's) has: every
    // type, every model, values across the range. Through-hole only.
    for (int t = 0; t < numElementTypes; ++t)
    {
        const auto type = static_cast<ElementType>(t);

        for (int m = 0; m < juce::jmax(1, getModelRecords(type).size()); ++m)
            for (const bool polarised : {false, true})
                for (const double value : {1.0, 1.0e-12, 1.0e-10, 4.7e-8, 2.2e-7, 4.7e-7, 1.0e-6, 2.2e-6, 4.7e-5, 1.0e-4, 2.2e-4, 1.0e-3, 2.2e-3})
                {
                    Element e;
                    e.type = type;
                    e.modelIndex = m;
                    e.polarised = polarised;
                    e.value = value;

                    const auto id = footprintFor(e);
                    const bool notOnAPedalBoard = type == ElementType::Triode || type == ElementType::Pentode || type == ElementType::VacuumDiode
                                                  || type == ElementType::Transformer || type == ElementType::CenterTapTransformer;
                    const bool notAPart = type == ElementType::Ground || type == ElementType::VoltageSource || type == ElementType::Node
                                          || type == ElementType::Text || type == ElementType::Rectangle;

                    INFO(getElementInfo(type).name << " " << m << " " << value << ": " << id);
                    CHECK(id.isEmpty() == (notOnAPedalBoard || notAPart));
                    CHECK(! id.containsIgnoreCase("SMD"));

                    if (id.isNotEmpty() && footprintFolder().isDirectory())
                        CHECK(padsOf(id).has_value());
                }
    }

    // The rules: pots by their three pins, op-amps socketed, film capacitors at 5 mm, a
    // pedal's electrolytics, parts lying on the board, transistors as packaged.
    Element pot;
    pot.type = ElementType::Potentiometer;
    CHECK(*padsOf(footprintFor(pot)) == std::set<juce::String> {"1", "2", "3"});
    CHECK(*padsOf(dualPotFootprint()) == std::set<juce::String> {"1", "2", "3", "4", "5", "6"});

    Element opAmp;
    opAmp.type = ElementType::OpAmp;
    CHECK(footprintFor(opAmp) == "Package_DIP:DIP-8_W7.62mm_Socket");

    Element film;
    film.type = ElementType::Capacitor;
    for (const double value : {1.0e-9, 1.0e-7, 2.2e-7, 4.7e-7, 1.0e-6, 2.2e-6})
    {
        film.value = value;
        CHECK(footprintFor(film).contains("_P5.00mm"));
    }
    film.value = 1.0e-7; // Musikding's MKT 100 nF: 7.2 x 2.5 mm
    CHECK(footprintFor(film) == "Capacitor_THT:C_Rect_L7.2mm_W2.5mm_P5.00mm_FKS2_FKP2_MKS2_MKP2");

    Element electrolytic;
    electrolytic.type = ElementType::Capacitor;
    electrolytic.polarised = true;
    electrolytic.value = 4.7e-5; // Musikding's 47 uF/35 V: 5 mm across, 2 mm apart
    CHECK(footprintFor(electrolytic) == "Capacitor_THT:CP_Radial_D5.0mm_P2.00mm");
    electrolytic.value = 1.0e-3; // and its 1000 uF/16 V: 10 mm, 5 mm apart
    CHECK(footprintFor(electrolytic) == "Capacitor_THT:CP_Radial_D10.0mm_P5.00mm");

    Element resistor;
    resistor.type = ElementType::Resistor;
    CHECK(footprintFor(resistor).endsWith("_Horizontal"));

    Element bjt;
    bjt.type = ElementType::Transistor;
    bjt.modelIndex = findModelById(ElementType::Transistor, "celine:bjt-2n3904");
    CHECK(footprintFor(bjt) == "Package_TO_SOT_THT:TO-92_Inline");
    CHECK(pinoutFor(bjt) == "EBC");
    bjt.modelIndex = findModelById(ElementType::Transistor, "celine:bjt-bc109c");
    CHECK(footprintFor(bjt) == "Package_TO_SOT_THT:TO-18-3");
    bjt.modelIndex = findModelById(ElementType::Transistor, "celine:bjt-2sc2240gr");
    CHECK(pinoutFor(bjt) == "ECB");

    Element jfet;
    jfet.type = ElementType::Jfet;
    jfet.modelIndex = findModelById(ElementType::Jfet, "celine:jfet-2n5952");
    CHECK(pinoutFor(jfet) == "GSD");

    // Switches and power: pads to solder their wires to.
    for (const auto type : {ElementType::Switch, ElementType::Spdt})
    {
        Element e;
        e.type = type;
        CHECK(footprintFor(e).startsWith("Connector_Wire:"));
    }

    // Jacks: a real 6.35 mm PCB jack, its tip and sleeve the symbol's T and S.
    for (const auto type : {ElementType::Input, ElementType::Output})
    {
        Element e;
        e.type = type;
        CHECK(footprintFor(e) == "Connector_Audio:Jack_6.35mm_Neutrik_NMJ4HCD2_Horizontal");

        if (footprintFolder().isDirectory())
        {
            const auto pads = padsOf(footprintFor(e));
            REQUIRE(pads.has_value());
            CHECK(pads->count("T") == 1);
            CHECK(pads->count("S") == 1);
        }
    }

    if (footprintFolder().isDirectory())
        for (int pins = 2; pins <= 8; ++pins)
            CHECK(padsOf(wirePads(pins)).has_value());
}

TEST_CASE("Every factory example exports to a KiCad netlist that joins what Celine joins", "[kicad]")
{
    const auto names = Examples::getNames();

    for (int i = 0; i < names.size(); ++i)
    {
        Schematic sheet;
        Examples::load(sheet, i);
        checkAgainstCeline(sheet, "example" + juce::String(i));
    }
}

TEST_CASE("Every part exports in every turn and mirror, connected and on its footprint", "[kicad]")
{
    // Each part alone, a wire out of every pin so each pin is its own net.
    for (int t = 0; t < numElementTypes; ++t)
    {
        const auto type = static_cast<ElementType>(t);

        if (type == ElementType::Text || type == ElementType::Rectangle || type == ElementType::Node || type == ElementType::Ground
            || type == ElementType::VoltageSource)
            continue;

        const int models = juce::jmax(1, getModelRecords(type).size());

        for (int m = 0; m < models; ++m)
        {
            Schematic sheet;
            add(sheet, ElementType::Ground, -40, -40);

            for (int o = 0; o < 8; ++o)
            {
                auto& e = add(sheet, type, (o % 4) * 30, (o / 4) * 30 + m * 0, o % 4, o >= 4);
                e.modelIndex = m;

                if (type == ElementType::Spdt)
                    e.switchAction = static_cast<SwitchAction>(o % 3);

                const auto copy = e;
                for (int p = 0; p < copy.getPinCount(); ++p)
                {
                    const auto pin = copy.getPinPosition(p);
                    const auto out = pin - juce::Point<int>(copy.x, copy.y);
                    const juce::Point<int> step {juce::jlimit(-1, 1, out.x), out.x == 0 ? juce::jlimit(-1, 1, out.y) : 0};
                    sheet.addWire(pin, pin + step * 3);
                }
            }

            // Every pin is left open here, which KiCad's ERC rightly reports.
            checkAgainstCeline(sheet, juce::String(getElementInfo(type).name).removeCharacters(" ()") + juce::String(m), false);
        }
    }
}

TEST_CASE("Ganged parts, dual packages, supplies and the power connector", "[kicad]")
{
    Schematic sheet;
    add(sheet, ElementType::Ground, 0, 40);

    // Two pots on one shaft, two switches on one lever.
    for (int k = 0; k < 2; ++k)
    {
        add(sheet, ElementType::Potentiometer, k * 12, 0).label = "Volume";
        auto& s = add(sheet, ElementType::Spdt, k * 12, 12);
        s.label = "Channel";
        s.switchAction = SwitchAction::OnOffOn;
    }

    // Three TL072 halves (one and a half packages), two 12AX7 halves, an LM308, a 9 V and a
    // 300 V supply.
    for (int k = 0; k < 3; ++k)
        add(sheet, ElementType::OpAmp, 40 + 14 * k, 0);

    auto& lm308 = add(sheet, ElementType::OpAmp, 40, 14);
    lm308.modelIndex = findModelById(ElementType::OpAmp, "celine:opamp-lm308");

    add(sheet, ElementType::Triode, 40, 30);
    add(sheet, ElementType::Triode, 52, 30);

    auto& supply = add(sheet, ElementType::VoltageSource, 80, 30);
    supply.value = 300.0;
    add(sheet, ElementType::Ground, 80, 34);

    Interchange::KiCadProject project;
    const auto netlist = exportAndRead(sheet, "ganged", project, false); // its pins are left open

    CHECK(project.schematic.contains("Device:R_Potentiometer_Dual_Separate"));
    CHECK(project.schematic.contains("Switch:SW_DPDT_x2"));
    CHECK(project.schematic.contains(dualPotFootprint()));
    CHECK(project.footprints.count("Potentiometer_16mm_Dual_PinsOnly_P5.00mm.kicad_mod") == 1);
    CHECK(project.schematic.contains("\"30pF\""));
    CHECK(project.schematic.contains("\"HTR_A\""));
    CHECK(project.schematic.contains("power:+300V"));

    if (! netlist)
        return;

    // Two packages of TL072 for three halves, one 12AX7 for two, one dual pot.
    CHECK(netlist->footprintOf.count("U1") == 1);
    std::set<juce::String> references;
    for (const auto& [reference, footprint] : netlist->footprintOf)
        references.insert(reference);

    int opAmps = 0, valves = 0, pots = 0;
    for (const auto& r : references)
    {
        opAmps += r.startsWith("U");
        valves += r.startsWith("V");
        pots += r.startsWith("RV");
    }

    CHECK(opAmps == 3); // two TL072 and the LM308
    CHECK(valves == 1);
    CHECK(pots == 1);

    // The op-amps and the valve heaters reach the power connector.
    bool nineVolts = false, heater = false;
    for (const auto& [key, net] : netlist->netOf)
    {
        nineVolts |= net == "/+9V" || net == "+9V";
        heater |= net.endsWith("HTR_A");
    }

    CHECK(nineVolts);
    CHECK(heater);
}

TEST_CASE("An EF86 exports on its own pins, its screen earthed", "[kicad]")
{
    // Plate, screen, grid, cathode, in Celine's order; the sheets' base connections.
    for (const auto* id : {"celine:pentode-ef806s-jj", "celine:pentode-ef86-gec"})
    {
        Schematic sheet;
        add(sheet, ElementType::Ground, -40, -40);
        add(sheet, ElementType::Pentode, 0, 0).modelIndex = findModelById(ElementType::Pentode, id);

        Interchange::KiCadProject project;
        const auto netlist = exportAndRead(sheet, "ef86", project, false); // its pins are left open

        CHECK(project.schematic.contains("\"HTR_A\""));

        if (! netlist)
            continue;

        const auto netOf = [&](const char* pin)
        {
            const auto found = netlist->netOf.find({juce::String("V1"), juce::String(pin)});
            return found == netlist->netOf.end() ? juce::String() : found->second;
        };

        INFO(id);
        CHECK(netOf("2").endsWith("GND"));
        CHECK(netOf("7").endsWith("GND"));
        CHECK(netOf("4").endsWith("HTR_A"));
        CHECK(netOf("5").endsWith("HTR_B"));
        CHECK(netOf("3").isNotEmpty());
        CHECK(netOf("8") == netOf("3")); // the suppressor on the cathode
    }
}

TEST_CASE("A 6FQ7 and a 6CG7 export on 6.3 V pins 4 and 5, with 6CG7 pin 9 earthed", "[kicad]")
{
    const int fq7Index = findModelById(ElementType::Triode, "celine:triode-6fq7-ge");
    const int cg7Index = findModelById(ElementType::Triode, "celine:triode-6cg7-ge");
    REQUIRE(fq7Index >= 0);
    REQUIRE(cg7Index >= 0);

    // Helper: wire one grounded-cathode triode stage so every pin is cleanly connected for ERC.
    const auto addWiredTriode = [&](Schematic& sheet, int cx, int cy, int modelIndex)
    {
        auto& v = add(sheet, ElementType::Triode, cx, cy);
        v.modelIndex = modelIndex;
        const auto plate = v.getPinPosition(0);   // (cx, cy - 3)
        const auto grid = v.getPinPosition(1);    // (cx - 3, cy)
        const auto cathode = v.getPinPosition(2); // (cx, cy + 3)

        auto& rp = add(sheet, ElementType::Resistor, plate.x, plate.y - 2);
        rp.value = 100000.0;
        const auto rpTop = rp.getPinPosition(0);

        auto& sup = add(sheet, ElementType::VoltageSource, plate.x + 6, plate.y - 6);
        sup.value = 250.0;
        const auto supPlus = sup.getPinPosition(0);
        const auto supMinus = sup.getPinPosition(1);
        // Connect supply top (+250 V) to plate resistor top and supply bottom to GND.
        sheet.addWire(rpTop, {rpTop.x, supPlus.y});
        sheet.addWire({rpTop.x, supPlus.y}, supPlus);
        add(sheet, ElementType::Ground, supMinus.x, supMinus.y + 2);

        auto& rg = add(sheet, ElementType::Resistor, grid.x - 2, grid.y + 2);
        rg.value = 1000000.0;
        const auto rgTop = rg.getPinPosition(0);
        const auto rgBot = rg.getPinPosition(1);
        sheet.addWire(grid, rgTop);
        add(sheet, ElementType::Ground, rgBot.x, rgBot.y + 2);

        auto& rk = add(sheet, ElementType::Resistor, cathode.x, cathode.y + 2);
        rk.value = 2700.0;
        const auto rkBot = rk.getPinPosition(1);
        add(sheet, ElementType::Ground, rkBot.x, rkBot.y + 2);
    };

    SECTION("Two 6FQ7 halves pack into one bottle with 4/5 heater and pin 9 omitted (NC)")
    {
        Schematic sheet;
        addWiredTriode(sheet, 10, 20, fq7Index);
        addWiredTriode(sheet, 30, 20, fq7Index);

        Interchange::KiCadProject project;
        const auto netlist = exportAndRead(sheet, "6fq7_dual", project, true);

        CHECK(project.schematic.contains("Celine:6FQ7"));
        CHECK(project.schematic.contains("\"HTR_A\""));
        CHECK(project.schematic.contains("\"HTR_B\""));

        if (! netlist)
            return;

        // Only one valve bottle (V1) for the two halves.
        CHECK(netlist->footprintOf.count("V1") == 1);
        CHECK(netlist->footprintOf.count("V2") == 0);

        const auto netOf = [&](const char* pin)
        {
            const auto found = netlist->netOf.find({juce::String("V1"), juce::String(pin)});
            return found == netlist->netOf.end() ? juce::String() : found->second;
        };

        // Heater across pins 4 and 5 alone (NOT strapped together like a 12AX7).
        CHECK(netOf("4").endsWith("HTR_A"));
        CHECK(netOf("5").endsWith("HTR_B"));
        CHECK(netOf("4") != netOf("5"));

        // EIA 9LP: pin 9 is NC on GE's 6FQ7 and omitted from the symbol.
        CHECK(netOf("9").isEmpty());

        // Both triode sections present on pins 1-2-3 and 6-7-8.
        for (const char* pin : {"1", "2", "3", "6", "7", "8"})
            CHECK(netOf(pin).isNotEmpty());
    }

    SECTION("Two 6CG7 halves pack into one bottle with 4/5 heater and pin 9 internal shield grounded")
    {
        Schematic sheet;
        addWiredTriode(sheet, 10, 20, cg7Index);
        addWiredTriode(sheet, 30, 20, cg7Index);

        Interchange::KiCadProject project;
        const auto netlist = exportAndRead(sheet, "6cg7_dual", project, true);

        CHECK(project.schematic.contains("Celine:6CG7"));

        if (! netlist)
            return;

        CHECK(netlist->footprintOf.count("V1") == 1);
        CHECK(netlist->footprintOf.count("V2") == 0);

        const auto netOf = [&](const char* pin)
        {
            const auto found = netlist->netOf.find({juce::String("V1"), juce::String(pin)});
            return found == netlist->netOf.end() ? juce::String() : found->second;
        };

        CHECK(netOf("4").endsWith("HTR_A"));
        CHECK(netOf("5").endsWith("HTR_B"));
        CHECK(netOf("4") != netOf("5"));
        CHECK(netOf("9") == "GND");

        for (const char* pin : {"1", "2", "3", "6", "7", "8"})
            CHECK(netOf(pin).isNotEmpty());
    }

    SECTION("Single 6CG7 half marks spare section NC while keeping heater 4/5 and pin 9 grounded")
    {
        Schematic sheet;
        addWiredTriode(sheet, 10, 20, cg7Index);

        Interchange::KiCadProject project;
        const auto netlist = exportAndRead(sheet, "6cg7_single", project, true);

        if (! netlist)
            return;

        const auto netOf = [&](const char* pin)
        {
            const auto found = netlist->netOf.find({juce::String("V1"), juce::String(pin)});
            return found == netlist->netOf.end() ? juce::String() : found->second;
        };

        CHECK(netOf("4").endsWith("HTR_A"));
        CHECK(netOf("5").endsWith("HTR_B"));
        CHECK(netOf("9") == "GND");
        CHECK(netOf("1").isNotEmpty());
        CHECK(netOf("2").isNotEmpty());
        CHECK(netOf("3").isNotEmpty());
        // Spare half pins 6, 7, 8 are NC (unconnected).
        CHECK(netOf("6").startsWith("unconnected-"));
        CHECK(netOf("7").startsWith("unconnected-"));
        CHECK(netOf("8").startsWith("unconnected-"));
    }

    SECTION("12AX7, 6FQ7 and 6CG7 on the same sheet keep their own heater and pin 9 wiring")
    {
        const int ax7Index = findModelById(ElementType::Triode, "celine:triode-12ax7-jj");
        REQUIRE(ax7Index >= 0);

        Schematic sheet;
        addWiredTriode(sheet, 10, 20, ax7Index); // V1 (leftmost)
        addWiredTriode(sheet, 30, 20, fq7Index); // V2
        addWiredTriode(sheet, 50, 20, cg7Index); // V3

        Interchange::KiCadProject project;
        const auto netlist = exportAndRead(sheet, "triode_pinouts", project, true);

        CHECK(project.schematic.contains("Celine:12AX7"));
        CHECK(project.schematic.contains("Celine:6FQ7"));
        CHECK(project.schematic.contains("Celine:6CG7"));

        if (! netlist)
            return;

        const auto netOf = [&](const char* ref, const char* pin)
        {
            const auto found = netlist->netOf.find({juce::String(ref), juce::String(pin)});
            return found == netlist->netOf.end() ? juce::String() : found->second;
        };

        // V1 (12AX7): 6.3 V centre-tapped (4+5 on HTR_B, 9 on HTR_A).
        CHECK(netOf("V1", "4").endsWith("HTR_B"));
        CHECK(netOf("V1", "5").endsWith("HTR_B"));
        CHECK(netOf("V1", "9").endsWith("HTR_A"));

        // V2 (6FQ7): 6.3 V across 4-5, pin 9 NC omitted.
        CHECK(netOf("V2", "4").endsWith("HTR_A"));
        CHECK(netOf("V2", "5").endsWith("HTR_B"));
        CHECK(netOf("V2", "9").isEmpty());

        // V3 (6CG7): 6.3 V across 4-5, pin 9 internal shield on GND.
        CHECK(netOf("V3", "4").endsWith("HTR_A"));
        CHECK(netOf("V3", "5").endsWith("HTR_B"));
        CHECK(netOf("V3", "9") == "GND");
    }
}

TEST_CASE("Real sheets export cleanly", "[kicad][.sheets]")
{
    // KICAD_SHEETS names a folder of .celsch files to put through the same checks.
    const auto folder = juce::File(juce::SystemStats::getEnvironmentVariable("KICAD_SHEETS", {}));

    if (! folder.isDirectory())
        SKIP("KICAD_SHEETS is not set");

    for (const auto& file : folder.findChildFiles(juce::File::findFiles, true, "*.celsch"))
    {
        const auto xml = juce::XmlDocument::parse(file);
        if (xml == nullptr)
            continue;

        const auto document = juce::ValueTree::fromXml(*xml);
        const auto tree = document.getChildWithName("SCHEMATIC");

        Schematic sheet;
        sheet.restoreFromValueTree(tree.isValid() ? tree : document);
        checkAgainstCeline(sheet, file.getFileNameWithoutExtension().retainCharacters("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-"));
    }
}

TEST_CASE("SExpr::parse rejects excessive nesting and leading top-level atoms", "[kicad]")
{
    CHECK_FALSE(Interchange::SExpr::parse("stray (a b)").has_value());
    CHECK_FALSE(Interchange::SExpr::parse("\"stray\" (a b)").has_value());

    const juce::String deep = juce::String::repeatedString("(", 300) + juce::String::repeatedString(")", 300);
    CHECK_FALSE(Interchange::SExpr::parse(deep).has_value());

    const auto ok = Interchange::SExpr::parse("(kicad_sch (version 20231120))");
    REQUIRE(ok.has_value());
    CHECK(ok->head() == "kicad_sch");

    // numberAt returns fallback on non-numeric tokens rather than silently returning 0.
    const auto mixed = Interchange::SExpr::parse("(item foo 42.5)");
    REQUIRE(mixed.has_value());
    CHECK(mixed->numberAt(1, -7.5) == Catch::Approx(-7.5));
    CHECK(mixed->numberAt(2, -7.5) == Catch::Approx(42.5));
}

TEST_CASE("writeKiCadProject rejects invalid names without overwriting fallback files and rolls back on failure", "[kicad]")
{
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory)
                            .getChildFile("celine-kicad-safe-" + juce::Uuid().toString());
    REQUIRE(folder.createDirectory());

    Schematic sheet;
    Examples::load(sheet, 0);

    // 1. Invalid / unsanitisable project names must fail instead of falling back to "schematic".
    const auto sentinel = folder.getChildFile("schematic.kicad_sch");
    REQUIRE(sentinel.replaceWithText("DO_NOT_OVERWRITE"));

    for (const auto* badName : {"", "   ", "...", "..", ".", "a/b", "a:b", " leading"})
    {
        INFO("badName: " << badName);
        juce::StringArray warnings;
        const auto res = Interchange::writeKiCadProject(sheet, folder, badName, warnings);
        CHECK(res.failed());
        CHECK(sentinel.loadFileAsString() == "DO_NOT_OVERWRITE");
    }

    // 2. If writing the .kicad_pro file is blocked (e.g., destination is a directory),
    //    existing .kicad_sch must remain untouched and no partial project may be created.
    const auto existingSch = folder.getChildFile("demo.kicad_sch");
    REQUIRE(existingSch.replaceWithText("OLD_SCHEMATIC"));
    const auto blockedPro = folder.getChildFile("demo.kicad_pro");
    REQUIRE(blockedPro.createDirectory());

    {
        juce::StringArray warnings;
        const auto res = Interchange::writeKiCadProject(sheet, folder, "demo", warnings);
        CHECK(res.failed());
        CHECK(existingSch.loadFileAsString() == "OLD_SCHEMATIC");
        CHECK_FALSE(folder.getChildFile("fp-lib-table").exists());
    }

    // 3. If a brand-new export fails because Celine.pretty is blocked by a regular file,
    //    neither fresh.kicad_sch nor fresh.kicad_pro may be left behind.
    const auto prettyBlocker = folder.getChildFile(juce::String(Interchange::celineFootprintLibrary) + ".pretty");
    REQUIRE(prettyBlocker.replaceWithText("NOT_A_DIRECTORY"));
    {
        juce::StringArray warnings;
        const auto res = Interchange::writeKiCadProject(sheet, folder, "fresh", warnings);
        CHECK(res.failed());
        CHECK_FALSE(folder.getChildFile("fresh.kicad_sch").exists());
        CHECK_FALSE(folder.getChildFile("fresh.kicad_pro").exists());
    }

    folder.deleteRecursively();
}
