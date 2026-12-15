#ifndef RPC_METHODS_HPP
#define RPC_METHODS_HPP

// rpc_methods: the transmission line methods exposed over JSON-RPC.
//   transmission.compute, transmission.sweep, conductors.list,
//   conductors.get, line.list
// Request and result shapes are defined by schema/*.json; keep them in step.
// Must not: do framing or thread handling (rpc_server does that).

#include "rpc_server.hpp"

#include <string>

namespace rpc {

// defaultDataDirectory is used when a request carries no dataDir; empty means
// $POWERSYSTEMS_DATA, else ./data.
void registerLineMethods(RpcServer& server, const std::string& defaultDataDirectory);

} // namespace rpc

#endif // RPC_METHODS_HPP
