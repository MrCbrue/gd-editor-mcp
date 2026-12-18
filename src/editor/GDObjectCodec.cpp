#include "GDObjectCodec.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <fmt/format.h>
#include <numbers>
#include <set>

namespace editor_mcp {

void GDObjectPropMap::set(std::string key, std::string value) {
    auto it = index.find(key);
    if (it != index.end()) {
        ordered[it->second].second = std::move(value);
        return;
    }
    index.emplace(key, ordered.size());
    ordered.emplace_back(std::move(key), std::move(value));
}

void GDObjectPropMap::erase(std::string const& key) {
    auto it = index.find(key);
    if (it == index.end()) return;
    size_t idx = it->second;
    ordered.erase(ordered.begin() + static_cast<ptrdiff_t>(idx));
    index.clear();
    for (size_t i = 0; i < ordered.size(); ++i) {
        index.emplace(ordered[i].first, i);
    }
}

bool GDObjectPropMap::has(std::string const& key) const {
    return index.contains(key);
}

std::string GDObjectPropMap::get(std::string const& key, std::string const& fallback) const {
    auto it = index.find(key);
    if (it == index.end()) return fallback;
    return ordered[it->second].second;
}

std::string GDObjectPropMap::serialize() const {
    std::string out;
    out.reserve(ordered.size() * 8);
    for (size_t i = 0; i < ordered.size(); ++i) {
        if (i > 0) out.push_back(',');
        out += ordered[i].first;
        out.push_back(',');
        out += ordered[i].second;
    }
    return out;
}

namespace {

std::string toLowerSimple(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

std::vector<int> parseDotIntList(std::string_view sv) {
    std::vector<int> out;
    while (!sv.empty()) {
        auto dot = sv.find('.');
        std::string_view tok = (dot == std::string_view::npos) ? sv : sv.substr(0, dot);
        if (auto v = GDObjectCodec::parseInt(tok)) {
            if (*v > 0) out.push_back(*v);
        }
        if (dot == std::string_view::npos) break;
        sv.remove_prefix(dot + 1);
    }
    return out;
}

std::string formatDotIntList(std::vector<int> const& vals) {
    std::string out;
    for (size_t i = 0; i < vals.size(); ++i) {
        if (i > 0) out.push_back('.');
        out += std::to_string(vals[i]);
    }
    return out;
}

std::optional<double> getJsonNumber(matjson::Value const& obj, std::string_view key) {
    if (!obj.isObject() || !obj.contains(key)) return std::nullopt;
    auto const& v = obj[key];
    if (auto d = v.asDouble()) return d.unwrap();
    if (auto i = v.asInt()) return static_cast<double>(i.unwrap());
    return std::nullopt;
}

std::optional<int> getJsonInt(matjson::Value const& obj, std::string_view key) {
    if (!obj.isObject() || !obj.contains(key)) return std::nullopt;
    auto const& v = obj[key];
    if (auto i = v.asInt()) return static_cast<int>(i.unwrap());
    if (auto d = v.asDouble()) return static_cast<int>(std::llround(d.unwrap()));
    return std::nullopt;
}

std::optional<bool> getJsonBool(matjson::Value const& obj, std::string_view key) {
    if (!obj.isObject() || !obj.contains(key)) return std::nullopt;
    auto const& v = obj[key];
    if (auto b = v.asBool()) return b.unwrap();
    if (auto i = v.asInt()) return i.unwrap() != 0;
    return std::nullopt;
}

std::optional<std::string> getJsonString(matjson::Value const& obj, std::string_view key) {
    if (!obj.isObject() || !obj.contains(key)) return std::nullopt;
    auto const& v = obj[key];
    if (auto s = v.asString()) return s.unwrap();
    return std::nullopt;
}

int remapId(int id, int offset, std::unordered_map<int, int> const& explicitMap, int maxId) {
    if (id <= 0) return id;
    if (auto it = explicitMap.find(id); it != explicitMap.end()) {
        return std::clamp(it->second, 1, maxId);
    }
    if (offset != 0 && id < 1000) {
        return std::clamp(id + offset, 1, maxId);
    }
    return id;
}

} // namespace

std::string GDObjectCodec::base64EncodeBytes(uint8_t const* data, size_t len, bool urlSafe) {
    static constexpr char kStd[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    static constexpr char kUrl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    char const* tbl = urlSafe ? kUrl : kStd;

    std::string out;
    out.reserve(((len + 2) / 3) * 4);

    size_t i = 0;
    while (i + 3 <= len) {
        uint32_t v = (static_cast<uint32_t>(data[i]) << 16) |
                     (static_cast<uint32_t>(data[i + 1]) << 8) |
                     static_cast<uint32_t>(data[i + 2]);
        out.push_back(tbl[(v >> 18) & 0x3F]);
        out.push_back(tbl[(v >> 12) & 0x3F]);
        out.push_back(tbl[(v >> 6) & 0x3F]);
        out.push_back(tbl[v & 0x3F]);
        i += 3;
    }

    size_t rem = len - i;
    if (rem == 1) {
        uint32_t v = static_cast<uint32_t>(data[i]) << 16;
        out.push_back(tbl[(v >> 18) & 0x3F]);
        out.push_back(tbl[(v >> 12) & 0x3F]);
        out.push_back('=');
        out.push_back('=');
    } else if (rem == 2) {
        uint32_t v = (static_cast<uint32_t>(data[i]) << 16) |
                     (static_cast<uint32_t>(data[i + 1]) << 8);
        out.push_back(tbl[(v >> 18) & 0x3F]);
        out.push_back(tbl[(v >> 12) & 0x3F]);
        out.push_back(tbl[(v >> 6) & 0x3F]);
        out.push_back('=');
    }

    return out;
}

std::string GDObjectCodec::base64Encode(std::string_view input, bool urlSafe) {
    return base64EncodeBytes(reinterpret_cast<uint8_t const*>(input.data()), input.size(), urlSafe);
}

std::optional<std::string> GDObjectCodec::base64Decode(std::string_view input) {
    auto decodeChar = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+' || c == '-') return 62;
        if (c == '/' || c == '_') return 63;
        return -1;
    };

    std::string out;
    out.reserve((input.size() * 3) / 4);
    uint32_t buf = 0;
    int bits = 0;

    for (char c : input) {
        if (c == '=' || c == '\0') break;
        if (c == ' ' || c == '\r' || c == '\n' || c == '\t') continue;
        int v = decodeChar(c);
        if (v < 0) return std::nullopt;
        buf = (buf << 6) | static_cast<uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>((buf >> bits) & 0xFF));
        }
    }
    return out;
}

std::string GDObjectCodec::formatNumber(double value) {
    if (!std::isfinite(value)) return "0";
    if (std::abs(value) < 1e-6) return "0";
    double rounded = std::round(value);
    if (std::abs(value - rounded) < 1e-5 && std::abs(rounded) < 1e12) {
        return std::to_string(static_cast<long long>(rounded));
    }
    std::string s = fmt::format("{:.4f}", value);
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    if (s == "-0" || s.empty()) return "0";
    return s;
}

std::optional<double> GDObjectCodec::parseDouble(std::string_view sv) {
    if (sv.empty()) return std::nullopt;
    double val = 0.0;
    auto res = std::from_chars(sv.data(), sv.data() + sv.size(), val);
    if (res.ec != std::errc{} || res.ptr != sv.data() + sv.size() || !std::isfinite(val)) {
        return std::nullopt;
    }
    return val;
}

std::optional<int> GDObjectCodec::parseInt(std::string_view sv) {
    if (sv.empty()) return std::nullopt;
    int val = 0;
    auto res = std::from_chars(sv.data(), sv.data() + sv.size(), val);
    if (res.ec != std::errc{} || res.ptr != sv.data() + sv.size()) {
        return std::nullopt;
    }
    return val;
}

GDObjectPropMap GDObjectCodec::parseObjectString(std::string_view objStr) {
    GDObjectPropMap map;
    while (!objStr.empty() && (objStr.back() == ';' || objStr.back() == ' ' || objStr.back() == '\n' || objStr.back() == '\r')) {
        objStr.remove_suffix(1);
    }

    size_t pos = 0;
    while (pos < objStr.size()) {
        auto c1 = objStr.find(',', pos);
        if (c1 == std::string_view::npos) break;
        std::string_view key = objStr.substr(pos, c1 - pos);
        pos = c1 + 1;

        auto c2 = objStr.find(',', pos);
        std::string_view val = (c2 == std::string_view::npos)
            ? objStr.substr(pos)
            : objStr.substr(pos, c2 - pos);

        if (!key.empty()) {
            map.set(std::string(key), std::string(val));
        }

        if (c2 == std::string_view::npos) break;
        pos = c2 + 1;
    }
    return map;
}

std::vector<std::string> GDObjectCodec::splitObjectBatch(std::string_view batchStr) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos < batchStr.size()) {
        auto semi = batchStr.find(';', pos);
        std::string_view item = (semi == std::string_view::npos)
            ? batchStr.substr(pos)
            : batchStr.substr(pos, semi - pos);
        if (!item.empty()) {
            out.emplace_back(item);
        }
        if (semi == std::string_view::npos) break;
        pos = semi + 1;
    }
    return out;
}

std::string GDObjectCodec::joinObjectBatch(std::vector<std::string> const& objects) {
    std::string out;
    size_t total = 0;
    for (auto const& o : objects) total += o.size() + 1;
    out.reserve(total);
    for (auto const& o : objects) {
        if (o.empty()) continue;
        out += o;
        if (out.back() != ';') out.push_back(';');
    }
    return out;
}

std::optional<int> GDObjectCodec::easingNameToId(std::string_view name) {
    if (auto numeric = parseInt(name)) {
        if (*numeric >= 0 && *numeric <= 18) return *numeric;
    }
    std::string low = toLowerSimple(name);
    static const std::unordered_map<std::string, int> kMap = {
        {"none", 0}, {"linear", 0},
        {"ease_in_out", 1}, {"easeinout", 1},
        {"ease_in", 2}, {"easein", 2},
        {"ease_out", 3}, {"easeout", 3},
        {"elastic_in_out", 4}, {"elasticinout", 4},
        {"elastic_in", 5}, {"elasticin", 5},
        {"elastic_out", 6}, {"elasticout", 6},
        {"bounce_in_out", 7}, {"bounceinout", 7},
        {"bounce_in", 8}, {"bouncein", 8},
        {"bounce_out", 9}, {"bounceout", 9},
        {"exponential_in_out", 10}, {"expo_in_out", 10}, {"exponentialinout", 10},
        {"exponential_in", 11}, {"expo_in", 11}, {"exponentialin", 11},
        {"exponential_out", 12}, {"expo_out", 12}, {"exponentialout", 12},
        {"sine_in_out", 13}, {"sineinout", 13},
        {"sine_in", 14}, {"sinein", 14},
        {"sine_out", 15}, {"sineout", 15},
        {"back_in_out", 16}, {"backinout", 16},
        {"back_in", 17}, {"backin", 17},
        {"back_out", 18}, {"backout", 18},
    };
    auto it = kMap.find(low);
    if (it != kMap.end()) return it->second;
    return std::nullopt;
}

std::string GDObjectCodec::easingIdToName(int id) {
    switch (id) {
        case 0: return "none";
        case 1: return "ease_in_out";
        case 2: return "ease_in";
        case 3: return "ease_out";
        case 4: return "elastic_in_out";
        case 5: return "elastic_in";
        case 6: return "elastic_out";
        case 7: return "bounce_in_out";
        case 8: return "bounce_in";
        case 9: return "bounce_out";
        case 10: return "exponential_in_out";
        case 11: return "exponential_in";
        case 12: return "exponential_out";
        case 13: return "sine_in_out";
        case 14: return "sine_in";
        case 15: return "sine_out";
        case 16: return "back_in_out";
        case 17: return "back_in";
        case 18: return "back_out";
        default: return std::to_string(id);
    }
}

std::optional<int> GDObjectCodec::zLayerNameToId(std::string_view name) {
    if (auto n = parseInt(name)) return *n;
    std::string low = toLowerSimple(name);
    if (low == "b5") return -5;
    if (low == "b4") return -3;
    if (low == "b3") return -1;
    if (low == "b2") return 1;
    if (low == "b1") return 3;
    if (low == "default") return 0;
    if (low == "t1") return 5;
    if (low == "t2") return 7;
    if (low == "t3") return 9;
    if (low == "t4") return 11;
    return std::nullopt;
}

std::string GDObjectCodec::zLayerIdToName(int zLayer) {
    switch (zLayer) {
        case -5: return "B5";
        case -3: return "B4";
        case -1: return "B3";
        case 0: return "Default";
        case 1: return "B2";
        case 3: return "B1";
        case 5: return "T1";
        case 7: return "T2";
        case 9: return "T3";
        case 11: return "T4";
        default: return std::to_string(zLayer);
    }
}

std::optional<int> GDObjectCodec::triggerNameToObjectId(std::string_view name) {
    if (auto n = parseInt(name)) return *n;
    std::string low = toLowerSimple(name);
    static const std::unordered_map<std::string, int> kTriggers = {
        {"color", 899},
        {"move", 901},
        {"pulse", 1006},
        {"alpha", 1007},
        {"toggle", 1049},
        {"spawn", 1268},
        {"rotate", 1346},
        {"follow", 1347},
        {"shake", 1520},
        {"animate", 1585},
        {"touch", 1595},
        {"count", 1611},
        {"hide_player", 1612},
        {"show_player", 1613},
        {"stop", 1616},
        {"instant_count", 1811},
        {"on_death", 1812},
        {"follow_player_y", 1814},
        {"collision", 1815},
        {"pickup", 1817},
        {"bg_effect_on", 1818},
        {"bg_effect_off", 1819},
        {"random", 1912},
        {"camera_zoom", 1913},
        {"camera_static", 1914},
        {"camera_offset", 1916},
        {"reverse", 1917},
        {"song", 1934},
        {"camera_rotate", 2015},
        {"camera_edge", 2062},
        {"scale", 2067},
        {"adv_random", 2068},
        {"gravity", 2066},
        {"gradient", 2903},
        {"shader", 2904},
        {"camera_mode", 2925},
        {"end", 3600},
        {"sfx", 3602},
        {"event", 3604},
        {"timewarp", 3608},
        {"sequence", 3607},
        {"spawn_particle", 3609},
        {"item_edit", 3619},
        {"item_compare", 3620},
    };
    auto it = kTriggers.find(low);
    if (it != kTriggers.end()) return it->second;
    return std::nullopt;
}

std::string GDObjectCodec::triggerObjectIdToName(int objectId) {
    switch (objectId) {
        case 899: return "color";
        case 901: return "move";
        case 1006: return "pulse";
        case 1007: return "alpha";
        case 1049: return "toggle";
        case 1268: return "spawn";
        case 1346: return "rotate";
        case 1347: return "follow";
        case 1520: return "shake";
        case 1585: return "animate";
        case 1595: return "touch";
        case 1611: return "count";
        case 1616: return "stop";
        case 1811: return "instant_count";
        case 1814: return "follow_player_y";
        case 1815: return "collision";
        case 1817: return "pickup";
        case 1912: return "random";
        case 1913: return "camera_zoom";
        case 1914: return "camera_static";
        case 1916: return "camera_offset";
        case 1917: return "reverse";
        case 1934: return "song";
        case 2015: return "camera_rotate";
        case 2067: return "scale";
        case 2903: return "gradient";
        case 2904: return "shader";
        case 3600: return "end";
        case 3602: return "sfx";
        case 3604: return "event";
        case 3607: return "sequence";
        case 3608: return "timewarp";
        default: return fmt::format("trigger_{}", objectId);
    }
}

std::optional<std::string> GDObjectCodec::encodeObjectJson(
    matjson::Value const& spec,
    std::string& errorOut
) {
    if (!spec.isObject()) {
        errorOut = "Object specification must be a JSON object";
        return std::nullopt;
    }

    // Raw GD object string escape hatch
    if (auto raw = getJsonString(spec, "raw")) {
        if (raw->empty()) {
            errorOut = "Empty 'raw' GD object string";
            return std::nullopt;
        }
        return *raw;
    }

    GDObjectPropMap props;

    auto idOpt = getJsonInt(spec, "id");
    if (!idOpt || *idOpt <= 0) {
        errorOut = "Object specification requires positive integer 'id'";
        return std::nullopt;
    }

    double x = getJsonNumber(spec, "x").value_or(0.0);
    double y = getJsonNumber(spec, "y").value_or(0.0);
    props.set("1", std::to_string(*idOpt));
    props.set("2", formatNumber(x));
    props.set("3", formatNumber(y));

    if (auto fx = getJsonBool(spec, "flip_x"); fx && *fx) props.set("4", "1");
    if (auto fy = getJsonBool(spec, "flip_y"); fy && *fy) props.set("5", "1");
    if (auto rot = getJsonNumber(spec, "rot"); rot && std::abs(*rot) > 1e-6) {
        props.set("6", formatNumber(*rot));
    }

    // Scaling (GD 2.2 uses 32 for uniform scale, 128/129 for independent X/Y scale)
    auto scaleUniform = getJsonNumber(spec, "scale");
    auto scaleX = getJsonNumber(spec, "scale_x");
    auto scaleY = getJsonNumber(spec, "scale_y");
    if (scaleX || scaleY) {
        double sx = scaleX.value_or(scaleUniform.value_or(1.0));
        double sy = scaleY.value_or(scaleUniform.value_or(1.0));
        if (std::abs(sx - sy) < 1e-5) {
            if (std::abs(sx - 1.0) > 1e-5) props.set("32", formatNumber(sx));
        } else {
            props.set("128", formatNumber(sx));
            props.set("129", formatNumber(sy));
        }
    } else if (scaleUniform && std::abs(*scaleUniform - 1.0) > 1e-5) {
        props.set("32", formatNumber(*scaleUniform));
    }

    if (auto layer = getJsonInt(spec, "layer"); layer && *layer != 0) {
        props.set("20", std::to_string(*layer));
    }
    if (auto layer2 = getJsonInt(spec, "layer2"); layer2 && *layer2 != 0) {
        props.set("61", std::to_string(*layer2));
    }
    if (auto c1 = getJsonInt(spec, "color1"); c1 && *c1 > 0) {
        props.set("21", std::to_string(*c1));
    }
    if (auto c2 = getJsonInt(spec, "color2"); c2 && *c2 > 0) {
        props.set("22", std::to_string(*c2));
    }

    if (spec.contains("z_layer")) {
        if (auto zlInt = getJsonInt(spec, "z_layer")) {
            props.set("24", std::to_string(*zlInt));
        } else if (auto zlStr = getJsonString(spec, "z_layer")) {
            if (auto resolved = zLayerNameToId(*zlStr)) {
                props.set("24", std::to_string(*resolved));
            }
        }
    }
    if (auto zOrder = getJsonInt(spec, "z_order")) {
        props.set("25", std::to_string(*zOrder));
    }

    // Group IDs (supports up to 10 in GD)
    if (spec.contains("groups") && spec["groups"].isArray()) {
        std::vector<int> groups;
        for (auto const& g : spec["groups"].asArray().unwrap()) {
            if (auto gi = g.asInt()) {
                int v = static_cast<int>(gi.unwrap());
                if (v > 0 && v <= 9999 && std::find(groups.begin(), groups.end(), v) == groups.end()) {
                    groups.push_back(v);
                }
            }
        }
        if (!groups.empty()) {
            props.set("57", formatDotIntList(groups));
        }
    }

    if (spec.contains("parent_groups") && spec["parent_groups"].isArray()) {
        std::vector<int> pgroups;
        for (auto const& g : spec["parent_groups"].asArray().unwrap()) {
            if (auto gi = g.asInt()) {
                int v = static_cast<int>(gi.unwrap());
                if (v > 0 && v <= 9999) pgroups.push_back(v);
            }
        }
        if (!pgroups.empty()) {
            props.set("274", formatDotIntList(pgroups));
        }
    }

    if (auto linked = getJsonInt(spec, "linked_group"); linked && *linked > 0) {
        props.set("108", std::to_string(*linked));
    }

    // Text object string (key 31 is URL-safe or normal base64 in GD)
    if (auto text = getJsonString(spec, "text")) {
        props.set("31", base64Encode(*text, false));
    }

    // HSV modifiers
    if (auto hsv1 = getJsonString(spec, "hsv1"); hsv1 && !hsv1->empty()) {
        props.set("41", "1");
        props.set("43", *hsv1);
    }
    if (auto hsv2 = getJsonString(spec, "hsv2"); hsv2 && !hsv2->empty()) {
        props.set("42", "1");
        props.set("44", *hsv2);
    }

    // Common boolean flags
    auto setFlag = [&](std::string_view field, char const* key) {
        if (auto b = getJsonBool(spec, field); b && *b) props.set(key, "1");
    };
    setFlag("touch_triggered", "11");
    setFlag("spawn_triggered", "62");
    setFlag("dont_fade", "64");
    setFlag("dont_enter", "67");
    setFlag("multi_trigger", "87");
    setFlag("no_glow", "96");
    setFlag("high_detail", "103");
    setFlag("no_effects", "116");
    setFlag("no_touch", "121");
    setFlag("passable", "134");
    setFlag("hide", "135");
    setFlag("non_stick_x", "136");
    setFlag("ice_block", "137");
    setFlag("grip_slope", "193");
    setFlag("non_stick_y", "289");
    setFlag("scale_stick", "356");
    setFlag("no_audio_scale", "372");
    setFlag("no_particles", "507");

    if (auto ord = getJsonInt(spec, "ord"); ord && *ord > 0) props.set("115", std::to_string(*ord));
    if (auto ch = getJsonInt(spec, "channel"); ch && *ch > 0) props.set("170", std::to_string(*ch));
    if (auto cid = getJsonInt(spec, "control_id"); cid && *cid > 0) props.set("534", std::to_string(*cid));

    // Raw property overrides escape hatch
    if (spec.contains("props") && spec["props"].isObject()) {
        for (auto const& [k, v] : spec["props"]) {
            if (auto s = v.asString()) {
                props.set(k, s.unwrap());
            } else if (auto b = v.asBool()) {
                props.set(k, b.unwrap() ? "1" : "0");
            } else if (auto i = v.asInt()) {
                props.set(k, std::to_string(i.unwrap()));
            } else if (auto d = v.asDouble()) {
                props.set(k, formatNumber(d.unwrap()));
            }
        }
    }

    return props.serialize();
}

std::optional<std::string> GDObjectCodec::encodeTriggerJson(
    std::string_view triggerType,
    matjson::Value const& spec,
    std::string& errorOut
) {
    auto objIdOpt = triggerNameToObjectId(triggerType);
    if (!objIdOpt) {
        errorOut = fmt::format("Unknown trigger type '{}'", triggerType);
        return std::nullopt;
    }

    matjson::Value objSpec = spec.isObject() ? spec : matjson::makeObject({});
    objSpec["id"] = *objIdOpt;

    matjson::Value propsObj = (objSpec.contains("props") && objSpec["props"].isObject())
        ? objSpec["props"]
        : matjson::makeObject({});

    auto setPropIfAbsent = [&](std::string const& key, std::string const& val) {
        if (!propsObj.contains(key)) {
            propsObj[key] = val;
        }
    };

    // Common trigger fields
    if (auto dur = getJsonNumber(objSpec, "duration")) {
        setPropIfAbsent("10", formatNumber(*dur));
    }
    if (auto tg = getJsonInt(objSpec, "target_group")) {
        setPropIfAbsent("51", std::to_string(*tg));
    }
    if (objSpec.contains("easing")) {
        if (auto ei = getJsonInt(objSpec, "easing")) {
            setPropIfAbsent("30", std::to_string(*ei));
        } else if (auto es = getJsonString(objSpec, "easing")) {
            if (auto resolved = easingNameToId(*es)) {
                setPropIfAbsent("30", std::to_string(*resolved));
            }
        }
    }
    if (auto er = getJsonNumber(objSpec, "easing_rate")) {
        setPropIfAbsent("85", formatNumber(*er));
    }

    std::string low = toLowerSimple(triggerType);
    int oid = *objIdOpt;

    if (oid == 901 || low == "move") {
        if (auto dx = getJsonNumber(objSpec, "dx")) setPropIfAbsent("28", formatNumber(*dx));
        if (auto dy = getJsonNumber(objSpec, "dy")) setPropIfAbsent("29", formatNumber(*dy));
        if (auto lx = getJsonBool(objSpec, "lock_x"); lx && *lx) setPropIfAbsent("58", "1");
        if (auto ly = getJsonBool(objSpec, "lock_y"); ly && *ly) setPropIfAbsent("59", "1");
        if (auto lcx = getJsonBool(objSpec, "lock_camera_x"); lcx && *lcx) setPropIfAbsent("141", "1");
        if (auto lcy = getJsonBool(objSpec, "lock_camera_y"); lcy && *lcy) setPropIfAbsent("142", "1");
        if (auto follow = getJsonInt(objSpec, "target_pos_group")) {
            setPropIfAbsent("71", std::to_string(*follow));
            setPropIfAbsent("100", "1");
        }
        if (auto smallStep = getJsonBool(objSpec, "small_step"); smallStep && *smallStep) setPropIfAbsent("393", "1");
    } else if (oid == 899 || low == "color") {
        if (auto ch = getJsonInt(objSpec, "target_channel")) setPropIfAbsent("23", std::to_string(*ch));
        if (auto r = getJsonInt(objSpec, "r")) setPropIfAbsent("7", std::to_string(std::clamp(*r, 0, 255)));
        if (auto g = getJsonInt(objSpec, "g")) setPropIfAbsent("8", std::to_string(std::clamp(*g, 0, 255)));
        if (auto b = getJsonInt(objSpec, "b")) setPropIfAbsent("9", std::to_string(std::clamp(*b, 0, 255)));
        if (auto op = getJsonNumber(objSpec, "opacity")) setPropIfAbsent("35", formatNumber(std::clamp(*op, 0.0, 1.0)));
        if (auto bl = getJsonBool(objSpec, "blending"); bl && *bl) setPropIfAbsent("17", "1");
        if (auto copyId = getJsonInt(objSpec, "copy_color_id")) setPropIfAbsent("50", std::to_string(*copyId));
        if (auto copyOp = getJsonBool(objSpec, "copy_opacity"); copyOp && *copyOp) setPropIfAbsent("60", "1");
    } else if (oid == 1006 || low == "pulse") {
        if (auto r = getJsonInt(objSpec, "r")) setPropIfAbsent("7", std::to_string(std::clamp(*r, 0, 255)));
        if (auto g = getJsonInt(objSpec, "g")) setPropIfAbsent("8", std::to_string(std::clamp(*g, 0, 255)));
        if (auto b = getJsonInt(objSpec, "b")) setPropIfAbsent("9", std::to_string(std::clamp(*b, 0, 255)));
        if (auto fi = getJsonNumber(objSpec, "fade_in")) setPropIfAbsent("45", formatNumber(*fi));
        if (auto ho = getJsonNumber(objSpec, "hold")) setPropIfAbsent("46", formatNumber(*ho));
        if (auto fo = getJsonNumber(objSpec, "fade_out")) setPropIfAbsent("47", formatNumber(*fo));
        if (auto pm = getJsonInt(objSpec, "pulse_mode")) setPropIfAbsent("48", std::to_string(*pm));
        if (auto hsv = getJsonString(objSpec, "hsv")) setPropIfAbsent("49", *hsv);
        if (auto tt = getJsonInt(objSpec, "target_type")) {
            setPropIfAbsent("52", std::to_string(*tt));
        } else if (objSpec.contains("target_group")) {
            setPropIfAbsent("52", "1");
        } else if (auto ch = getJsonInt(objSpec, "target_channel")) {
            setPropIfAbsent("51", std::to_string(*ch));
            setPropIfAbsent("52", "0");
        }
        if (auto ex = getJsonBool(objSpec, "exclusive"); ex && *ex) setPropIfAbsent("86", "1");
        if (auto mo = getJsonBool(objSpec, "main_only"); mo && *mo) setPropIfAbsent("65", "1");
        if (auto doOnly = getJsonBool(objSpec, "detail_only"); doOnly && *doOnly) setPropIfAbsent("66", "1");
    } else if (oid == 1007 || low == "alpha") {
        if (auto op = getJsonNumber(objSpec, "opacity")) {
            setPropIfAbsent("35", formatNumber(std::clamp(*op, 0.0, 1.0)));
        }
    } else if (oid == 1049 || low == "toggle") {
        if (auto act = getJsonBool(objSpec, "activate")) {
            setPropIfAbsent("56", *act ? "1" : "0");
        }
    } else if (oid == 1268 || low == "spawn") {
        if (auto delay = getJsonNumber(objSpec, "delay")) setPropIfAbsent("63", formatNumber(*delay));
        if (auto dvar = getJsonNumber(objSpec, "delay_variance")) setPropIfAbsent("556", formatNumber(*dvar));
        if (auto ord = getJsonBool(objSpec, "spawn_ordered"); ord && *ord) setPropIfAbsent("441", "1");
        if (auto prev = getJsonBool(objSpec, "preview_disable"); prev && *prev) setPropIfAbsent("102", "1");
        if (auto remap = getJsonString(objSpec, "remap")) setPropIfAbsent("442", *remap);
    } else if (oid == 1346 || low == "rotate") {
        if (auto cg = getJsonInt(objSpec, "center_group")) setPropIfAbsent("71", std::to_string(*cg));
        if (auto deg = getJsonNumber(objSpec, "degrees")) setPropIfAbsent("68", formatNumber(*deg));
        if (auto t360 = getJsonInt(objSpec, "times_360")) setPropIfAbsent("69", std::to_string(*t360));
        if (auto lr = getJsonBool(objSpec, "lock_rotation"); lr && *lr) setPropIfAbsent("70", "1");
    } else if (oid == 2067 || low == "scale") {
        if (auto cg = getJsonInt(objSpec, "center_group")) setPropIfAbsent("71", std::to_string(*cg));
        if (auto sx = getJsonNumber(objSpec, "scale_x")) setPropIfAbsent("150", formatNumber(*sx));
        if (auto sy = getJsonNumber(objSpec, "scale_y")) setPropIfAbsent("151", formatNumber(*sy));
        if (auto s = getJsonNumber(objSpec, "scale")) {
            setPropIfAbsent("150", formatNumber(*s));
            setPropIfAbsent("151", formatNumber(*s));
        }
        if (auto rel = getJsonBool(objSpec, "relative_scale"); rel && *rel) setPropIfAbsent("153", "1");
    } else if (oid == 1347 || low == "follow") {
        if (auto fg = getJsonInt(objSpec, "follow_group")) setPropIfAbsent("71", std::to_string(*fg));
        if (auto xm = getJsonNumber(objSpec, "x_mod")) setPropIfAbsent("72", formatNumber(*xm));
        if (auto ym = getJsonNumber(objSpec, "y_mod")) setPropIfAbsent("73", formatNumber(*ym));
    } else if (oid == 1520 || low == "shake") {
        if (auto st = getJsonNumber(objSpec, "strength")) setPropIfAbsent("75", formatNumber(*st));
        if (auto iv = getJsonNumber(objSpec, "interval")) setPropIfAbsent("84", formatNumber(*iv));
    } else if (oid == 1817 || low == "pickup") {
        if (auto iid = getJsonInt(objSpec, "item_id")) setPropIfAbsent("80", std::to_string(*iid));
        if (auto cnt = getJsonInt(objSpec, "count")) setPropIfAbsent("77", std::to_string(*cnt));
        if (auto ov = getJsonBool(objSpec, "override"); ov && *ov) setPropIfAbsent("139", "1");
    } else if (oid == 1811 || oid == 1611 || low == "instant_count" || low == "count") {
        if (auto iid = getJsonInt(objSpec, "item_id")) setPropIfAbsent("80", std::to_string(*iid));
        if (auto cnt = getJsonInt(objSpec, "count")) setPropIfAbsent("77", std::to_string(*cnt));
        if (auto cmp = getJsonInt(objSpec, "comparison")) setPropIfAbsent("88", std::to_string(*cmp));
        if (auto act = getJsonBool(objSpec, "activate")) setPropIfAbsent("56", *act ? "1" : "0");
    } else if (oid == 1912 || low == "random") {
        if (auto ga = getJsonInt(objSpec, "group_a")) setPropIfAbsent("51", std::to_string(*ga));
        if (auto gb = getJsonInt(objSpec, "group_b")) setPropIfAbsent("71", std::to_string(*gb));
        if (auto ch = getJsonNumber(objSpec, "chance")) setPropIfAbsent("10", formatNumber(*ch));
    } else if (oid == 1913 || low == "camera_zoom") {
        if (auto z = getJsonNumber(objSpec, "zoom")) setPropIfAbsent("371", formatNumber(*z));
    } else if (oid == 1914 || low == "camera_static") {
        if (auto ex = getJsonBool(objSpec, "exit_static"); ex && *ex) setPropIfAbsent("110", "1");
        if (auto exi = getJsonBool(objSpec, "exit_instant"); exi && *exi) setPropIfAbsent("465", "1");
    } else if (oid == 1916 || low == "camera_offset") {
        if (auto dx = getJsonNumber(objSpec, "dx")) setPropIfAbsent("28", formatNumber(*dx));
        if (auto dy = getJsonNumber(objSpec, "dy")) setPropIfAbsent("29", formatNumber(*dy));
    } else if (oid == 2015 || low == "camera_rotate") {
        if (auto deg = getJsonNumber(objSpec, "degrees")) setPropIfAbsent("68", formatNumber(*deg));
    } else if (oid == 3608 || low == "timewarp") {
        if (auto tm = getJsonNumber(objSpec, "time_mod")) setPropIfAbsent("120", formatNumber(*tm));
    }

    objSpec["props"] = propsObj;
    return encodeObjectJson(objSpec, errorOut);
}

matjson::Value GDObjectCodec::decodeObjectStringToJson(std::string_view objStr, bool includeRawProps) {
    auto props = parseObjectString(objStr);
    matjson::Value out = matjson::makeObject({});

    if (auto id = parseInt(props.get("1"))) out["id"] = *id;
    if (auto x = parseDouble(props.get("2"))) out["x"] = *x;
    if (auto y = parseDouble(props.get("3"))) out["y"] = *y;
    if (props.get("4") == "1") out["flip_x"] = true;
    if (props.get("5") == "1") out["flip_y"] = true;
    if (auto rot = parseDouble(props.get("6"))) out["rot"] = *rot;

    double sx = parseDouble(props.get("128")).value_or(parseDouble(props.get("32")).value_or(1.0));
    double sy = parseDouble(props.get("129")).value_or(parseDouble(props.get("32")).value_or(1.0));
    out["scale_x"] = sx;
    out["scale_y"] = sy;

    if (auto l1 = parseInt(props.get("20"))) out["layer"] = *l1;
    if (auto l2 = parseInt(props.get("61"))) out["layer2"] = *l2;
    if (auto c1 = parseInt(props.get("21"))) out["color1"] = *c1;
    if (auto c2 = parseInt(props.get("22"))) out["color2"] = *c2;
    if (auto zl = parseInt(props.get("24"))) {
        out["z_layer"] = *zl;
        out["z_layer_name"] = zLayerIdToName(*zl);
    }
    if (auto zo = parseInt(props.get("25"))) out["z_order"] = *zo;

    auto groups = extractObjectGroups(props);
    if (!groups.empty()) {
        std::vector<matjson::Value> gArr;
        for (int g : groups) gArr.push_back(g);
        out["groups"] = std::move(gArr);
    }

    if (props.has("31")) {
        if (auto dec = base64Decode(props.get("31"))) {
            out["text"] = *dec;
        }
    }

    if (includeRawProps) {
        matjson::Value rawProps = matjson::makeObject({});
        for (auto const& [k, v] : props.ordered) {
            rawProps[k] = v;
        }
        out["props"] = std::move(rawProps);
    }

    return out;
}

std::string GDObjectCodec::transformAndRemapObject(
    std::string_view objStr,
    TransformRemapOptions const& opts
) {
    auto props = parseObjectString(objStr);
    if (!props.has("1")) return std::string(objStr);

    double x = parseDouble(props.get("2")).value_or(0.0);
    double y = parseDouble(props.get("3")).value_or(0.0);
    double rot = parseDouble(props.get("6")).value_or(0.0);
    bool fx = (props.get("4") == "1");
    bool fy = (props.get("5") == "1");

    double sx = parseDouble(props.get("128")).value_or(parseDouble(props.get("32")).value_or(1.0));
    double sy = parseDouble(props.get("129")).value_or(parseDouble(props.get("32")).value_or(1.0));

    // Transform position around pivot: scale -> flip -> rotate (CW) -> translate
    double lx = (x - opts.pivotX) * opts.scaleX * (opts.flipX ? -1.0 : 1.0);
    double ly = (y - opts.pivotY) * opts.scaleY * (opts.flipY ? -1.0 : 1.0);

    if (std::abs(opts.rotateDeg) > 1e-6) {
        // GD rotation is clockwise, so mathematical angle is -rotateDeg
        double rad = -opts.rotateDeg * (std::numbers::pi / 180.0);
        double cs = std::cos(rad);
        double sn = std::sin(rad);
        double rx = lx * cs - ly * sn;
        double ry = lx * sn + ly * cs;
        lx = rx;
        ly = ry;
        rot += opts.rotateDeg;
    }

    if (opts.flipX) {
        fx = !fx;
        rot = -rot;
    }
    if (opts.flipY) {
        fy = !fy;
        rot = -rot;
    }

    // Normalize rotation to (-180, 180]
    while (rot > 180.0) rot -= 360.0;
    while (rot <= -180.0) rot += 360.0;

    props.set("2", formatNumber(opts.pivotX + lx + opts.offsetX));
    props.set("3", formatNumber(opts.pivotY + ly + opts.offsetY));

    if (fx) props.set("4", "1"); else props.erase("4");
    if (fy) props.set("5", "1"); else props.erase("5");
    if (std::abs(rot) > 1e-5) props.set("6", formatNumber(rot)); else props.erase("6");

    double newSx = sx * opts.scaleX;
    double newSy = sy * opts.scaleY;
    if (std::abs(newSx - newSy) < 1e-5) {
        props.erase("128");
        props.erase("129");
        if (std::abs(newSx - 1.0) > 1e-5) props.set("32", formatNumber(newSx));
        else props.erase("32");
    } else {
        props.erase("32");
        props.set("128", formatNumber(newSx));
        props.set("129", formatNumber(newSy));
    }

    // Group remapping (object groups key 57, parent groups 274, trigger target group keys)
    bool remapGroups = (opts.groupOffset != 0 || !opts.explicitGroupMap.empty() || opts.addGroup.has_value());
    if (remapGroups) {
        auto groups = parseDotIntList(props.get("57"));
        for (int& g : groups) {
            g = remapId(g, opts.groupOffset, opts.explicitGroupMap, 9999);
        }
        if (opts.addGroup && *opts.addGroup > 0) {
            if (std::find(groups.begin(), groups.end(), *opts.addGroup) == groups.end() && groups.size() < 10) {
                groups.push_back(*opts.addGroup);
            }
        }
        if (!groups.empty()) {
            props.set("57", formatDotIntList(groups));
        }

        if (props.has("274")) {
            auto pgroups = parseDotIntList(props.get("274"));
            for (int& g : pgroups) g = remapId(g, opts.groupOffset, opts.explicitGroupMap, 9999);
            if (!pgroups.empty()) props.set("274", formatDotIntList(pgroups));
        }

        // Remap trigger target group IDs (key 51 unless pulse targeting color channel 52==0, plus key 71 center/secondary group)
        int objId = parseInt(props.get("1")).value_or(0);
        bool isPulseColorChannel = (objId == 1006 && props.get("52", "0") == "0");
        if (props.has("51") && !isPulseColorChannel) {
            if (auto g = parseInt(props.get("51"))) {
                props.set("51", std::to_string(remapId(*g, opts.groupOffset, opts.explicitGroupMap, 9999)));
            }
        }
        if (props.has("71")) {
            if (auto g = parseInt(props.get("71"))) {
                props.set("71", std::to_string(remapId(*g, opts.groupOffset, opts.explicitGroupMap, 9999)));
            }
        }
    }

    // Color channel remapping (keys 21, 22, 23, and pulse color channel key 51 when 52==0)
    if (opts.colorOffset != 0 || !opts.explicitColorMap.empty()) {
        for (char const* ckey : {"21", "22", "23", "50"}) {
            if (props.has(ckey)) {
                if (auto c = parseInt(props.get(ckey))) {
                    props.set(ckey, std::to_string(remapId(*c, opts.colorOffset, opts.explicitColorMap, 999)));
                }
            }
        }
        int objId = parseInt(props.get("1")).value_or(0);
        if (objId == 1006 && props.get("52", "0") == "0" && props.has("51")) {
            if (auto c = parseInt(props.get("51"))) {
                props.set("51", std::to_string(remapId(*c, opts.colorOffset, opts.explicitColorMap, 999)));
            }
        }
    }

    if (opts.overrideLayer) {
        props.set("20", std::to_string(*opts.overrideLayer));
    }

    return props.serialize();
}

std::vector<int> GDObjectCodec::extractObjectGroups(GDObjectPropMap const& props) {
    return parseDotIntList(props.get("57"));
}

std::vector<int> GDObjectCodec::extractTriggerTargetGroups(GDObjectPropMap const& props) {
    std::vector<int> out;
    int objId = parseInt(props.get("1")).value_or(0);
    bool isPulseColorChannel = (objId == 1006 && props.get("52", "0") == "0");
    if (!isPulseColorChannel && props.has("51")) {
        if (auto g = parseInt(props.get("51")); g && *g > 0) out.push_back(*g);
    }
    if (props.has("71")) {
        if (auto g = parseInt(props.get("71")); g && *g > 0) {
            if (std::find(out.begin(), out.end(), *g) == out.end()) out.push_back(*g);
        }
    }
    return out;
}

std::vector<int> GDObjectCodec::extractColorChannels(GDObjectPropMap const& props) {
    std::vector<int> out;
    auto pushUnique = [&](int v) {
        if (v > 0 && std::find(out.begin(), out.end(), v) == out.end()) out.push_back(v);
    };
    for (char const* key : {"21", "22", "23"}) {
        if (props.has(key)) {
            if (auto v = parseInt(props.get(key))) pushUnique(*v);
        }
    }
    int objId = parseInt(props.get("1")).value_or(0);
    if (objId == 1006 && props.get("52", "0") == "0" && props.has("51")) {
        if (auto v = parseInt(props.get("51"))) pushUnique(*v);
    }
    return out;
}

} // namespace editor_mcp
