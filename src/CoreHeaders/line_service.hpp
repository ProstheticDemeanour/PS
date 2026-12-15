#ifndef LINE_SERVICE_HPP
#define LINE_SERVICE_HPP

// line_service: everything needed to turn "where the inputs come from" into a
// computed transmission line. Shared by the CLI command and the JSON-RPC
// methods so both give identical answers.
//
// Responsible for: layering inputs (built-in defaults, base file, line file,
// conductor database, individual overrides), validating them, computing phase
// distances and running parameter sweeps.
// Must not: print anything, read argv, or know about JSON-RPC framing.

#include "TransmissionLine.hpp"

#include <exception>
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace line_service {

// The caller supplied something unusable (unknown conductor, bad number...).
// The CLI prints it; the RPC layer maps it to error code -32002.
class InputError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// Thrown by long operations when the caller asked them to stop.
class OperationCancelled : public std::exception {
public:
    const char* what() const noexcept override { return "operation cancelled"; }
};

// ---- Numeric overrides ----------------------------------------------------------
// One entry per individually overridable number. flagName is the CLI spelling,
// jsonName the RPC spelling. Units are the units of the value.
struct NumericOverrideSpec {
    std::string flagName;
    std::string jsonName;
    std::string unit;
    std::string help;
};

const std::vector<NumericOverrideSpec>& numericOverrideSpecs();
bool isNumericOverrideFlag(const std::string& flagName);

// ---- Input layering -------------------------------------------------------------
struct LineRequest {
    std::string dataDirectory;       // empty = $POWERSYSTEMS_DATA, else "data"
    std::string baseFile;            // empty = <dataDirectory>/base_line.linetool
    std::string lineName;            // empty = no line definition
    std::string linesDirectory;      // empty = <dataDirectory>/lines
    std::string conductorCodename;   // empty = keep the conductor from base/line

    // Keyed by NumericOverrideSpec::flagName. overrideOrder records the order
    // the caller gave them in, for reporting only.
    std::map<std::string, double> numericOverrides;
    std::vector<std::string>      overrideOrder;
};

struct ResolvedLine {
    LineTool::GeometryInput  geometry;
    std::string              baseDescription;
    std::string              lineDescription = "none";
    std::string              conductorDescription = "base file";
    std::vector<std::string> appliedOverrideFlagNames;
    std::vector<std::string> warnings;
};

std::string  resolveDataDirectory(const std::string& requestedDataDirectory);
ResolvedLine resolveLine(const LineRequest& request);

// Names (file stems) of the *.json files in the lines directory, sorted.
std::vector<std::string> listLineNames(const std::string& linesDirectory);

// ---- Derived geometry -----------------------------------------------------------
struct PhaseDistances {
    double d12Meters = 0.0;
    double d23Meters = 0.0;
    double d13Meters = 0.0;
    double geometricMeanDistanceMeters = 0.0;
};

PhaseDistances computePhaseDistances(const LineTool::GeometryInput& geometry);

// ---- Sweeps ---------------------------------------------------------------------
enum class SweepVariable { Length, Voltage, Current, Frequency };

// Returns false when the name is not one of length, voltage, current, frequency.
bool parseSweepVariable(const std::string& name, SweepVariable& variable);
std::string sweepVariableUnit(SweepVariable variable);

constexpr int kMinimumSweepPointCount = 2;
constexpr int kMaximumSweepPointCount = 100000;

struct SweepSeries {
    std::string         name;
    std::vector<double> values;
};

struct SweepResult {
    std::vector<double>      xValues;
    std::vector<SweepSeries> series;
};

// Evenly spaced points from fromValue to toValue inclusive. isCancelled is
// polled every few points; reportProgress receives 0..1.
SweepResult sweepLine(const LineTool::GeometryInput&   baseGeometry,
                      SweepVariable                    variable,
                      double                           fromValue,
                      double                           toValue,
                      int                              pointCount,
                      const std::function<bool()>&     isCancelled,
                      const std::function<void(double)>& reportProgress);

} // namespace line_service

#endif // LINE_SERVICE_HPP
