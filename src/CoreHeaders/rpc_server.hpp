#ifndef RPC_SERVER_HPP
#define RPC_SERVER_HPP

// rpc_server: JSON-RPC 2.0 over the binary frames of rpc_frame.hpp.
//
// Threading model: one reader thread parses incoming frames and handles
// "$/cancel" immediately; the calling thread runs the methods one at a time
// and is the only writer to the output stream. Requests are therefore served
// in arrival order, so error code -32003 (busy) is never produced.
//
// This file must not know about transmission lines.

#include "rpc_frame.hpp"

#include <nlohmann/json.hpp>

#include <cstdio>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace rpc {

constexpr int kProtocolVersion = 1;

// Error codes from the protocol specification.
constexpr int kErrorCoreFailure   = -32000;
constexpr int kErrorCancelled     = -32001;
constexpr int kErrorInvalidParams = -32002;
// -32003 (busy) is reserved but unused, see the threading note above.

// Standard JSON-RPC 2.0 codes, used for malformed traffic.
constexpr int kErrorParse          = -32700;
constexpr int kErrorInvalidRequest = -32600;
constexpr int kErrorMethodNotFound = -32601;

class RpcError : public std::runtime_error {
public:
    RpcError(int errorCode, const std::string& message,
             nlohmann::json errorData = nlohmann::json())
        : std::runtime_error(message), code_(errorCode), data_(std::move(errorData)) {}

    int code() const { return code_; }
    const nlohmann::json& data() const { return data_; }

private:
    int            code_;
    nlohmann::json data_;
};

struct MethodResult {
    nlohmann::json            result = nlohmann::json::object();
    std::vector<std::uint8_t> binary;
};

// What a running method can ask of the server.
class CallContext {
public:
    CallContext(std::function<bool()> isCancelledCallback,
                std::function<void(double, const std::string&)> progressCallback,
                const std::vector<std::uint8_t>& requestBinary)
        : isCancelledCallback_(std::move(isCancelledCallback)),
          progressCallback_(std::move(progressCallback)),
          requestBinary_(requestBinary) {}

    bool isCancelled() const { return isCancelledCallback_(); }
    // fraction is 0..1.
    void reportProgress(double fraction, const std::string& message) const
    {
        progressCallback_(fraction, message);
    }
    const std::vector<std::uint8_t>& requestBinary() const { return requestBinary_; }

private:
    std::function<bool()>                           isCancelledCallback_;
    std::function<void(double, const std::string&)> progressCallback_;
    const std::vector<std::uint8_t>&                requestBinary_;
};

using MethodHandler = std::function<MethodResult(const nlohmann::json& params, CallContext& context)>;

class RpcServer {
public:
    explicit RpcServer(std::string coreVersion);

    // "hello" is registered by the server itself.
    void registerMethod(const std::string& name, MethodHandler handler);

    // Serves requests until the input ends. Returns the process exit code:
    // 0 on clean end of input, 2 on a protocol error, 3 when output fails.
    int run(std::FILE* input, std::FILE* output);

private:
    std::string                          coreVersion_;
    std::map<std::string, MethodHandler> handlers_;
};

} // namespace rpc

#endif // RPC_SERVER_HPP
