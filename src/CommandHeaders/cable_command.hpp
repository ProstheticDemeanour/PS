#ifndef CABLE_COMMAND_HPP
#define CABLE_COMMAND_HPP

#include "base_command.hpp"

// ps cable [options]
// Three phase cable run: voltage drop, I^2R and dielectric losses, charging
// current; or, with --max-length, the longest route inside the volt drop and
// loss limits. Inputs: <inputs>/cable_system.json, then flags.
class cable_command : public BaseCommand {
public:
    explicit cable_command(const SoftwareConfig* cfg) : BaseCommand(cfg) {}

    std::string getName() const override { return "cable"; }
    std::string getDescription() const override
    {
        return "Cable run volt drop, losses and charging, or max route length";
    }
    int  execute(const std::vector<std::string>& args) override;
    void showHelp() const override;
};

#endif // CABLE_COMMAND_HPP
