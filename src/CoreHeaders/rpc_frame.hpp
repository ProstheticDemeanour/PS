#ifndef RPC_FRAME_HPP
#define RPC_FRAME_HPP

// rpc_frame: the binary framing used on stdin/stdout in --rpc mode.
//
//   u32 json_len | u32 bin_len | json (UTF-8, space padded so json_len % 8 == 0) | bin
//
// All integers are little-endian. Total frame size is 8 + json_len + bin_len.
// The bin section starts at frame offset 8 + json_len, a multiple of 8, and
// every buffer offset inside bin is relative to the bin start and a multiple
// of 8, so the receiver can view it as a Float64Array without copying.
//
// Worked example: a message whose JSON text is 13 bytes is padded with 3
// spaces to 16, so json_len = 16. With 16 bytes of binary the header reads
//   10 00 00 00  10 00 00 00
// and the frame is 8 + 16 + 16 = 40 bytes.
//
// This file must not know about methods, JSON-RPC semantics or threading.

#include <nlohmann/json.hpp>

#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

namespace rpc {

constexpr std::size_t        kFrameHeaderSizeBytes = 8;
constexpr std::size_t        kBinaryAlignmentBytes = 8;
constexpr std::uint64_t      kMaxFrameSizeBytes    = 1ull << 30;   // 1 GiB

// The byte stream is damaged and cannot be re-synchronised.
class ProtocolError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

struct Frame {
    nlohmann::json            message;
    std::string               jsonParseErrorMessage;   // non-empty when the JSON part was invalid
    std::vector<std::uint8_t> binary;
};

enum class ReadResult { FrameRead, EndOfStream };

// Blocks until one whole frame is read. EndOfStream only when the stream ends
// cleanly between frames; a stream that ends mid-frame throws ProtocolError.
ReadResult readFrame(std::FILE* input, Frame& frame);

// Writes one frame with a single fwrite and flushes.
void writeFrame(std::FILE* output, const nlohmann::json& message,
                const std::vector<std::uint8_t>& binary);

// Pure function behind writeFrame, exposed for tests.
std::vector<std::uint8_t> encodeFrame(const nlohmann::json& message,
                                      const std::vector<std::uint8_t>& binary);

// Collects named float64 arrays into one binary section and describes each
// one in the form used by result.buffers.
class BinarySectionBuilder {
public:
    // Returns {"name","dtype":"f64","shape":[n],"offset","length"}.
    nlohmann::json addFloat64Buffer(const std::string& name, const std::vector<double>& values);

    std::vector<std::uint8_t> takeBytes() { return std::move(bytes_); }

private:
    std::vector<std::uint8_t> bytes_;
};

} // namespace rpc

#endif // RPC_FRAME_HPP
