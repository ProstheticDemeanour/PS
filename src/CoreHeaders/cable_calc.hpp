// cable_calc.hpp
// Cable run calculator (voltage drop, losses, charging) and maximum route
// length solver for a three phase cable circuit. Header-only, C++17.
//
// Ported from Calculator.cpp onto LineTool::cables (Cables.hpp), so the CLI
// does not need CableData.h or DatabaseManager.
//
// Shunt quantities are computed from first principles; the tabulated
// charging current and dielectric loss in the JSON are never used:
//   Ic = omega C U0                        (per phase)
//   Wd = omega C U0^2 tan(delta)           (per phase, IEC 60287-1-1 2.2)
// C is the tabulated per-phase capacitance (individually screened cores, so
// coaxial C per core for single core, three core and triplex alike).
// tan(delta) is Cable::tan_delta, set by Cables.hpp per IEC 60287-1-1
// Table 3 (XLPE 0.004 up to and including 19/33 kV, Um 36 kV); a
// SystemSetup::tanDelta > 0 overrides it.
// Reactance is scaled from the 50 Hz tabulated value by frequencyHz.
//
// Series model: short line, R + jX only, full-load current fixed by S and U
// at the sending end, lagging power factor:
//   dV_ph = I (R cos phi + X sin phi)
// Charging current is reported but not included in dV or losses. Losses are
// I^2 R only; dielectric loss is reported separately and is not counted in
// losses_pct.
#pragma once

#include "Cables.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace cable_calc {

namespace cb = LineTool::cables;
using cb::Arrangement;
using cb::Cable;
using cb::CableTable;
using cb::Construction;
using cb::Material;

struct SystemSetup {
    double      voltageKV      = 33.0;
    double      powerMVA       = 10.0;
    double      powerFactor    = 0.95;
    double      lengthKm       = 1.0;
    Arrangement arrangement    = Arrangement::Trefoil;

    // Lookup key into the cable tables.
    int         sizeMm2        = 240;

    // Catalogue identifiers. cableId is accepted and reported but cannot be
    // resolved against the JSON tables. voltageRating (e.g. "19/33kV") picks
    // the table by its U rating; empty means use voltageKV.
    int         cableId        = -1;
    std::string voltageRating;

    // "copper", "aluminium" or empty for either (copper wins a tie).
    std::string conductorMaterial;

    // Table selection, passed to cables::findTable().
    Construction construction  = Construction::SingleCore;
    bool         armoured      = false;

    // Design limits
    double      maxVoltDropPct = 5.0;    // % of nominal phase voltage
    double      maxLossPct     = 3.0;    // % of transmitted active power

    // When true, lengthKm is ignored and the longest route within both
    // limits is solved for and used as the working length.
    bool        useMaxLength   = false;

    // Not in the original struct.
    double      frequencyHz    = 50.0;   // tabulated reactances are 50 Hz values
    double      tanDelta       = 0.0;    // 0 = IEC 60287-1-1 Table 3 default
};

struct CalcResults {
    double R           = 0.0;   // ohm, per phase, whole route
    double X           = 0.0;   // ohm
    double Z           = 0.0;   // ohm
    double current     = 0.0;   // A
    double deltaV_V    = 0.0;   // V, line to line
    double deltaV_pct  = 0.0;   // % of nominal
    double P_MW        = 0.0;
    double Q_Mvar      = 0.0;
    double losses_kW   = 0.0;   // I^2 R, three phases
    double dielLoss_kW = 0.0;   // omega C U0^2 tan(delta), three phases
    double losses_pct  = 0.0;   // losses_kW / P
    double chargingA   = 0.0;   // omega C U0, per phase, whole route
};

struct MaxLengthResult {
    double lengthKm_voltDrop = 0.0;   // km at which %dV == maxVoltDropPct
    double lengthKm_loss     = 0.0;   // km at which %loss == maxLossPct
    double lengthKm          = 0.0;   // governing (smaller) length
    bool   voltDropGoverns   = true;
};

// ---- shunt quantities, first principles -----------------------------------------

// Cables.hpp sets Cable::tan_delta per IEC 60287-1-1 Table 3 at load
// (0.004 for XLPE up to 19/33 kV). SystemSetup::tanDelta > 0 overrides.
inline double tanDeltaFor(const SystemSetup& s, const Cable& c)
{
    return s.tanDelta > 0.0 ? s.tanDelta : c.tan_delta;
}

// Charging current per phase, A/km, at operating U (kV).
inline double charging_A_km(const Cable& c, double voltageKV, double freqHz)
{
    return c.chargingCurrent_A_km(voltageKV, freqHz);
}

// Dielectric loss per phase, W/km, at operating U (kV).
inline double dielectric_W_km(const Cable& c, double voltageKV, double freqHz, double tanDelta)
{
    const double u0 = voltageKV * 1e3 / std::sqrt(3.0);
    return c.susceptance_S_km(freqHz) * tanDelta * u0 * u0;
}

// ---- series impedance -------------------------------------------------------------

// Throws std::invalid_argument for flat arrangements on three core / triplex.
inline void perKmImpedance(const Cable& c, Arrangement a, double freqHz,
                           double& R_per_km, double& X_per_km)
{
    R_per_km = c.acResistance(a);
    X_per_km = c.reactance(a, freqHz);
}

// ---- validation ---------------------------------------------------------------

inline std::vector<std::string> validate(const SystemSetup& p)
{
    std::vector<std::string> e;
    if (!(p.voltageKV > 0.0))                           e.push_back("voltage must be > 0 kV");
    if (!(p.powerMVA >= 0.0))                           e.push_back("power must be >= 0 MVA");
    if (!(p.powerFactor > 0.0 && p.powerFactor <= 1.0)) e.push_back("power factor must be in (0, 1]");
    if (!p.useMaxLength && !(p.lengthKm >= 0.0))        e.push_back("length must be >= 0 km");
    if (!(p.maxVoltDropPct > 0.0))                      e.push_back("max volt drop must be > 0 %");
    if (!(p.maxLossPct > 0.0))                          e.push_back("max loss must be > 0 %");
    if (!(p.frequencyHz > 0.0))                         e.push_back("frequency must be > 0 Hz");
    if (!(p.tanDelta >= 0.0 && p.tanDelta < 1.0))       e.push_back("tan delta must be in [0, 1), 0 = IEC default");
    if (p.sizeMm2 <= 0)                                 e.push_back("cable size must be > 0 mm2");
    return e;
}

// ---- calculation --------------------------------------------------------------

inline CalcResults calculate(const SystemSetup& p, const Cable& cable, double tanDelta)
{
    double R_km = 0.0, X_km = 0.0;
    perKmImpedance(cable, p.arrangement, p.frequencyHz, R_km, X_km);

    CalcResults r;
    r.R = R_km * p.lengthKm;
    r.X = X_km * p.lengthKm;
    r.Z = std::hypot(r.R, r.X);

    const double Vph    = p.voltageKV * 1e3 / std::sqrt(3.0);
    const double sinPhi = std::sqrt(std::max(0.0, 1.0 - p.powerFactor * p.powerFactor));
    r.current           = p.powerMVA * 1e6 / (std::sqrt(3.0) * p.voltageKV * 1e3);

    const double dVph   = r.current * (r.R * p.powerFactor + r.X * sinPhi);
    r.deltaV_V          = dVph * std::sqrt(3.0);
    r.deltaV_pct        = dVph / Vph * 100.0;

    r.P_MW              = p.powerMVA * p.powerFactor;
    r.Q_Mvar            = p.powerMVA * sinPhi;
    r.losses_kW         = 3.0 * r.current * r.current * r.R / 1e3;
    r.dielLoss_kW       = 3.0 * dielectric_W_km(cable, p.voltageKV, p.frequencyHz, tanDelta) * p.lengthKm / 1e3;
    r.losses_pct        = (r.P_MW > 0.0) ? r.losses_kW / (r.P_MW * 1e3) * 100.0 : 0.0;
    r.chargingA         = charging_A_km(cable, p.voltageKV, p.frequencyHz) * p.lengthKm;
    return r;
}

// Both %dV and %loss are linear in L at fixed I, so each limit is solved
// directly. A limit that can never be reached (zero load) gives +inf.
inline MaxLengthResult calculateMaxLength(const SystemSetup& p, const Cable& cable)
{
    double R_km = 0.0, X_km = 0.0;
    perKmImpedance(cable, p.arrangement, p.frequencyHz, R_km, X_km);

    const double inf     = std::numeric_limits<double>::infinity();
    const double Vph     = p.voltageKV * 1e3 / std::sqrt(3.0);
    const double current = p.powerMVA * 1e6 / (std::sqrt(3.0) * p.voltageKV * 1e3);
    const double sinPhi  = std::sqrt(std::max(0.0, 1.0 - p.powerFactor * p.powerFactor));
    const double P_kW    = p.powerMVA * p.powerFactor * 1e3;

    MaxLengthResult res;
    const double vdPerKm = 100.0 * current * (R_km * p.powerFactor + X_km * sinPhi) / Vph;
    res.lengthKm_voltDrop = (vdPerKm > 0.0) ? p.maxVoltDropPct / vdPerKm : inf;

    const double lossPerKm = (P_kW > 0.0) ? (3.0 * current * current * R_km / 1e3) / P_kW * 100.0 : 0.0;
    res.lengthKm_loss = (lossPerKm > 0.0) ? p.maxLossPct / lossPerKm : inf;

    res.voltDropGoverns = res.lengthKm_voltDrop <= res.lengthKm_loss;
    res.lengthKm        = std::min(res.lengthKm_voltDrop, res.lengthKm_loss);
    return res;
}

// ---- system JSON ---------------------------------------------------------------
// Keys are the SystemSetup member names. Missing keys keep their defaults.
// "arrangement" and "construction" are strings. Unknown keys come back as
// warnings so a typo does not pass silently.

inline std::vector<std::string> applyJson(SystemSetup& s, const nlohmann::json& j)
{
    using nlohmann::json;
    if (!j.is_object()) throw std::runtime_error("system file: top level is not an object");

    std::vector<std::string> warnings;
    auto number = [&](const std::string& key, const json& v) {
        if (!v.is_number()) throw std::runtime_error("system file: \"" + key + "\" must be a number");
        return v.get<double>();
    };
    auto text = [&](const std::string& key, const json& v) {
        if (!v.is_string()) throw std::runtime_error("system file: \"" + key + "\" must be a string");
        return v.get<std::string>();
    };
    auto boolean = [&](const std::string& key, const json& v) {
        if (!v.is_boolean()) throw std::runtime_error("system file: \"" + key + "\" must be true or false");
        return v.get<bool>();
    };

    for (const auto& [key, v] : j.items()) {
        if      (key == "voltageKV")         s.voltageKV = number(key, v);
        else if (key == "powerMVA")          s.powerMVA = number(key, v);
        else if (key == "powerFactor")       s.powerFactor = number(key, v);
        else if (key == "lengthKm")          s.lengthKm = number(key, v);
        else if (key == "sizeMm2")           s.sizeMm2 = static_cast<int>(std::lround(number(key, v)));
        else if (key == "cableId")           s.cableId = static_cast<int>(std::lround(number(key, v)));
        else if (key == "maxVoltDropPct")    s.maxVoltDropPct = number(key, v);
        else if (key == "maxLossPct")        s.maxLossPct = number(key, v);
        else if (key == "frequencyHz")       s.frequencyHz = number(key, v);
        else if (key == "tanDelta")          s.tanDelta = number(key, v);
        else if (key == "voltageRating")     s.voltageRating = text(key, v);
        else if (key == "conductorMaterial") s.conductorMaterial = text(key, v);
        else if (key == "arrangement")       s.arrangement = cb::parseArrangement(text(key, v));
        else if (key == "construction")      s.construction = cb::parseConstruction(text(key, v));
        else if (key == "armoured")          s.armoured = boolean(key, v);
        else if (key == "useMaxLength")      s.useMaxLength = boolean(key, v);
        else warnings.push_back("system file: unknown key \"" + key + "\" ignored");
    }
    return warnings;
}

inline std::vector<std::string> loadSystemFile(SystemSetup& s, const std::filesystem::path& path)
{
    std::ifstream f(path);
    if (!f) throw std::runtime_error("cannot open system file " + path.string());
    try {
        return applyJson(s, nlohmann::json::parse(f));
    } catch (const nlohmann::json::exception& ex) {
        throw std::runtime_error(path.filename().string() + ": " + ex.what());
    }
}

// ---- cable selection -----------------------------------------------------------

// "19/33kV" -> 33, "33kV" -> 33, "33" -> 33. Returns 0 if no number found.
inline double ratingKV(const std::string& rating)
{
    const auto slash = rating.rfind('/');
    const std::string tail = (slash == std::string::npos) ? rating : rating.substr(slash + 1);
    const char* begin = tail.c_str();
    char* end = nullptr;
    const double v = std::strtod(begin, &end);
    return (end != begin && v > 0.0) ? v : 0.0;
}

struct Selection {
    const CableTable* table = nullptr;
    const Cable*      cable = nullptr;
    double            tanDelta = 0.0;
    std::vector<std::string> warnings;
};

// Table: cables::findTable() on rated U (voltageRating if given, else
// voltageKV), construction, armoured and material. Without voltageRating and
// no exact match, the lowest rating above voltageKV is used with a warning.
// Cable: exact size match in that table.
inline Selection selectCable(const std::vector<CableTable>& tables, const SystemSetup& s)
{
    Selection sel;
    if (tables.empty()) throw std::runtime_error("no cable tables found");

    std::optional<Material> material;
    if (!s.conductorMaterial.empty()) material = cb::parseMaterial(s.conductorMaterial);

    const bool byRating = !s.voltageRating.empty();
    const double wantKV = byRating ? ratingKV(s.voltageRating) : s.voltageKV;
    if (byRating && wantKV <= 0.0)
        throw std::runtime_error("cannot read a kV rating from voltage rating '" + s.voltageRating + "'");

    sel.table = cb::findTable(tables, wantKV, s.construction, material, s.armoured);

    if (!sel.table && !byRating) {
        for (const CableTable& t : tables) {
            if (t.voltage_kV < s.voltageKV) continue;
            if (!cb::findTable(tables, t.voltage_kV, s.construction, material, s.armoured)) continue;
            if (!sel.table || t.voltage_kV < sel.table->voltage_kV)
                sel.table = cb::findTable(tables, t.voltage_kV, s.construction, material, s.armoured);
        }
        if (sel.table) {
            char buf[200];
            std::snprintf(buf, sizeof buf, "no table rated at %g kV, using %s (%s)",
                          wantKV, sel.table->label().c_str(), sel.table->voltage_rating.c_str());
            sel.warnings.push_back(buf);
        }
    }

    if (!sel.table) {
        std::string have;
        for (const CableTable& t : tables) {
            if (t.construction != s.construction || t.armoured != s.armoured) continue;
            if (material && t.material != *material) continue;
            if (have.find(t.voltage_rating) == std::string::npos)
                have += (have.empty() ? "" : ", ") + t.voltage_rating;
        }
        char buf[300];
        std::snprintf(buf, sizeof buf, "no %s%s %s table rated %g kV (ratings for that type: %s)",
                      cb::toString(s.construction), s.armoured ? " armoured" : "",
                      material ? cb::toString(*material) : "", wantKV, have.empty() ? "none" : have.c_str());
        throw std::runtime_error(buf);
    }

    if (s.voltageKV > sel.table->voltage_kV * 1.10 + 1e-9) {
        char buf[160];
        std::snprintf(buf, sizeof buf, "operating voltage %g kV exceeds the %s cable rating by more than 10 %%",
                      s.voltageKV, sel.table->voltage_rating.c_str());
        sel.warnings.push_back(buf);
    }

    sel.cable = cb::findBySize(*sel.table, s.sizeMm2);
    if (!sel.cable) {
        std::string have;
        for (const Cable& c : sel.table->cables) {
            char b[16];
            std::snprintf(b, sizeof b, "%g", c.size_mm2);
            have += (have.empty() ? "" : ", ") + std::string(b);
        }
        throw std::runtime_error("no " + std::to_string(s.sizeMm2) + " mm2 cable in "
                                 + sel.table->label() + " (sizes: " + have + ")");
    }
    if (!sel.cable->hasArrangement(s.arrangement))
        throw std::runtime_error(std::string(cb::toString(s.construction)) + " cables have no "
                                 + cb::toString(s.arrangement) + " data, use --arrangement trefoil");
    if (!(sel.cable->capacitance_uF_km > 0.0))
        throw std::runtime_error(sel.cable->describe() + " has no tabulated capacitance");

    sel.tanDelta = tanDeltaFor(s, *sel.cable);

    if (s.cableId >= 0)
        sel.warnings.push_back("cableId " + std::to_string(s.cableId)
                               + " ignored: the JSON tables have no catalogue ids, selected by size");
    return sel;
}

} // namespace cable_calc
