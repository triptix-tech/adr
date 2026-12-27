#include "adr/area_database.h"

#include <cmath>
#include <algorithm>
#include <ranges>
#include <tuple>
#include <utility>

#include "cista/containers/nvec.h"

#include "utl/concat.h"
#include "utl/enumerate.h"
#include "utl/equal_ranges_linear.h"
#include "utl/erase_if.h"
#include "utl/helpers/algorithm.h"
#include "utl/parallel_for.h"
#include "utl/timer.h"
#include "utl/verify.h"

#include "geo/box.h"

#include "osm/assembler/assembler_types.h"

#include "rtree.h"

#include "tg.h"

#include "adr/typeahead.h"

namespace fs = std::filesystem;
namespace v = std::ranges::views;

namespace adr {

using inner_rings_t = mm_nvec<area_idx_t, coordinates, 3U>;
using outer_rings_t = mm_nvec<area_idx_t, coordinates, 2U>;

struct area_box {
  geo::box box_;
  area_idx_t area_;
};

tg_ring* convert_ring(std::vector<tg_point>& ring_tmp, auto&& osm_ring) {
  ring_tmp.clear();
  for (auto const& p : osm_ring) {
    ring_tmp.emplace_back(tg_point{p.lon(), p.lat()});
  }
  return tg_ring_new(ring_tmp.data(), static_cast<int>(ring_tmp.size()));
}

struct area_database::impl {
  impl(fs::path p, cista::mmap::protection const mode)
      : p_{std::move(p)},
        mode_{mode},
        rtree_{rtree_new()},
        outer_rings_{{mm_vec<std::uint64_t>{mm("outer_rings_idx_0.bin")},
                      mm_vec<std::uint64_t>{mm("outer_rings_idx_1.bin")}},
                     mm_vec<coordinates>{mm("outer_rings_data.bin")}},
        inner_rings_{{mm_vec<std::uint64_t>{mm("inner_rings_idx_0.bin")},
                      mm_vec<std::uint64_t>{mm("inner_rings_idx_1.bin")},
                      mm_vec<std::uint64_t>{mm("inner_rings_idx_2.bin")}},
                     mm_vec<coordinates>{mm("inner_rings_data.bin")}} {
    if (mode == cista::mmap::protection::READ) {
      struct tmp {
        std::vector<tg_point> ring_tmp_;
        std::vector<tg_ring*> inner_tmp_;
        std::vector<tg_poly*> polys_tmp_;
        basic_string<area_idx_t> areas_;
      };

      auto mutex = std::mutex{};

      idx_.resize(outer_rings_.size());
      boxes_.resize(outer_rings_.size());
      utl::parallel_for_run_threadlocal<tmp>(
          outer_rings_.size(), [&](tmp& tmp, std::size_t const i) {
            tmp.polys_tmp_.clear();

            auto const area_idx = area_idx_t{i};
            auto const& outer_rings = outer_rings_[area_idx];

            auto box = geo::box{};
            for (auto const [outer_idx, outer_ring] :
                 utl::enumerate(outer_rings)) {
              tmp.inner_tmp_.clear();
              for (auto const inner_ring : inner_rings_[area_idx][outer_idx]) {
                tmp.inner_tmp_.emplace_back(
                    convert_ring(tmp.ring_tmp_, inner_ring));
              }

              for (auto const& c : outer_ring) {
                box.extend(c);
              }

              auto const outer = convert_ring(tmp.ring_tmp_, outer_ring);
              auto const poly =
                  tg_poly_new(outer, tmp.inner_tmp_.data(),
                              static_cast<int>(tmp.inner_tmp_.size()));
              tg_ring_free(outer);
              tmp.polys_tmp_.emplace_back(poly);

              for (auto const& x : tmp.inner_tmp_) {
                tg_ring_free(x);
              }
            }

            idx_[i] = tg_geom_new_multipolygon(
                tmp.polys_tmp_.data(), static_cast<int>(tmp.polys_tmp_.size()));
            boxes_[i] = {.box_ = box, .area_ = area_idx};

            {
              auto const lock = std::scoped_lock{mutex};
              utl::concat(polys_to_free_, tmp.polys_tmp_);
            }
          });
      build_rtree();
    }
  }

  ~impl() {
    for (auto const& p : polys_to_free_) {
      tg_poly_free(p);
    }
    for (auto const& mp : idx_) {
      tg_geom_free(mp);
    }
    rtree_free(rtree_);
  }

  cista::mmap mm(char const* file) {
    return cista::mmap{(p_ / file).generic_string().c_str(), mode_};
  }

  void lookup(typeahead const& t,
              coordinates const c,
              basic_string<area_idx_t>& rtree_results) const {
    auto const min = c.as_latlng().lnglat();
    rtree_results.clear();
    rtree_search(
        rtree_, min.data(), nullptr,
        [](double const*, double const*, void const* item, void* udata) {
          auto const area = area_idx_t{static_cast<area_idx_t::value_t>(
              reinterpret_cast<std::intptr_t>(item))};
          auto const rtree_results_ptr =
              reinterpret_cast<basic_string<area_idx_t>*>(udata);
          rtree_results_ptr->push_back(area);
          return true;
        },
        &rtree_results);
    utl::erase_if(rtree_results,
                  [&](area_idx_t const a) { return !is_within(c, a); });
    utl::sort(rtree_results, [&](area_idx_t const a, area_idx_t const b) {
      return t.area_admin_level_[a] < t.area_admin_level_[b];
    });
  }

  void add_area(area_idx_t const area_idx, osm::polygon_area const& area) {
    polys_tmp_.clear();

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
      return coordinates::from_location(n.location());
    };
    auto const ring_to_coordinates = [&](std::span<osm::node_ref const> r) {
      return r | v::transform(nodes_to_coordinates);
    };

    assert(area_idx == outer_rings_.size());
    assert(area_idx == inner_rings_.size());
    outer_rings_.emplace_back(outers | v::transform(ring_to_coordinates));
    inner_rings_.emplace_back(inners | v::transform([&](auto const& rings) {
                                return rings |
                                       v::transform(ring_to_coordinates);
                              }));

    for (auto const [outer_idx, outer_ring] : utl::enumerate(outers)) {
      inner_tmp_.clear();
      for (auto const inner_ring : inners[outer_idx]) {
        inner_tmp_.emplace_back(
            convert_ring(ring_tmp_, ring_to_coordinates(inner_ring)));
      }
      auto const outer =
          convert_ring(ring_tmp_, ring_to_coordinates(outer_ring));
      polys_tmp_.emplace_back(tg_poly_new(outer, inner_tmp_.data(),
                                          static_cast<int>(inner_tmp_.size())));
      for (auto const r : inner_tmp_) {
        tg_ring_free(r);
      }
      tg_ring_free(outer);
    }

    idx_.emplace_back(tg_geom_new_multipolygon(
        polys_tmp_.data(), static_cast<int>(polys_tmp_.size())));
    for (auto const p : polys_tmp_) {
      tg_poly_free(p);
    }

    for (auto const outer : outers) {
      auto outer_env = geo::box{};
      for (auto const c : ring_to_coordinates(outer)) {
        outer_env.extend(c);
      }
      boxes_.push_back({.box_ = outer_env, .area_ = area_idx});
    }
  }

  void build_rtree() {
    std::ranges::sort(boxes_, {}, [](area_box const& b) {
      auto const& min = b.box_.min_;
      auto const& max = b.box_.max_;
      return std::tuple{
          std::ilogb((max.lat() - min.lat()) * (max.lng() - min.lng())),
          geo::morton_encode(
              {(min.lat() + max.lat()) / 2.0, (min.lng() + max.lng()) / 2.0}),
          b.area_};
    });
    for (auto const& b : boxes_) {
      auto const min_corner = b.box_.min_.lnglat();
      auto const max_corner = b.box_.max_.lnglat();
      rtree_insert(rtree_, min_corner.data(), max_corner.data(),
                   reinterpret_cast<void*>(
                       static_cast<std::uintptr_t>(to_idx(b.area_))));
    }
    boxes_ = {};
  }

  bool is_within(coordinates const c, area_idx_t const area) const {
    auto const point = tg_geom_new_point(tg_point{c.lon(), c.lat()});
    auto const result = tg_geom_within(point, idx_[to_idx(area)]);
    tg_geom_free(point);
    return result;
  }

  std::filesystem::path p_;
  cista::mmap::protection mode_;

  rtree* rtree_;

  outer_rings_t outer_rings_;
  inner_rings_t inner_rings_;

  std::vector<tg_point> ring_tmp_;
  std::vector<tg_ring*> inner_tmp_;
  std::vector<tg_poly*> polys_tmp_;

  std::vector<tg_geom*> idx_;
  std::vector<tg_poly*> polys_to_free_;
  std::vector<area_box> boxes_;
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