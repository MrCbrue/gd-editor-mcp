#pragma once

#include <cstdint>
#include <map>
#include <matjson.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace editor_mcp {

struct GDObjectPropMap {
    std::vector<std::pair<std::string, std::string>> ordered;
    std::unordered_map<std::string, size_t> index;

    void set(std::string key, std::string value);
    void erase(std::string const& key);
    bool has(std::string const& key) const;
    std::string get(std::string const& key, std::string const& fallback = "") const;
    std::string serialize() const;
};

struct TransformRemapOptions {
    double offsetX = 0.0;
    double offsetY = 0.0;
    double pivotX = 0.0;
    double pivotY = 0.0;
    double rotateDeg = 0.0; // clockwise degrees (GD convention)
    double scaleX = 1.0;
    double scaleY = 1.0;
    bool flipX = false;
    bool flipY = false;
    int groupOffset = 0;
    int colorOffset = 0;
    std::unordered_map<int, int> explicitGroupMap;
    std::unordered_map<int, int> explicitColorMap;
    std::optional<int> overrideLayer;
    std::optional<int> addGroup;
};

class GDObjectCodec {
public:
    // Pure C++ Base64 (Normal & URL-safe) used for GD text property 31 and PNG encoding
    static std::string base64Encode(std::string_view input, bool urlSafe = false);
    static std::string base64EncodeBytes(uint8_t const* data, size_t len, bool urlSafe = false);
    static std::optional<std::string> base64Decode(std::string_view input);

    // Formatting numbers cleanly for GD save strings (no trailing zeros, finite check)
    static std::string formatNumber(double value);
    static std::optional<double> parseDouble(std::string_view sv);
    static std::optional<int> parseInt(std::string_view sv);

    // Parse/serialize raw GD object strings ("1,1,2,15,3,15;1,8,2,45,3,15;")
    static GDObjectPropMap parseObjectString(std::string_view objStr);
    static std::vector<std::string> splitObjectBatch(std::string_view batchStr);
    static std::string joinObjectBatch(std::vector<std::string> const& objects);

    // Named conversions
    static std::optional<int> easingNameToId(std::string_view name);
    static std::string easingIdToName(int id);
    static std::optional<int> zLayerNameToId(std::string_view name);
    static std::string zLayerIdToName(int zLayer);
    static std::optional<int> triggerNameToObjectId(std::string_view name);
    static std::string triggerObjectIdToName(int objectId);

    // Convert rich JSON object specification -> GD property map / string
    static std::optional<std::string> encodeObjectJson(
        matjson::Value const& spec,
        std::string& errorOut
    );

    // Convert named trigger JSON specification -> GD object string
    static std::optional<std::string> encodeTriggerJson(
        std::string_view triggerType,
        matjson::Value const& spec,
        std::string& errorOut
    );

    // Convert raw GD object string -> friendly JSON summary + raw props
    static matjson::Value decodeObjectStringToJson(std::string_view objStr, bool includeRawProps = true);

    // Transform & remap a GD object string (used for prefabs, duplication, and batch modifications)
    static std::string transformAndRemapObject(
        std::string_view objStr,
        TransformRemapOptions const& opts
    );

    // Extract referenced group IDs / target group IDs / color channels from a GD object string
    static std::vector<int> extractObjectGroups(GDObjectPropMap const& props);
    static std::vector<int> extractTriggerTargetGroups(GDObjectPropMap const& props);
    static std::vector<int> extractColorChannels(GDObjectPropMap const& props);
};

} // namespace editor_mcp
