#ifndef TRANSMISSION_COMMAND_HPP
#define TRANSMISSION_COMMAND_HPP

#include "base_command.hpp"

// ps transmission [options]
// Single circuit line parameters from TransmissionLine.hpp. Inputs come from
// <data-dir>/base_line.linetool, then --conductor, then individual flags.
class transmission_command : public BaseCommand {
public:
    explicit transmission_command(const SoftwareConfig* cfg) : BaseCommand(cfg) {}

    std::string getName() const override { return "transmission"; }
    std::string getDescription() const override
    {
        return "Transmission line parameters (R, L, C, Zc, SIL, ABCD) for a single circuit";
    }
    int  execute(const std::vector<std::string>& args) override;
    void showHelp() const override;
};

#endif // TRANSMISSION_COMMAND_HPP
