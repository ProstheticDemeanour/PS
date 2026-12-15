// Cables.hpp
// Single-header power cable database loader (C++17), companion to
// Conductors.hpp. Requires nlohmann/json (https://github.com/nlohmann/json).
//
// Reads the MV cable tables in <root>/src/Inputs/cables (Olex style: SC_*, TC_*,
// Triplex_*, single core, three core, SWA armoured and triplex, Cu and Al,
// 3.8/6.6 kV to 19/33 kV) and exposes per-km sequence impedances, current
// ratings, fault ratings and an RLGC mapping for TransmissionLine.hpp.
//
// Usage:
//   #include "TransmissionLine.hpp"
//   #include "Cables.hpp"
//   using namespace LineTool;
//
//   auto tables = cables::loadAll();                  // <root>/src/Inputs/cables/*.json
//   const auto* t = cables::findTable(tables, 33.0, cables::Construction::SingleCore,
//                                     cables::Material::Copper);
//   const auto* c = cables::findBySize(*t, 240);
//
//   auto z1 = c->z1(cables::Arrangement::Trefoil);    // ohm/km, complex
//   auto z0 = c->z0();                                // ohm/km, complex
//   auto Iz = c->ratings.get(cables::Installation::Ground,
//                            cables::Arrangement::Trefoil,
//                            cables::Bonding::Solid); // A, optional
//
//   LineRLGC q;                                       // any type with r, l, g, c
//   c->applyTo(q, cables::Arrangement::Trefoil);
//
// ---- Shunt quantities from first principles ------------------------------------
// Charging current and dielectric loss are computed, never read from the
// JSON (the tabulated values load into tabulated_* fields for reference):
//   Ic = omega C U0          Wd = omega C U0^2 tan(delta)
// tan(delta) defaults per IEC 60287-1-1 Table 3 (see defaultTanDelta()).
//
// ---- Tables -------------------------------------------------------------------
// A CableTable is one file AND one conductor material. The source files mix
// copper and aluminium, so loadFile() splits each file into one table per
// material; within a table a size is unique and findBySize() is unambiguous.
// loadAll() reads every *.json in the folder that has a "cables" array and
// silently skips the rest. It
// sorts tables by U, then construction (single core, three core, triplex),
// unarmoured before armoured, standard before URD, copper before aluminium.
//
// ---- JSON layout ----------------------------------------------------------------
//   { "meta":   { "manufacturer", "catalogue", "standard", "construction",
//                 "voltage_rating": "U0/UkV", "insulation",
//                 "temperature_rating_C", "fault_level", "notes" },
//     "cables": [ { "conductor_material", "size_mm2", "product_code",
//                   "overall_diameter_mm", "max_dc_resistance_20C", ...,
//                   "current_ratings": { "in_air": {...}, "in_ground": {...},
//                                        "in_duct": {...},
//                                        "fault_current_1s_kA": {...} },
//                   "armour_dc_resistance_20C" (SWA only) }, ... ] }
// The older single-file layout (cables_33kV_XLPE.json: meta.voltage_rating_kV,
// meta.conductor, no per-cable material) still loads.
//
// Units as tabulated (the JSON keys do not carry most of them):
//   resistance, reactance, screen, armour, zero sequence : ohm/km
//   capacitance_uF_per_km                                : uF/km
//   charging_current_per_phase                           : A/km at rated U0
//   dielectric_loss_per_phase                            : W/km at rated U0
//   insulation_resistance_20C_Mohm_km                    : Mohm.km
//   max_dielectric_stress_kV_per_mm                      : kV/mm
//   current ratings A, fault currents kA for 1 s
// Tabulated reactances are 50 Hz values.
//
// ---- Nulls and missing data ---------------------------------------------------
// A null or absent number loads as 0.0 (std::nullopt for the optional
// fields) and its key is listed in Cable::missing().
//   * ac_resistance_flat_spaced is null in every source row. acResistance()
//     falls back to the flat touching value for FlatSpaced (the old 33 kV
//     table put flat spaced R about 1 % above flat touching).
//   * Three core and triplex rows carry no flat reactance. hasArrangement()
//     is false for those, and acResistance()/reactance()/z1()/applyTo() throw
//     std::invalid_argument rather than return X = 0.
//
// ASCII only (MSVC safe).
#pragma once

#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#endif

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <tuple>
#include <vector>

namespace LineTool {
namespace cables {

using cdouble = std::complex<double>;

// ---- Input locations -----------------------------------------------------------
// Project root: $PS_ROOT, else the first ancestor of the executable that
// holds src/Inputs, else the current directory. Inputs live in
// <root>/src/Inputs (cable_system.json) and <root>/src/Inputs/cables (tables).
inline std::filesystem::path projectRoot()
{
    namespace fs = std::filesystem;
#ifdef _WIN32
    if (const wchar_t* env = _wgetenv(L"PS_ROOT"); env && *env) return fs::path(env);
    wchar_t buf[MAX_PATH];
    const DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    const fs::path exe = (n > 0 && n < MAX_PATH) ? fs::path(buf) : fs::path();
#else
    if (const char* env = std::getenv("PS_ROOT"); env && *env) return fs::path(env);
    std::error_code ec;
    const fs::path exe = fs::read_symlink("/proc/self/exe", ec);
#endif
    for (fs::path p = exe.parent_path(); !p.empty(); p = p.parent_path()) {
        std::error_code ec2;
        if (fs::is_directory(p / "src" / "Inputs", ec2)) return p;
        if (p == p.root_path()) break;
    }
    return fs::current_path();
}

inline std::filesystem::path defaultInputsDir() { return projectRoot() / "src" / "Inputs"; }
inline std::filesystem::path defaultCableDir()  { return defaultInputsDir() / "cables"; }

// ---- Enums --------------------------------------------------------------------
enum class Arrangement  { Trefoil, FlatTouching, FlatSpaced };
enum class Material     { Unknown, Copper, Aluminium };
enum class Construction { Unknown, SingleCore, ThreeCore, Triplex };
enum class Installation { Air, Ground, Duct };
// Rating key suffix as in the source: "_solid" and "_bonded". The solid
// figures are the lower ones in air and in ground on every row, which fits
// screens solidly bonded at both ends (circulating current loss); "bonded"
// is presumably single point or cross bonded. Check against the catalogue.
enum class Bonding      { Solid, Bonded };

inline const char* toString(Arrangement a)
{
    switch (a) {
        case Arrangement::Trefoil:      return "trefoil";
        case Arrangement::FlatTouching: return "flat_touching";
        case Arrangement::FlatSpaced:   return "flat_spaced";
    }
    return "?";
}

inline const char* toString(Material m)
{
    switch (m) {
        case Material::Copper:    return "copper";
        case Material::Aluminium: return "aluminium";
        case Material::Unknown:   break;
    }
    return "unknown";
}

inline const char* toString(Construction c)
{
    switch (c) {
        case Construction::SingleCore: return "single_core";
        case Construction::ThreeCore:  return "three_core";
        case Construction::Triplex:    return "triplex";
        case Construction::Unknown:    break;
    }
    return "unknown";
}

inline const char* toString(Installation i)
{
    switch (i) {
        case Installation::Air:    return "in_air";
        case Installation::Ground: return "in_ground";
        case Installation::Duct:   return "in_duct";
    }
    return "?";
}

inline const char* toString(Bonding b) { return b == Bonding::Solid ? "solid" : "bonded"; }

namespace detail {
inline std::string lowerAlnum(const std::string& s)
{
    std::string k;
    for (unsigned char ch : s)
        if (std::isalnum(ch)) k += static_cast<char>(std::tolower(ch));
    return k;
}
} // namespace detail

// "trefoil", "flat_touching", "flat_spaced" (also "flat" -> FlatTouching),
// case and separator insensitive. Throws std::invalid_argument otherwise.
inline Arrangement parseArrangement(const std::string& s)
{
    const std::string k = detail::lowerAlnum(s);
    if (k == "trefoil" || k == "trefoiltouching") return Arrangement::Trefoil;
    if (k == "flat" || k == "flattouching")       return Arrangement::FlatTouching;
    if (k == "flatspaced")                        return Arrangement::FlatSpaced;
    throw std::invalid_argument("Unknown cable arrangement '" + s
                                + "' (trefoil, flat_touching, flat_spaced)");
}

// "copper"/"cu", "aluminium"/"aluminum"/"al". Throws on anything else.
inline Material parseMaterial(const std::string& s)
{
    const std::string k = detail::lowerAlnum(s);
    if (k == "cu" || k.find("copper") != std::string::npos)              return Material::Copper;
    if (k == "al" || k.find("alumin") != std::string::npos)              return Material::Aluminium;
    throw std::invalid_argument("Unknown conductor material '" + s + "' (copper, aluminium)");
}

// "sc"/"single_core", "tc"/"three_core", "triplex". Throws on anything else.
inline Construction parseConstruction(const std::string& s)
{
    const std::string k = detail::lowerAlnum(s);
    if (k == "sc" || k == "singlecore") return Construction::SingleCore;
    if (k == "tc" || k == "threecore")  return Construction::ThreeCore;
    if (k == "triplex")                 return Construction::Triplex;
    throw std::invalid_argument("Unknown cable construction '" + s
                                + "' (single_core, three_core, triplex)");
}

// Resistance temperature coefficient at 20 degC, 1/K (IEC 60228 basis).
inline double alpha20(Material m) { return m == Material::Aluminium ? 0.00403 : 0.00393; }

// Loss tangent defaults, IEC 60287-1-1 Table 3. The lower band is "up to and
// including 18/30 (36) kV", i.e. Um = 36 kV, which takes in 19/33 kV
// (U0 = 19.05 kV). The Olex tables give 0.004 at every voltage up to 33 kV.
inline constexpr double kTanDeltaBandU0_kV  = 19.05;   // U0 above this -> HV row
inline constexpr double kTanDeltaXlpe       = 0.004;   // XLPE unfilled, up to 18/30 (36) kV
inline constexpr double kTanDeltaXlpeHv     = 0.001;   // XLPE unfilled, above
inline constexpr double kTanDeltaEpr        = 0.020;   // EPR, up to 18/30 (36) kV
inline constexpr double kTanDeltaEprHv      = 0.005;   // EPR, above
inline constexpr double kTanDeltaPvc        = 0.100;
inline constexpr double kTanDeltaPe         = 0.001;

// tan(delta) for an insulation name ("XLPE", "EPR", "PVC", "PE") at U0 (kV).
// Unrecognised names get the XLPE value.
inline double defaultTanDelta(const std::string& insulation, double U0_kV)
{
    std::string k;
    for (unsigned char ch : insulation) k += static_cast<char>(std::toupper(ch));
    const bool hv = U0_kV > kTanDeltaBandU0_kV + 1e-6;
    if (k.find("XLPE") != std::string::npos) return hv ? kTanDeltaXlpeHv : kTanDeltaXlpe;
    if (k.find("EPR")  != std::string::npos) return hv ? kTanDeltaEprHv  : kTanDeltaEpr;
    if (k.find("PVC")  != std::string::npos) return kTanDeltaPvc;
    if (k.find("PE")   != std::string::npos) return kTanDeltaPe;
    return hv ? kTanDeltaXlpeHv : kTanDeltaXlpe;
}

// ---- Current ratings ------------------------------------------------------------
// Continuous ratings (A) per IEC 60287 at the conditions in meta.notes, and
// 1 s fault ratings (kA). Absent combinations are std::nullopt: single core
// tables carry flat ratings in ground and duct, three core and triplex
// tables only trefoil in air and in ground.
struct CurrentRatings {
    std::optional<double> amps[3][3][2];   // [Installation][Arrangement][Bonding]
    std::optional<double> fault_conductor_1s_kA;
    std::optional<double> fault_screen_1s_kA;

    std::optional<double> get(Installation i, Arrangement a, Bonding b) const
    {
        return amps[int(i)][int(a)][int(b)];
    }

    // Adiabatic scaling I_t = I_1s / sqrt(t), kA. Conservative (low) for
    // t much over 1 s, where IEC 60949 non-adiabatic credit is ignored.
    std::optional<double> conductorFault_kA(double t_s) const
    {
        if (!fault_conductor_1s_kA || !(t_s > 0.0)) return std::nullopt;
        return *fault_conductor_1s_kA / std::sqrt(t_s);
    }
    std::optional<double> screenFault_kA(double t_s) const
    {
        if (!fault_screen_1s_kA || !(t_s > 0.0)) return std::nullopt;
        return *fault_screen_1s_kA / std::sqrt(t_s);
    }
};

// ---- Cable --------------------------------------------------------------------
struct Cable {
    Material    material = Material::Unknown;
    double      size_mm2 = 0.0;
    std::string product_code;
    double      overall_diameter_mm = 0.0;

    // Conductor (0.0 = not tabulated, see missing())
    double dc_resistance_20C = 0.0;            // ohm/km, maximum
    double ac_resistance_trefoil = 0.0;        // ohm/km, trefoil touching, at rated temp
    double ac_resistance_flat_touching = 0.0;  // ohm/km
    double ac_resistance_flat_spaced = 0.0;    // ohm/km (null in all current data)
    double reactance_trefoil = 0.0;            // ohm/km, 50 Hz
    double reactance_flat_touching = 0.0;      // ohm/km, 50 Hz
    double reactance_flat_spaced = 0.0;        // ohm/km, 50 Hz

    // Insulation
    double insulation_resistance_Mohm_km = 0.0;   // at 20 degC
    double capacitance_uF_km = 0.0;               // per phase
    double max_stress_kV_mm = 0.0;
    // Loss tangent used for G and dielectric loss. Set by the loader from
    // defaultTanDelta(insulation, U0); overwrite it to use your own value.
    double tan_delta = kTanDeltaXlpe;

    // Catalogue values, kept for reference only. Nothing in this header
    // uses them: chargingCurrent_A_km() and dielectricLoss_W_km() work from
    // C, U and tan(delta).
    double tabulated_charging_A_km = 0.0;         // per phase at rated U0
    double tabulated_dielectric_loss_W_km = 0.0;  // per phase at rated U0

    // Screen, armour, zero sequence
    double                screen_dc_resistance_20C = 0.0;   // ohm/km
    std::optional<double> armour_dc_resistance_20C;         // ohm/km, SWA only
    double                r0_ohm_km = 0.0;                  // zero_sequence_resistance_20C
    double                x0_ohm_km = 0.0;                  // zero_sequence_reactance_50hz

    CurrentRatings ratings;

    std::vector<std::string> missing_keys;     // null or absent, filled by the loader

    const std::vector<std::string>& missing() const { return missing_keys; }

    std::string describe() const
    {
        char buf[64];
        std::snprintf(buf, sizeof buf, "%g mm2 %s", size_mm2, toString(material));
        return product_code.empty() ? std::string(buf) : std::string(buf) + " (" + product_code + ")";
    }

    // True if the table gives a reactance for this arrangement. False for
    // the flat arrangements on three core and triplex cables.
    bool hasArrangement(Arrangement a) const { return x50(a) > 0.0; }

    // Positive sequence AC resistance at rated temperature, ohm/km.
    // FlatSpaced falls back to FlatTouching when the table leaves it null.
    // Throws std::invalid_argument if !hasArrangement(a).
    double acResistance(Arrangement a) const
    {
        require(a);
        switch (a) {
            case Arrangement::Trefoil:      return ac_resistance_trefoil;
            case Arrangement::FlatTouching: return ac_resistance_flat_touching;
            case Arrangement::FlatSpaced:
                return ac_resistance_flat_spaced > 0.0 ? ac_resistance_flat_spaced
                                                       : ac_resistance_flat_touching;
        }
        return 0.0;
    }

    // Positive sequence reactance, ohm/km, scaled linearly from 50 Hz.
    // Throws std::invalid_argument if !hasArrangement(a).
    double reactance(Arrangement a, double freqHz = 50.0) const
    {
        require(a);
        return x50(a) * freqHz / 50.0;
    }

    // Positive (= negative) sequence series impedance, ohm/km.
    // Flat formation values are the tabulated average of the three phases.
    cdouble z1(Arrangement a, double freqHz = 50.0) const
    {
        return { acResistance(a), reactance(a, freqHz) };
    }

    // Zero sequence series impedance, ohm/km, as tabulated. The source labels
    // R0 at 20 degC and does not state the return path; on single core and
    // triplex rows R0 is 0.87 to 0.98 x (R + R_screen), i.e. screen return.
    cdouble z0(double freqHz = 50.0) const
    {
        return { r0_ohm_km, x0_ohm_km * freqHz / 50.0 };
    }

    // Shunt capacitance per phase, F/km.
    double capacitance_F_km() const { return capacitance_uF_km * 1e-6; }

    // Shunt susceptance per phase, S/km.
    double susceptance_S_km(double freqHz = 50.0) const
    {
        return 2.0 * 3.14159265358979323846 * freqHz * capacitance_F_km();
    }

    // Charging current per phase, A/km, at line voltage U (kV):
    //   Ic = omega * C * U / sqrt(3)
    double chargingCurrent_A_km(double voltage_kV, double freqHz = 50.0) const
    {
        return susceptance_S_km(freqHz) * voltage_kV * 1e3 / std::sqrt(3.0);
    }

    // Shunt conductance per phase, S/km: G = omega * C * tan(delta).
    double shuntConductance_S_km(double freqHz = 50.0) const
    {
        return susceptance_S_km(freqHz) * tan_delta;
    }

    // Dielectric loss per phase, W/km, at line voltage U (kV):
    //   Wd = omega * C * U0^2 * tan(delta),  U0 = U / sqrt(3)   (IEC 60287-1-1)
    double dielectricLoss_W_km(double voltage_kV, double freqHz = 50.0) const
    {
        const double u0 = voltage_kV * 1e3 / std::sqrt(3.0);
        return shuntConductance_S_km(freqHz) * u0 * u0;
    }

    // DC resistance at temperature T, using the conductor material's alpha20.
    double dcResistanceAt(double tempC) const
    {
        return dcResistanceAt(tempC, alpha20(material));
    }
    double dcResistanceAt(double tempC, double alpha) const
    {
        return dc_resistance_20C * (1.0 + alpha * (tempC - 20.0));
    }

    // Map onto a TransmissionLine RLGC struct (any type with r, l, g, c in
    // ohm/km, H/km, S/km, F/km, e.g. LineTool::LineRLGC).
    //   r <- acResistance(a)
    //   l <- reactance(a, 50 Hz) / (2 pi 50)
    //   g <- omega C tan(delta) at 50 Hz
    //   c <- capacitance
    template <class RLGC>
    void applyTo(RLGC& q, Arrangement a) const
    {
        q.r = acResistance(a);
        q.l = reactance(a, 50.0) / (2.0 * 3.14159265358979323846 * 50.0);
        q.g = shuntConductance_S_km(50.0);
        q.c = capacitance_F_km();
    }

private:
    double x50(Arrangement a) const
    {
        switch (a) {
            case Arrangement::Trefoil:      return reactance_trefoil;
            case Arrangement::FlatTouching: return reactance_flat_touching;
            case Arrangement::FlatSpaced:   return reactance_flat_spaced;
        }
        return 0.0;
    }

    void require(Arrangement a) const
    {
        if (!hasArrangement(a))
            throw std::invalid_argument(describe() + ": no " + toString(a)
                                        + " data (three core and triplex cables are trefoil only)");
    }
};

// One source file, one conductor material. Cables sorted by size.
struct CableTable {
    std::string source_file;
    std::string manufacturer;
    std::string catalogue;
    std::string standard;
    std::string construction_text;     // meta.construction as written
    std::string insulation;
    std::string fault_level;           // meta.fault_level as written
    std::string notes;
    std::string voltage_rating;        // e.g. "19/33kV"

    Construction construction = Construction::Unknown;
    bool         armoured = false;     // SWA in construction text
    bool         urd = false;          // URD in construction text
    Material     material = Material::Unknown;
    std::string  conductor;            // "copper" / "aluminium" (old layout: meta.conductor)

    double U0_kV = 0.0;                // phase to earth
    double voltage_kV = 0.0;           // U, phase to phase
    double temperature_rating_C = 0.0;
    std::vector<Cable> cables;

    // "SC_19_33kV_XLPE_PVC.json [copper]"
    std::string label() const { return source_file + " [" + toString(material) + "]"; }
};

// ---- JSON ingestion ---------------------------------------------------------------
namespace detail {

using json = nlohmann::json;

// Number at key, else 0.0 and the key recorded as missing (null or absent).
inline double num(const json& o, const char* key, std::vector<std::string>& missing)
{
    const auto it = o.find(key);
    if (it != o.end() && it->is_number()) return it->get<double>();
    missing.push_back(key);
    return 0.0;
}

inline std::optional<double> opt(const json& o, const char* key)
{
    if (!o.is_object()) return std::nullopt;
    const auto it = o.find(key);
    if (it != o.end() && it->is_number()) return it->get<double>();
    return std::nullopt;
}

inline std::string str(const json& o, const char* key)
{
    if (!o.is_object()) return {};
    const auto it = o.find(key);
    return (it != o.end() && it->is_string()) ? it->get<std::string>() : std::string();
}

inline const json& sub(const json& o, const char* key)
{
    static const json empty = json::object();
    if (!o.is_object()) return empty;
    const auto it = o.find(key);
    return (it != o.end() && it->is_object()) ? *it : empty;
}

inline bool contains(const std::string& hay, const char* needle)
{
    std::string h;
    for (unsigned char ch : hay) h += static_cast<char>(std::tolower(ch));
    return h.find(needle) != std::string::npos;
}

// "19/33kV" -> {19, 33}; "33kV" -> {33/sqrt3, 33}. {0, 0} if no number.
inline std::pair<double, double> parseVoltageRating(const std::string& s)
{
    std::vector<double> v;
    const char* p = s.c_str();
    while (*p) {
        if (std::isdigit(static_cast<unsigned char>(*p)) || *p == '.') {
            char* end = nullptr;
            const double x = std::strtod(p, &end);
            if (end == p) { ++p; continue; }
            v.push_back(x);
            p = end;
        } else {
            ++p;
        }
    }
    if (v.size() >= 2) return {v[0], v[1]};
    if (v.size() == 1) return {v[0] / std::sqrt(3.0), v[0]};
    return {0.0, 0.0};
}

inline Construction constructionFrom(const std::string& text)
{
    if (contains(text, "triplex"))     return Construction::Triplex;
    if (contains(text, "three core"))  return Construction::ThreeCore;
    if (contains(text, "single core")) return Construction::SingleCore;
    return Construction::Unknown;
}

inline Material materialFrom(const std::string& text)
{
    if (contains(text, "copper")) return Material::Copper;
    if (contains(text, "alumin")) return Material::Aluminium;
    return Material::Unknown;
}

inline void parseRatings(const json& cr, CurrentRatings& r)
{
    static const char* inst[3] = {"in_air", "in_ground", "in_duct"};
    static const char* arr[3]  = {"trefoil", "flat", "flat_spaced"};
    static const char* bond[2] = {"solid", "bonded"};
    for (int i = 0; i < 3; ++i) {
        const json& block = sub(cr, inst[i]);
        for (int a = 0; a < 3; ++a)
            for (int b = 0; b < 2; ++b)
                r.amps[i][a][b] = opt(block, (std::string(arr[a]) + "_" + bond[b]).c_str());
    }
    const json& fault = sub(cr, "fault_current_1s_kA");
    r.fault_conductor_1s_kA = opt(fault, "conductor");
    r.fault_screen_1s_kA    = opt(fault, "screen");
}

inline Cable parseCable(const json& j, Material fallback)
{
    if (!j.is_object()) throw std::runtime_error("cable entry is not an object");
    Cable c;
    auto& m = c.missing_keys;

    const std::string mat = str(j, "conductor_material");
    c.material = mat.empty() ? fallback : materialFrom(mat);
    if (c.material == Material::Unknown) m.push_back("conductor_material");

    c.size_mm2                      = num(j, "size_mm2", m);
    c.product_code                  = str(j, "product_code");
    if (const auto d = opt(j, "overall_diameter_mm")) c.overall_diameter_mm = *d;
    c.dc_resistance_20C             = num(j, "max_dc_resistance_20C", m);
    c.ac_resistance_trefoil         = num(j, "ac_resistance_trefoil_touching", m);
    c.ac_resistance_flat_touching   = num(j, "ac_resistance_flat_touching", m);
    c.ac_resistance_flat_spaced     = num(j, "ac_resistance_flat_spaced", m);
    c.reactance_trefoil             = num(j, "inductive_reactance_trefoil", m);
    c.reactance_flat_touching       = num(j, "inductive_reactance_flat_touching", m);
    c.reactance_flat_spaced         = num(j, "inductive_reactance_flat_spaced", m);
    c.insulation_resistance_Mohm_km = num(j, "insulation_resistance_20C_Mohm_km", m);
    c.capacitance_uF_km             = num(j, "capacitance_uF_per_km", m);
    c.tabulated_charging_A_km       = num(j, "charging_current_per_phase", m);
    c.tabulated_dielectric_loss_W_km = num(j, "dielectric_loss_per_phase", m);
    c.max_stress_kV_mm              = num(j, "max_dielectric_stress_kV_per_mm", m);
    c.screen_dc_resistance_20C      = num(j, "screen_dc_resistance_20C", m);
    c.armour_dc_resistance_20C      = opt(j, "armour_dc_resistance_20C");
    c.r0_ohm_km                     = num(j, "zero_sequence_resistance_20C", m);
    c.x0_ohm_km                     = num(j, "zero_sequence_reactance_50hz", m);
    parseRatings(sub(j, "current_ratings"), c.ratings);
    return c;
}

inline int constructionRank(Construction c)
{
    switch (c) {
        case Construction::SingleCore: return 0;
        case Construction::ThreeCore:  return 1;
        case Construction::Triplex:    return 2;
        case Construction::Unknown:    break;
    }
    return 3;
}

inline auto sortKey(const CableTable& t)
{
    return std::make_tuple(t.voltage_kV, constructionRank(t.construction), t.armoured, t.urd,
                           static_cast<int>(t.material == Material::Unknown ? 3 : int(t.material)),
                           t.source_file);
}

// Builds tables from a parsed document. Returns empty if it has no
// "cables" array (not a cable file).
inline std::vector<CableTable> tablesFrom(const json& data, const std::string& name)
{
    std::vector<CableTable> out;
    if (!data.is_object()) return out;
    const auto listIt = data.find("cables");
    if (listIt == data.end() || !listIt->is_array()) return out;

    CableTable base;
    base.source_file = name;
    const json& meta = sub(data, "meta");
    base.manufacturer         = str(meta, "manufacturer");
    base.catalogue            = str(meta, "catalogue");
    base.standard             = str(meta, "standard");
    base.construction_text    = str(meta, "construction");
    base.insulation           = str(meta, "insulation");
    base.fault_level          = str(meta, "fault_level");
    base.notes                = str(meta, "notes");
    base.temperature_rating_C = opt(meta, "temperature_rating_C").value_or(0.0);
    base.construction         = constructionFrom(base.construction_text);
    base.armoured             = contains(base.construction_text, "swa");
    base.urd                  = contains(base.construction_text, "urd");

    base.voltage_rating = str(meta, "voltage_rating");
    if (!base.voltage_rating.empty()) {
        std::tie(base.U0_kV, base.voltage_kV) = parseVoltageRating(base.voltage_rating);
    } else if (const auto u = opt(meta, "voltage_rating_kV")) {        // old layout
        base.voltage_kV = *u;
        base.U0_kV      = *u / std::sqrt(3.0);
        char buf[32];
        std::snprintf(buf, sizeof buf, "%gkV", *u);
        base.voltage_rating = buf;
    }
    if (!(base.voltage_kV > 0.0))
        throw std::runtime_error("meta has no readable voltage_rating");

    const std::string metaConductor = str(meta, "conductor");          // old layout
    const Material    fallback      = materialFrom(metaConductor);

    for (const json& j : *listIt) {
        Cable c = parseCable(j, fallback);
        c.tan_delta = defaultTanDelta(base.insulation, base.U0_kV);
        auto it = std::find_if(out.begin(), out.end(),
                               [&](const CableTable& t) { return t.material == c.material; });
        if (it == out.end()) {
            out.push_back(base);
            out.back().material  = c.material;
            out.back().conductor = metaConductor.empty() ? toString(c.material) : metaConductor;
            it = std::prev(out.end());
        }
        it->cables.push_back(std::move(c));
    }

    for (CableTable& t : out) {
        std::stable_sort(t.cables.begin(), t.cables.end(),
                         [](const Cable& a, const Cable& b) { return a.size_mm2 < b.size_mm2; });
        for (std::size_t i = 1; i < t.cables.size(); ++i)
            if (t.cables[i].size_mm2 == t.cables[i - 1].size_mm2)
                throw std::runtime_error("duplicate " + t.cables[i].describe());
    }
    std::sort(out.begin(), out.end(),
              [](const CableTable& a, const CableTable& b) { return sortKey(a) < sortKey(b); });
    return out;
}

template <class F>
auto withFile(const std::filesystem::path& path, F&& f)
{
    std::ifstream in(path);
    if (!in) throw std::runtime_error("Cannot open " + path.string());
    const std::string name = path.filename().string();
    try {
        return f(json::parse(in), name);
    } catch (const json::exception& ex) {
        throw std::runtime_error(name + ": " + ex.what());
    } catch (const std::runtime_error& ex) {
        const std::string what = ex.what();
        if (what.rfind(name, 0) == 0) throw;
        throw std::runtime_error(name + ": " + what);
    }
}

} // namespace detail

// Load one cable JSON file: one table per conductor material, copper first.
// Throws std::runtime_error (file name included) on I/O or JSON errors, a
// missing "cables" array, an unreadable voltage rating or a duplicate size.
inline std::vector<CableTable> loadFile(const std::filesystem::path& path)
{
    return detail::withFile(path, [](const nlohmann::json& data, const std::string& name) {
        auto t = detail::tablesFrom(data, name);
        if (t.empty()) throw std::runtime_error(name + ": no \"cables\" array");
        return t;
    });
}

// Load every *.json in dir (default defaultCableDir()) that has a "cables"
// array. Files without one are skipped and, if `skipped` is given, listed
// there. Throws if dir does not exist or a file is not valid JSON. Sorted as
// described at the top of this file.
inline std::vector<CableTable> loadAll(const std::filesystem::path& dirIn = {},
                                       std::vector<std::string>* skipped = nullptr)
{
    namespace fs = std::filesystem;
    const fs::path dir = dirIn.empty() ? defaultCableDir() : dirIn;
    if (!fs::is_directory(dir))
        throw std::runtime_error("Cable input folder not found: " + dir.string());

    std::vector<fs::path> files;
    for (const auto& entry : fs::directory_iterator(dir))
        if (entry.is_regular_file() && entry.path().extension() == ".json")
            files.push_back(entry.path());
    std::sort(files.begin(), files.end());

    std::vector<CableTable> out;
    for (const auto& p : files) {
        auto tables = detail::withFile(p, [](const nlohmann::json& data, const std::string& name) {
            return detail::tablesFrom(data, name);
        });
        if (tables.empty() && skipped) skipped->push_back(p.filename().string());
        out.insert(out.end(), std::make_move_iterator(tables.begin()),
                              std::make_move_iterator(tables.end()));
    }
    std::stable_sort(out.begin(), out.end(), [](const CableTable& a, const CableTable& b) {
        return detail::sortKey(a) < detail::sortKey(b);
    });
    return out;
}

// ---- Lookup ---------------------------------------------------------------------

// Exact size match (mm2) within one table, or nullptr.
inline const Cable* findBySize(const CableTable& t, double size_mm2)
{
    for (const Cable& c : t.cables)
        if (std::fabs(c.size_mm2 - size_mm2) < 1e-9) return &c;
    return nullptr;
}

// First table rated U = voltage_kV (within 0.01 kV), or nullptr. With
// several constructions at one voltage this is the first in sort order
// (single core, unarmoured, copper); use findTable() to choose.
inline const CableTable* findByVoltage(const std::vector<CableTable>& tables, double voltage_kV)
{
    for (const CableTable& t : tables)
        if (std::fabs(t.voltage_kV - voltage_kV) < 0.01) return &t;
    return nullptr;
}

// First table matching every given criterion; std::nullopt means "any".
inline const CableTable* findTable(const std::vector<CableTable>& tables, double voltage_kV,
                                   std::optional<Construction> construction = std::nullopt,
                                   std::optional<Material>     material     = std::nullopt,
                                   std::optional<bool>         armoured     = std::nullopt,
                                   std::optional<bool>         urd          = std::nullopt)
{
    for (const CableTable& t : tables) {
        if (std::fabs(t.voltage_kV - voltage_kV) >= 0.01)          continue;
        if (construction && t.construction != *construction)       continue;
        if (material && t.material != *material)                   continue;
        if (armoured && t.armoured != *armoured)                   continue;
        if (urd && t.urd != *urd)                                  continue;
        return &t;
    }
    return nullptr;
}

struct CableRef {
    const CableTable* table = nullptr;
    const Cable*      cable = nullptr;
    explicit operator bool() const { return cable != nullptr; }
};

// Catalogue lookup by product code (case insensitive), across all tables.
inline CableRef findByProductCode(const std::vector<CableTable>& tables, const std::string& code)
{
    const std::string want = detail::lowerAlnum(code);
    for (const CableTable& t : tables)
        for (const Cable& c : t.cables)
            if (!c.product_code.empty() && detail::lowerAlnum(c.product_code) == want)
                return {&t, &c};
    return {};
}

} // namespace cables
} // namespace LineTool
