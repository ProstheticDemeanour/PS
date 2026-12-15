#include "transmission_command.hpp"

#include "line_service.hpp"
#include "TransmissionLine.hpp"
#include "cliout.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

// Command line front end only: parses flags, calls line_service, prints.
// All input layering and validation lives in line_service so the RPC server
// behaves identically.

namespace {

namespace co = cliout;

struct Options {
    bool help = false;
    bool json = false, terse = false, noColor = false, ascii = false;
    line_service::LineRequest request;
};

double parseNumber(const std::string& flag, const std::string& text)
{
    char* end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (text.empty() || end != text.c_str() + text.size() || !std::isfinite(value))
        throw std::runtime_error("--" + flag + ": '" + text + "' is not a number");
    return value;
}

Options parseArgs(const std::vector<std::string>& args)
{
    Options options;
    line_service::LineRequest& request = options.request;

    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& argument = args[i];
        if (argument == "-h" || argument == "--help") { options.help = true; continue; }
        if (argument.size() < 3 || argument.compare(0, 2, "--") != 0)
            throw std::runtime_error("unexpected argument '" + argument + "' (see --help)");

        std::string name = argument.substr(2), value;
        bool hasValue = false;
        const auto equalsPosition = name.find('=');
        if (equalsPosition != std::string::npos) {
            value = name.substr(equalsPosition + 1);
            name.resize(equalsPosition);
            hasValue = true;
        }

        if (name == "json" || name == "terse" || name == "no-color" || name == "ascii") {
            if (hasValue) throw std::runtime_error("--" + name + " does not take a value");
            if (name == "json")          options.json = true;
            else if (name == "terse")    options.terse = true;
            else if (name == "no-color") options.noColor = true;
            else                         options.ascii = true;
            continue;
        }

        const bool isText = name == "base" || name == "data-dir" || name == "conductor" ||
                            name == "line" || name == "lines-dir";
        const bool isNumber = line_service::isNumericOverrideFlag(name);
        if (!isText && !isNumber) throw std::runtime_error("unknown option --" + name + " (see --help)");

        if (!hasValue) {
            if (i + 1 >= args.size()) throw std::runtime_error("--" + name + " needs a value");
            value = args[++i];
        }

        if (isNumber) {
            request.numericOverrides[name] = parseNumber(name, value);
            request.overrideOrder.push_back(name);
        } else if (name == "base")      request.baseFile = value;
        else if (name == "data-dir")    request.dataDirectory = value;
        else if (name == "line")        request.lineName = value;
        else if (name == "lines-dir")   request.linesDirectory = value;
        else                            request.conductorCodename = value;
    }
    if (options.json && options.terse)
        throw std::runtime_error("--json and --terse are mutually exclusive");
    return options;
}

void applyOutputOptions(const Options& options)
{
    co::Config& config = co::config();
    if (options.json)       config.format = co::Format::Json;
    else if (options.terse) config.format = co::Format::Terse;
    if (options.noColor)    config.color = co::ColorMode::Never;
    if (options.ascii)      co::set_unicode(false);
}

// ---- report -----------------------------------------------------------------------
// Sectioned key/value report. Human: one "=== Section" block per section with
// aligned "Label: value unit" lines. --terse: "section.key<TAB>value<TAB>unit" at
// full precision. --json: [{"key": "section.key", "value": ..., "unit": ...}].

// A unit as shown to people and as written in machine output (always ASCII).
struct Unit {
    std::string human, machine;
    Unit(const char* both = "") : human(both), machine(both) {}
    Unit(std::string h, std::string m) : human(std::move(h)), machine(std::move(m)) {}
};

struct Glyphs {
    std::string ohm, micro, deg, angle, beta, lambda;
    static Glyphs current()
    {
        if (co::config().unicode)
            return {"\xCE\xA9", "\xC2\xB5", "\xC2\xB0", "\xE2\x88\xA0", "\xCE\xB2", "\xCE\xBB"};
        return {"ohm", "u", "deg", "<", "beta", "lambda"};
    }
};

std::string machineNumber(double value)
{
    if (!std::isfinite(value)) return "";
    char buffer[64];
    std::snprintf(buffer, sizeof buffer, "%.10g", value);
    return buffer;
}

// Fixed point to `decimals`, but never fewer than 3 significant digits, so small
// values such as susceptance (~3e-6 S/km) do not collapse to 0.000003.
std::string fixed(double value, int decimals, bool sign = false)
{
    if (!std::isfinite(value)) return "n/a";
    char buffer[64];
    std::snprintf(buffer, sizeof buffer, sign ? "%+.*f" : "%.*f", decimals, value);
    return buffer;
}

// Fixed point to `decimals`, but never fewer than 3 significant digits, so small
// values such as susceptance (~3e-6 S/km) do not collapse to 0.000003.
std::string humanNumber(double value, int decimals)
{
    if (std::isfinite(value) && value != 0.0) {
        const int exponent = static_cast<int>(std::floor(std::log10(std::fabs(value))));
        decimals = std::max(decimals, 2 - exponent);
    }
    return fixed(value, decimals);
}

std::string slug(const std::string& text)
{
    std::string out;
    bool pending = false;
    for (unsigned char ch : text) {
        if (std::isalnum(ch)) {
            if (pending && !out.empty()) out += '_';
            pending = false;
            out += static_cast<char>(std::tolower(ch));
        } else {
            pending = true;
        }
    }
    return out;
}

class Report {
public:
    Report& section(const std::string& title, const std::string& key = "")
    {
        sections_.push_back({title, key.empty() ? slug(title) : key, {}});
        return *this;
    }
    Report& text(const std::string& label, const std::string& key, const std::string& value)
    {
        add(label, value, "", {{key, value, ""}});
        return *this;
    }
    Report& number(const std::string& label, const std::string& key, double value, int decimals,
                   const Unit& unit = Unit())
    {
        add(label, humanNumber(value, decimals), unit.human, {{key, machineNumber(value), unit.machine}});
        return *this;
    }
    Report& integer(const std::string& label, const std::string& key, long long value)
    {
        add(label, std::to_string(value), "", {{key, std::to_string(value), ""}});
        return *this;
    }
    // Human text differs from the machine value (e.g. an "auto" radius).
    Report& alternate(const std::string& label, const std::string& key, const std::string& humanText,
                      double machineValue, const Unit& unit)
    {
        add(label, humanText, "", {{key, machineNumber(machineValue), unit.machine}});
        return *this;
    }
    // "0.9944 <angle> +1.23<deg>"; machine keys KEY_mag and KEY_ang (deg).
    Report& polar(const std::string& label, const std::string& key, double magnitude, double angleDeg)
    {
        const Glyphs g = Glyphs::current();
        add(label, humanNumber(magnitude, 4) + " " + g.angle + " " + fixed(angleDeg, 2, true) + g.deg, "",
            {{key + "_mag", machineNumber(magnitude), ""}, {key + "_ang", machineNumber(angleDeg), "deg"}});
        return *this;
    }
    // "(x, y) m"; machine keys KEY_x and KEY_y.
    Report& xy(const std::string& label, const std::string& key, double x, double y, int decimals = 2)
    {
        add(label, "(" + humanNumber(x, decimals) + ", " + humanNumber(y, decimals) + ")", "m",
            {{key + "_x", machineNumber(x), "m"}, {key + "_y", machineNumber(y), "m"}});
        return *this;
    }

    void print(const std::string& title) const
    {
        if (co::config().format == co::Format::Human) {
            // Like cliout::Kv, but labels line up across every section.
            const co::Theme& theme = co::config().theme;
            std::size_t width = 0;
            for (const Section& section : sections_)
                for (const Row& row : section.rows) width = std::max(width, co::display_width(row.label) + 1);
            std::string out = co::header_line(title) + "\n";
            for (const Section& section : sections_) {
                out += "\n" + co::header_line(section.title) + "\n";
                for (const Row& row : section.rows) {
                    const std::string label = row.label + ":";
                    out += co::paint(theme.key, label) + std::string(width - co::display_width(label) + 1, ' ')
                         + row.value + (row.unit.empty() ? "" : " " + co::muted(row.unit)) + "\n";
                }
            }
            co::print(out);
            return;
        }
        co::Table table;
        table.col("Key").col("Value", co::Align::Right, 0, true).col("Unit");
        for (const Section& section : sections_)
            for (const Row& row : section.rows)
                for (const Field& field : row.fields)
                    table.row({section.key + "." + field.key, field.value, field.unit});
        table.print();
    }

private:
    struct Field { std::string key, value, unit; };
    struct Row { std::string label, value, unit; std::vector<Field> fields; };
    struct Section { std::string title, key; std::vector<Row> rows; };

    void add(const std::string& label, const std::string& value, const std::string& unit,
             std::vector<Field> fields)
    {
        if (sections_.empty()) section("General");
        sections_.back().rows.push_back({label, value, unit, std::move(fields)});
    }

    std::vector<Section> sections_;
};

double phaseDistance(double xa, double ya, double xb, double yb)
{
    const double d = std::hypot(xb - xa, yb - ya);
    return d < 0.1 ? 0.1 : d;   // same 0.1 m floor as TransmissionLine::compute()
}

void addInputs(Report& report, const LineTool::GeometryInput& g)
{
    const Glyphs y = Glyphs::current();
    const Unit ohmKm(y.ohm + "/km", "ohm/km");

    report.section("Phase coordinates (x, y)", "phase_coordinates");
    report.xy("Phase A", "phase_a", g.x1, g.y1);
    report.xy("Phase B", "phase_b", g.x2, g.y2);
    report.xy("Phase C", "phase_c", g.x3, g.y3);

    report.section("Conductor");
    report.number("GMR, DS", "gmr", g.DS, 5, "m");
    if (g.radius_m > 0) report.number("Outer radius", "outer_radius", g.radius_m, 5, "m");
    else report.alternate("Outer radius", "outer_radius", "auto (DS / 0.7788, solid round)",
                          g.DS / std::exp(-0.25), "m");
    report.integer("Sub-conductors per phase", "bundle_conductors", g.bundleNo);
    if (g.bundleNo > 1) report.number("Bundle spacing", "bundle_spacing", g.bundleSpace, 3, "m");
    report.number("AC resistance", "r_ac", g.r_ac, 4, ohmKm);

    report.section("Operating");
    report.number("Frequency", "frequency", g.freq, 1, "Hz");
    report.number("Length", "length", g.lengthKm, 1, "km");
    report.number("Voltage (L-L)", "voltage_ll", g.voltageKV, 1, "kV");
    report.number("Current", "current", g.currentA, 1, "A");

    const double d12 = phaseDistance(g.x1, g.y1, g.x2, g.y2);
    const double d23 = phaseDistance(g.x2, g.y2, g.x3, g.y3);
    const double d13 = phaseDistance(g.x1, g.y1, g.x3, g.y3);
    report.section("Geometry");
    report.number("D12", "d12", d12, 3, "m");
    report.number("D23", "d23", d23, 3, "m");
    report.number("D13", "d13", d13, 3, "m");
    report.number("GMD", "gmd", std::cbrt(d12 * d23 * d13), 3, "m");
}

void addResults(Report& report, const LineTool::LineResults& r)
{
    const Glyphs y = Glyphs::current();
    const Unit ohm(y.ohm, "ohm"), ohmKm(y.ohm + "/km", "ohm/km"), uFkm(y.micro + "F/km", "uF/km");

    report.section("Per-unit length");
    report.number("Inductance", "inductance", r.inductance_mH_km, 4, "mH/km");
    report.number("Capacitance", "capacitance", r.capacitance_uF_km, 5, uFkm);
    report.number("Reactance", "reactance", r.reactance_ohm_km, 4, ohmKm);
    report.number("Susceptance", "susceptance", r.susceptance_S_km, 6, "S/km");

    report.section("Propagation");
    report.number("Zc", "zc", r.Zc_ohm, 3, ohm);
    report.number(y.beta + " (k)", "beta", r.k_rad_km, 6, "rad/km");
    report.number("Velocity factor", "velocity_factor", r.vel_factor, 4);

    report.section("Power system");
    report.number("SIL", "sil", r.SIL_MVA, 2, "MVA");
    report.number(y.lambda + "/4 length", "quarter_wave_length", r.quarter_wave_km, 1, "km");
    report.number("Total admittance", "total_admittance", r.admittance_S, 4, "S");
    report.number("Charging", "charging", r.charging_MVAR, 2, "MVAR");
    report.number("Loadability", "loadability", r.loadability_MW, 1, "MW");

    report.section("ABCD matrix");
    report.polar("A", "a", r.A_mag, r.A_ang);
    report.polar("B", "b", r.B_mag, r.B_ang);
    report.polar("C", "c", r.C_mag, r.C_ang);
    report.polar("D", "d", r.D_mag, r.D_ang);
}

std::string joinFlags(const std::vector<std::string>& flags)
{
    std::string joined;
    for (const std::string& flag : flags) joined += (joined.empty() ? "" : ", ") + std::string("--") + flag;
    return joined.empty() ? "none" : joined;
}

} // namespace

void transmission_command::showHelp() const
{
    std::cout <<
        "Usage: ps transmission [options]\n\n"
        "Single circuit transmission line parameters: per-unit length R/L/C, Zc, beta,\n"
        "SIL, charging, loadability and the ABCD matrix.\n\n"
        "Inputs are layered, later layers win:\n"
        "  1. base file   <data-dir>/base_line.linetool (132 kV, FIRH150m0G geometry)\n"
        "  2. --line      line definition .json (same schema as the base file; partial is fine)\n"
        "  3. --conductor codename from <data-dir>/conductors/*.json (sets GMR, radius, Rac)\n"
        "  4. individual flags below\n\n"
        "Source options:\n"
        "  --base FILE          base .linetool file (default <data-dir>/base_line.linetool)\n"
        "  --data-dir DIR       data directory (default $POWERSYSTEMS_DATA, else ./data)\n"
        "  --line NAME|FILE     line definition: a .json path, or NAME for <lines-dir>/NAME.json\n"
        "  --lines-dir DIR      lines directory (default <data-dir>/lines)\n"
        "  --conductor NAME     conductor codename, e.g. Venus, Iodine, Cricket\n\n"
        "Overrides (values in the units shown):\n";
    for (const auto& spec : line_service::numericOverrideSpecs())
        std::cout << "  --" << std::left << std::setw(14) << spec.flagName << " "
                  << std::setw(7) << spec.unit << " " << spec.help << "\n";
    std::cout <<
        "\nOutput options:\n"
        "  --json               one JSON document\n"
        "  --terse              tab separated key/value/unit, full precision\n"
        "  --no-color           disable colour\n"
        "  --ascii              ASCII symbols in human output\n"
        "  -h, --help           this text\n\n"
        "Flags accept '--flag value' or '--flag=value'.\n";
}

int transmission_command::execute(const std::vector<std::string>& args)
{
    try {
        const Options options = parseArgs(args);
        applyOutputOptions(options);
        if (options.help) { showHelp(); return 0; }

        const line_service::ResolvedLine resolved = line_service::resolveLine(options.request);
        for (const std::string& warning : resolved.warnings) co::warn(warning);

        const LineTool::GeometryInput& geometry = resolved.geometry;
        const LineTool::LineResults results = LineTool::TransmissionLine::compute(geometry);

        Report report;
        report.section("Source");
        report.text("Base", "base", resolved.baseDescription);
        report.text("Line", "line", resolved.lineDescription);
        report.text("Conductor", "conductor", resolved.conductorDescription);
        report.text("Overrides", "overrides", joinFlags(resolved.appliedOverrideFlagNames));
        addInputs(report, geometry);
        addResults(report, results);
        report.print("Transmission line");
        return 0;
    }
    catch (const std::exception& failure) {
        co::error(failure.what());
        return 1;
    }
}
