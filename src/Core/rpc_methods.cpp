#include "rpc_methods.hpp"

#include "Conductors.hpp"
#include "line_service.hpp"
#include "rpc_frame.hpp"

#include <cmath>
#include <filesystem>
#include <optional>
#include <set>

namespace rpc {

namespace {

namespace fs = std::filesystem;
using json = nlohmann::json;
using line_service::InputError;
using LineTool::GeometryInput;
using LineTool::LineResults;
using LineTool::conductors::Conductor;
using LineTool::conductors::RatingCondition;

// Points per sweep when the caller does not say.
constexpr int kDefaultSweepPointCount = 200;

// ---- Error mapping ---------------------------------------------------------------
// Turns the service's exceptions into protocol error codes so every method
// reports problems the same way.
MethodHandler withErrorMapping(MethodHandler inner)
{
    return [inner](const json& params, CallContext& context) {
        try {
            return inner(params, context);
        } catch (const InputError& failure) {
            throw RpcError(kErrorInvalidParams, failure.what());
        } catch (const line_service::OperationCancelled&) {
            throw RpcError(kErrorCancelled, "cancelled");
        }
    };
}

// ---- Parameter parsing -----------------------------------------------------------
const json& requireObject(const json& params)
{
    if (!params.is_object()) throw InputError("params must be an object");
    return params;
}

std::string readStringParam(const json& params, const char* key)
{
    const auto found = params.find(key);
    if (found == params.end()) return "";
    if (!found->is_string()) throw InputError(std::string("params.") + key + " must be a string");
    return found->get<std::string>();
}

double requireNumberParam(const json& params, const char* key)
{
    const auto found = params.find(key);
    if (found == params.end()) throw InputError(std::string("params.") + key + " is required");
    if (!found->is_number()) throw InputError(std::string("params.") + key + " must be a number");
    return found->get<double>();
}

// Builds a LineRequest from the shared line parameters. Keys in
// extraAllowedKeys belong to the calling method and are ignored here.
line_service::LineRequest parseLineRequest(const json& rawParams,
                                           const std::string& defaultDataDirectory,
                                           const std::set<std::string>& extraAllowedKeys)
{
    const json& params = requireObject(rawParams);
    line_service::LineRequest request;
    request.dataDirectory    = readStringParam(params, "dataDir");
    request.baseFile         = readStringParam(params, "base");
    request.lineName         = readStringParam(params, "line");
    request.linesDirectory   = readStringParam(params, "linesDir");
    request.conductorCodename = readStringParam(params, "conductor");
    if (request.dataDirectory.empty()) request.dataDirectory = defaultDataDirectory;

    std::set<std::string> knownKeys = extraAllowedKeys;
    for (const char* key : {"dataDir", "base", "line", "linesDir", "conductor"}) knownKeys.insert(key);

    for (const auto& spec : line_service::numericOverrideSpecs()) {
        knownKeys.insert(spec.jsonName);
        const auto found = params.find(spec.jsonName);
        if (found == params.end()) continue;
        if (!found->is_number()) throw InputError("params." + spec.jsonName + " must be a number");
        request.numericOverrides[spec.flagName] = found->get<double>();
        request.overrideOrder.push_back(spec.flagName);
    }

    for (const auto& entry : params.items())
        if (knownKeys.count(entry.key()) == 0)
            throw InputError("unknown parameter '" + entry.key() + "'");
    return request;
}

// ---- Result building -------------------------------------------------------------
json buildSourceJson(const line_service::ResolvedLine& resolved)
{
    return {
        {"base", resolved.baseDescription},
        {"line", resolved.lineDescription},
        {"conductor", resolved.conductorDescription},
        {"overrides", resolved.appliedOverrideFlagNames},
    };
}

// Keys match the request parameter names so a form can be filled from this
// and sent straight back.
json buildInputsJson(const GeometryInput& g)
{
    return {
        {"voltage", g.voltageKV}, {"current", g.currentA}, {"length", g.lengthKm}, {"freq", g.freq},
        {"x1", g.x1}, {"y1", g.y1}, {"x2", g.x2}, {"y2", g.y2}, {"x3", g.x3}, {"y3", g.y3},
        {"ds", g.DS}, {"radius", g.radius_m > 0 ? g.radius_m : g.DS / std::exp(-0.25)},
        {"rAc", g.r_ac}, {"bundleNo", g.bundleNo}, {"bundleSpace", g.bundleSpace},
    };
}

json phasor(double magnitude, double angleDegrees)
{
    return {{"magnitude", magnitude}, {"angleDeg", angleDegrees}};
}

json buildResultsJson(const LineResults& r, const line_service::PhaseDistances& d)
{
    return {
        {"inductanceMhPerKm", r.inductance_mH_km},
        {"capacitanceUfPerKm", r.capacitance_uF_km},
        {"reactanceOhmPerKm", r.reactance_ohm_km},
        {"susceptanceSPerKm", r.susceptance_S_km},
        {"zcOhm", r.Zc_ohm},
        {"betaRadPerKm", r.k_rad_km},
        {"velocityFactor", r.vel_factor},
        {"silMva", r.SIL_MVA},
        {"quarterWaveKm", r.quarter_wave_km},
        {"totalAdmittanceS", r.admittance_S},
        {"chargingMvar", r.charging_MVAR},
        {"loadabilityMw", r.loadability_MW},
        {"abcd", {{"a", phasor(r.A_mag, r.A_ang)}, {"b", phasor(r.B_mag, r.B_ang)},
                  {"c", phasor(r.C_mag, r.C_ang)}, {"d", phasor(r.D_mag, r.D_ang)}}},
        {"geometry", {{"d12M", d.d12Meters}, {"d23M", d.d23Meters}, {"d13M", d.d13Meters},
                      {"gmdM", d.geometricMeanDistanceMeters}}},
    };
}

json optionalNumber(const std::optional<double>& value)
{
    return value ? json(*value) : json(nullptr);
}

json buildRatingConditionJson(const RatingCondition& c)
{
    return {{"still", optionalNumber(c.still)}, {"wind1ms", optionalNumber(c.wind_1ms)},
            {"wind2ms", optionalNumber(c.wind_2ms)}};
}

json buildConductorJson(const Conductor& c, bool includeRatings)
{
    json out = {
        {"id", c.id}, {"type", c.type}, {"codename", c.codename}, {"stranding", c.stranding},
        {"overallDiameterMm", c.overall_diameter_mm}, {"areaMm2", c.area_mm2},
        {"massKgPerKm", c.mass_kg_km},
        {"acResistance50HzOhmPerKm", c.ac_resistance_50Hz},
        {"reactance50HzOhmPerKm", c.reactance_50Hz},
    };
    if (!includeRatings) return out;

    out["breakingLoadKn"]            = c.breaking_load_kN;
    out["modulusGpa"]                = c.modulus_GPa;
    out["expansionPerMillionPerDegC"] = c.expansion_1e6;
    out["dcResistance20COhmPerKm"]   = c.dc_resistance_20C;
    out["dcResistance75COhmPerKm"]   = optionalNumber(c.dc_resistance_75C);
    out["radiusM"]                   = c.radius_m();
    out["gmrM"]                      = c.gmr_m();
    out["rating"] = {
        {"rural", {{"winter", buildRatingConditionJson(c.rating.rural.winter)},
                   {"summer", buildRatingConditionJson(c.rating.rural.summer)}}},
        {"industrial", {{"winter", buildRatingConditionJson(c.rating.industrial.winter)},
                        {"summer", buildRatingConditionJson(c.rating.industrial.summer)}}},
    };
    return out;
}

std::vector<Conductor> loadConductors(const std::string& requestedDataDirectory,
                                      const std::string& defaultDataDirectory,
                                      json& warningsOut)
{
    const std::string directory = line_service::resolveDataDirectory(
        requestedDataDirectory.empty() ? defaultDataDirectory : requestedDataDirectory);
    std::vector<std::string> warnings;
    auto conductors = LineTool::conductors::loadAll(directory, &warnings);
    warningsOut = json::array();
    for (const std::string& warning : warnings) warningsOut.push_back(warning);
    return conductors;
}

// ---- Methods ---------------------------------------------------------------------
MethodResult computeMethod(const json& params, const std::string& defaultDataDirectory)
{
    const auto request  = parseLineRequest(params, defaultDataDirectory, {});
    const auto resolved = line_service::resolveLine(request);

    const LineResults results = LineTool::TransmissionLine::compute(resolved.geometry);
    const auto distances      = line_service::computePhaseDistances(resolved.geometry);

    MethodResult reply;
    reply.result = {
        {"source", buildSourceJson(resolved)},
        {"inputs", buildInputsJson(resolved.geometry)},
        {"results", buildResultsJson(results, distances)},
        {"warnings", resolved.warnings},
    };
    return reply;
}

MethodResult sweepMethod(const json& params, const std::string& defaultDataDirectory,
                         CallContext& context)
{
    const auto request  = parseLineRequest(params, defaultDataDirectory,
                                           {"variable", "from", "to", "pointCount"});
    const json& object  = requireObject(params);

    line_service::SweepVariable variable;
    const std::string variableName = readStringParam(object, "variable");
    if (!line_service::parseSweepVariable(variableName, variable))
        throw InputError("params.variable must be one of length, voltage, current, frequency; got '" +
                         variableName + "'");
    const double fromValue = requireNumberParam(object, "from");
    const double toValue   = requireNumberParam(object, "to");
    int pointCount = kDefaultSweepPointCount;
    if (object.contains("pointCount")) {
        const double requestedPointCount = requireNumberParam(object, "pointCount");
        // Checked before the cast: converting an out-of-range double to int is undefined.
        if (requestedPointCount != std::floor(requestedPointCount) ||
            requestedPointCount < line_service::kMinimumSweepPointCount ||
            requestedPointCount > line_service::kMaximumSweepPointCount)
            throw InputError("params.pointCount must be a whole number between " +
                             std::to_string(line_service::kMinimumSweepPointCount) + " and " +
                             std::to_string(line_service::kMaximumSweepPointCount));
        pointCount = static_cast<int>(requestedPointCount);
    }

    const auto resolved = line_service::resolveLine(request);
    const auto sweep = line_service::sweepLine(
        resolved.geometry, variable, fromValue, toValue, pointCount,
        [&context] { return context.isCancelled(); },
        [&context](double fraction) { context.reportProgress(fraction, "sweeping"); });

    BinarySectionBuilder binary;
    json bufferDescriptions = json::array();
    bufferDescriptions.push_back(binary.addFloat64Buffer("x", sweep.xValues));
    for (const auto& series : sweep.series)
        bufferDescriptions.push_back(binary.addFloat64Buffer(series.name, series.values));

    MethodResult reply;
    reply.result = {
        {"variable", variableName},
        {"unit", line_service::sweepVariableUnit(variable)},
        {"pointCount", pointCount},
        {"source", buildSourceJson(resolved)},
        {"inputs", buildInputsJson(resolved.geometry)},
        {"warnings", resolved.warnings},
        {"buffers", bufferDescriptions},
    };
    reply.binary = binary.takeBytes();
    return reply;
}

MethodResult conductorsListMethod(const json& params, const std::string& defaultDataDirectory)
{
    const json& object = requireObject(params);
    for (const auto& entry : object.items())
        if (entry.key() != "dataDir" && entry.key() != "type")
            throw InputError("unknown parameter '" + entry.key() + "'");
    const std::string typeFilter = readStringParam(object, "type");

    json warnings;
    const auto conductors = loadConductors(readStringParam(object, "dataDir"),
                                           defaultDataDirectory, warnings);
    json list = json::array();
    for (const Conductor& conductor : conductors) {
        if (!typeFilter.empty() && conductor.type != typeFilter) continue;
        list.push_back(buildConductorJson(conductor, false));
    }
    MethodResult reply;
    reply.result = {{"conductors", list}, {"warnings", warnings}};
    return reply;
}

MethodResult conductorsGetMethod(const json& params, const std::string& defaultDataDirectory)
{
    const json& object = requireObject(params);
    for (const auto& entry : object.items())
        if (entry.key() != "dataDir" && entry.key() != "codename")
            throw InputError("unknown parameter '" + entry.key() + "'");
    const std::string codename = readStringParam(object, "codename");
    if (codename.empty()) throw InputError("params.codename is required");

    json warnings;
    const auto conductors = loadConductors(readStringParam(object, "dataDir"),
                                           defaultDataDirectory, warnings);
    LineTool::conductors::Filter filter;
    filter.codename = codename;
    const auto matches = LineTool::conductors::find(conductors, filter);
    if (matches.empty()) throw InputError("conductor '" + codename + "' not found");

    MethodResult reply;
    reply.result = {{"conductor", buildConductorJson(*matches.front(), true)},
                    {"warnings", warnings}};
    return reply;
}

MethodResult lineListMethod(const json& params, const std::string& defaultDataDirectory)
{
    const json& object = requireObject(params);
    for (const auto& entry : object.items())
        if (entry.key() != "dataDir" && entry.key() != "linesDir")
            throw InputError("unknown parameter '" + entry.key() + "'");

    std::string dataDirectory = readStringParam(object, "dataDir");
    if (dataDirectory.empty()) dataDirectory = defaultDataDirectory;
    dataDirectory = line_service::resolveDataDirectory(dataDirectory);

    std::string linesDirectory = readStringParam(object, "linesDir");
    if (linesDirectory.empty()) linesDirectory = (fs::path(dataDirectory) / "lines").string();

    MethodResult reply;
    reply.result = {{"lines", line_service::listLineNames(linesDirectory)}};
    return reply;
}

} // namespace

void registerLineMethods(RpcServer& server, const std::string& defaultDataDirectory)
{
    server.registerMethod("transmission.compute", withErrorMapping(
        [defaultDataDirectory](const json& params, CallContext&) {
            return computeMethod(params, defaultDataDirectory);
        }));
    server.registerMethod("transmission.sweep", withErrorMapping(
        [defaultDataDirectory](const json& params, CallContext& context) {
            return sweepMethod(params, defaultDataDirectory, context);
        }));
    server.registerMethod("conductors.list", withErrorMapping(
        [defaultDataDirectory](const json& params, CallContext&) {
            return conductorsListMethod(params, defaultDataDirectory);
        }));
    server.registerMethod("conductors.get", withErrorMapping(
        [defaultDataDirectory](const json& params, CallContext&) {
            return conductorsGetMethod(params, defaultDataDirectory);
        }));
    server.registerMethod("line.list", withErrorMapping(
        [defaultDataDirectory](const json& params, CallContext&) {
            return lineListMethod(params, defaultDataDirectory);
        }));
}

} // namespace rpc
