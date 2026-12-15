#include "rpc_frame.hpp"

#include <cstring>

namespace rpc {

namespace {

// The wire format is little-endian float64. Every platform this project
// targets (Windows and macOS on x86-64 or ARM64) is little-endian, so doubles
// are copied byte for byte.
constexpr std::size_t kBytesPerFloat64 = 8;

constexpr std::size_t kHexPreviewByteCount = 16;

std::uint32_t decodeUint32LittleEndian(const std::uint8_t* bytes)
{
    return static_cast<std::uint32_t>(bytes[0])
         | (static_cast<std::uint32_t>(bytes[1]) << 8)
         | (static_cast<std::uint32_t>(bytes[2]) << 16)
         | (static_cast<std::uint32_t>(bytes[3]) << 24);
}

void appendUint32LittleEndian(std::vector<std::uint8_t>& destination, std::uint32_t value)
{
    destination.push_back(static_cast<std::uint8_t>(value & 0xFF));
    destination.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
    destination.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFF));
    destination.push_back(static_cast<std::uint8_t>((value >> 24) & 0xFF));
}

std::string hexPreview(const std::uint8_t* bytes, std::size_t count)
{
    static const char digits[] = "0123456789abcdef";
    std::string text;
    for (std::size_t i = 0; i < count && i < kHexPreviewByteCount; ++i) {
        if (i > 0) text += ' ';
        text += digits[bytes[i] >> 4];
        text += digits[bytes[i] & 0x0F];
    }
    return text;
}

// Reads exactly byteCount bytes. Returns how many were actually read.
std::size_t readBytes(std::FILE* input, std::uint8_t* destination, std::size_t byteCount)
{
    if (byteCount == 0) return 0;
    return std::fread(destination, 1, byteCount, input);
}

} // namespace

ReadResult readFrame(std::FILE* input, Frame& frame)
{
    std::uint8_t header[kFrameHeaderSizeBytes];
    const std::size_t headerBytesRead = readBytes(input, header, kFrameHeaderSizeBytes);
    if (headerBytesRead == 0) return ReadResult::EndOfStream;
    if (headerBytesRead != kFrameHeaderSizeBytes)
        throw ProtocolError("stream ended inside a frame header: expected " +
                            std::to_string(kFrameHeaderSizeBytes) + " bytes, got " +
                            std::to_string(headerBytesRead));

    const std::uint32_t jsonLengthBytes   = decodeUint32LittleEndian(header);
    const std::uint32_t binaryLengthBytes = decodeUint32LittleEndian(header + 4);
    const std::uint64_t totalSizeBytes =
        kFrameHeaderSizeBytes + std::uint64_t{jsonLengthBytes} + std::uint64_t{binaryLengthBytes};

    if (totalSizeBytes > kMaxFrameSizeBytes)
        throw ProtocolError("frame size " + std::to_string(totalSizeBytes) +
                            " exceeds maximum " + std::to_string(kMaxFrameSizeBytes) +
                            "; header bytes: " + hexPreview(header, kFrameHeaderSizeBytes));
    if (jsonLengthBytes % kBinaryAlignmentBytes != 0)
        throw ProtocolError("json_len " + std::to_string(jsonLengthBytes) +
                            " is not a multiple of 8; header bytes: " +
                            hexPreview(header, kFrameHeaderSizeBytes));

    std::string jsonText(jsonLengthBytes, '\0');
    const std::size_t jsonBytesRead =
        readBytes(input, reinterpret_cast<std::uint8_t*>(&jsonText[0]), jsonLengthBytes);
    if (jsonBytesRead != jsonLengthBytes)
        throw ProtocolError("stream ended inside the JSON section: expected " +
                            std::to_string(jsonLengthBytes) + " bytes, got " +
                            std::to_string(jsonBytesRead));

    frame.binary.assign(binaryLengthBytes, 0);
    const std::size_t binaryBytesRead = readBytes(input, frame.binary.data(), binaryLengthBytes);
    if (binaryBytesRead != binaryLengthBytes)
        throw ProtocolError("stream ended inside the binary section: expected " +
                            std::to_string(binaryLengthBytes) + " bytes, got " +
                            std::to_string(binaryBytesRead));

    frame.jsonParseErrorMessage.clear();
    try {
        frame.message = nlohmann::json::parse(jsonText);   // trailing padding spaces are valid JSON whitespace
    } catch (const nlohmann::json::parse_error& parseFailure) {
        // The frame boundaries are still intact, so this is recoverable: the
        // server answers with a parse error and carries on.
        frame.message = nlohmann::json();
        frame.jsonParseErrorMessage = parseFailure.what();
    }
    return ReadResult::FrameRead;
}

std::vector<std::uint8_t> encodeFrame(const nlohmann::json& message,
                                      const std::vector<std::uint8_t>& binary)
{
    std::string jsonText = message.dump();
    while (jsonText.size() % kBinaryAlignmentBytes != 0) jsonText += ' ';

    const std::uint64_t totalSizeBytes = kFrameHeaderSizeBytes + jsonText.size() + binary.size();
    if (totalSizeBytes > kMaxFrameSizeBytes)
        throw ProtocolError("outgoing frame size " + std::to_string(totalSizeBytes) +
                            " exceeds maximum " + std::to_string(kMaxFrameSizeBytes));

    std::vector<std::uint8_t> frameBytes;
    frameBytes.reserve(static_cast<std::size_t>(totalSizeBytes));
    appendUint32LittleEndian(frameBytes, static_cast<std::uint32_t>(jsonText.size()));
    appendUint32LittleEndian(frameBytes, static_cast<std::uint32_t>(binary.size()));
    frameBytes.insert(frameBytes.end(), jsonText.begin(), jsonText.end());
    frameBytes.insert(frameBytes.end(), binary.begin(), binary.end());
    return frameBytes;
}

void writeFrame(std::FILE* output, const nlohmann::json& message,
                const std::vector<std::uint8_t>& binary)
{
    const std::vector<std::uint8_t> frameBytes = encodeFrame(message, binary);
    const std::size_t written = std::fwrite(frameBytes.data(), 1, frameBytes.size(), output);
    if (written != frameBytes.size() || std::fflush(output) != 0)
        throw std::runtime_error("failed to write frame to output stream");
}

nlohmann::json BinarySectionBuilder::addFloat64Buffer(const std::string& name,
                                                      const std::vector<double>& values)
{
    // Offsets must be multiples of 8. float64 data is always a multiple of 8
    // bytes long, so appending buffers back to back keeps every offset aligned.
    const std::size_t offsetBytes = bytes_.size();
    const std::size_t lengthBytes = values.size() * kBytesPerFloat64;

    bytes_.resize(offsetBytes + lengthBytes);
    if (lengthBytes > 0) std::memcpy(bytes_.data() + offsetBytes, values.data(), lengthBytes);

    return {
        {"name", name},
        {"dtype", "f64"},
        {"shape", nlohmann::json::array({values.size()})},
        {"offset", offsetBytes},
        {"length", lengthBytes},
    };
}

} // namespace rpc
