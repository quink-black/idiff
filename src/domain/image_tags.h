#ifndef IDIFF_DOMAIN_IMAGE_TAGS_H
#define IDIFF_DOMAIN_IMAGE_TAGS_H

#include <bitset>
#include <set>
#include <string>

namespace idiff {

enum class TagCategory { Numeric, Colors, Texts, All };

struct ImageTags {
    std::bitset<5> colors;
    std::bitset<9> numbers;
    std::set<std::string> labels;

    bool empty() const {
        return colors.none() && numbers.none() && labels.empty();
    }

    bool clear(TagCategory category) {
        bool changed = false;
        if (category == TagCategory::Numeric || category == TagCategory::All) {
            changed |= numbers.any();
            numbers.reset();
        }
        if (category == TagCategory::Colors || category == TagCategory::All) {
            changed |= colors.any();
            colors.reset();
        }
        if (category == TagCategory::Texts || category == TagCategory::All) {
            changed |= !labels.empty();
            labels.clear();
        }
        return changed;
    }

    void add_label(const std::string& value) {
        const auto start = value.find_first_not_of(" \t\r\n");
        if (start == std::string::npos) return;
        const auto end = value.find_last_not_of(" \t\r\n");
        labels.insert(value.substr(start, end - start + 1));
    }

    bool matches(const ImageTags& filter) const {
        if (filter.empty() || (colors & filter.colors).any() ||
            (numbers & filter.numbers).any()) return true;
        for (const auto& label : filter.labels) {
            if (labels.count(label)) return true;
        }
        return false;
    }
};

} // namespace idiff

#endif // IDIFF_DOMAIN_IMAGE_TAGS_H
