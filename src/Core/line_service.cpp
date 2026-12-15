#include "line_service.hpp"

#include "Conductors.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace line_service {

namespace {

namespace fs = std::filesystem;
using json = nlohmann::json;
using LineTool::GeometryInput;
using LineTool::LineResults;
using LineTool::TransmissionLine;

// ---- Overrides that map straight onto a GeometryInput member -------------------
struct FieldOverride {
    const char*             flagName;
    const char*             jsonName;
    double GeometryInput::* field;
    const char*             unit;
    const char*             help;
};

const FieldOverride kFieldOverrides[] = {
    {"voltage",      "voltage",     &GeometryInput::voltageKV,   "kV",     "Line-to-line voltage"},
    {"current",      "current",     &GeometryInput::currentA,    "A",      "Line current (loadability proxy)"},
    {"length",       "length",      &GeometryInput::lengthKm,    "km",     "Line length"},
    {"freq",         "freq",        &GeometryInput::freq,        "Hz",     "System frequency"},
    {"x1",           "x1",          &GeometryInput::x1,          "m",      "Phase A x"},
    {"y1",           "y1",          &GeometryInput::y1,          "m",      "Phase A height"},
    {"x2",           "x2",          &GeometryInput::x2,          "m",      "Phase B x"},
    {"y2",           "y2",          &GeometryInput::y2,          "m",      "Phase B height"},
    {"x3",           "x3",          &GeometryInput::x3,          "m",      "Phase C x"},
    {"y3",           "y3",          &GeometryInput::y3,          "m",      "Phase C height"},
    {"ds",           "ds",          &GeometryInput::DS,          "m",      "Conductor GMR (inductance)"},
    {"radius",       "radius",      &GeometryInput::radius_m,    "m",      "Conductor outer radius (capacitance)"},
    {"r-ac",         "rAc",         &GeometryInput::r_ac,        "ohm/km", "AC resistance per phase"},
    {"bundle-space", "bundleSpace", &GeometryInput::bundleSpace, "m",      "Adjacent sub-conductor spacing"},
};

// Handled separately because they do not map onto one member.
constexpr const char* kDiameterFlag    = "diameter";
constexpr const char* kBundleCountFlag = "bundle-no";

// Smallest and largest GMR/radius ratio that is plausible for stranded conductor.
constexpr double kMinimumPlausibleGmrRatio = 0.6;
constexpr double kMaximumPlausibleGmrRatio = 0.8;

// Phases closer than this are treated as 0.1 m apart, same floor as TransmissionLine.
constexpr double kMinimumPhaseDistanceMeters = 0.1;

// How often a sweep polls for cancellation, in points.
constexpr int kSweepCancelCheckIntervalPoints = 32;

// ---- Defaults --------------------------------------------------------------------
// Used only when the base file cannot be found. Mirrors data/base_line.linetool:
// 132 kV single circuit, FIRH150m0G firtree geometry.
GeometryInput builtinDefaults()
{
    GeometryInput g;
    g.x1 =  2.0; g.y1 = 17.6;     // A, top arm
    g.x2 = -1.8; g.y2 = 16.3;     // B, middle arm
    g.x3 =  3.0; g.y3 = 15.0;     // C, bottom arm
    g.DS          = 0.005;
    g.radius_m    = 0.0169;
    g.bundleNo    = 1;
    g.bundleSpace = 0.4;
    g.r_ac        = 0.0539;
    g.freq        = 50.0;
    g.lengthKm    = 100.0;
    g.voltageKV   = 132.0;
    g.currentA    = 1000.0;
    return g;
}

// ---- Line / base files -----------------------------------------------------------
void setNumberIfPresent(const json& object, const char* key, double& destination)
{
    if (!object.is_object()) return;
    const auto found = object.find(key);
    if (found != object.end() && found->is_number()) destination = found->get<double>();
}

// Applies the "setup" block of a .linetool / line definition to geometry.
// Returns the conductor codename when "conductor" is given as a string.
std::string applyLineFile(GeometryInput& geometry, const fs::path& path)
{
    std::ifstream file(path);
    if (!file) throw std::runtime_error("cannot open " + path.string());

    json document;
    try {
        document = json::parse(file);
    } catch (const json::exception& parseFailure) {
        throw std::runtime_error(path.string() + ": " + parseFailure.what());
    }

    const auto setupIterator = document.find("setup");
    if (setupIterator == document.end() || !setupIterator->is_object())
        throw InputError(path.string() + ": missing \"setup\" object");
    const json& setup = *setupIterator;

    if (setup.value("dualCircuit", false))
        throw InputError(path.string() + ": dualCircuit is true; only single circuit is supported");

    setNumberIfPresent(setup, "voltageKV", geometry.voltageKV);
    setNumberIfPresent(setup, "currentA",  geometry.currentA);
    setNumberIfPresent(setup, "lengthKm",  geometry.lengthKm);
    setNumberIfPresent(setup, "freqHz",    geometry.freq);
    setNumberIfPresent(setup, "x1", geometry.x1); setNumberIfPresent(setup, "y1", geometry.y1);
    setNumberIfPresent(setup, "x2", geometry.x2); setNumberIfPresent(setup, "y2", geometry.y2);
    setNumberIfPresent(setup, "x3", geometry.x3); setNumberIfPresent(setup, "y3", geometry.y3);

    std::string codename;
    const auto conductorIterator = setup.find("conductor");
    if (conductorIterator != setup.end() && conductorIterator->is_string())
        codename = conductorIterator->get<std::string>();

    if (conductorIterator != setup.end() && conductorIterator->is_object()) {
        const json& conductor = *conductorIterator;
        setNumberIfPresent(conductor, "ds_gmr",      geometry.DS);
        setNumberIfPresent(conductor, "r_ac_ohm_km", geometry.r_ac);
        setNumberIfPresent(conductor, "bundleSpace", geometry.bundleSpace);

        double diameterMeters = 0.0;
        setNumberIfPresent(conductor, "diameter_m", diameterMeters);
        if (diameterMeters > 0.0) geometry.radius_m = 0.5 * diameterMeters;

        double bundleCount = geometry.bundleNo;
        setNumberIfPresent(conductor, "bundleNo", bundleCount);
        geometry.bundleNo = static_cast<int>(std::lround(bundleCount));
    }
    return codename;
}

// NAME -> <linesDirectory>/NAME.json. A path to an existing file is used as given.
fs::path findLineFile(const std::string& lineName, const fs::path& linesDirectory)
{
    const fs::path asGiven(lineName);
    if (fs::is_regular_file(asGiven)) return asGiven;

    fs::path insideDirectory = linesDirectory / lineName;
    if (fs::is_regular_file(insideDirectory)) return insideDirectory;

    insideDirectory += ".json";
    if (fs::is_regular_file(insideDirectory)) return insideDirectory;

    throw InputError("line definition '" + lineName + "' not found (looked in " +
                     linesDirectory.string() + ")");
}

// ---- Validation ------------------------------------------------------------------
void requirePositive(double value, const std::string& what)
{
    if (!(value > 0.0)) throw InputError(what + " must be positive");
}

void validateGeometry(const GeometryInput& g)
{
    requirePositive(g.voltageKV, "voltage");
    requirePositive(g.lengthKm,  "length");
    requirePositive(g.freq,      "frequency");
    requirePositive(g.DS,        "GMR (ds)");
    if (g.r_ac < 0.0)   throw InputError("AC resistance cannot be negative");
    if (g.bundleNo < 1) throw InputError("bundle-no must be >= 1");
    if (g.bundleNo > 1) requirePositive(g.bundleSpace, "bundle-space");
}

void addGmrRatioWarning(const GeometryInput& g, std::vector<std::string>& warnings)
{
    if (g.radius_m <= 0.0) return;
    const double ratio = g.DS / g.radius_m;
    if (ratio >= kMinimumPlausibleGmrRatio && ratio <= kMaximumPlausibleGmrRatio) return;

    char text[160];
    std::snprintf(text, sizeof text,
        "GMR/radius = %.3f (stranded conductors are about 0.72 to 0.78); check --ds / --radius",
        ratio);
    warnings.push_back(text);
}

// ---- Conductor -------------------------------------------------------------------
std::string applyConductor(GeometryInput& geometry, const std::string& codename,
                           const std::string& dataDirectory,
                           std::vector<std::string>& warnings)
{
    std::vector<std::string> loaderWarnings;
    const auto allConductors = LineTool::conductors::loadAll(dataDirectory, &loaderWarnings);
    for (std::string message : loaderWarnings) {
        const std::string prefix = "Warning: ";
        if (message.compare(0, prefix.size(), prefix) == 0) message.erase(0, prefix.size());
        warnings.push_back(message);
    }
    if (allConductors.empty())
        throw InputError("no conductor data under " +
                         (fs::path(dataDirectory) / "conductors").string());

    LineTool::conductors::Filter filter;
    filter.codename = codename;
    const auto matches = LineTool::conductors::find(allConductors, filter);
    if (matches.empty()) throw InputError("conductor '" + codename + "' not found");
    if (matches.size() > 1)
        warnings.push_back("conductor '" + codename + "' matches " +
                           std::to_string(matches.size()) + " records, using the first");

    matches.front()->applyTo(geometry);
    return matches.front()->type + " " + matches.front()->codename;
}

} // namespace

// ---- Public: overrides -----------------------------------------------------------
const std::vector<NumericOverrideSpec>& numericOverrideSpecs()
{
    static const std::vector<NumericOverrideSpec> specs = [] {
        std::vector<NumericOverrideSpec> built;
        for (const FieldOverride& field : kFieldOverrides)
            built.push_back({field.flagName, field.jsonName, field.unit, field.help});
        built.push_back({kDiameterFlag,    "diameter", "m", "Conductor outer diameter (sets radius; radius wins)"});
        built.push_back({kBundleCountFlag, "bundleNo", "-", "Sub-conductors per phase (regular n-gon)"});
        return built;
    }();
    return specs;
}

bool isNumericOverrideFlag(const std::string& flagName)
{
    for (const NumericOverrideSpec& spec : numericOverrideSpecs())
        if (spec.flagName == flagName) return true;
    return false;
}

// ---- Public: layering ------------------------------------------------------------
std::string resolveDataDirectory(const std::string& requestedDataDirectory)
{
    if (!requestedDataDirectory.empty()) return requestedDataDirectory;

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
    const char* fromEnvironment = std::getenv("POWERSYSTEMS_DATA");
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
    if (fromEnvironment && *fromEnvironment) return fromEnvironment;
    return "data";
}

ResolvedLine resolveLine(const LineRequest& request)
{
    ResolvedLine resolved;
    resolved.geometry        = builtinDefaults();
    resolved.baseDescription = "built-in defaults";
    GeometryInput& geometry  = resolved.geometry;

    const std::string dataDirectory = resolveDataDirectory(request.dataDirectory);

    // 1. base file
    const fs::path basePath = request.baseFile.empty()
        ? fs::path(dataDirectory) / "base_line.linetool" : fs::path(request.baseFile);
    if (fs::exists(basePath)) {
        applyLineFile(geometry, basePath);
        resolved.baseDescription = basePath.string();
    } else if (!request.baseFile.empty()) {
        throw InputError("base file not found: " + basePath.string());
    } else {
        resolved.warnings.push_back("base file " + basePath.string() +
                                    " not found, using built-in defaults");
    }

    // 1b. line definition
    std::string conductorFromLine;
    if (!request.lineName.empty()) {
        const fs::path linesDirectory = request.linesDirectory.empty()
            ? fs::path(dataDirectory) / "lines" : fs::path(request.linesDirectory);
        const fs::path linePath = findLineFile(request.lineName, linesDirectory);
        conductorFromLine = applyLineFile(geometry, linePath);
        resolved.lineDescription = linePath.string();
    }

    // 2. conductor (an explicit conductor beats a codename given in the line file)
    const std::string conductorName =
        !request.conductorCodename.empty() ? request.conductorCodename : conductorFromLine;
    if (!conductorName.empty())
        resolved.conductorDescription =
            applyConductor(geometry, conductorName, dataDirectory, resolved.warnings);

    // 3. individual overrides (diameter first so that radius can beat it)
    const auto& overrides = request.numericOverrides;
    if (const auto diameter = overrides.find(kDiameterFlag); diameter != overrides.end())
        geometry.radius_m = 0.5 * diameter->second;
    for (const FieldOverride& field : kFieldOverrides)
        if (const auto found = overrides.find(field.flagName); found != overrides.end())
            geometry.*(field.field) = found->second;
    if (const auto count = overrides.find(kBundleCountFlag); count != overrides.end()) {
        if (count->second < 1 || count->second != std::floor(count->second))
            throw InputError("bundle-no must be a whole number >= 1");
        geometry.bundleNo = static_cast<int>(count->second);
    }
    resolved.appliedOverrideFlagNames = request.overrideOrder;

    validateGeometry(geometry);
    addGmrRatioWarning(geometry, resolved.warnings);
    return resolved;
}

std::vector<std::string> listLineNames(const std::string& linesDirectory)
{
    std::vector<std::string> names;
    std::error_code ignoredError;   // a missing directory simply means no lines
    if (!fs::is_directory(linesDirectory, ignoredError)) return names;

    for (const fs::directory_entry& entry : fs::directory_iterator(linesDirectory)) {
        if (entry.is_regular_file() && entry.path().extension() == ".json")
            names.push_back(entry.path().stem().string());
    }
    std::sort(names.begin(), names.end());
    return names;
}

// ---- Public: geometry ------------------------------------------------------------
PhaseDistances computePhaseDistances(const GeometryInput& g)
{
    auto distance = [](double xa, double ya, double xb, double yb) {
        return std::max(std::hypot(xb - xa, yb - ya), kMinimumPhaseDistanceMeters);
    };
    PhaseDistances out;
    out.d12Meters = distance(g.x1, g.y1, g.x2, g.y2);
    out.d23Meters = distance(g.x2, g.y2, g.x3, g.y3);
    out.d13Meters = distance(g.x1, g.y1, g.x3, g.y3);
    out.geometricMeanDistanceMeters = std::cbrt(out.d12Meters * out.d23Meters * out.d13Meters);
    return out;
}

// ---- Public: sweeps --------------------------------------------------------------
bool parseSweepVariable(const std::string& name, SweepVariable& variable)
{
    if (name == "length")    { variable = SweepVariable::Length;    return true; }
    if (name == "voltage")   { variable = SweepVariable::Voltage;   return true; }
    if (name == "current")   { variable = SweepVariable::Current;   return true; }
    if (name == "frequency") { variable = SweepVariable::Frequency; return true; }
    return false;
}

std::string sweepVariableUnit(SweepVariable variable)
{
    switch (variable) {
        case SweepVariable::Length:    return "km";
        case SweepVariable::Voltage:   return "kV";
        case SweepVariable::Current:   return "A";
        case SweepVariable::Frequency: return "Hz";
    }
    return "";
}

namespace {

void applySweepValue(GeometryInput& geometry, SweepVariable variable, double value)
{
    switch (variable) {
        case SweepVariable::Length:    geometry.lengthKm  = value; break;
        case SweepVariable::Voltage:   geometry.voltageKV = value; break;
        case SweepVariable::Current:   geometry.currentA  = value; break;
        case SweepVariable::Frequency: geometry.freq      = value; break;
    }
}

// The series every sweep returns, in this order. Names are part of the
// RPC contract (schema/transmission.sweep.result.json).
const char* const kSweepSeriesNames[] = {
    "zcOhm", "silMva", "chargingMvar", "loadabilityMw",
    "aMagnitude", "aAngleDeg", "bMagnitude", "bAngleDeg", "cMagnitude", "cAngleDeg",
};
constexpr std::size_t kSweepSeriesCount = sizeof kSweepSeriesNames / sizeof kSweepSeriesNames[0];

void storeSweepPoint(SweepResult& result, std::size_t pointIndex, const LineResults& r)
{
    const double values[kSweepSeriesCount] = {
        r.Zc_ohm, r.SIL_MVA, r.charging_MVAR, r.loadability_MW,
        r.A_mag, r.A_ang, r.B_mag, r.B_ang, r.C_mag, r.C_ang,
    };
    for (std::size_t s = 0; s < kSweepSeriesCount; ++s)
        result.series[s].values[pointIndex] = values[s];
}

} // namespace

SweepResult sweepLine(const GeometryInput& baseGeometry, SweepVariable variable,
                      double fromValue, double toValue, int pointCount,
                      const std::function<bool()>& isCancelled,
                      const std::function<void(double)>& reportProgress)
{
    if (pointCount < kMinimumSweepPointCount || pointCount > kMaximumSweepPointCount)
        throw InputError("pointCount must be between " + std::to_string(kMinimumSweepPointCount) +
                         " and " + std::to_string(kMaximumSweepPointCount) +
                         ", got " + std::to_string(pointCount));
    if (!std::isfinite(fromValue) || !std::isfinite(toValue))
        throw InputError("sweep range must be finite");
    if (variable != SweepVariable::Current && (fromValue <= 0.0 || toValue <= 0.0))
        throw InputError("sweep range must be positive for " + sweepVariableUnit(variable) + " sweeps");

    SweepResult result;
    result.xValues.resize(static_cast<std::size_t>(pointCount));
    for (const char* name : kSweepSeriesNames)
        result.series.push_back({name, std::vector<double>(static_cast<std::size_t>(pointCount))});

    const int lastPointIndex = pointCount - 1;
    for (int pointIndex = 0; pointIndex < pointCount; ++pointIndex) {
        if (pointIndex % kSweepCancelCheckIntervalPoints == 0) {
            if (isCancelled()) throw OperationCancelled();
            reportProgress(static_cast<double>(pointIndex) / pointCount);
        }

        const double fraction = static_cast<double>(pointIndex) / lastPointIndex;
        const double x = fromValue + (toValue - fromValue) * fraction;

        GeometryInput geometry = baseGeometry;
        applySweepValue(geometry, variable, x);
        try {
            const LineResults pointResult = TransmissionLine::compute(geometry);
            const auto slot = static_cast<std::size_t>(pointIndex);
            result.xValues[slot] = x;
            storeSweepPoint(result, slot, pointResult);
        } catch (const std::invalid_argument& failure) {
            throw InputError("sweep failed at " + std::to_string(x) + " " +
                             sweepVariableUnit(variable) + ": " + failure.what());
        }
    }
    reportProgress(1.0);
    return result;
}

} // namespace line_service
