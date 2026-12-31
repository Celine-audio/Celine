#!/usr/bin/env python3
"""Turns a circuit read off a schematic (image or PDF) into a Céline sheet (.celsch), and tests it.

    celine_import.py view   schematic.pdf       pictures to read it from; --page N for close-ups
    celine_import.py parts                      what Céline can model, from Element.h
    celine_import.py check  circuit.json        read-back and electrical checks only
    celine_import.py draw   circuit.json        check, lay out, route, write the .celsch
    celine_import.py bench  sheet.celsch        run it on Céline's engine (builds the bench once)
    celine_import.py run    circuit.json        draw, then bench, then set a safe output level

README.md describes the circuit.json format and how to fill it in from an image.
Standard library only, but for `view`, which keeps pypdfium2 and Pillow in Builds/. Exit code 1 when something must be fixed.
"""
import argparse
import heapq
import json
import math
import os
import re
import statistics
import subprocess
import sys
import xml.etree.ElementTree as ET
from collections import defaultdict
from pathlib import Path

HERE = Path(__file__).absolute().parent
REPO = HERE.parent.parent


class Problems:
    def __init__(self):
        self.errors, self.warnings, self.notes = [], [], []

    def error(self, text):
        self.errors.append(text)

    def warn(self, text):
        self.warnings.append(text)

    def note(self, text):
        self.notes.append(text)

    def show(self):
        for kind, items in (("ERROR", self.errors), ("WARNING", self.warnings), ("note", self.notes)):
            for text in items:
                print(f"{kind}: {text}")


# ---------------------------------------------------------------------------------------
# Céline's part table, read from its source so it can never be out of date here.

def load_table():
    source = (REPO / "source/Schematic/Element.h").read_text(encoding="utf-8")
    source = re.sub(r"/\*.*?\*/", "", source, flags=re.S)
    source = re.sub(r"//[^\n]*", "", source)
    names = re.findall(r"\b([A-Z]\w+)\s*,", re.search(r"enum class ElementType\s*\{(.*?)\};", source, re.S)[1])
    body = re.search(r"table\[numElementTypes\]\s*=\s*\{(.*?)\n        \};", source, re.S)[1]
    row = re.compile(r'\{\s*"([^"]*)"\s*,\s*(\d+)\s*,\s*\{((?:\{[^}]*\}\s*,?\s*)*)\}\s*,\s*((?:"[^"]*"|[^{}"])*)\}')
    table = {}
    rows = row.findall(body)
    count = int(re.search(r"numElementTypes = (\d+)", source)[1])
    if len(rows) != count or len(names) != count:
        sys.exit(f"Element.h's part table has changed shape (read {len(rows)} rows, {len(names)} types, "
                 f"expected {count}). load_table() in {__file__} needs updating.")
    for index, (type_name, (_, pins, offsets, rest)) in enumerate(zip(names, rows)):
        models = []
        # Adjacent literals are one string; the model list is the one holding ids.
        strings = re.findall(r'"([^"]*)"', re.sub(r'"\s*"(?=celine:)', "", rest))
        for record in next((s for s in strings if s.startswith("celine:")), "").split(";"):
            if record:
                fields = (record.split("|") + ["", "", ""])[:4]
                models.append(dict(zip(("id", "name", "about", "group"), fields)))
        table[type_name] = {
            "index": index, "models": models,
            "pins": [tuple(map(int, p)) for p in re.findall(r"\{\s*(-?\d+)\s*,\s*(-?\d+)\s*\}", offsets)][:int(pins)],
        }
    return table


# circuit.json type -> (Element.h type, pin names in Element.h's pin order, value unit)
KINDS = {
    "resistor": ("Resistor", ("1", "2"), "ohm"),
    "capacitor": ("Capacitor", ("1", "2"), "F"),
    "inductor": ("Inductor", ("1", "2"), "H"),
    "pot": ("Potentiometer", ("cw", "w", "ccw"), "ohm"),
    "switch": ("Switch", ("1", "2"), None),
    "spdt": ("Spdt", ("com", "a", "b"), None),
    "sp3t": ("Spdt", ("com", "a", "b", "c"), None),
    "6way": ("Spdt", ("com", "1", "2", "3", "4", "5", "6"), None),
    "vsource": ("VoltageSource", ("+", "-"), "V"),
    "isource": ("CurrentSource", ("+", "-"), "A"),
    "lfo": ("LfoSource", ("+", "-"), "V"),
    "diode": ("Diode", ("a", "k"), None),
    "bjt": ("Transistor", ("b", "c", "e"), None),
    "jfet": ("Jfet", ("d", "g", "s"), None),
    "mosfet": ("Mosfet", ("d", "g", "s"), None),
    "opamp": ("OpAmp", ("in+", "in-", "out"), None),
    "lm386": ("PowerAmp", ("in+", "in-", "out", "1", "8"), None),
    "triode": ("Triode", ("p", "g", "k"), None),
    "pentode": ("Pentode", ("p", "g2", "g1", "k"), None),
    "rectifier": ("VacuumDiode", ("p", "k"), None),
    "transformer": ("Transformer", ("p1", "p2", "s1", "s2"), None),
    "transformer_ct": ("CenterTapTransformer", ("p1", "p2", "s1", "ct", "s2"), None),
    "input": ("Input", ("1",), None),
    "output": ("Output", ("1",), None),
    "probe": ("Probe", ("1",), None),
}
# Element.h's SwitchAction -> (throws, positions).
SWITCH_SHAPES = {"0": (2, 2), "1": (2, 3), "2": (3, 3), "3": (6, 6)}
SYMMETRIC = {"resistor", "capacitor", "inductor", "switch"}
TAPERS = {"B": 0, "A": 1, "C": 2, "5A": 3, "10A": 4, "15A": 5, "20A": 6, "30A": 7}

# The same part under another number: (kind, printed) -> Céline's name.
SAME = {
    "diode": {"1N914A": "1N914", "1N914B": "1N914", "1N34": "1N34A",
              **{f"1N400{n}": "1N4001" for n in range(2, 8)}},
    "bjt": {"BC109": "BC109C", "BC547C": "BC109C", "BC548C": "BC109C", "BC549C": "BC109C", "BC550C": "BC109C",
            "BC108C": "BC109C", "BC547A": "BC108A", "BC548A": "BC108A",
            "BC547B": "BC108B", "BC548B": "BC108B", "BC549B": "BC108B", "BC550B": "BC108B", "BC109B": "BC108B",
            "2N2222": "2N2222A", "PN2222A": "2N2222A"},
    "mosfet": {"BS170": "2N7000"},
    "opamp": {"TL071": "TL071/TL072", "TL072": "TL071/TL072", "TL074": "TL071/TL072", "4558": "JRC4558",
              "RC4558": "JRC4558", "NJM4558": "JRC4558", "JRC4558D": "JRC4558", "UA741": "LM741", "741": "LM741",
              "LM308N": "LM308", "NE5532P": "NE5532"},
    "lm386": {"LM386N": "LM386"},
    "triode": {"12AX7": "12AX7 JJ", "12AX7A": "12AX7 JJ", "ECC83": "12AX7 JJ", "7025": "12AX7 JJ",
               "12AT7": "12AT7 JJ", "ECC81": "12AT7 JJ", "12AY7": "12AY7 JJ", "6072": "12AY7 JJ",
               "12AU7": "12AU7 JJ", "ECC82": "12AU7 JJ"},
    "pentode": {"EL34": "EL34 JJ", "6CA7": "EL34 JJ", "6L6": "6L6GC JJ", "6L6GC": "6L6GC JJ", "5881": "6L6GC JJ",
                "EL84": "EL84 JJ", "6BQ5": "EL84 JJ", "KT66": "KT66 JJ", "KT77": "KT77 JJ", "6V6": "6V6S JJ",
                "6V6GT": "6V6S JJ", "KT88": "KT88 JJ", "6550": "KT88 JJ", "EF86": "EF86 GEC", "6267": "EF86 GEC"},
    "rectifier": {"GZ34": "GZ34 JJ", "5AR4": "GZ34 JJ", "5U4": "5U4GB JJ", "5U4GB": "5U4GB JJ",
                  "5Y3": "5Y3GT JJ", "5Y3GT": "5Y3GT JJ"},
}
# Listed above because they share a slot, but not electrically identical: say so.
APPROXIMATE = {"BC109", "7025", "6072", "5881", "6CA7", "6L6", "6550", "2N2222", "6V6GT", "TL074"}


def flat(text):
    return re.sub(r"[\s\-_]", "", str(text)).upper()


def find_model(table, kind, printed):
    models = table[KINDS[kind][0]]["models"]
    wanted = flat(printed)
    for model in models:
        if wanted in (flat(model["name"]), flat(model["id"])):
            return model
    target = next((v for k, v in SAME.get(kind, {}).items() if flat(k) == wanted), None)
    return next((m for m in models if m["name"] == target), None)


# ---------------------------------------------------------------------------------------
# Values

PREFIX = {"p": 1e-12, "n": 1e-9, "u": 1e-6, "m": 1e-3, "": 1.0, "k": 1e3, "K": 1e3, "M": 1e6}


def parse_value(text, unit):
    """'4k7', '47n', '0.022uF', '1M', '250pF' -> a number, or ValueError saying what is unclear."""
    if isinstance(text, (int, float)) and not isinstance(text, bool):
        if unit in ("F", "H"):
            raise ValueError(f"{text} has no unit; write it as '22n' or '0.022uF'")
        return float(text)
    s = str(text).strip().replace("µ", "u").replace("μ", "u").replace("Ω", "").replace("\u2126", "").replace(",", ".").replace(" ", "")
    if unit == "F":
        s = re.sub(r"(?i)(mmfd|mmf|uuf)$", "pF", s)
        s = re.sub(r"(?i)mfd$", "uF", s)
        s = re.sub(r"(?i)f$", "", s).replace("U", "u").replace("N", "n").replace("P", "p")
    elif unit == "H":
        s = re.sub(r"(?i)h$", "", s)
    elif unit in ("V", "A"):
        s = re.sub(unit + "$", "", s, flags=re.I)
    else:
        s = re.sub(r"(?i)(ohms?|r)$", "", s)
        s = re.sub(r"(?i)meg$", "M", s)
        s = re.sub(r"(?i)^(\d+)r(\d+)$", r"\1.\2", s)
    match = re.fullmatch(r"([+-]?\d*\.?\d+|[+-]?\d+\.)([pnumkKM]?)(\d*)", s)
    if not match or (match[3] and ("." in match[1] or not match[2])):
        raise ValueError(f"cannot read '{text}'")
    number, prefix, tail = match.groups()
    if unit == "F" and prefix == "":
        raise ValueError(f"'{text}' has no unit; '.022' on an old drawing is microfarads, so write '0.022uF'")
    if unit == "F" and prefix in "mkKM":
        raise ValueError(f"'{text}': milli, kilo and mega are not capacitor units; an old 'MFD' is 'uF'")
    if unit == "ohm" and prefix in ("m", "u", "n", "p"):
        raise ValueError(f"'{text}' is not a resistance; megohms take a capital M")
    return float(number + ("." + tail if tail else "")) * PREFIX[prefix]


E24 = {10, 11, 12, 13, 15, 16, 18, 20, 22, 24, 27, 30, 33, 36, 39, 43, 47, 51, 56, 62, 68, 75, 82, 91}
E96 = {round(100 * 10 ** (i / 96)) for i in range(96)}
OLD = {25, 40, 50, 80, 60}  # old capacitors, wirewounds and pots


def is_standard(value):
    mantissa = value / 10 ** math.floor(math.log10(value) + 1e-12)
    return any(abs(mantissa * 10 - e) < 0.02 for e in E24 | OLD) or any(abs(mantissa * 100 - e) < 0.02 for e in E96)


# ---------------------------------------------------------------------------------------
# Reading and checking circuit.json

GROUND = "gnd"


def read_circuit(path, table, problems):
    spec = json.loads(Path(path).read_text(encoding="utf-8"))
    side_by_side(spec.get("parts", []))
    parts, seen = [], set()

    for raw in spec.get("parts", []):
        ref, kind = str(raw.get("ref", "")).strip(), raw.get("type")
        if not ref or ref in seen:
            problems.error(f"part ref '{ref}' is missing or used twice")
            continue
        seen.add(ref)
        if kind not in KINDS:
            problems.error(f"{ref}: type '{kind}' is not one of {', '.join(KINDS)}")
            continue

        type_name, pin_names, unit = KINDS[kind]
        pins = {str(k).lower(): str(v).strip() for k, v in raw.get("pins", {}).items()}
        if kind == "capacitor" and raw.get("polarised") and set(pins) == {"+", "-"}:
            pins = {"1": pins["+"], "2": pins["-"]}
        elif kind == "capacitor" and raw.get("polarised"):
            problems.error(f"{ref}: a polarised capacitor's pins are '+' and '-'")
            continue
        if kind == "lm386":
            pins = {**{"1": f"{ref}_open1", "8": f"{ref}_open8"}, **pins}
        if set(pins) != set(pin_names) or not all(pins.values()):
            problems.error(f"{ref}: pins should be {', '.join(pin_names)}; got {', '.join(pins) or 'none'}")
            continue

        nets = [GROUND if pins[p].lower() in ("gnd", "ground", "0") else pins[p] for p in pin_names]
        part = {"ref": ref, "kind": kind, "type": type_name, "pin_names": pin_names, "nets": nets, "value": 0.0,
                "valueB": None, "model": None, "attrs": {}, "raw": raw, "at": raw.get("at"),
                "label": str(raw.get("label", ref if kind not in ("input", "output") else ""))}
        try:
            fill_values(part, raw, unit, table, problems)
        except (ValueError, TypeError) as e:
            problems.error(f"{ref}: {e}")
        if raw.get("uncertain"):
            problems.warn(f"{ref}: marked uncertain: {raw['uncertain']}")
        parts.append(part)

    used = {net for part in parts for net in part["nets"]}
    for net, volts in spec.get("supplies", {}).items():
        if net not in used:
            problems.note(f"supply {net} is not drawn: no pin is on it (Céline's op-amps carry their own supplies)")
            continue
        ref = f"V({net})"
        value = parse_value(volts, "V")
        nets = [net, GROUND] if value >= 0 else [GROUND, net]
        if value == 0:
            problems.error(f"supply {net} is 0 V")
        parts.append({"ref": ref, "kind": "vsource", "type": "VoltageSource", "pin_names": ("+", "-"), "nets": nets,
                      "value": abs(value), "valueB": None, "model": None, "attrs": {}, "raw": {}, "at": None,
                      "label": net})
    return spec, parts


def side_by_side(raw_parts):
    """Parts read from several pages: each page is laid to the right of the one before."""
    pages = defaultdict(list)
    for raw in raw_parts:
        if raw.get("at"):
            pages[int(raw.get("page", 1))].append(raw)
    start = None
    for page in sorted(pages):
        left = min(raw["at"][0] for raw in pages[page])
        shift = 0 if start is None else start - left
        for raw in pages[page]:
            raw["at"] = [raw["at"][0] + shift, raw["at"][1]]
        start = max(raw["at"][0] for raw in pages[page]) + 120


def check_text_layer(path, spec, parts, problems):
    """A PDF drawn by a program prints its values and refs as text: hold the reading to it."""
    files = spec.get("text_layer", [])
    words = []
    for entry in files if isinstance(files, list) else [files]:
        entry = {"file": entry} if isinstance(entry, str) else entry
        x0, y0, x1, y1 = entry.get("area", (-math.inf, -math.inf, math.inf, math.inf))
        source = Path(path).parent / entry["file"]
        if not source.is_file():
            problems.error(f"\"text_layer\" names a missing file: {source}")
            continue
        words += [w[0].strip("(),;:") for w in json.loads(source.read_text(encoding="utf-8"))["words"]
                  if x0 <= w[1] <= x1 and y0 <= w[2] <= y1]
    if not words:
        if files and not problems.errors:
            problems.note("the PDF has no text layer, so nothing could be checked against it")
        return
    whole = " ".join(words)
    printed = {flat(w) for w in words}
    numbers = defaultdict(set)
    for unit in ("ohm", "F", "H"):
        for word in words + [a + b for a, b in zip(words, words[1:])]:
            try:
                numbers[unit].add(f"{parse_value(word, unit):.4g}")
            except ValueError:
                pass
    drawn = [p for p in parts if not p["ref"].startswith("V(") and p["kind"] not in ("input", "output", "probe")]
    doubts = []
    for part in drawn:
        unit = KINDS[part["kind"]][2]
        value, model = part["raw"].get("value"), part["raw"].get("model")
        if unit in numbers and f"{part['value']:.4g}" not in numbers[unit] and flat(value) not in printed:
            doubts.append(f"{part['ref']}: {value} is not among the values in the PDF's text. Check it.")
        elif not unit and model and flat(model) not in flat(whole):
            doubts.append(f"{part['ref']}: {model} is not in the PDF's text. Check it.")
    # A scanned drawing on a page with typed captions has text, but not the drawing's.
    if len(doubts) > 0.6 * len(drawn):
        problems.note("the PDF's text does not cover the drawing (it is probably a picture), so nothing was checked "
                      "against it")
        return
    for doubt in doubts:
        problems.warn(doubt)
    refs = {flat(w) for w in words if re.fullmatch(r"(?:R|C|L|D|Q|TR|VR|RV|U|IC)\d{1,4}[A-Z]?", w)}
    # U1 stands for its halves U1A and U1B, and the other way round.
    known = {flat(p["ref"]) for p in drawn} | {flat(p["label"]) for p in drawn}
    known |= {re.sub(r"(?<=\d)[A-Z]$", "", k) for k in known}
    left_out = {flat(r) for r in spec.get("left_out", [])}
    missing = sorted((r for r in refs if r not in known and re.sub(r"(?<=\d)[A-Z]$", "", r) not in known
                      and r not in left_out), key=lambda r: (re.sub(r"\d.*", "", r), int(re.search(r"\d+", r)[0])))
    if missing:
        problems.warn(f"in the PDF's text but not in \"parts\": {', '.join(missing)}. Add them, or list the ones "
                      "meant to be absent in \"left_out\".")


def fill_values(part, raw, unit, table, problems):
    kind, ref = part["kind"], part["ref"]
    if unit:
        if "value" not in raw:
            raise ValueError("no value")
        part["value"] = parse_value(raw["value"], unit)
        if part["value"] <= 0:
            raise ValueError("value must be above zero")
        low, high = {"ohm": (1, 25e6), "F": (0.9e-12, 0.011), "H": (1e-6, 1000)}.get(unit, (0, 1e9))
        if not low <= part["value"] <= high:
            problems.warn(f"{ref}: {raw['value']} is an unusual size. Check the prefix.")
        elif unit in ("ohm", "F") and not is_standard(part["value"]):
            problems.warn(f"{ref}: {raw['value']} is not a standard value. Check the digits.")

    if kind == "capacitor":
        part["attrs"]["polarised"] = "1" if raw.get("polarised") else "0"
        if part["value"] >= 1e-6 and "polarised" not in raw:
            problems.warn(f"{ref}: {raw['value']} is usually electrolytic. Say \"polarised\": true or false.")
    elif kind == "pot":
        taper = str(raw.get("taper", "")).upper()
        if taper not in TAPERS:
            raise ValueError(f"taper should be one of {', '.join(TAPERS)} (B linear, A audio, C reverse audio)")
        part["attrs"]["taper"] = str(TAPERS[taper])
        position = float(raw.get("position", 0.5))
        if not 0 <= position <= 1:
            raise ValueError("position runs from 0 to 1")
        part["attrs"]["controlPosition"] = repr(position)
    elif kind == "switch":
        part["attrs"]["closed"] = "1" if raw.get("closed", False) else "0"
    elif kind in ("spdt", "sp3t"):
        action = 2 if kind == "sp3t" else 1 if raw.get("centre_off") else 0
        throw = str(raw.get("throw", "a")).lower()
        places = {0: {"b": 0, "a": 1}, 1: {"b": 0, "off": 1, "a": 2}, 2: {"c": 0, "b": 1, "a": 2}}[action]
        if throw not in places:
            raise ValueError(f"throw should be one of {', '.join(places)}")
        part["attrs"].update(action=str(action), switchPosition=str(places[throw]),
                             closed="1" if throw == "a" else "0")
    elif kind == "6way":
        throw = str(raw.get("throw", "1"))
        if throw not in ("1", "2", "3", "4", "5", "6"):
            raise ValueError("throw should be 1 to 6")
        part["attrs"].update(action="3", switchPosition=str(int(throw) - 1), closed="1" if throw == "1" else "0")
    elif kind == "opamp":
        ideal = flat(raw.get("model", "")) in ("IDEAL", "CELINE:OPAMPIDEAL")
        if not ideal and "v+" not in raw:
            raise ValueError("an op-amp needs its supplies: \"v+\": 9, \"v-\": 0")
        part["value"], part["valueB"] = parse_value(raw.get("v+", 9), "V"), parse_value(raw.get("v-", 0), "V")
        if part["value"] <= 0 or part["valueB"] > 0:
            raise ValueError("v+ must be above ground and v- at or below it")
    elif kind == "lm386":
        part["value"] = parse_value(raw.get("supply", 0), "V")
        raw = {"model": "LM386", **raw}
    elif kind == "lfo":
        part["valueB"] = float(raw["hz"])
        raw = {"model": "Sine", **raw}
    elif kind.startswith("transformer"):
        part["value"], part["valueB"] = float(raw["primary_turns"]), float(raw["secondary_turns"])
        raw = {"model": "Real", **raw}

    models = table[part["type"]]["models"]
    if models:
        printed = raw.get("model")
        if not printed:
            raise ValueError("no model (the part number on the drawing)")
        choice = raw.get("use", printed)
        part["model"] = find_model(table, kind, choice)
        if part["model"] is None:
            raise ValueError(f"Céline has no {choice}. Choose the closest with \"use\": "
                             + "; ".join(f"{m['name']} ({m['about']})" for m in models))
        name = part["model"]["name"]
        if "use" in raw and flat(choice) != flat(printed):
            problems.warn(f"{ref}: {printed} is modelled by a {name}, a substitute chosen by hand")
        elif flat(printed) in {flat(a) for a in APPROXIMATE}:
            problems.warn(f"{ref}: {printed} is modelled by the {name}, close but not identical")
        elif flat(printed) != flat(name):
            problems.note(f"{ref}: {printed} is modelled by the {name}")


def nets_of(parts):
    nets = defaultdict(list)
    for part in parts:
        for pin, net in enumerate(part["nets"]):
            nets[net].append((part, pin))
    return nets


def check_circuit(spec, parts, problems):
    nets = nets_of(parts)
    by_kind = defaultdict(list)
    for part in parts:
        by_kind[part["kind"]].append(part)
    for kind in ("input", "output"):
        if len(by_kind[kind]) != 1:
            problems.error(f"there must be exactly one part of type '{kind}'; there are {len(by_kind[kind])}")
    if GROUND not in nets:
        problems.error("nothing is on net 'gnd'")
    if by_kind["input"] and by_kind["output"]:
        i, o = by_kind["input"][0]["nets"][0], by_kind["output"][0]["nets"][0]
        if i == o or GROUND in (i, o):
            problems.error("the input and output must be on two different nets, neither of them ground")
    folded = defaultdict(set)
    for net in nets:
        folded[net.strip().lower()].add(net)
    for names in folded.values():
        if len(names) > 1:
            problems.error(f"nets {', '.join(sorted(names))} differ only in case; Céline would join them")
    if len(by_kind["probe"]) > 12:
        problems.warn("Céline reads twelve probes at most")

    open_pins = set(spec.get("open_pins", []))
    for net, pins in nets.items():
        if len(pins) == 1:
            part, pin = pins[0]
            name = f"{part['ref']}.{part['pin_names'][pin]}"
            if name not in open_pins and "_open" not in net:
                problems.error(f"net '{net}' has only {name} on it. A wire was missed, or list it in \"open_pins\".")
    for part in parts:
        if len(part["nets"]) > 1 and len(set(part["nets"])) == 1:
            problems.error(f"{part['ref']}: every pin is on net '{part['nets'][0]}'")

    # A node reached only through capacitors, gates, grids or op-amp inputs has no bias.
    joined = defaultdict(set)
    blocks = {"capacitor": (0, 1), "opamp": (0, 1, 2), "lm386": (), "jfet": (1,), "mosfet": (1,),
              "triode": (1,), "pentode": (2,), "probe": (0,)}
    fixed = {GROUND}
    for part in parts:
        if part["kind"] in ("input", "output"):  # an output coupling capacitor often has no load drawn
            fixed.add(part["nets"][0])
            continue
        if part["kind"] in ("opamp", "lm386"):
            fixed.add(part["nets"][2])
            if part["kind"] == "lm386":
                fixed.update(part["nets"])
            continue
        if part["kind"].startswith("transformer"):
            groups = [part["nets"][:2], part["nets"][2:]]
        else:
            groups = [[n for i, n in enumerate(part["nets"]) if i not in blocks.get(part["kind"], ())]]
        for group in groups:
            for a in group:
                joined[a].update(group)
    reached, queue = set(fixed), list(fixed)
    while queue:
        for net in joined[queue.pop()]:
            if net not in reached:
                reached.add(net)
                queue.append(net)
    for net in nets:
        if net not in reached and "_open" not in net and not all(p["kind"] == "probe" for p, _ in nets[net]):
            touching = ", ".join(sorted({p["ref"] for p, _ in nets[net]}))
            problems.warn(f"net '{net}' ({touching}) has no DC path to ground. A resistor may have been missed.")

    check_second_reading(spec, parts, nets, problems)


def check_second_reading(spec, parts, nets, problems):
    """The circuit is read twice, part by part and net by net; the two must agree."""
    second = spec.get("second_reading")
    if not second:
        problems.warn("no \"second_reading\". One pass over an image is not reliable; see README.md.")
        return
    own = [p for p in parts if not p["ref"].startswith("V(")]
    by_ref = {p["ref"]: p for p in own}

    values = second.get("values", {})
    for ref in sorted(set(by_ref) ^ set(values)):
        if ref in values:
            problems.error(f"{ref} is in the second reading but not in \"parts\"")
        elif by_ref[ref]["kind"] not in ("input", "output", "probe"):
            problems.error(f"{ref} is in \"parts\" but not in the second reading's values")
    for ref in set(by_ref) & set(values):
        part, unit = by_ref[ref], KINDS[by_ref[ref]["kind"]][2]
        if unit and part["value"]:
            try:
                same = math.isclose(parse_value(values[ref], unit), part["value"], rel_tol=1e-6)
            except ValueError:
                same = False
            printed = part["raw"].get("value")
        else:
            printed = part["raw"].get("model")
            same = printed is None or flat(printed) == flat(values[ref])
        if not same:
            problems.error(f"{ref} was read as {printed}, then as {values[ref]}. Look at the image again.")

    def token(ref, pin):
        part = by_ref[ref]
        symmetric = part["kind"] in SYMMETRIC and not part["raw"].get("polarised")
        return ref if symmetric or len(part["nets"]) == 1 else f"{ref}.{pin}"

    first = {net: sorted(token(p["ref"], "+-"[i] if p["raw"].get("polarised") else p["pin_names"][i])
                         for p, i in pins if p["ref"] in by_ref) for net, pins in nets.items()}
    again = []
    for group in second.get("nets", []):
        tokens = []
        for item in group:
            ref, _, pin = str(item).partition(".")
            if ref not in by_ref:
                problems.error(f"the second reading's nets name an unknown part '{ref}'")
                continue
            tokens.append(token(ref, pin.lower()))
        again.append(sorted(tokens))
    left = list(again)
    for net, tokens in first.items():
        if len(tokens) < 2 and tokens not in left:
            continue
        if tokens in left:
            left.remove(tokens)
        else:
            closest = max(again, key=lambda g: len(set(g) & set(tokens)), default=[])
            only_first = sorted(set(tokens) - set(closest)) or "nothing"
            only_second = sorted(set(closest) - set(tokens)) or "nothing"
            problems.error(f"net '{net}': the first reading alone has {only_first}, the second alone has {only_second}")
    for tokens in left:
        if tokens not in first.values() and not any(set(tokens) & set(t) for t in first.values()):
            problems.error(f"the second reading has a net the first does not: {tokens}")


# ---------------------------------------------------------------------------------------
# Geometry, as Element::localToSheet has it: mirror, then quarter turns clockwise.

def place_point(x, y, part):
    if part["mirrored"]:
        x = -x
    for _ in range(part["orientation"]):
        x, y = -y, x
    return part["x"] + x, part["y"] + y


def local_pins(part, table):
    if part["type"] == "Spdt":
        throws = SWITCH_SHAPES[part["attrs"].get("action", "0")][0]
        return [(0, 2)] + [(2 * t - (throws - 1), -2) for t in range(throws)]
    return table[part["type"]]["pins"]


def pins_of(part, table):
    return [place_point(x, y, part) for x, y in local_pins(part, table)]


def body_of(part, table):
    """The rectangle no wire may enter: the symbol, less the squares its pins sit on."""
    pins = local_pins(part, table)
    xs, ys = [p[0] for p in pins] + [0], [p[1] for p in pins] + [0]
    if part["type"] in ("Ground", "Input", "Output", "Probe"):
        box = (-1, -1, 1, 1)
    elif part["type"] == "Node":
        body = max(2, round(0.62 * len(part["label"])) + 1)
        box = (1 - body, -1, 1, 1)
    else:
        box = (min(min(xs) + 1, -1), min(min(ys) + 1, -1), max(max(xs) - 1, 1), max(max(ys) - 1, 1))
    corners = [place_point(x, y, part) for x, y in ((box[0], box[1]), (box[2], box[3]))]
    (ax, ay), (bx, by) = corners
    return min(ax, bx), min(ay, by), max(ax, bx), max(ay, by)


def reach_of(part, table):
    """Body and pins together."""
    x0, y0, x1, y1 = body_of(part, table)
    for x, y in pins_of(part, table):
        x0, y0, x1, y1 = min(x0, x), min(y0, y), max(x1, x), max(y1, y)
    return x0, y0, x1, y1


def overlaps(a, b, gap):
    return a[0] - gap <= b[2] and b[0] - gap <= a[2] and a[1] - gap <= b[3] and b[1] - gap <= a[3]


# ---------------------------------------------------------------------------------------
# Placement: the image's own layout, on Céline's grid

def rough_positions(parts, supplies):
    """Centres in arbitrary units. Parts without "at" are laid out by distance from the input."""
    known = [p for p in parts if p["at"]]
    if known and len(known) >= 0.7 * len(parts):
        nearest = [min(math.dist(a["at"], b["at"]) for b in known if b is not a) for a in known]
        unit = max(statistics.median(nearest), 1e-6) if len(known) > 1 else 1.0
        places = {p["ref"]: (p["at"][0] / unit, p["at"][1] / unit) for p in known}
    else:
        nets, depth, front = nets_of(parts), {}, [p for p in parts if p["kind"] == "input"]
        for part in front:
            depth[part["ref"]] = 0
        while front:
            following = []
            for part in front:
                for net in part["nets"]:
                    if net == GROUND or net in supplies:
                        continue
                    for other, _ in nets[net]:
                        if other["ref"] not in depth:
                            depth[other["ref"]] = depth[part["ref"]] + 1
                            following.append(other)
            front = following
        rows, places = defaultdict(int), {}
        for part in parts:
            if part["ref"].startswith("V("):
                continue
            column = depth.get(part["ref"], max(depth.values(), default=0) + 1)
            places[part["ref"]] = (column * 1.3, rows[column] * 1.3)
            rows[column] += 1

    right = max((x for x, _ in places.values()), default=0)
    top = min((y for _, y in places.values()), default=0)
    extra = 0
    for part in parts:
        if part["ref"] in places:
            continue
        neighbours = [places[q["ref"]] for q in parts if q["ref"] in places
                      and set(q["nets"]) & set(part["nets"]) - {GROUND} - set(supplies)]
        if neighbours and not part["ref"].startswith("V("):
            places[part["ref"]] = tuple(statistics.mean(c) for c in zip(*neighbours))
        else:
            extra += 1
            places[part["ref"]] = (right + 1.5 * extra, top + 0.5)
    return places


def place(parts, table, supplies, scale):
    places = rough_positions(parts, supplies)
    for part in parts:
        x, y = places[part["ref"]]
        part.update(x=round(x * scale), y=round(y * scale), orientation=0, mirrored=False)
        if part["type"] == "Output":
            part["orientation"] = 0
    nets = nets_of(parts)

    for sweep in range(3):
        for part in parts:
            if len(part["nets"]) == 1 and part["type"] in ("Input", "Output"):
                continue
            best = None
            for orientation in range(4):
                for mirrored in (False, True):
                    trial = {**part, "orientation": orientation, "mirrored": mirrored}
                    cost = 0.8 * mirrored
                    if part["type"] in ("OpAmp", "PowerAmp", "Triode", "Pentode", "Transistor", "Jfet", "Mosfet",
                                        "Transformer", "CenterTapTransformer"):
                        cost += (orientation % 2) * 14 + (orientation == 2) * 5
                    for pin, (x, y) in enumerate(pins_of(trial, table)):
                        net = part["nets"][pin]
                        if net == GROUND:
                            cost += 0.8 * (part["y"] - y)
                        elif net in supplies:
                            cost += 0.8 * (y - part["y"])
                        else:
                            others = [pins_of(q, table)[i] if sweep else (q["x"], q["y"])
                                      for q, i in nets[net] if q is not part]
                            if others:
                                cost += min(abs(x - ox) + abs(y - oy) for ox, oy in others)
                    if best is None or cost < best[0] - 1e-9:
                        best = (cost, orientation, mirrored)
            part["orientation"], part["mirrored"] = best[1], best[2]

    # Nudge apart, left to right, leaving channels for the wires.
    done = []
    for part in sorted(parts, key=lambda p: (p["x"] + p["y"] * 0.2, p["ref"])):
        home = part["x"], part["y"]
        for dx, dy in spiral(60):
            part["x"], part["y"] = home[0] + dx, home[1] + dy
            box = reach_of(part, table)
            if not any(overlaps(box, reach_of(q, table), 3) for q in done):
                break
        done.append(part)


def spiral(radius):
    points = [(dx, dy) for dx in range(-radius, radius + 1) for dy in range(-radius, radius + 1)]
    return sorted(points, key=lambda p: (abs(p[0]) + abs(p[1]), p))


SPIRAL = spiral(9)


# ---------------------------------------------------------------------------------------
# Routing. In Céline a wire crossing another does not join it, but a wire end or a pin lying
# anywhere on a wire does, so ends, corners and pins keep off every other net's wires.

class Sheet:
    def __init__(self, parts, table):
        self.table, self.parts, self.wires = table, [], []
        self.body, self.pin_net, self.used = set(), {}, {}
        for part in parts:
            self.add(part)

    def add(self, part):
        self.parts.append(part)
        x0, y0, x1, y1 = body_of(part, self.table)
        self.body.update((x, y) for x in range(x0, x1 + 1) for y in range(y0, y1 + 1))
        for point, net in zip(pins_of(part, self.table), part["nets"]):
            self.pin_net[point] = net

    def bounds(self):
        xs = [p[0] for p in self.pin_net]
        ys = [p[1] for p in self.pin_net]
        return min(xs) - 10, min(ys) - 10, max(xs) + 10, max(ys) + 10

    def route(self, net, sources, targets):
        """Cheapest right-angled path from any source to any target, or None."""
        x0, y0, x1, y1 = self.bounds()
        targets = set(targets)
        tx0, tx1 = min(t[0] for t in targets), max(t[0] for t in targets)
        ty0, ty1 = min(t[1] for t in targets), max(t[1] for t in targets)

        def ahead(p):
            return max(tx0 - p[0], 0, p[0] - tx1) + max(ty0 - p[1], 0, p[1] - ty1)

        queue, best, came = [], {}, {}
        for s in sources:
            best[(s, None)] = 0
            heapq.heappush(queue, (ahead(s), 0, s, None))
        while queue:
            _, cost, point, heading = heapq.heappop(queue)
            state = (point, heading)
            if cost > best.get(state, math.inf):
                continue
            here = self.used.get(point)
            crossing = here is not None and here[0] != net
            if point in targets:
                path = [point]
                while state in came:
                    state = came[state]
                    path.append(state[0])
                return path[::-1]
            for step in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                if heading and (step == (-heading[0], -heading[1]) or crossing and step != heading):
                    continue
                q = point[0] + step[0], point[1] + step[1]
                if not (x0 <= q[0] <= x1 and y0 <= q[1] <= y1) or q in self.body:
                    continue
                if q in self.pin_net and self.pin_net[q] != net:
                    continue
                price = 1 + (3 if heading and step != heading else 0)
                there = self.used.get(q)
                if there and there[0] != net:
                    if there[1] != ("v" if step[0] else "h"):
                        continue
                    price += 5
                elif there and there[1] == "x":
                    continue
                for side in ((step[1], step[0]), (-step[1], -step[0])):
                    beside = q[0] + side[0], q[1] + side[1]
                    if beside in self.body or self.pin_net.get(beside, net) != net \
                            or self.used.get(beside, (net,))[0] != net:
                        price += 0.7
                following = (q, step)
                if cost + price < best.get(following, math.inf) - 1e-9:
                    best[following] = cost + price
                    came[following] = state
                    heapq.heappush(queue, (cost + price + ahead(q), cost + price, q, step))
        return None

    def lay(self, net, path):
        if len(path) < 2:
            return
        corners = [path[0]] + [b for a, b, c in zip(path, path[1:], path[2:])
                               if (b[0] - a[0], b[1] - a[1]) != (c[0] - b[0], c[1] - b[1])] + [path[-1]]
        self.wires.extend(zip(corners, corners[1:]))
        for i, point in enumerate(path):
            other = self.used.get(point)
            if other and other[0] != net:
                self.used[point] = (net, "x")
            elif point in corners or other:
                self.used[point] = (net, "x" if other and other[1] == "x" else "n")
            else:
                self.used[point] = (net, "h" if path[i - 1][1] == point[1] else "v")

    def terminal(self, net, pin, kind, label=""):
        """A ground symbol or a named node, on the pin if there is room, else wired to it."""
        owner = next(p for p in self.parts if pin in pins_of(p, self.table))
        outward = pin[0] - owner["x"], pin[1] - owner["y"]
        candidates = []
        for orientation in range(4):
            part = {"type": kind, "kind": kind, "nets": [net], "label": label, "mirrored": False,
                    "orientation": orientation, "x": 0, "y": 0, "ref": "", "value": 0.0, "valueB": None,
                    "model": None, "attrs": {}}
            tip = pins_of(part, self.table)[0]
            away = -tip[0], -tip[1]
            turn = 0 if kind == "Ground" and orientation == 0 else 3 if kind == "Ground" else 0
            if kind == "Node" and orientation == 2:
                turn = 1
            for dx, dy in SPIRAL:
                towards = 0 if away[0] * (outward[0] + dx) + away[1] * (outward[1] + dy) > 0 else 6
                candidates.append((abs(dx) + abs(dy) + (2 if dx or dy else 0) + turn + towards, len(candidates),
                                   {**part, "x": pin[0] + dx - tip[0], "y": pin[1] + dy - tip[1]}))
        candidates.sort(key=lambda c: c[:2])
        boxes = [reach_of(p, self.table) for p in self.parts if p is not owner]
        inner = body_of(owner, self.table)
        for _, _, part in candidates:
            tip, box, reach = pins_of(part, self.table)[0], body_of(part, self.table), reach_of(part, self.table)
            if tip != pin and (tip in self.pin_net or tip in self.used or tip in self.body):
                continue
            if any(overlaps(reach, b, 0) for b in boxes) or overlaps(box, inner, 0):
                continue
            if any((x, y) in self.used or (x, y) in self.pin_net
                   for x in range(box[0], box[2] + 1) for y in range(box[1], box[3] + 1)):
                continue
            added = {(x, y) for x in range(box[0], box[2] + 1) for y in range(box[1], box[3] + 1)}
            fresh = added - self.body
            self.body |= added
            path = [pin] if tip == pin else self.route(net, [pin], [tip])
            self.body -= fresh
            if path:
                self.add(part)
                self.lay(net, path)
                return True
        return False


def draw(parts, table, supplies):
    """Tries looser and looser layouts; keeps the one with the fewest named nodes standing in
    for wires."""
    best = None
    for scale in (8, 10, 12.5, 16):
        trial = [dict(p) for p in parts]
        place(trial, table, supplies, scale)
        sheet, fallbacks = Sheet(trial, table), []
        nets = {net: [pins_of(p, table)[i] for p, i in pins] for net, pins in nets_of(trial).items()}
        ok = True
        # Signal nets first, short ones before long; a pin's way out is worth more than a symbol's.
        def span(net):
            xs, ys = zip(*nets[net])
            return max(xs) - min(xs) + max(ys) - min(ys)

        for net in (GROUND, *supplies):
            for pin in dict.fromkeys(nets.get(net, [])):
                ok = ok and sheet.terminal(net, pin, "Ground" if net == GROUND else "Node", net)
        for net in sorted((n for n in nets if n != GROUND and n not in supplies), key=lambda n: (span(n), n)):
            left = list(dict.fromkeys(nets[net]))
            tree, stranded = [left.pop(0)], []
            while left and ok:
                left.sort(key=lambda p: min(math.dist(p, t) for t in tree))
                path = sheet.route(net, [t for t in tree if sheet.used.get(t, (net, ""))[1] != "x"], left)
                if path is None:
                    stranded, left = left, []
                    break
                sheet.lay(net, path)
                left.remove(path[-1])
                tree.extend(path)
            if stranded:
                fallbacks.append(net)
                for pin in [nets[net][0], *stranded]:
                    ok = ok and sheet.terminal(net, pin, "Node", net)
        if not ok:
            continue
        x0, y0, x1, y1 = sheet.bounds()
        score = len(fallbacks), (x1 - x0) * (y1 - y0)
        if best is None or score < best[0]:
            best = (score, sheet, fallbacks)
        if not fallbacks:
            break
    if best is None:
        sys.exit("ERROR: could not lay the circuit out. Spread the parts' \"at\" positions and try again.")
    return best[1], best[2]


# ---------------------------------------------------------------------------------------
# The .celsch, as Schematic::toValueTree and PluginProcessor::createDocument write it

def write_sheet(path, sheet, parts, table, output_db=0.0):
    document = ET.Element("CELINESCHEMATIC", celineVersion=(REPO / "VERSION").read_text().strip())
    parameters = ET.SubElement(document, "PARAMETERS")
    drawing = ET.SubElement(document, "SCHEMATIC")
    controls = {}
    for number, part in enumerate(sheet.parts, 1):
        attributes = {"id": number, "type": table[part["type"]]["index"], "x": part["x"], "y": part["y"],
                      "orientation": part["orientation"], "mirrored": int(part["mirrored"]),
                      "value": repr(float(part["value"]))}
        if part["valueB"] is not None:
            attributes["valueB"] = repr(float(part["valueB"]))
        if part["model"]:
            attributes["modelId"] = part["model"]["id"]
        attributes.update(label=part["label"], taper=0, polarised=0, closed=1)
        if part["type"] == "Output":
            attributes.update(cab=0, cabFile="")
        attributes.update(part["attrs"])
        ET.SubElement(drawing, "ELEMENT", {k: str(v) for k, v in attributes.items()})
        if part["type"] in ("Potentiometer", "Switch", "Spdt"):
            position = float(part["attrs"].get("controlPosition", part["attrs"].get("closed", 0)))
            if part["type"] == "Spdt":
                position = int(part["attrs"]["switchPosition"]) / (SWITCH_SHAPES[part["attrs"]["action"]][1] - 1)
            controls.setdefault((part["type"] == "Potentiometer", part["label"]), position)
    for number, (a, b) in enumerate(sheet.wires, 1):
        ET.SubElement(drawing, "WIRE", {"id": str(number), "x1": str(a[0]), "y1": str(a[1]),
                                        "x2": str(b[0]), "y2": str(b[1])})
    # Loading takes the knobs from here, not from the parts.
    values = {"bypass": 0.0, "input": 0.0, "output": output_db, "channels": 0.0}
    values.update({f"knob{i}": p for i, p in enumerate(list(controls.values())[:16], 1)})
    for name, value in values.items():
        ET.SubElement(parameters, "PARAM", id=name, value=repr(float(value)))
    ET.indent(document)
    Path(path).write_bytes(b'<?xml version="1.0" encoding="UTF-8"?>\n\n' + ET.tostring(document, "utf-8") + b"\n")
    return len(controls)


def read_sheet_nets(path, table):
    """Connectivity from a written .celsch, as Schematic::extractNets works it out: a list of
    (label, type name, [net of each pin])."""
    drawing = ET.parse(path).getroot().find("SCHEMATIC")
    type_names = list(table)
    parent = {}

    def find(p):
        parent.setdefault(p, p)
        while parent[p] != p:
            parent[p] = parent[parent[p]]
            p = parent[p]
        return p

    elements, points = [], set()
    for e in drawing.findall("ELEMENT"):
        name = type_names[int(e.get("type"))]
        part = {"type": name, "attrs": {"action": e.get("action", "0")}, "x": int(e.get("x")),
                "y": int(e.get("y")), "orientation": int(e.get("orientation")), "mirrored": e.get("mirrored") == "1"}
        pins = pins_of(part, table)
        points.update(pins)
        elements.append((e.get("label", ""), name, pins))
    wires = [((int(w.get("x1")), int(w.get("y1"))), (int(w.get("x2")), int(w.get("y2")))) for w in drawing.findall("WIRE")]
    for wire in wires:
        points.update(wire)
    for a, b in wires:
        for p in points:
            if min(a[0], b[0]) <= p[0] <= max(a[0], b[0]) and min(a[1], b[1]) <= p[1] <= max(a[1], b[1]):
                parent[find(p)] = find(a)
    named = {}
    for label, name, pins in elements:
        key = "gnd" if name == "Ground" else "node " + label.strip().lower() if name == "Node" else None
        if key:
            parent[find(pins[0])] = find(named.setdefault(key, pins[0]))
    return [(label, name, [find(p) for p in pins]) for label, name, pins in elements]


def compare_connectivity(parts, drawn, problems, source):
    """The drawing must hold exactly the circuit that was asked for: `drawn` is in the order
    the parts were written, so refs are matched by position."""
    forward, backward = {}, {}
    if len(drawn) < len(parts):
        problems.error(f"{source} read {len(drawn)} parts; {len(parts)} were written")
        return
    for part, (_, _, nets) in zip(parts, drawn):
        for i, (wanted, got) in enumerate(zip(part["nets"], nets)):
            if forward.setdefault(wanted, got) != got:
                problems.error(f"{source}: net '{wanted}' is broken at {part['ref']}.{part['pin_names'][i]}")
            if backward.setdefault(got, wanted) != wanted:
                problems.error(f"{source}: nets '{wanted}' and '{backward[got]}' are shorted at {part['ref']}")


# ---------------------------------------------------------------------------------------
# Looking at the schematic

def run_view(source, folder, page):
    """pages.py needs two packages. They go in a private environment under Builds/, which git
    ignores, so nothing is installed into the user's own Python."""
    home = REPO / "Builds/schematic-import-python"
    python = home / ("Scripts/python.exe" if os.name == "nt" else "bin/python")
    ready = [str(python), "-c", "import PIL, pypdfium2"]
    if not python.exists() or subprocess.run(ready, capture_output=True).returncode:
        print("Fetching the PDF reader (first time only)...", file=sys.stderr)
        for command in ([sys.executable, "-m", "venv", "--clear", str(home)],
                        [str(python), "-m", "pip", "install", "--quiet", "--disable-pip-version-check",
                         "--only-binary", ":all:", "pypdfium2>=4.30,<6", "pillow>=10"]):
            done = subprocess.run(command, capture_output=True, text=True)
            if done.returncode:
                sys.exit("ERROR: could not set up the PDF reader.\n" + (done.stderr or done.stdout).strip()[-800:])
    folder = folder or Path(source).with_name(Path(source).stem + "-pages")
    return subprocess.run([str(python), str(HERE / "pages.py"), str(source), str(folder), page or ""]).returncode


# ---------------------------------------------------------------------------------------
# The bench: Céline's own code, built beside the plugin

BENCH_BUILD = REPO / "Builds/bench"


def quietly(command):
    """Runs a build step, keeping its output (hundreds of compiler warnings) in a log."""
    log = BENCH_BUILD / "bench-build.log"
    BENCH_BUILD.mkdir(parents=True, exist_ok=True)
    try:
        with log.open("a") as out:
            code = subprocess.run(command, stdout=out, stderr=subprocess.STDOUT).returncode
    except FileNotFoundError:
        sys.exit("ERROR: CMake is not installed. `check` and `draw` work without it; the bench does not.")
    if code:
        wanted = [line for line in log.read_text(errors="replace").splitlines() if re.search(r"error|Error", line)]
        sys.exit("ERROR: the bench did not build.\n" + "\n".join(wanted[-8:]) + f"\nFull log: {log}")


def bench_binary():
    binary = BENCH_BUILD / "celine-bench"
    if not any((BENCH_BUILD / name).exists() for name in ("Makefile", "build.ninja")):
        print("Configuring the bench (first time only)...", file=sys.stderr)
        # Not Release: that turns on link-time optimisation, which takes minutes at every link.
        quietly(["cmake", "-S", str(REPO), "-B", str(BENCH_BUILD), "-DCMAKE_BUILD_TYPE=RelWithDebInfo",
                 "-DCMAKE_CXX_FLAGS_RELWITHDEBINFO=-O2 -DNDEBUG",
                 f"-DCMAKE_PROJECT_Celine_INCLUDE={HERE / 'bench/bench.cmake'}"])
    if not binary.exists():
        print("Building the bench. The first build takes several minutes...", file=sys.stderr)
    quietly(["cmake", "--build", str(BENCH_BUILD), "--target", "celine-bench",
             "--parallel", str(max(1, (os.cpu_count() or 2) - 1))])
    return binary


def run_bench(sheet, extra=()):
    done = subprocess.run([str(bench_binary()), str(sheet), "--png", str(Path(sheet).with_suffix(".png")), *extra],
                          capture_output=True, text=True)
    if done.returncode not in (0, 1):
        sys.exit(done.stderr.strip() or f"celine-bench stopped with code {done.returncode}")
    report = json.loads(done.stdout)
    Path(sheet).with_suffix(".bench.json").write_text(json.dumps(report, indent=1, ensure_ascii=False))
    return report


def show_bench(report, problems, parts=None, spec=None):
    for message in report["messages"]:
        text = f"Céline: {message['text']} {message.get('part', '')}".rstrip()
        (problems.error if message["severity"] == "error" else problems.warn)(text)
    if not report["built"]:
        return
    print("\nBias (V), pin by pin:")
    for part in report["parts"]:
        if part["type"] in ("BJ Transistor", "JFE Transistor", "MOSFE Transistor", "Triode", "Pentode", "OP-Amp",
                            "Power amp", "Diode", "Vacuum Diode", "Probe"):
            kind = next((names for name, names, _ in KINDS.values()
                         if name == {"BJ Transistor": "Transistor", "JFE Transistor": "Jfet",
                                     "MOSFE Transistor": "Mosfet", "OP-Amp": "OpAmp", "Power amp": "PowerAmp",
                                     "Vacuum Diode": "VacuumDiode"}.get(part["type"], part["type"])), ())
            print(f"  {part['label'] or part['type']:<12}" + "  ".join(f"{n} {v:.2f}" for n, v in zip(kind, part["bias"])))
    print("Gain, small signal (dB): " + "  ".join(f"{f:.0f} Hz {g:.1f}" for f, g in report["responseDb"]))
    for drive in report["drive200Hz"]:
        print(f"200 Hz at {drive['inputPeakV']} V peak in: {drive['outputPeakV']:.3g} V peak out, "
              f"{drive['thdPercent']:.1f}% THD")
        if not drive["finite"] or drive["heldSamples"]:
            problems.error(f"the solver did not settle: {drive['heldSamples']} samples held at {drive['inputPeakV']} V in")
    print("Controls, gain in dB at 100 Hz / 1 kHz / 5 kHz with the others left alone:")
    for control in report["controls"]:
        sweep = control["gainDbAt100_1k_5k"]
        print(f"  {control['name']:<12}" + "   ".join(
            f"{at}: " + "/".join(f"{g:.0f}" for g in gains) for at, gains in zip(("0", "half", "full") if len(sweep) == 3 else range(1, len(sweep) + 1), sweep)))
        if max(max(c) - min(c) for c in zip(*sweep)) < 0.1:
            problems.warn(f"control '{control['name']}' changes nothing at small signal. Check its wiring on the image.")
    if max(g for _, g in report["responseDb"]) < -80:
        problems.error("almost nothing reaches the output. The signal path is broken somewhere.")

    # Voltages printed on the drawing are the best evidence that it was read correctly.
    if parts and spec and spec.get("voltages"):
        bias = {net: volts for part, seen in zip(parts, report["parts"]) for net, volts in zip(part["nets"], seen["bias"])}
        print("Printed voltages against the model:")
        for net, printed in spec["voltages"].items():
            if net not in bias:
                problems.error(f"\"voltages\" names an unknown net '{net}'")
                continue
            wanted, got = parse_value(printed, "V"), bias[net]
            print(f"  {net:<12}{wanted:g} printed, {got:.2f} modelled")
            if abs(got - wanted) > max(0.2 * abs(wanted), 0.3):
                problems.warn(f"net '{net}' sits at {got:.2f} V; the drawing says {wanted:g} V")


# ---------------------------------------------------------------------------------------

def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("command", choices=("view", "parts", "check", "draw", "bench", "run"))
    parser.add_argument("file", nargs="?")
    parser.add_argument("-o", "--output", help="the .celsch to write, or view's folder "
                                                 "(default: beside the file)")
    parser.add_argument("--page", metavar="N", help="view: pages to cut close-ups of, as 3 or 2-4 or 1,5")
    parser.add_argument("--set", action="append", default=[], metavar="NAME=0.5", help="bench: a control's position")
    parser.add_argument("--wav", nargs=2, metavar=("IN", "OUT"), help="bench: play a file through the sheet")
    args = parser.parse_args()
    if args.command == "view":
        if not args.file:
            parser.error("a file is needed")
        return run_view(args.file, args.output, args.page)
    table, problems = load_table(), Problems()

    if args.command == "parts":
        for kind, (type_name, pins, unit) in KINDS.items():
            print(f"{kind}: pins {', '.join(pins)}" + (f"; value in {unit}" if unit else ""))
            for model in table[type_name]["models"]:
                print(f"    {model['name']}" + (f" ({model['about']})" if model["about"] else ""))
        return 0
    if not args.file:
        parser.error("a file is needed")

    extra = [x for s in args.set for x in ("--set", s)] + (["--wav", *args.wav] if args.wav else [])
    if args.command == "bench":
        show_bench(run_bench(args.file, extra), problems)
        problems.show()
        return 1 if problems.errors else 0

    spec, parts = read_circuit(args.file, table, problems)
    if not problems.errors:
        check_circuit(spec, parts, problems)
        check_text_layer(args.file, spec, parts, problems)
    if problems.errors or args.command == "check":
        problems.show()
        print(f"{len(parts)} parts, {len(nets_of(parts))} nets, {len(problems.errors)} errors")
        return 1 if problems.errors else 0

    supplies = [n for n in spec.get("supplies", {}) if n != GROUND]
    sheet, fallbacks = draw(parts, table, supplies)
    if fallbacks:
        problems.note(f"joined by name instead of by wire: {', '.join(fallbacks)}")
    out = Path(args.output) if args.output else Path(args.file).with_suffix(".celsch")
    if write_sheet(out, sheet, parts, table) > 16:
        problems.warn("Céline has 16 knobs; controls past the sixteenth stay where they were drawn")
    compare_connectivity(parts, read_sheet_nets(out, table), problems, "the drawing")

    if args.command == "run" and not problems.errors:
        report = run_bench(out, extra)
        compare_connectivity(parts, [(p["label"], p["type"], p["nets"]) for p in report["parts"]], problems, "Céline")
        show_bench(report, problems, parts, spec)
        if report["built"]:
            peak = max(d["outputPeakV"] for d in report["drive200Hz"])
            trim = max(-40.0, round(min(0.0, -6.0 - 20 * math.log10(max(peak, 1e-9))), 1))
            write_sheet(out, sheet, parts, table, trim)
            print(f"Output knob set to {trim} dB, so 0.5 V in peaks at or under -6 dBFS"
                  + (" (as low as it goes; still loud)" if trim == -40.0 else ""))
    problems.show()
    print(f"{'NOT READY' if problems.errors else 'Wrote'}: {out}")
    return 1 if problems.errors else 0


if __name__ == "__main__":
    sys.exit(main())
