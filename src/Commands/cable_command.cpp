#include "cable_command.hpp"

#include "cable_calc.hpp"
#include "Cables.hpp"
#include "cliout.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

// Layering: SystemSetup defaults < system JSON < command line flags.

namespace {

namespace co = cliout;
namespace fs = std::filesystem;
using cable_calc::SystemSetup;

struct Options {
    bool help = false;
    bool json = false, terse = false, noColor = false, ascii = false, verbose = false;
    fs::path inputsDir;             // empty = cables::defaultCableDir()
    fs::path systemFile;            // empty = cables::defaultInputsDir()/cable_system.json
    bool systemFileGiven = false;
    std::vector<std::pair<std::string, std::string>> overrides;   // flag, value, in order
    int useMaxLength = -1;          // -1 not given, 0 --no-max-length, 1 --max-length
    int armoured = -1;              // -1 not given, 0 --unarmoured, 1 --armoured
};

// flag -> what it sets. Order here is the help order.
struct FlagSpec { const char* flag; const char* unit; const char* help; };
const std::vector<FlagSpec>& valueFlags()
{
    static const std::vector<FlagSpec> specs = {
        {"voltage",        "kV",   "operating voltage, line to line        (voltageKV)"},
        {"power",          "MVA",  "apparent power at the sending end      (powerMVA)"},
        {"pf",             "",     "power factor, lagging, 0 < pf <= 1     (powerFactor)"},
        {"length",         "km",   "route length, ignored with --max-length (lengthKm)"},
        {"arrangement",    "",     "trefoil | flat_touching | flat_spaced  (arrangement)"},
        {"size",           "mm2",  "conductor size                          (sizeMm2)"},
        {"cable-id",       "",     "catalogue id, reported only            (cableId)"},
        {"voltage-rating", "",     "cable rating used to pick the table, e.g. 19/33kV (voltageRating)"},
        {"material",       "",     "copper | aluminium                      (conductorMaterial)"},
        {"construction",   "",     "single_core | three_core | triplex     (construction)"},
        {"max-vd",         "%",    "volt drop limit, % of nominal          (maxVoltDropPct)"},
        {"max-loss",       "%",    "I2R loss limit, % of P                 (maxLossPct)"},
        {"freq",           "Hz",   "system frequency, scales X, Ic and Wd  (frequencyHz)"},
        {"tan-delta",      "",     "loss tangent, 0 = IEC 60287 default     (tanDelta)"},
    };
    return specs;
}

bool isValueFlag(const std::string& name)
{
    for (const auto& s : valueFlags()) if (name == s.flag) return true;
    return false;
}

double parseNumber(const std::string& flag, const std::string& text)
{
    char* end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (text.empty() || end != text.c_str() + text.size() || !std::isfinite(value))
        throw std::runtime_error("--" + flag + ": '" + text + "' is not a number");
    return value;
}

int parseInteger(const std::string& flag, const std::string& text)
{
    const double v = parseNumber(flag, text);
    if (std::fabs(v - std::round(v)) > 1e-9) throw std::runtime_error("--" + flag + ": '" + text + "' is not an integer");
    return static_cast<int>(std::lround(v));
}

Options parseArgs(const std::vector<std::string>& args)
{
    Options o;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        if (arg == "-h" || arg == "--help") { o.help = true; continue; }
        if (arg.size() < 3 || arg.compare(0, 2, "--") != 0)
            throw std::runtime_error("unexpected argument '" + arg + "' (see --help)");

        std::string name = arg.substr(2), value;
        bool hasValue = false;
        if (const auto eq = name.find('='); eq != std::string::npos) {
            value = name.substr(eq + 1);
            name.resize(eq);
            hasValue = true;
        }

        static const char* switches[] = {"json", "terse", "no-color", "ascii", "max-length", "no-max-length", "verbose",
                                        "armoured", "unarmoured"};
        if (std::find(std::begin(switches), std::end(switches), name) != std::end(switches)) {
            if (hasValue) throw std::runtime_error("--" + name + " does not take a value");
            if      (name == "json")       o.json = true;
            else if (name == "terse")      o.terse = true;
            else if (name == "no-color")   o.noColor = true;
            else if (name == "ascii")      o.ascii = true;
            else if (name == "max-length") o.useMaxLength = 1;
            else if (name == "no-max-length") o.useMaxLength = 0;
            else if (name == "armoured")   o.armoured = 1;
            else if (name == "verbose")    o.verbose = true;
            else                           o.armoured = 0;
            continue;
        }

        const bool isPath = name == "system" || name == "inputs";
        if (!isPath && !isValueFlag(name)) throw std::runtime_error("unknown option --" + name + " (see --help)");
        if (!hasValue) {
            if (i + 1 >= args.size()) throw std::runtime_error("--" + name + " needs a value");
            value = args[++i];
        }
        if (name == "system")      { o.systemFile = value; o.systemFileGiven = true; }
        else if (name == "inputs") o.inputsDir = value;
        else                       o.overrides.emplace_back(name, value);
    }
    if (o.json && o.terse) throw std::runtime_error("--json and --terse are mutually exclusive");
    if (o.systemFile.empty()) o.systemFile = LineTool::cables::defaultInputsDir() / "cable_system.json";
    if (o.inputsDir.empty())  o.inputsDir  = LineTool::cables::defaultCableDir();
    return o;
}

void applyOverride(SystemSetup& s, const std::string& f, const std::string& v)
{
    if      (f == "voltage")        s.voltageKV = parseNumber(f, v);
    else if (f == "power")          s.powerMVA = parseNumber(f, v);
    else if (f == "pf")             s.powerFactor = parseNumber(f, v);
    else if (f == "length")         s.lengthKm = parseNumber(f, v);
    else if (f == "arrangement")    s.arrangement = LineTool::cables::parseArrangement(v);
    else if (f == "construction")   s.construction = LineTool::cables::parseConstruction(v);
    else if (f == "size")           s.sizeMm2 = parseInteger(f, v);
    else if (f == "cable-id")       s.cableId = parseInteger(f, v);
    else if (f == "voltage-rating") s.voltageRating = v;
    else if (f == "material")       s.conductorMaterial = v;
    else if (f == "max-vd")         s.maxVoltDropPct = parseNumber(f, v);
    else if (f == "max-loss")       s.maxLossPct = parseNumber(f, v);
    else if (f == "freq")           s.frequencyHz = parseNumber(f, v);
    else if (f == "tan-delta")      s.tanDelta = parseNumber(f, v);
}

// ---- output -----------------------------------------------------------------------
// Human: one "=== Section" header and a Quantity/Value/Unit table per section.
// --terse / --json: one Key/Value/Unit table, key "section.key", full precision,
// same shape as `ps transmission --json`.

struct Unit {
    std::string human, machine;
    Unit(const char* both = "") : human(both), machine(both) {}
    Unit(std::string h, std::string m) : human(std::move(h)), machine(std::move(m)) {}
};

std::string machineNumber(double v)
{
    if (!std::isfinite(v)) return "";
    char b[64];
    std::snprintf(b, sizeof b, "%.10g", v);
    return b;
}

// Fixed to `decimals`, but at least 3 significant figures.
std::string humanNumber(double v, int decimals)
{
    if (std::isinf(v)) return "unbounded";
    if (!std::isfinite(v)) return "n/a";
    if (v != 0.0) {
        const int exponent = static_cast<int>(std::floor(std::log10(std::fabs(v))));
        decimals = std::max(decimals, 2 - exponent);
    }
    char b[64];
    std::snprintf(b, sizeof b, "%.*f", decimals, v);
    return b;
}

class Report {
public:
    void section(std::string title, std::string key) { sections_.push_back({std::move(title), std::move(key), {}}); }
    void number(const std::string& label, const std::string& key, double v, int decimals, const Unit& u = Unit())
    {
        sections_.back().rows.push_back({label, key, humanNumber(v, decimals), machineNumber(v), u, "", false});
    }
    void text(const std::string& label, const std::string& key, const std::string& v)
    {
        sections_.back().rows.push_back({label, key, v, v, Unit(), "", false});
    }
    // Marks the last row as exceeding a limit: value in the error colour and
    // `note` after the unit (so it still reads with --no-color).
    // Machine output only (--json / --terse); not shown in the human table.
    void machineText(const std::string& key, const std::string& v)
    {
        sections_.back().rows.push_back({"", key, v, v, Unit(), "", true});
    }
    void exceeded(const std::string& note) { sections_.back().rows.back().exceeded = note; }

    // Human: "=== title", then one table per section; a section header is
    // only drawn when there is more than one section.
    void print(const std::string& title) const
    {
        if (co::config().format == co::Format::Human) {
            const co::Theme& theme = co::config().theme;
            co::println(co::header_line(title));
            for (const Section& s : sections_) {
                co::println();
                if (sections_.size() > 1) co::println(co::header_line(s.title));
                co::Table t;
                t.col("Quantity").col("Value", co::Align::Right).col("Unit");
                for (const Row& r : s.rows) {
                    if (r.machineOnly) continue;
                    if (r.exceeded.empty()) { t.row({r.label, r.human, co::muted(r.unit.human)}); continue; }
                    t.row({co::paint(theme.error, r.label), co::paint(theme.error, r.human),
                           co::muted(r.unit.human) + "  " + co::paint(theme.error, r.exceeded)});
                }
                t.print();
            }
            return;
        }
        co::Table t;
        t.col("Key").col("Value", co::Align::Right, 0, true).col("Unit");
        for (const Section& s : sections_)
            for (const Row& r : s.rows) t.row({s.key + "." + r.key, r.machine, r.unit.machine});
        t.print();
    }

private:
    struct Row { std::string label, key, human, machine; Unit unit; std::string exceeded; bool machineOnly = false; };
    struct Section { std::string title, key; std::vector<Row> rows; };
    std::vector<Section> sections_;
};

std::string pct(double v)
{
    char b[32];
    std::snprintf(b, sizeof b, "%.2f", v);
    return b;
}

} // namespace

void cable_command::showHelp() const
{
    std::cout <<
        "Usage: ps cable [options]\n\n"
        "Three phase cable run. Default mode reports R, X, Z, current, volt drop,\n"
        "P, Q, I2R loss, dielectric loss and charging current for the given length.\n"
        "With --max-length (or \"useMaxLength\": true) it solves the longest route\n"
        "that stays inside both --max-vd and --max-loss, then reports the same\n"
        "results at that length.\n"
        "Values over --max-vd (volt drop, % of U) or --max-loss (I2R loss, % of P)\n"
        "are shown in red. --verbose adds the source, cable data and inputs.\n\n"
        "Inputs are layered, later layers win:\n"
        "  1. built-in defaults (33 kV, 10 MVA, 0.95 pf, 1 km, trefoil, 240 mm2,\n"
        "     single core unarmoured, 5 %, 3 %)\n"
        "  2. system file   src/Inputs/cable_system.json, keys named as in SystemSetup\n"
        "  3. flags below\n"
        "Cable data comes from every *.json in src/Inputs/cables that has a\n"
        "\"cables\" array. Paths are under the project root: $PS_ROOT if set, else\n"
        "the first folder above the executable that holds src/Inputs.\n"
        "The table is picked by rated U (--voltage-rating if set, else --voltage),\n"
        "--construction, --armoured and --material; then the cable by --size.\n"
        "Three core and triplex cables are trefoil only.\n\n"
        "Source options:\n"
        "  --inputs DIR          cable table folder (default src/Inputs/cables)\n"
        "  --system FILE         system file (default src/Inputs/cable_system.json)\n\n"
        "Overrides:\n";
    for (const auto& s : valueFlags())
        std::printf("  --%-15s %-4s %s\n", s.flag, s.unit, s.help);
    std::cout <<
        "  --max-length              solve for max route length  (useMaxLength = true)\n"
        "  --no-max-length           use --length                (useMaxLength = false)\n"
        "  --armoured                SWA armoured table          (armoured = true)\n"
        "  --unarmoured              unarmoured table            (armoured = false)\n\n"
        "Output options:\n"
        "  --verbose             also show source, cable data and inputs\n"
        "  --json                one JSON array of {key, value, unit}\n"
        "  --terse               tab separated key/value/unit, full precision\n"
        "  --no-color            disable colour\n"
        "  --ascii               ASCII symbols in human output\n"
        "  -h, --help            this text\n\n"
        "Shunt quantities are computed, not read from the tables:\n"
        "Ic = omega C U0 and Wd = omega C U0^2 tan(delta) (IEC 60287-1-1), with the\n"
        "tabulated C and tan(delta) per IEC 60287-1-1 Table 3 unless --tan-delta.\n\n"
        "Model: series R + jX at full-load current, lagging pf,\n"
        "dV = I (R cos phi + X sin phi). Shunt charging current is reported but not\n"
        "included in dV or losses. Loss % is I2R only (dielectric loss shown apart).\n\n"
        "Examples:\n"
        "  ps cable\n"
        "  ps cable --size 300 --length 4.2 --power 15\n"
        "  ps cable --max-length --max-vd 3 --arrangement flat_spaced\n";
}

int cable_command::execute(const std::vector<std::string>& args)
{
    try {
        const Options o = parseArgs(args);
        if (o.json)       co::config().format = co::Format::Json;
        else if (o.terse) co::config().format = co::Format::Terse;
        if (o.noColor)    co::config().color = co::ColorMode::Never;
        if (o.ascii)      co::set_unicode(false);
        if (o.help) { showHelp(); return 0; }

        // 1-2. defaults, then system file
        SystemSetup s;
        std::string systemSource = "built-in defaults";
        std::vector<std::string> warnings;
        if (fs::is_regular_file(o.systemFile)) {
            for (auto& w : cable_calc::loadSystemFile(s, o.systemFile)) warnings.push_back(std::move(w));
            systemSource = o.systemFile.string();
        } else if (o.systemFileGiven) {
            throw std::runtime_error("system file not found: " + o.systemFile.string());
        } else {
            warnings.push_back("no " + o.systemFile.string() + ", using built-in defaults");
        }

        // 3. flags
        std::string overrides;
        for (const auto& [flag, value] : o.overrides) {
            applyOverride(s, flag, value);
            overrides += (overrides.empty() ? "--" : ", --") + flag;
        }
        if (o.armoured >= 0) {
            s.armoured = o.armoured == 1;
            overrides += std::string(overrides.empty() ? "--" : ", --") + (s.armoured ? "armoured" : "unarmoured");
        }
        if (o.useMaxLength >= 0) {
            s.useMaxLength = o.useMaxLength == 1;
            overrides += std::string(overrides.empty() ? "--" : ", --") + (s.useMaxLength ? "max-length" : "no-max-length");
        }

        const auto errors = cable_calc::validate(s);
        if (!errors.empty()) {
            for (const auto& e : errors) co::error(e);
            return 1;
        }

        std::vector<std::string> skipped;
        const auto tables = LineTool::cables::loadAll(o.inputsDir, &skipped);
        const cable_calc::Selection sel = cable_calc::selectCable(tables, s);
        for (const auto& w : sel.warnings) warnings.push_back(w);

        cable_calc::MaxLengthResult ml;
        if (s.useMaxLength) {
            ml = cable_calc::calculateMaxLength(s, *sel.cable);
            if (!std::isfinite(ml.lengthKm))
                throw std::runtime_error("max length is unbounded: zero load current (power = 0)");
            s.lengthKm = ml.lengthKm;
        }
        const cable_calc::CalcResults r = cable_calc::calculate(s, *sel.cable, sel.tanDelta);

        for (const auto& w : warnings) co::warn(w);

        // ---- report
        const bool uni = co::config().unicode;
        const std::string ohmH = uni ? "\xCE\xA9" : "ohm", mm2H = uni ? "mm\xC2\xB2" : "mm2";
        const Unit ohm(ohmH, "ohm"), ohmKm(ohmH + "/km", "ohm/km"), mm2(mm2H, "mm2"), uFkm(uni ? "\xC2\xB5" "F/km" : "uF/km", "uF/km");

        double Rkm = 0.0, Xkm = 0.0;
        cable_calc::perKmImpedance(*sel.cable, s.arrangement, s.frequencyHz, Rkm, Xkm);

        const LineTool::cables::CableTable& tb = *sel.table;
        const std::string i2r = uni ? "I\xC2\xB2R" : "I2R";
        const bool vdOver   = r.deltaV_pct > s.maxVoltDropPct + 1e-9;
        const bool lossOver = r.losses_pct > s.maxLossPct + 1e-9;

        Report rep;
        if (o.verbose) {
            rep.section("Source", "source");
            rep.text("System file", "system_file", systemSource);
            rep.text("Overrides", "overrides", overrides.empty() ? "none" : overrides);
            rep.text("Cable table", "cable_table", tb.label());
            rep.text("Cable", "cable", sel.cable->describe() + ", " + tb.voltage_rating + " " + tb.insulation
                                       + ", " + tb.construction_text
                                       + (tb.manufacturer.empty() ? "" : ", " + tb.manufacturer));

            rep.section("Inputs", "input");
            rep.number("Voltage (L-L)", "voltage", s.voltageKV, 2, "kV");
            rep.number("Apparent power", "power", s.powerMVA, 3, "MVA");
            rep.number("Power factor", "power_factor", s.powerFactor, 3);
            rep.number("Frequency", "frequency", s.frequencyHz, 1, "Hz");
            rep.text("Arrangement", "arrangement", LineTool::cables::toString(s.arrangement));
            rep.text("Construction", "construction", std::string(LineTool::cables::toString(s.construction))
                                                     + (s.armoured ? ", armoured" : ""));
            rep.number("Conductor size", "size", s.sizeMm2, 0, mm2);
            if (s.cableId >= 0) rep.number("Cable id", "cable_id", s.cableId, 0);
            rep.number("R (ac, per km)", "r_per_km", Rkm, 4, ohmKm);
            rep.number("X (per km)", "x_per_km", Xkm, 4, ohmKm);
            rep.number("C (per km)", "c_per_km", sel.cable->capacitance_uF_km, 3, uFkm);
            rep.number(uni ? "tan \xCE\xB4" : "tan delta", "tan_delta", sel.tanDelta, 4);
            rep.number(uni ? "Ic = \xCF\x89" "CU\xE2\x82\x80 (per km)" : "Ic = wCU0 (per km)", "ic_per_km",
                       cable_calc::charging_A_km(*sel.cable, s.voltageKV, s.frequencyHz), 3, "A/km");
            rep.number(uni ? "Wd = \xCF\x89" "CU\xE2\x82\x80\xC2\xB2" "tan\xCE\xB4 (per km)" : "Wd = wCU0^2 tand (per km)",
                       "wd_per_km",
                       cable_calc::dielectric_W_km(*sel.cable, s.voltageKV, s.frequencyHz, sel.tanDelta), 2, "W/km");
            rep.number("Volt drop limit", "max_volt_drop", s.maxVoltDropPct, 2, "%");
            rep.number(i2r + " loss limit", "max_loss", s.maxLossPct, 2, "% of P");
        }

        rep.section("Results", "result");
        if (s.useMaxLength) {
            rep.number("Maximum length", "length", ml.lengthKm, 3, "km");
            rep.number("Length at volt drop limit", "length_volt_drop", ml.lengthKm_voltDrop, 3, "km");
            rep.number("Length at " + i2r + " loss limit", "length_loss", ml.lengthKm_loss, 3, "km");
        } else {
            rep.number("Length", "length", s.lengthKm, 3, "km");
        }
        rep.number("R", "r", r.R, 4, ohm);
        rep.number("X", "x", r.X, 4, ohm);
        rep.number("Z", "z", r.Z, 4, ohm);
        rep.number("Current", "current", r.current, 1, "A");
        rep.number("Volt drop (L-L)", "volt_drop", r.deltaV_V, 1, "V");
        if (vdOver) rep.exceeded("> limit");
        rep.number("Volt drop", "volt_drop_pct", r.deltaV_pct, 3, Unit("% of U", "%"));
        if (vdOver) rep.exceeded("> " + pct(s.maxVoltDropPct) + " % limit");
        rep.number("P", "p", r.P_MW, 3, "MW");
        rep.number("Q", "q", r.Q_Mvar, 3, "Mvar");
        rep.number(i2r + " loss", "losses", r.losses_kW, 2, "kW");
        if (lossOver) rep.exceeded("> limit");
        rep.number(i2r + " loss", "losses_pct", r.losses_pct, 3, Unit("% of P", "%"));
        if (lossOver) rep.exceeded("> " + pct(s.maxLossPct) + " % limit");
        rep.number("Dielectric loss", "dielectric_losses", r.dielLoss_kW, 3, "kW");
        rep.number("Charging current", "charging_current", r.chargingA, 2, "A");
        if (s.useMaxLength) rep.machineText("governs", ml.voltDropGoverns ? "volt_drop" : "loss");
        rep.machineText("volt_drop_check", vdOver ? "exceeded" : "ok");
        rep.machineText("loss_check", lossOver ? "exceeded" : "ok");

        char title[200];
        std::snprintf(title, sizeof title, "Cable run: %g %s %s %s, %s%s, %s", sel.cable->size_mm2, mm2H.c_str(),
                      LineTool::cables::toString(sel.cable->material), tb.voltage_rating.c_str(),
                      LineTool::cables::toString(s.construction), s.armoured ? " armoured" : "",
                      LineTool::cables::toString(s.arrangement));
        rep.print(title);

        // Human output: the governing limit, as a message under the table.
        if (co::config().format == co::Format::Human && s.useMaxLength) {
            const co::Theme& theme = co::config().theme;
            const std::string msg = ml.voltDropGoverns
                ? "volt drop, " + pct(s.maxVoltDropPct) + " % of U reached at " + humanNumber(ml.lengthKm, 3)
                  + " km (" + i2r + " loss limit would allow " + humanNumber(ml.lengthKm_loss, 3) + " km)"
                : i2r + " loss, " + pct(s.maxLossPct) + " % of P reached at " + humanNumber(ml.lengthKm, 3)
                  + " km (volt drop limit would allow " + humanNumber(ml.lengthKm_voltDrop, 3) + " km)";
            co::println();
            co::print(co::detail::boxed(theme.command, "Governed by", msg));
        }
        return 0;
    }
    catch (const std::exception& failure) {
        co::error(failure.what());
        return 1;
    }
}
