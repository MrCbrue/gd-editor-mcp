#pragma once

#include <functional>
#include <matjson.hpp>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace editor_mcp {

struct ToolContentBlock {
    std::string type; // "text" or "image"
    std::string text;
    std::string data;     // base64 for image
    std::string mimeType; // e.g. "image/png"

    static ToolContentBlock makeText(std::string value) {
        ToolContentBlock b;
        b.type = "text";
        b.text = std::move(value);
        return b;
    }

    static ToolContentBlock makeImage(std::string base64Data, std::string mime = "image/png") {
        ToolContentBlock b;
        b.type = "image";
        b.data = std::move(base64Data);
        b.mimeType = std::move(mime);
        return b;
    }

    matjson::Value toJson() const {
        if (type == "image") {
            return matjson::makeObject({
                {"type", "image"},
                {"data", data},
                {"mimeType", mimeType},
            });
        }
        return matjson::makeObject({
            {"type", "text"},
            {"text", text},
        });
    }
};

struct ToolResult {
    bool isError = false;
    std::string summary;
    std::vector<ToolContentBlock> content;
    matjson::Value structured;

    static ToolResult ok(matjson::Value data, std::string summaryText = "") {
        ToolResult r;
        r.isError = false;
        r.summary = summaryText.empty() ? "ok" : std::move(summaryText);
        r.structured = std::move(data);
        r.content.push_back(ToolContentBlock::makeText(r.structured.dump(matjson::NO_INDENTATION)));
        return r;
    }

    static ToolResult okWithImage(
        matjson::Value metadata,
        std::string base64Png,
        std::string summaryText = ""
    ) {
        ToolResult r;
        r.isError = false;
        r.summary = summaryText.empty() ? "captured viewport" : std::move(summaryText);
        r.structured = std::move(metadata);
        r.content.push_back(ToolContentBlock::makeText(r.structured.dump(matjson::NO_INDENTATION)));
        r.content.push_back(ToolContentBlock::makeImage(std::move(base64Png), "image/png"));
        return r;
    }

    static ToolResult error(std::string message) {
        ToolResult r;
        r.isError = true;
        r.summary = message;
        r.structured = matjson::makeObject({
            {"ok", false},
            {"error", message},
        });
        r.content.push_back(ToolContentBlock::makeText(r.structured.dump(matjson::NO_INDENTATION)));
        return r;
    }

    matjson::Value toMcpJson() const {
        std::vector<matjson::Value> blocks;
        blocks.reserve(content.size());
        for (auto const& c : content) {
            blocks.push_back(c.toJson());
        }
        matjson::Value out = matjson::makeObject({
            {"content", blocks},
            {"isError", isError},
        });
        if (!structured.isNull()) {
            out["structuredContent"] = structured;
        }
        return out;
    }
};

struct ToolSpec {
    std::string name;
    std::string description;
    matjson::Value inputSchema;
    bool readOnly = false;
    std::function<ToolResult(matjson::Value const&)> handler;
};

struct ResourceSpec {
    std::string uri;
    std::string name;
    std::string description;
    std::string mimeType;
    std::function<matjson::Value()> reader; // returns { "uri", "mimeType", "text" }
};

struct PromptArgSpec {
    std::string name;
    std::string description;
    bool required = false;
};

struct PromptSpec {
    std::string name;
    std::string description;
    std::vector<PromptArgSpec> arguments;
    std::function<matjson::Value(matjson::Value const&)> builder; // returns { "description", "messages" }
};

class ToolRegistry {
public:
    static ToolRegistry& get();

    void registerTool(ToolSpec spec);
    void registerResource(ResourceSpec spec);
    void registerPrompt(PromptSpec spec);

    bool hasTool(std::string const& name) const;
    bool isToolReadOnly(std::string const& name) const;

    matjson::Value listToolsJson() const;
    matjson::Value listResourcesJson() const;
    matjson::Value listPromptsJson() const;

    ToolResult callTool(
        std::string const& name,
        matjson::Value const& arguments,
        bool readOnlyMode
    ) const;

    std::optional<matjson::Value> readResource(std::string const& uri) const;
    std::optional<matjson::Value> getPrompt(std::string const& name, matjson::Value const& args) const;

    size_t toolCount() const { return m_toolOrder.size(); }

    /// Registers built-in GD reference docs resources and workflow prompts.
    void registerBuiltInDocsAndPrompts();

private:
    ToolRegistry() = default;

    std::vector<std::string> m_toolOrder;
    std::unordered_map<std::string, ToolSpec> m_tools;

    std::vector<std::string> m_resourceOrder;
    std::unordered_map<std::string, ResourceSpec> m_resources;

    std::vector<std::string> m_promptOrder;
    std::unordered_map<std::string, PromptSpec> m_prompts;
};

} // namespace editor_mcp
