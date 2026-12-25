#pragma once

#include <array>
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "cista/hash.h"

#include "adr/categories.h"

namespace adr {

struct osm_tags {
  static constexpr auto const kLangPrefixes = std::array<std::string_view, 4U>{
      "name:", "short_name:", "alt_name:", "official_name:"};

  template <typename Tags>
    requires(!std::is_same_v<std::remove_cvref_t<Tags>, osm_tags>)
  explicit osm_tags(Tags&& tags) {
    for (auto const& [k, v] : tags) {
      auto const key = std::string_view{k};
      auto const value = std::string_view{v};
      switch (cista::hash(key)) {
        case cista::hash("name"): name_ = value; break;
        case cista::hash("old_name"): old_name_ = value; break;
        case cista::hash("alt_name"): alt_name_ = value; break;
        case cista::hash("short_name"): short_name_ = value; break;
        case cista::hash("official_name"): official_name_ = value; break;
        case cista::hash("addr:housenumber"): house_number_ = value; break;
        case cista::hash("addr:street"): addr_street_ = value; break;
        case cista::hash("addr:place"): addr_place_ = value; break;
        case cista::hash("population"): population_ = value; break;
        case cista::hash("postal_code"): postal_code_ = value; break;
        case cista::hash("timezone"): timezone_ = value; break;
        case cista::hash("admin_level"): admin_level_ = value; break;
        case cista::hash("boundary"): boundary_ = value; break;
        case cista::hash("ISO3166-1"): iso3166_1_ = value; break;
        case cista::hash("highway"): highway_ = value; break;
        case cista::hash("public_transport"): public_transport_ = value; break;
        case cista::hash("electrified"): electrified_ = value; break;
        case cista::hash("railway"): railway_ = value; break;
        case cista::hash("waterway"): waterway_ = value; break;
        case cista::hash("tunnel"): tunnel_ = value; break;
        case cista::hash("traffic_sign"): traffic_sign_ = value; break;
        case cista::hash("information"): information_ = value; break;
        case cista::hash("amenity"): amenity_ = value; break;
        case cista::hash("natural"): natural_ = value; break;
        case cista::hash("leisure"): leisure_ = value; break;
        case cista::hash("access"): access_ = value; break;
        case cista::hash("power"): power_ = value; break;
        case cista::hash("substation"): substation_ = value; break;
        case cista::hash("emergency"): emergency_ = value; break;
        case cista::hash("building"): building_ = value; break;
        case cista::hash("type"): type_ = value; break;
        case cista::hash("area"): area_ = value; break;
        default:
          for (auto i = 0U; i != kLangPrefixes.size(); ++i) {
            if (key.starts_with(kLangPrefixes[i])) {
              lang_names_[i].emplace_back(key.substr(kLangPrefixes[i].size()),
                                          value);
              break;
            }
          }
      }
    }
    if (name_.has_value()) {
      category_ = amenity_tags{tags}.get_category();
    }
  }

  std::optional<std::string_view> name_;
  std::optional<std::string_view> old_name_;
  std::optional<std::string_view> alt_name_;
  std::optional<std::string_view> short_name_;
  std::optional<std::string_view> official_name_;
  std::optional<std::string_view> house_number_;
  std::optional<std::string_view> addr_street_;
  std::optional<std::string_view> addr_place_;
  std::optional<std::string_view> population_;
  std::optional<std::string_view> postal_code_;
  std::optional<std::string_view> timezone_;
  std::optional<std::string_view> admin_level_;
  std::optional<std::string_view> boundary_;
  std::optional<std::string_view> iso3166_1_;
  std::optional<std::string_view> highway_;
  std::optional<std::string_view> public_transport_;
  std::optional<std::string_view> electrified_;
  std::optional<std::string_view> railway_;
  std::optional<std::string_view> waterway_;
  std::optional<std::string_view> tunnel_;
  std::optional<std::string_view> traffic_sign_;
  std::optional<std::string_view> information_;
  std::optional<std::string_view> amenity_;
  std::optional<std::string_view> natural_;
  std::optional<std::string_view> leisure_;
  std::optional<std::string_view> access_;
  std::optional<std::string_view> power_;
  std::optional<std::string_view> substation_;
  std::optional<std::string_view> emergency_;
  std::optional<std::string_view> building_;
  std::optional<std::string_view> type_;
  std::optional<std::string_view> area_;
  std::array<std::vector<std::pair<std::string_view, std::string_view>>,
             kLangPrefixes.size()>
      lang_names_;
  amenity_category category_{};
};

}  // namespace adr
