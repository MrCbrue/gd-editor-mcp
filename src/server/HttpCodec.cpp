#include "HttpCodec.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <fmt/format.h>

namespace editor_mcp {

std::string HttpRequest::getHeader(std::string_view lowerName) const {
    auto it = headers.find(std::string(lowerName));
    if (it == headers.end()) {
        return {};
    }
    return it->second;
}

std::string HttpCodec::toLowerAscii(std::string_view input) {
    std::string out(input);
    for (char& ch : out) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    return out;
}

std::string_view HttpCodec::trimAscii(std::string_view input) {
    while (!input.empty() && (input.front() == ' ' || input.front() == '\t' || input.front() == '\r' || input.front() == '\n')) {
        input.remove_prefix(1);
    }
    while (!input.empty() && (input.back() == ' ' || input.back() == '\t' || input.back() == '\r' || input.back() == '\n')) {
        input.remove_suffix(1);
    }
    return input;
}

namespace {

int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

std::optional<size_t> parseUnsignedDecimal(std::string_view sv) {
    sv = HttpCodec::trimAscii(sv);
    if (sv.empty()) return std::nullopt;
    size_t val = 0;
    auto res = std::from_chars(sv.data(), sv.data() + sv.size(), val, 10);
    if (res.ec != std::errc{} || res.ptr != sv.data() + sv.size()) {
        return std::nullopt;
    }
    return val;
}

std::optional<size_t> parseUnsignedHex(std::string_view sv) {
    sv = HttpCodec::trimAscii(sv);
    if (sv.empty()) return std::nullopt;
    // Strip optional chunk extensions (;ext=val)
    auto semi = sv.find(';');
    if (semi != std::string_view::npos) {
        sv = HttpCodec::trimAscii(sv.substr(0, semi));
    }
    if (sv.empty()) return std::nullopt;
    size_t val = 0;
    auto res = std::from_chars(sv.data(), sv.data() + sv.size(), val, 16);
    if (res.ec != std::errc{} || res.ptr != sv.data() + sv.size()) {
        return std::nullopt;
    }
    return val;
}

} // namespace

std::string HttpCodec::urlDecode(std::string_view encoded) {
    std::string out;
    out.reserve(encoded.size());
    for (size_t i = 0; i < encoded.size(); ++i) {
        char c = encoded[i];
        if (c == '+') {
            out.push_back(' ');
        } else if (c == '%' && i + 2 < encoded.size()) {
            int hi = hexValue(encoded[i + 1]);
            int lo = hexValue(encoded[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
            } else {
                out.push_back(c);
            }
        } else {
            out.push_back(c);
        }
    }
    return out;
}

std::unordered_map<std::string, std::string> HttpCodec::parseQuery(std::string_view query) {
    std::unordered_map<std::string, std::string> out;
    while (!query.empty()) {
        auto amp = query.find('&');
        std::string_view part = (amp == std::string_view::npos) ? query : query.substr(0, amp);
        if (!part.empty()) {
            auto eq = part.find('=');
            if (eq == std::string_view::npos) {
                out[urlDecode(part)] = "";
            } else {
                out[urlDecode(part.substr(0, eq))] = urlDecode(part.substr(eq + 1));
            }
        }
        if (amp == std::string_view::npos) break;
        query.remove_prefix(amp + 1);
    }
    return out;
}

HttpParseResult HttpCodec::parseRequest(std::string_view buffer, size_t maxBodyBytes) {
    HttpParseResult res;

    auto headerEnd = buffer.find("\r\n\r\n");
    if (headerEnd == std::string_view::npos) {
        if (buffer.size() > kMaxHeaderBytes) {
            res.status = HttpParseStatus::PayloadTooLarge;
            res.errorMessage = "HTTP header block exceeds maximum size";
            return res;
        }
        res.status = HttpParseStatus::Incomplete;
        return res;
    }

    if (headerEnd > kMaxHeaderBytes) {
        res.status = HttpParseStatus::PayloadTooLarge;
        res.errorMessage = "HTTP header block exceeds maximum size";
        return res;
    }

    std::string_view headerBlock = buffer.substr(0, headerEnd);
    size_t bodyOffset = headerEnd + 4;

    // Parse request line
    auto firstCrlf = headerBlock.find("\r\n");
    std::string_view requestLine = (firstCrlf == std::string_view::npos)
        ? headerBlock
        : headerBlock.substr(0, firstCrlf);

    auto sp1 = requestLine.find(' ');
    if (sp1 == std::string_view::npos || sp1 == 0) {
        res.status = HttpParseStatus::BadRequest;
        res.errorMessage = "Malformed HTTP request line";
        return res;
    }
    auto sp2 = requestLine.find(' ', sp1 + 1);
    if (sp2 == std::string_view::npos || sp2 <= sp1 + 1) {
        res.status = HttpParseStatus::BadRequest;
        res.errorMessage = "Malformed HTTP request line (missing HTTP version)";
        return res;
    }

    res.request.method = std::string(requestLine.substr(0, sp1));
    res.request.rawTarget = std::string(requestLine.substr(sp1 + 1, sp2 - sp1 - 1));
    res.request.version = std::string(requestLine.substr(sp2 + 1));

    if (!res.request.version.starts_with("HTTP/1.")) {
        res.status = HttpParseStatus::BadRequest;
        res.errorMessage = "Unsupported HTTP version";
        return res;
    }

    auto qpos = res.request.rawTarget.find('?');
    if (qpos == std::string::npos) {
        res.request.path = res.request.rawTarget;
    } else {
        res.request.path = res.request.rawTarget.substr(0, qpos);
        res.request.query = res.request.rawTarget.substr(qpos + 1);
    }

    // Parse headers
    if (firstCrlf != std::string_view::npos) {
        std::string_view rest = headerBlock.substr(firstCrlf + 2);
        while (!rest.empty()) {
            auto nextCrlf = rest.find("\r\n");
            std::string_view line = (nextCrlf == std::string_view::npos) ? rest : rest.substr(0, nextCrlf);
            if (!line.empty()) {
                auto colon = line.find(':');
                if (colon == std::string_view::npos || colon == 0) {
                    res.status = HttpParseStatus::BadRequest;
                    res.errorMessage = "Malformed HTTP header line";
                    return res;
                }
                std::string key = toLowerAscii(trimAscii(line.substr(0, colon)));
                std::string val(trimAscii(line.substr(colon + 1)));
                auto it = res.request.headers.find(key);
                if (it != res.request.headers.end()) {
                    it->second += ", ";
                    it->second += val;
                } else {
                    res.request.headers.emplace(std::move(key), std::move(val));
                }
            }
            if (nextCrlf == std::string_view::npos) break;
            rest.remove_prefix(nextCrlf + 2);
        }
    }

    // Determine transfer encoding / content length
    std::string te = toLowerAscii(res.request.getHeader("transfer-encoding"));
    bool isChunked = (te.find("chunked") != std::string::npos);

    if (isChunked) {
        size_t pos = bodyOffset;
        std::string decoded;
        while (true) {
            auto lineEnd = buffer.find("\r\n", pos);
            if (lineEnd == std::string_view::npos) {
                res.status = HttpParseStatus::Incomplete;
                return res;
            }
            auto chunkLenOpt = parseUnsignedHex(buffer.substr(pos, lineEnd - pos));
            if (!chunkLenOpt) {
                res.status = HttpParseStatus::BadRequest;
                res.errorMessage = "Invalid chunk size in chunked body";
                return res;
            }
            size_t chunkLen = *chunkLenOpt;
            pos = lineEnd + 2;

            if (chunkLen == 0) {
                // Consume trailing headers until empty CRLF
                while (true) {
                    auto trailerEnd = buffer.find("\r\n", pos);
                    if (trailerEnd == std::string_view::npos) {
                        res.status = HttpParseStatus::Incomplete;
                        return res;
                    }
                    if (trailerEnd == pos) {
                        pos += 2;
                        break;
                    }
                    pos = trailerEnd + 2;
                }
                res.request.body = std::move(decoded);
                res.bytesConsumed = pos;
                res.status = HttpParseStatus::Complete;
                return res;
            }

            if (decoded.size() + chunkLen > maxBodyBytes) {
                res.status = HttpParseStatus::PayloadTooLarge;
                res.errorMessage = "Chunked HTTP body exceeds maximum allowed size";
                return res;
            }

            if (buffer.size() < pos + chunkLen + 2) {
                res.status = HttpParseStatus::Incomplete;
                return res;
            }

            decoded.append(buffer.substr(pos, chunkLen));
            pos += chunkLen;
            if (buffer[pos] != '\r' || buffer[pos + 1] != '\n') {
                res.status = HttpParseStatus::BadRequest;
                res.errorMessage = "Missing CRLF after chunk payload";
                return res;
            }
            pos += 2;
        }
    }

    std::string clStr = res.request.getHeader("content-length");
    size_t contentLength = 0;
    if (!clStr.empty()) {
        auto parsed = parseUnsignedDecimal(clStr);
        if (!parsed) {
            res.status = HttpParseStatus::BadRequest;
            res.errorMessage = "Invalid Content-Length header";
            return res;
        }
        contentLength = *parsed;
        if (contentLength > maxBodyBytes) {
            res.status = HttpParseStatus::PayloadTooLarge;
            res.errorMessage = "Request body exceeds maximum allowed size";
            return res;
        }
    }

    if (buffer.size() < bodyOffset + contentLength) {
        res.status = HttpParseStatus::Incomplete;
        return res;
    }

    res.request.body = std::string(buffer.substr(bodyOffset, contentLength));
    res.bytesConsumed = bodyOffset + contentLength;
    res.status = HttpParseStatus::Complete;
    return res;
}

std::string HttpCodec::buildResponse(
    int statusCode,
    std::string_view statusText,
    std::string_view contentType,
    std::string_view body,
    std::vector<std::pair<std::string, std::string>> const& extraHeaders
) {
    std::string out;
    out.reserve(256 + body.size());
    out += fmt::format("HTTP/1.1 {} {}\r\n", statusCode, statusText);
    if (!contentType.empty()) {
        out += fmt::format("Content-Type: {}\r\n", contentType);
    }
    out += fmt::format("Content-Length: {}\r\n", body.size());
    out += "Connection: close\r\n";
    out += "Access-Control-Allow-Origin: *\r\n";
    out += "Access-Control-Allow-Methods: GET, POST, DELETE, OPTIONS\r\n";
    out += "Access-Control-Allow-Headers: Content-Type, Authorization, Mcp-Session-Id, Accept\r\n";
    out += "Access-Control-Expose-Headers: Mcp-Session-Id\r\n";
    out += "Cache-Control: no-store\r\n";
    for (auto const& [k, v] : extraHeaders) {
        out += fmt::format("{}: {}\r\n", k, v);
    }
    out += "\r\n";
    out.append(body);
    return out;
}

} // namespace editor_mcp
