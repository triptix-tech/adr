#include "adr/area_database.h"

#include <cassert>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include "utl/helpers/algorithm.h"

#include "geo/area_db.h"

#include "osm/assembler/assembler_types.h"

#include "adr/typeahead.h"

namespace fs = std::filesystem;
namespace v = std::ranges::views;

namespace adr {

struct area_database::impl {
  impl(fs::path p, cista::mmap::protection const mode)
      : storage_{std::move(p), mode} {
    if (mode == cista::mmap::protection::READ) {
      build_rtree();
    }
  }

  void lookup(typeahead const& t,
              coordinates const c,
              basic_string<area_idx_t>& rtree_results) const {
    lookup_->lookup(c.as_latlng(), rtree_results);
    utl::sort(rtree_results, [&](area_idx_t const a, area_idx_t const b) {
      return t.area_admin_level_[a] < t.area_admin_level_[b];
    });
  }

  void add_area(area_idx_t const area_idx, osm::polygon_area const& area) {
    auto outers = std::vector<std::span<osm::node_ref const>>{};
    auto inners = std::vector<std::vector<std::span<osm::node_ref const>>>{};
    for (auto const& ap : area.area_) {
      auto const outer = ap.get_outer();
      if (outer.empty()) {
        continue;
      }
      outers.push_back(outer);
      auto& outer_inners = inners.emplace_back();
      for (auto i = 0U; i + 1U < ap.offsets_.size(); ++i) {
        if (auto const inner = ap.get_inner_at(i); !inner.empty()) {
          outer_inners.push_back(inner);
        }
      }
    }

    auto const nodes_to_coordinates = [](osm::node_ref const& n) {
      return n.location();
    };
    auto const ring_to_coordinates = [&](std::span<osm::node_ref const> r) {
      return r | v::transform(nodes_to_coordinates);
    };

    [[maybe_unused]] auto const added =
        storage_.add_area(outers | v::transform(ring_to_coordinates),
                          inners | v::transform([&](auto const& rings) {
                            return rings | v::transform(ring_to_coordinates);
                          }));
    assert(added == area_idx);
  }

  void build_rtree() { lookup_.emplace(storage_); }

  bool is_within(coordinates const c, area_idx_t const area) const {
    return lookup_->is_within(c.as_latlng(), area);
  }

  geo::area_db_storage<area_idx_t> storage_;
  std::optional<geo::area_db_lookup<area_idx_t>> lookup_;
};

area_database::area_database(std::filesystem::path p,
                             cista::mmap::protection const mode)
    : impl_{std::make_unique<area_database::impl>(std::move(p), mode)} {}

area_database::area_database(area_database&&) = default;
area_database& area_database::operator=(adr::area_database&&) = default;

area_database::~area_database() = default;

void area_database::build_rtree() { impl_->build_rtree(); }

void area_database::lookup(typeahead const& t,
                           coordinates const c,
                           basic_string<area_idx_t>& rtree_results) const {
  impl_->lookup(t, c, rtree_results);
}

void area_database::add_area(area_idx_t const area_idx,
                             osm::polygon_area const& area) {
  impl_->add_area(area_idx, area);
}

bool area_database::is_within(coordinates const c, area_idx_t area) const {
  return impl_->is_within(c, area);
}

}  // namespace adr