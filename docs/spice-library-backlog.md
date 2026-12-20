# Model library: edge cases for later

What the first version of the model library (`source/Schematic/ModelLibrary.h`, the Library
panel) leaves open. Each is written down so it is decided on purpose rather than found by a
user. None is solved yet.

## Identity and versions

- **Editing a model changes saved sheets when they are reopened.** The library's values win
  over the copy a sheet carries, so a sheet saved last month plays with today's values on
  this machine, and with last month's on a machine without the model. A hash of the values in
  the id, or a version number with "this sheet carries an older version" in the console,
  would make that visible. Until then the rule is simple and stated in `ModelLibrary.h`.
- **Same id, different values on two machines.** Only possible if the author edits a model
  after sending a sheet. The receiver's library (if they kept the first copy) wins on their
  machine. Same fix as above.
- **Two models with the same name.** Allowed: their ids differ by the hash. The dropdown
  shows two identical names. Refuse a name already in the library for that type, or show the
  author beside it?
- **Renaming a model to a factory part's name** ("2N3904"): allowed, and the caption cannot
  tell them apart. Mark user models on the sheet (a dot, another caption colour)?
- **The author's name is in every id**, so it travels with every sheet. Say so in the panel
  next to the AUTHOR field? Allow changing it later? (Changing it never changes old ids.)
- **Changing a model's kind** (NPN to PNP, a Silicon diode to a Zener) changes the symbol and
  polarity of every part already using it, on every sheet on this machine, at once and
  without a word. Warn when an open sheet uses it?

## Deleting and keeping

- **Deleting a model a sheet uses.** It stays as a sheet model for the rest of the session
  and the sheet still carries it, so nothing breaks. After a restart, a sheet saved with it
  still carries it; one saved by a build from before this feature does not (it never did).
  Should deleting warn when an open sheet uses the model?
- **"Not in your library" grows for the whole session**: every model any sheet brought, in
  any instance of the plugin in this process. Show only the open sheet's? Clear on new
  sheet?
- **Keeping a model that has a value out of range** (a hand-edited or newer file): `keep()`
  copies it as it is, and the build refuses it with a message naming the part. Refuse to
  keep it instead?

## Loading

- **No "add to my library?" prompt**, as decided (CLAUDE.md, the model library, says why): a sheet's
  models play from its copy, the console says so once as information, and KEEP in the panel
  is the way in. If a prompt is ever added, it must never be asked during a host's state
  restore, and never more than once per sheet per session.
- **A sheet from a newer build** may carry parameters this build does not know. They are kept
  by name in the model and written back, but the panel does not show them. Show them
  greyed?
- **A sheet carrying a model for a type this build has no library for** (a future valve
  card): the model is skipped silently and the part falls back with the usual message.
- **Two plugin formats in one session** (VST3 and AU) are two copies of the library in
  memory. A model added in one reaches the other only when that one's panel or a window
  opens (`refreshFromDisk()`); a sheet loaded meanwhile in the other plays from its own copy.
- **Simultaneous writes**: two instances saving the file at the same moment; the last one
  wins and the other's new model is lost from the file (it stays in that instance's memory
  as a library model and is written again by its next save). A lock file, or merging on save,
  would close it.

## Parts, copies and presets

- **Ganged and copied parts**: a copy (`cloneElement`, middle click, duplicate, paste)
  carries the model index, so it is the same model. Nothing special, but untested for paste
  between two instances.
- **Factory presets** cannot use library models (they would carry them, but nobody should
  ship a factory sheet that depends on a user model). A check in the examples' test?
- **Preset browsing**: loading presets one after another fills "Not in your library" with
  every model they bring.
- **Undo**: library edits are not on the sheet's undo stack; undoing a sheet change never
  undoes a model edit. A model edit marks the sheet modified and asks for a rebuild only when
  the open sheet uses the model.

## The engine

- **Parameter ranges the engine cannot solve.** The panel refuses only what a parameter
  cannot mean (a negative gain, a negative capacitance). A legal but extreme card (IS of 1 A,
  BF of 1e9, a MOSFET with KP of 1e3) may make Newton fail or hold samples; the console then
  reports held samples, but nothing points at the model. Sensible soft limits, or a warning
  when a value is decades away from every factory part's?
- **The card is the engine's model**, so a field the engine adds (a BJT's NK, a diode's
  temperature terms) needs a column too, or duplicates stop being exact. "Every factory model
  duplicated is that model to the bit" catches a factory model that uses it.
- **A BJT's thirteen columns** make a wide table: it scrolls sideways at any window size.
  Group the leakage and capacitance columns, or let columns be hidden?
- **NSUB is not SPICE's** (it is the engine's subthreshold slope); a card pasted from a
  datasheet will not have it, and gets 1.5.
- **Pasting a `.model` line** from a datasheet into the new row would save typing every
  value. The parser for single values is already SPICE's.
- **Duplicating repeatedly** makes "X copy copy". Number them instead ("X copy 2")?
- **Valves** are left out on purpose (fitted by hand). A user valve fit would need its own
  panel: the fitting, not the typing, is the work.

## KiCad

- A library model is exported as the nearest factory part of its kind, with one warning
  naming each. Its values are
  not written anywhere in the KiCad project; a SPICE model field (`Sim.Params`) could carry
  them for KiCad's simulator.

## Parameters the engine does not model

A card holds every field the engine's models have (thermal voltage aside), so these are
missing from the panel because they are missing from the engine, in `../CelineEngine`:

- **Temperature**: one thermal voltage, 0.025852 V (about 27 °C), for every model; no TNOM,
  XTI, EG, XTB. A per-model or per-sheet temperature would need the engine's temperature
  terms first.
- **Voltage-dependent capacitance**: CJO, CJE, CJC, CGS and CGD are constants at their
  zero-bias figure, so VJ, M (and VJE MJE, VJC MJC, PB) and FC have nowhere to go.
- **Diode**: IKF (high injection), the noise terms KF and AF.
- **BJT**: VAR, IKR (the reverse Early voltage and knee), RB, RE, RC (terminal
  resistances), NK, the transit times TF, TR and their terms, XCJC, noise.
- **JFET**: RD, RS, B (the Statz term), ALPHA, PB, FC.
- **MOSFET**: RD, RG, the body diode's RS, CJO and TT, the VDMOS's Cgdmax/Cgdmin curve,
  MTRIPLE. KP here is K = KP·W/L, the device's whole square-law scale, as a VDMOS card's
  is.
- A card pasted from a datasheet will carry some of these: an import should say which it
  ignored rather than drop them silently.
