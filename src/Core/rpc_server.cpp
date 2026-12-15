#include "rpc_server.hpp"

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <iostream>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

namespace rpc {

namespace {

using json = nlohmann::json;

constexpr const char* kCancelMethodName   = "$/cancel";
constexpr const char* kProgressMethodName = "progress";

// ---- Cancellation -----------------------------------------------------------------
// Written by the reader thread, read by the worker thread. Request ids are
// stored as their JSON text so integer and string ids both work.
class CancelRegistry {
public:
    void requestCancel(const std::string& requestIdKey)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cancelledRequestIdKeys_.insert(requestIdKey);
    }
    bool isCancelRequested(const std::string& requestIdKey) const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return cancelledRequestIdKeys_.count(requestIdKey) > 0;
    }
    void forget(const std::string& requestIdKey)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cancelledRequestIdKeys_.erase(requestIdKey);
    }

private:
    mutable std::mutex    mutex_;
    std::set<std::string> cancelledRequestIdKeys_;
};

// ---- Queue between the reader thread and the worker ---------------------------------
struct InboundItem {
    Frame       frame;
    bool        isEndOfInput = false;
    std::string fatalProtocolError;   // non-empty: the stream is unusable
};

class InboundQueue {
public:
    void push(InboundItem item)
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            items_.push_back(std::move(item));
        }
        itemAvailable_.notify_one();
    }
    InboundItem popBlocking()
    {
        std::unique_lock<std::mutex> lock(mutex_);
        itemAvailable_.wait(lock, [this] { return !items_.empty(); });
        InboundItem item = std::move(items_.front());
        items_.pop_front();
        return item;
    }

private:
    std::mutex              mutex_;
    std::condition_variable itemAvailable_;
    std::deque<InboundItem> items_;
};

bool isCancelNotification(const json& message)
{
    return message.is_object() && !message.contains("id") &&
           message.value("method", std::string()) == kCancelMethodName;
}

// Reads frames until the stream ends. "$/cancel" is handled here so it takes
// effect while the worker is busy; everything else goes to the queue.
void readerThreadMain(std::FILE* input, std::shared_ptr<InboundQueue> queue,
                      std::shared_ptr<CancelRegistry> cancels)
{
    while (true) {
        InboundItem item;
        try {
            if (readFrame(input, item.frame) == ReadResult::EndOfStream) {
                item.isEndOfInput = true;
                queue->push(std::move(item));
                return;
            }
        } catch (const ProtocolError& failure) {
            item.fatalProtocolError = failure.what();
            queue->push(std::move(item));
            return;
        }

        if (isCancelNotification(item.frame.message)) {
            const json& params = item.frame.message.value("params", json::object());
            if (params.is_object() && params.contains("id"))
                cancels->requestCancel(params["id"].dump());
            continue;
        }
        queue->push(std::move(item));
    }
}

// ---- Replies ------------------------------------------------------------------------
json makeErrorReply(const json& requestId, int code, const std::string& message, const json& data)
{
    json error = {{"code", code}, {"message", message}};
    if (!data.is_null()) error["data"] = data;
    return {{"jsonrpc", "2.0"}, {"id", requestId}, {"error", error}};
}

json makeSuccessReply(const json& requestId, json result)
{
    return {{"jsonrpc", "2.0"}, {"id", requestId}, {"result", std::move(result)}};
}

} // namespace

RpcServer::RpcServer(std::string coreVersion) : coreVersion_(std::move(coreVersion)) {}

void RpcServer::registerMethod(const std::string& name, MethodHandler handler)
{
    handlers_[name] = std::move(handler);
}

int RpcServer::run(std::FILE* input, std::FILE* output)
{
    // hello lists every method, itself included, so it is registered here
    // where the final method list is known.
    handlers_["hello"] = [this](const json&, CallContext&) {
        std::vector<std::string> methodNames;
        for (const auto& entry : handlers_) methodNames.push_back(entry.first);
        MethodResult reply;
        reply.result = {{"protocol", kProtocolVersion},
                        {"coreVersion", coreVersion_},
                        {"methods", methodNames}};
        return reply;
    };

    // Shared with the reader thread, which can outlive this function when it
    // is detached on an error path (see the end of run()).
    const auto queueOwner   = std::make_shared<InboundQueue>();
    const auto cancelsOwner = std::make_shared<CancelRegistry>();
    InboundQueue&   queue   = *queueOwner;
    CancelRegistry& cancels = *cancelsOwner;
    std::thread     reader(readerThreadMain, input, queueOwner, cancelsOwner);

    const std::vector<std::uint8_t> noBinary;
    int exitCode = 0;

    try {
        while (true) {
            InboundItem item = queue.popBlocking();
            if (item.isEndOfInput) break;
            if (!item.fatalProtocolError.empty()) {
                std::cerr << "protocol error: " << item.fatalProtocolError << std::endl;
                exitCode = 2;
                break;
            }

            const json& message = item.frame.message;

            if (!item.frame.jsonParseErrorMessage.empty()) {
                writeFrame(output, makeErrorReply(nullptr, kErrorParse,
                           "invalid JSON: " + item.frame.jsonParseErrorMessage, nullptr), noBinary);
                continue;
            }
            if (!message.is_object() || !message.contains("method") || !message["method"].is_string()) {
                writeFrame(output, makeErrorReply(nullptr, kErrorInvalidRequest,
                           "expected a JSON object with a string \"method\"", nullptr), noBinary);
                continue;
            }
            if (!message.contains("id")) {
                // A notification other than $/cancel: nothing to answer.
                std::cerr << "ignoring notification " << message["method"] << std::endl;
                continue;
            }

            const json        requestId    = message["id"];
            const std::string requestIdKey = requestId.dump();
            const std::string methodName   = message["method"].get<std::string>();
            const json        params       = message.value("params", json::object());

            if (cancels.isCancelRequested(requestIdKey)) {
                cancels.forget(requestIdKey);
                writeFrame(output, makeErrorReply(requestId, kErrorCancelled, "cancelled before start", nullptr), noBinary);
                continue;
            }
            const auto handlerIterator = handlers_.find(methodName);
            if (handlerIterator == handlers_.end()) {
                writeFrame(output, makeErrorReply(requestId, kErrorMethodNotFound,
                           "method '" + methodName + "' not found", nullptr), noBinary);
                continue;
            }

            CallContext context(
                [&cancels, &requestIdKey] { return cancels.isCancelRequested(requestIdKey); },
                [output, &requestId, &noBinary](double fraction, const std::string& progressMessage) {
                    writeFrame(output, {{"jsonrpc", "2.0"}, {"method", kProgressMethodName},
                               {"params", {{"id", requestId}, {"frac", fraction}, {"msg", progressMessage}}}},
                               noBinary);
                },
                item.frame.binary);

            try {
                MethodResult methodResult = handlerIterator->second(params, context);
                writeFrame(output, makeSuccessReply(requestId, std::move(methodResult.result)),
                           methodResult.binary);
            } catch (const RpcError& failure) {
                writeFrame(output, makeErrorReply(requestId, failure.code(), failure.what(), failure.data()), noBinary);
            } catch (const std::exception& failure) {
                writeFrame(output, makeErrorReply(requestId, kErrorCoreFailure, failure.what(), nullptr), noBinary);
            }
            cancels.forget(requestIdKey);
        }
    } catch (const std::exception& outputFailure) {
        // Writing to stdout failed: the UI has gone away, nothing left to tell it.
        std::cerr << "output failure: " << outputFailure.what() << std::endl;
        exitCode = 3;
    }

    // The reader may still be blocked in fread on the error paths above; the
    // process is about to exit, so detach instead of waiting for stdin.
    if (exitCode == 0) reader.join();
    else               reader.detach();
    return exitCode;
}

} // namespace rpc
