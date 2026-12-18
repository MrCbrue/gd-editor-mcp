#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace editor_mcp {

struct HttpRequest {
    std::string method;
    std::string rawTarget;
    std::string path;
    std::string query;
    std::string version;
    std::unordered_map<std::string, std::string> headers; // lowercase header names
    std::string body;

    std::string getHeader(std::string_view lowerName) const;
};

enum class HttpParseStatus {
    Incomplete,
    Complete,
    BadRequest,
    PayloadTooLarge,
};

struct HttpParseResult {
    HttpParseStatus status = HttpParseStatus::Incomplete;
    HttpRequest request;
    size_t bytesConsumed = 0;
    std::string errorMessage;
};

class HttpCodec {
public:
    static constexpr size_t kDefaultMaxBodyBytes = 32 * 1024 * 1024; // 32 MiB
    static constexpr size_t kMaxHeaderBytes = 64 * 1024;             // 64 KiB

    static HttpParseResult parseRequest(
        std::string_view buffer,
        size_t maxBodyBytes = kDefaultMaxBodyBytes
    );

    static std::string buildResponse(
        int statusCode,
        std::string_view statusText,
        std::string_view contentType,
        std::string_view body,
        std::vector<std::pair<std::string, std::string>> const& extraHeaders = {}
    );

    static std::unordered_map<std::string, std::string> parseQuery(std::string_view query);
    static std::string urlDecode(std::string_view encoded);
    static std::string toLowerAscii(std::string_view input);
    static std::string_view trimAscii(std::string_view input);
};

} // namespace editor_mcp
