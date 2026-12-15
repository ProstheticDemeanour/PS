#ifndef RPC_COMMAND_HPP
#define RPC_COMMAND_HPP

#include "base_command.hpp"

// ps rpc   (also reachable as: ps --rpc)
// Serves JSON-RPC over binary frames on stdin/stdout until stdin closes.
// stdout carries frames only; logs go to stderr.
class rpc_command : public BaseCommand {
public:
    explicit rpc_command(const SoftwareConfig* cfg) : BaseCommand(cfg) {}

    std::string getName() const override { return "rpc"; }
    std::string getDescription() const override
    {
        return "Serve JSON-RPC over stdin/stdout (used by the desktop UI)";
    }
    int  execute(const std::vector<std::string>& args) override;
    void showHelp() const override;
};

#endif // RPC_COMMAND_HPP
