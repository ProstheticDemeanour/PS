#include "rpc_command.hpp"

#include "rpc_methods.hpp"
#include "rpc_server.hpp"

#include <cstdio>
#include <iostream>

#if defined(_WIN32)
  #include <fcntl.h>
  #include <io.h>
#endif

namespace {

// Bumped when methods are added or changed. Reported by "hello".
constexpr const char* kCoreVersion = "0.1.0";

// Frames are binary. In text mode Windows would translate 0x0A bytes and stop
// reading at 0x1A, corrupting every frame, so both streams must be binary.
void switchStandardStreamsToBinaryMode()
{
#if defined(_WIN32)
    _setmode(_fileno(stdin),  _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
}

} // namespace

void rpc_command::showHelp() const
{
    std::cout <<
        "Usage: ps rpc [--data-dir DIR]   (or: ps --rpc)\n\n"
        "Serves JSON-RPC 2.0 over length-prefixed binary frames on stdin/stdout.\n"
        "Exits when stdin closes. Logs go to stderr.\n\n"
        "  --data-dir DIR   default data directory for requests that give none\n";
}

int rpc_command::execute(const std::vector<std::string>& args)
{
    std::string defaultDataDirectory;
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "-h" || args[i] == "--help") { showHelp(); return 0; }
        if (args[i] == "--data-dir" && i + 1 < args.size()) { defaultDataDirectory = args[++i]; continue; }
        std::cerr << "rpc: unexpected argument '" << args[i] << "'" << std::endl;
        return 1;
    }

    switchStandardStreamsToBinaryMode();

    rpc::RpcServer server(kCoreVersion);
    rpc::registerLineMethods(server, defaultDataDirectory);
    return server.run(stdin, stdout);
}
