#include "core/comparison_config.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <initializer_list>
#include <sstream>
#include <string>
#include <string_view>

namespace idiff {
namespace {

using nlohmann::json;

// Case-insensitive lookup of the first key in `candidates` that exists
// on `obj`.  Returns nullptr if none match.  Case-insensitive so we
// tolerate snake_case vs. camelCase vs. PascalCase without a separate
// entry per spelling.
template<class Json>
Json* find_first_key(Json& obj,
                     std::initializer_list<std::string_view> candidates,
                     std::string* key = nullptr) {
    if (!obj.is_object()) return nullptr;
    auto lower = [](std::string s) {
        for (auto& c : s) {
            c = static_cast<char>(std::tolower(
                static_cast<unsigned char>(c)));
        }
        return s;
    };
    for (auto cand : candidates) {
        std::string needle = lower(std::string(cand));
        for (auto it = obj.begin(); it != obj.end(); ++it) {
            if (lower(it.key()) == needle) {
                if (key) *key = it.key();
                return &it.value();
            }
        }
    }
    return nullptr;
}

// Coerce any scalar-ish JSON node to a string.  Numbers and booleans
// get a sensible text representation; arrays / objects return empty so
// we don't accidentally stringify an entire sub-document into a label.
std::string to_string_flex(const json& v) {
    if (v.is_null()) return {};
    if (v.is_string()) return v.get<std::string>();
    if (v.is_number_integer()) return std::to_string(v.get<long long>());
    if (v.is_number_unsigned()) return std::to_string(v.get<unsigned long long>());
    if (v.is_number_float()) {
        std::ostringstream os;
        os << v.get<double>();
        return os.str();
    }
    if (v.is_boolean()) return v.get<bool>() ? "true" : "false";
    return {};
}

constexpr const char* colors[] = {"rose", "ochre", "teal", "blue", "violet"};

ImageTags read_tags(const json& node) {
    ImageTags tags;
    if (auto* values = find_first_key(node, {"colors"}); values && values->is_array()) {
        for (const auto& value : *values)
            for (std::size_t i = 0; i < tags.colors.size(); ++i)
                if (value == colors[i]) tags.colors.set(i);
    }
    if (auto* values = find_first_key(node, {"numbers"}); values && values->is_array()) {
        for (const auto& value : *values)
            if (value.is_number_integer() && value >= 1 && value <= 9)
                tags.numbers.set(value.get<int>() - 1);
    }
    if (auto* values = find_first_key(node, {"labels"}); values && values->is_array()) {
        for (const auto& value : *values)
            if (value.is_string()) tags.add_label(value.get<std::string>());
    }
    return tags;
}

// A legacy file can already use "tags" for unrelated scalar or array data.
std::string tag_key(const json& item) {
    std::string key = "tags";
    const auto* tags = find_first_key(item, {"tags"}, &key);
    return tags && !tags->is_object() ? "idiffTags" : key;
}

void write_tags(json& item, const ImageTags& tags, const std::string& key) {
    const auto old = item.contains(key) ? read_tags(item.at(key)) : ImageTags{};
    auto update = [&](const char* name, const json& values) {
        auto& object = item[key];
        std::string field = name;
        find_first_key(object, {name}, &field);
        if (values.empty()) object.erase(field);
        else object[field] = values;
        if (object.empty()) item.erase(key);
    };
    if (old.colors != tags.colors) {
        std::vector<std::string> names;
        for (std::size_t i = 0; i < tags.colors.size(); ++i)
            if (tags.colors[i]) names.push_back(colors[i]);
        update("colors", names);
    }
    if (old.numbers != tags.numbers) {
        std::vector<int> numbers;
        for (std::size_t i = 0; i < tags.numbers.size(); ++i)
            if (tags.numbers[i]) numbers.push_back(static_cast<int>(i + 1));
        update("numbers", numbers);
    }
    if (old.labels != tags.labels) update("labels", tags.labels);
}

template<class Json>
Json* item_list(Json& node) {
    if (node.is_array()) return &node;
    return find_first_key(node, {"images", "items", "pictures", "files", "urls", "assets", "photos"});
}

// Extract a (url, title, description) triple from a JSON node that is
// expected to describe one image.  Returns false when no URL could be
// found -- callers use that to silently skip malformed entries rather
// than aborting the whole load.
bool read_item(const json& node, ComparisonItem& out) {
    if (node.is_string()) {
        out.url = node.get<std::string>();
        return !out.url.empty();
    }
    if (!node.is_object()) return false;

    const json* url_node =
        find_first_key(node, {"url", "src", "href", "link", "path", "image"});
    if (!url_node) return false;
    out.url = to_string_flex(*url_node);
    if (out.url.empty()) return false;

    const auto key = tag_key(node);
    if (node.contains(key)) out.tags = read_tags(node.at(key));
    if (const json* t = find_first_key(node,
            {"title", "name", "label", "caption", "tag"})) {
        out.title = to_string_flex(*t);
    }
    if (const json* d = find_first_key(node,
            {"description", "desc", "detail", "note", "comment"})) {
        out.description = to_string_flex(*d);
    }
    return true;
}

// Read a single group.  `node` may be an object (with an explicit
// items list) or an array (treated as an items list directly).  Groups
// that end up with zero items are dropped by the caller so the UI does
// not display empty rows.
bool read_group(const json& node, ComparisonGroup& out) {
    if (const json* n = find_first_key(node, {"name", "title", "label", "id"})) {
        out.name = to_string_flex(*n);
    }
    if (const json* d = find_first_key(node,
            {"description", "desc", "detail", "note"})) {
        out.description = to_string_flex(*d);
    }

    const json* items = item_list(node);
    if (items && items->is_array()) {
        for (std::size_t i = 0; i < items->size(); ++i) {
            ComparisonItem ci;
            ci.source_index = i;
            if (read_item(items->at(i), ci)) out.items.push_back(std::move(ci));
        }
    } else if (node.is_object()) {
        // No dedicated items field.  As a last resort, scan the object
        // for any string value that looks like a URL -- this rescues
        // hand-written configs like { "orig": "http://...", "srA": "..." }.
        for (auto it = node.begin(); it != node.end(); ++it) {
            if (!it.value().is_string()) continue;
            const std::string& v = it.value().get_ref<const std::string&>();
            if (v.rfind("http://", 0) == 0 ||
                v.rfind("https://", 0) == 0 ||
                v.rfind("file://", 0) == 0) {
                ComparisonItem ci;
                ci.url = v;
                ci.title = it.key();
                if (node.contains("idiffTagsByKey") && node.at("idiffTagsByKey").contains(ci.title))
                    ci.tags = read_tags(node.at("idiffTagsByKey").at(ci.title));
                out.items.push_back(std::move(ci));
            }
        }
    }
    return !out.items.empty();
}

void read_groups(const json& groups, const std::string& prefix, ComparisonConfig& cfg) {
    for (std::size_t i = 0; i < groups.size(); ++i) {
        ComparisonGroup group;
        group.json_pointer = prefix + "/" + std::to_string(i);
        if (read_group(groups.at(i), group)) cfg.groups.push_back(std::move(group));
    }
}

} // namespace

ComparisonConfig load_comparison_config(const std::string& path) {
    ComparisonConfig cfg;
    cfg.source_path = path;

    std::ifstream in(path);
    if (!in.is_open()) {
        cfg.error = "cannot open config file: " + path;
        return cfg;
    }

    json doc;
    try {
        cfg.original_json.assign(std::istreambuf_iterator<char>(in),
                                 std::istreambuf_iterator<char>());
        doc = json::parse(cfg.original_json);
    } catch (const json::parse_error& ex) {
        cfg.error = std::string("JSON parse error: ") + ex.what();
        return cfg;
    } catch (const std::exception& ex) {
        cfg.error = std::string("JSON read error: ") + ex.what();
        return cfg;
    }

    if (doc.is_array()) {
        if (std::any_of(doc.begin(), doc.end(), [](const json& e) { return item_list(e) != nullptr; })) {
            read_groups(doc, "", cfg);
        } else {
            ComparisonGroup group;
            if (read_group(doc, group)) cfg.groups.push_back(std::move(group));
        }
    } else if (doc.is_object()) {
        // Look for a groups-like field first.
        std::string key;
        const json* groups = find_first_key(doc, {
            "comparisonGroups", "comparison_groups", "groups", "cases",
            "sets", "collections"}, &key);
        if (groups && groups->is_array()) {
            read_groups(*groups, "/" + key, cfg);
        } else {
            // No explicit groups -- treat the top-level object as one
            // flat group (common case for ad-hoc configs).
            ComparisonGroup cg;
            if (read_group(doc, cg)) cfg.groups.push_back(std::move(cg));
        }
    } else {
        cfg.error = "unsupported JSON top-level type (expected object or array)";
        return cfg;
    }

    // Auto-name any groups that didn't carry an explicit label so the
    // UI can present them unambiguously.
    int unnamed = 0;
    for (std::size_t i = 0; i < cfg.groups.size(); ++i) {
        if (cfg.groups[i].name.empty()) {
            cfg.groups[i].name = "Group " + std::to_string(++unnamed);
        }
    }

    if (cfg.groups.empty()) {
        cfg.error = "no image groups found in " + path;
    }
    return cfg;
}

std::string save_comparison_config(ComparisonConfig& config, const std::string& path) {
    namespace fs = std::filesystem;
    if (config.groups.empty() || path.empty()) return "No comparison configuration or destination";
    try {
        auto doc = json::parse(config.original_json);
        for (const auto& group : config.groups) {
            auto& node = doc.at(json::json_pointer(group.json_pointer));
            auto* items = item_list(node);
            for (const auto& item : group.items) {
                if (items && items->is_array()) {
                    auto& image = items->at(item.source_index);
                    if (image.is_string()) {
                        if (item.tags.empty()) continue;
                        image = json{{"url", item.url}};
                    }
                    write_tags(image, item.tags, tag_key(image));
                } else {
                    // Legacy URL maps have no per-image object to extend.
                    const char* key = "idiffTagsByKey";
                    if (!node.contains(key) && item.tags.empty()) continue;
                    auto& map = node[key];
                    write_tags(map, item.tags, item.title);
                    if (map.empty()) node.erase(key);
                }
            }
        }

        // Stage beside the destination so rename never crosses filesystems.
        const auto text = doc.dump(2) + "\n";
        const fs::path target(path);
        const fs::path staging(path + ".idiff-tmp");
        if (!fs::create_directory(staging)) return "Temporary save directory already exists";
        const auto temp = staging / "config.json";
        std::error_code ec;
        std::ofstream out(temp, std::ios::binary);
        out << text;
        out.close();
        if (out) fs::rename(temp, target, ec);
        std::error_code ignored;
        fs::remove(temp, ignored);
        fs::remove(staging, ignored);
        if (!out) return "Cannot write " + path;
        if (ec) return "Cannot replace " + path + ": " + ec.message();
        config.source_path = path;
        return {};
    } catch (const std::exception& ex) {
        return ex.what();
    }
}

} // namespace idiff
