#include <cista/mmap.h>

#include <cstdlib>
#include <ranges>
#include <string_view>

#include "fmt/std.h"

#include "cista/io.h"

#include "utl/enumerate.h"
#include "utl/erase_duplicates.h"
#include "utl/helpers/algorithm.h"
#include "utl/parallel_for.h"
#include "utl/progress_tracker.h"
#include "utl/timer.h"
#include "utl/timing.h"
#include "utl/to_vec.h"
#include "utl/verify.h"
#include "utl/zip.h"

#include "osm/assembler.h"
#include "osm/hnidx/hybrid_node_index.h"
#include "osm/mp_manager.h"
#include "osm/parse_blocks.h"
#include "osm/raw_reader.h"

#include "adr/area_database.h"
#include "adr/import_context.h"
#include "adr/reverse.h"
#include "adr/typeahead.h"

namespace adr {

bool is_street_place_or_address(osm::way const& w, osm_tags const& tags) {
  return !w.nodes().empty() && (tags.name_ || tags.house_number_) &&
         !tags.public_transport_ && !tags.electrified_ && !tags.railway_ &&
         !tags.waterway_ && tags.information_ != "board" && !tags.tunnel_ &&
         tags.amenity_ != "toilets" && tags.natural_ != "wood" &&
         tags.leisure_ != "playground" && tags.access_ != "false" &&
         tags.amenity_ != "taxi" &&
         (tags.power_ != "substation" || tags.substation_ == "transmission" ||
          tags.substation_ == "distribution");
}

bool is_place_or_address(osm_tags const& tags) {
  return (tags.name_ || tags.house_number_) && tags.natural_ != "tree" &&
         tags.natural_ != "tree_stump" && tags.emergency_ != "fire_hydrant" &&
         !tags.public_transport_ && /* stops from timetable */
         !tags.highway_ && /* named motorway_junction */
         !tags.electrified_ && !tags.railway_ && tags.information_ != "board" &&
         !tags.waterway_ && !tags.tunnel_ && tags.amenity_ != "toilets" &&
         tags.natural_ != "wood" && !tags.traffic_sign_ &&
         tags.building_ != "industrial" && tags.amenity_ != "bicycle_rental" &&
         tags.leisure_ != "playground" && tags.access_ != "false" &&
         tags.amenity_ != "taxi" &&
         (tags.power_ != "substation" || tags.substation_ == "transmission" ||
          tags.substation_ == "distribution");
}

struct tagged_node {
  std::int64_t id_;
  osm::location pos_;
  osm_tags tags_;
};

struct tagged_way {
  osm_tags tags_;
  bool is_street_place_or_address_{false};
  bool is_area_{false};
};

std::int64_t to_area_id(std::int64_t const id, osm::member_type const type) {
  auto const area_id =
      std::abs(id) * 2 + (type == osm::member_type::kRelation ? 1 : 0);
  return id < 0 ? -area_id : area_id;
}

bool matches_area_filter(osm_tags const& tags) {
  return tags.timezone_ || tags.boundary_ == "postal_code" ||
         tags.boundary_ == "administrative" || tags.name_ || tags.house_number_;
}

bool is_area_relation(osm_tags const& tags) {
  return (tags.type_ == "multipolygon" || tags.type_ == "boundary") &&
         matches_area_filter(tags);
}

bool is_area_way(osm::way const& w, osm_tags const& tags) {
  return (tags.timezone_ || tags.boundary_) && w.nodes().size() > 3U &&
         w.nodes().front().location().is_set() &&
         w.nodes().back().location().is_set() &&
         w.nodes().front().location() == w.nodes().back().location() &&
         tags.area_ != "no" && matches_area_filter(tags);
}

bool has_invalid_location(osm::way const& w) {
  return utl::any_of(
      w.nodes(), [](osm::node_ref const& n) { return !n.location().valid(); });
}

bool is_associated_street(osm_tags const& tags) {
  return tags.type_ == "associatedStreet" && tags.name_.has_value();
}

// Street names of the "house" members of associatedStreet relations. Collected
// in the first pass, then only read: lookups from the parallel second pass are
// safe.
struct associated_streets {
  using house_t = std::pair<osm::object_id_type, associated_street_idx_t>;

  void add(std::string_view const name, osm::member_range auto&& members) {
    auto const name_idx = associated_street_idx_t{names_.size()};
    names_.emplace_back(name);
    for (auto const [ref, role, type] : members) {
      if (role != "house") {
        continue;
      }
      switch (type) {
        case osm::member_type::kNode: nodes_.emplace_back(ref, name_idx); break;
        case osm::member_type::kWay: ways_.emplace_back(ref, name_idx); break;
        case osm::member_type::kRelation:
          relations_.emplace_back(ref, name_idx);
          break;
      }
    }
  }

  void append(associated_streets const& o) {
    auto const offset = names_.size();
    for (auto const name : o.names_) {
      names_.emplace_back(name);
    }
    auto const append_houses = [&](std::vector<house_t>& to,
                                   std::vector<house_t> const& from) {
      for (auto const& [id, name_idx] : from) {
        to.emplace_back(id, associated_street_idx_t{offset + to_idx(name_idx)});
      }
    };
    append_houses(nodes_, o.nodes_);
    append_houses(ways_, o.ways_);
    append_houses(relations_, o.relations_);
  }

  void finish() {
    for (auto* houses : {&nodes_, &ways_, &relations_}) {
      utl::erase_duplicates(*houses, std::less<house_t>{},
                            [](house_t const& a, house_t const& b) {
                              return a.first == b.first;
                            });
    }
  }

  void set_street(std::vector<house_t> const& houses,
                  osm::object_id_type const id,
                  osm_tags& tags) const {
    // Many French addresses carry only addr:housenumber: the street is the
    // name of the associatedStreet relation they belong to.
    if (!tags.house_number_ || tags.addr_street_ || tags.addr_place_) {
      return;
    }
    auto const it =
        std::ranges::lower_bound(houses, id, std::less<>{}, &house_t::first);
    if (it != end(houses) && it->first == id) {
      tags.addr_street_ = names_[it->second].view();
    }
  }

  cista::raw::vecvec<associated_street_idx_t, char> names_;
  std::vector<house_t> nodes_, ways_, relations_;
};

void extract(std::filesystem::path const& in_path,
             std::filesystem::path const& out_path,
             std::filesystem::path const& tmp_dname) {
  auto ec = std::error_code{};
  std::filesystem::create_directories(out_path, ec);

  utl::verify(std::filesystem::exists(in_path), "load_osm failed [file={}]",
              in_path);
  auto const pbf = osm::pbf_file{in_path.generic_string()};

  auto pt = utl::get_active_progress_tracker_or_activate("import");
  pt->status("Load OSM").out_mod(3.F);

  auto area_db = area_database{out_path, cista::mmap::protection::WRITE};
  auto node_idx =
      osm::hybrid_node_idx{cista::mmap{tmp_dname.generic_string().c_str(),
                                       cista::mmap::protection::TMPFILE},
                           cista::mmap{tmp_dname.generic_string().c_str(),
                                       cista::mmap::protection::TMPFILE}};
  auto mp = osm::polygon_manager{};
  auto associated = associated_streets{};

  // ======
  // PASS 1
  // ------
  {  // Collect node coordinates.
    pt->status("Load OSM / Pass 1")
        .in_high(pbf.blocks_.size())
        .out_bounds(0.F, 50.F);

    struct pass1_ctx {
      osm::hybrid_block_encoder enc_;
      osm::hybrid_block nodes_;
      associated_streets associated_;
    };

    auto node_idx_merger = osm::hybrid_block_merger{node_idx};
    osm::parallel_reader{pbf}
        .on_node([](pass1_ctx& ctx, std::int64_t const id,
                    geo::latlng const& pos, osm::tag_range auto&&) {
          ctx.enc_.node(osm::node{id, geo::fixed_latlng::from_latlng(pos)});
        })
        .on_rel([&](pass1_ctx& ctx, std::int64_t const id,
                    osm::member_range auto&& members,
                    osm::tag_range auto&& tags) {
          auto const f = osm_tags{tags};
          if (is_area_relation(f)) {
            mp.save_ways_of_relation(id, members, tags);
          }
          if (is_associated_street(f)) {
            ctx.associated_.add(*f.name_, members);
          }
        })
        .on_flush(
            [](pass1_ctx& ctx) { ctx.nodes_ = std::move(ctx.enc_).finish(); })
        .collect([&](pass1_ctx&& ctx) {
          node_idx_merger.merge(std::move(ctx.nodes_));
          associated.append(ctx.associated_);
        })
        .progress(pt->update_fn())
        .run();
    node_idx_merger.finish();
    mp.index_relation_members();
    associated.finish();
  }

  auto ctx = import_context{};
  auto t = typeahead{};
  auto r = reverse{out_path, cista::mmap::protection::WRITE};
  t.lang_names_.emplace_back("default");
  {  // Extract streets, places, and areas.
    pt->status("Load OSM / Pass 2")
        .in_high(pbf.blocks_.size())
        .out_bounds(50.F, 100.F);

    struct pass2_ctx : osm::block_owner {
      std::vector<tagged_node> nodes_;
      std::vector<osm::way> ways_;
      std::vector<tagged_way> tagged_ways_;
      std::vector<osm::owned_relation> relations_;
      std::vector<osm::polygon_area> relation_areas_;
    };

    auto const insert_area = [&](osm::polygon_area const& a,
                                 osm_tags const& tags) {
      if (tags.timezone_ || tags.boundary_) {
        if (tags.timezone_ && !tags.admin_level_) {
          std::clog << a.origin_id_ << ": " << *tags.timezone_ << "\n";
          auto const tz_area_idx = t.add_timezone_area(ctx, tags);
          if (tz_area_idx != area_idx_t::invalid()) {
            area_db.add_area(tz_area_idx, a);
          }
          return;
        }

        if (!a.valid_ ||
            ((!tags.admin_level_ || !tags.name_) && !tags.postal_code_)) {
          return;
        }

        auto const admin_area_idx = t.add_admin_area(ctx, tags);
        if (admin_area_idx != area_idx_t::invalid()) {
          if (tags.timezone_) {
            std::clog << a.origin_id_ << ": " << *tags.timezone_ << "\n";
          }
          area_db.add_area(admin_area_idx, a);
        }

        auto const postal_code_area_idx = t.add_postal_code_area(ctx, tags);
        if (postal_code_area_idx != area_idx_t::invalid()) {
          area_db.add_area(postal_code_area_idx, a);
        }
        return;
      }
      if (a.from_way_ || !a.valid_) {
        return;
      }
      auto const loc = a.area_.front().get_outer().front().location();

      t.add_address(ctx, tags, loc);

      if (tags.name_) {
        t.add_place(ctx, a.origin_id_, true, tags, loc);
      }
    };

    osm::parallel_reader{pbf}
        .on_node([&](pass2_ctx& block, std::int64_t const id,
                     geo::latlng const& pos, osm::tag_range auto&& tags) {
          if (std::ranges::begin(tags) == std::ranges::end(tags)) {
            return;
          }
          auto f = osm_tags{tags};
          if (!is_place_or_address(f)) {
            return;
          }
          associated.set_street(associated.nodes_, id, f);
          block.nodes_.push_back({.id_ = id,
                                  .pos_ = osm::location::from_latlng(pos),
                                  .tags_ = std::move(f)});
        })
        .on_way([&](pass2_ctx& block, std::int64_t const id,
                    osm::ref_range auto&& refs, osm::tag_range auto&& tags) {
          auto f = osm_tags{tags};
          if (!f.name_ && !f.house_number_ && !f.timezone_ && !f.boundary_ &&
              !mp.is_relation_member(id)) {
            return;
          }
          associated.set_street(associated.ways_, id, f);
          block.ways_.emplace_back(id, refs);
          block.tagged_ways_.push_back({.tags_ = std::move(f)});
        })
        .on_rel([&](pass2_ctx& block, std::int64_t const id,
                    osm::member_range auto&& members,
                    osm::tag_range auto&& tags) {
          if (!is_area_relation(osm_tags{tags})) {
            return;
          }
          auto r = osm::owned_relation{id, members, tags};
          if (utl::none_of(r.members_, [](osm::relation_member const& m) {
                return m.type_ == osm::member_type::kWay;
              })) {
            return;
          }
          auto pa = mp.assemble_area(r.id_, r.members_, r.tags_);
          if (!pa.valid_ || pa.missing_flag_) {
            return;
          }
          pa.origin_id_ = to_area_id(r.id_, osm::member_type::kRelation);
          block.relations_.push_back(std::move(r));
          block.relation_areas_.push_back(std::move(pa));
        })
        .on_flush([&](pass2_ctx& block) {
          osm::update_locations(node_idx, block.ways_);
          for (auto const [w, f] : utl::zip(block.ways_, block.tagged_ways_)) {
            f.is_street_place_or_address_ =
                is_street_place_or_address(w, f.tags_);
            f.is_area_ = is_area_way(w, f.tags_) && !has_invalid_location(w);
            if (mp.is_relation_member(w.id_)) {
              mp.save_ways(w);
            }
          }
        })
        .collect([&](pass2_ctx&& block) {
          for (auto const& n : block.nodes_) {
            t.add_address(ctx, n.tags_, n.pos_);
            t.add_place(ctx, n.id_, false, n.tags_, n.pos_);
          }

          for (auto const [w, f] : utl::zip(block.ways_, block.tagged_ways_)) {
            if (!f.is_street_place_or_address_) {
              continue;
            }
            auto const loc = w.nodes().front().location();
            if (f.tags_.highway_) {
              auto const street = t.add_street(ctx, f.tags_, loc);
              if (street != street_idx_t::invalid()) {
                r.add_street(ctx, street, w);
              }
            } else {
              t.add_place(ctx, w.id_, true, f.tags_, loc);
            }
            t.add_address(ctx, f.tags_, loc);
          }

          for (auto const [w, f] : utl::zip(block.ways_, block.tagged_ways_)) {
            if (!f.is_area_) {
              continue;
            }
            auto pa =
                osm::polygon_area{to_area_id(w.id_, osm::member_type::kWay)};
            osm::assembly{}.assembling_area_from_way(w, pa);
            pa.from_way_ = true;
            insert_area(pa, f.tags_);
          }

          for (auto const [rel, pa] :
               utl::zip(block.relations_, block.relation_areas_)) {
            auto tags = osm_tags{rel.tags_};
            associated.set_street(associated.relations_, rel.id_, tags);
            insert_area(pa, tags);
          }
        })
        .progress(pt->update_fn())
        .run<osm::relations::kAfterWays>();

    pt->update(pt->in_high_);
  }

  associated = {};

  {  // Copy data from context to typeahead (not possible before, because vecvec
     // requires to build indices 0, ..., N in order).
    UTL_START_TIMING(copy_data);
    for (auto const b : ctx.street_pos_) {
      t.street_pos_.emplace_back(b);
    }
    for (auto const b : ctx.house_numbers_) {
      t.house_numbers_.emplace_back(b);
    }
    for (auto const b : ctx.house_coordinates_) {
      t.house_coordinates_.emplace_back(b);
    }
    for (auto const locations : ctx.string_to_location_) {
      auto idxs = t.string_to_location_.add_back_sized(locations.size());
      auto types = t.string_to_type_.add_back_sized(locations.size());
      for (auto i = 0U; i != locations.size(); ++i) {
        idxs[i] = locations[i].first;
        types[i] = locations[i].second;
      }
    }
    t.string_to_location_.resize(t.strings_.size());
    t.string_to_type_.resize(t.strings_.size());
    r.write(ctx);
    UTL_STOP_TIMING(copy_data);
    std::clog << "copy data timing: " << UTL_TIMING_MS(copy_data) << "\n";
  }

  area_db.build_rtree();

  {  // Assign place/street/housenumber coordinates to areas.
    auto timer = utl::scoped_timer{"coordinate to area mapping"};

    {
      auto place_areas = std::vector<basic_string<area_idx_t>>{};
      place_areas.resize(t.place_coordinates_.size());

      utl::parallel_for_run_threadlocal<basic_string<area_idx_t>>(
          t.place_coordinates_.size(),
          [&](basic_string<area_idx_t>& areas, std::size_t const i) {
            area_db.lookup(t, t.place_coordinates_[place_idx_t{i}], areas);
            place_areas[i] = std::move(areas);
          });

      for (auto const& x : place_areas) {
        t.place_areas_.emplace_back(t.get_or_create_area_set(ctx, x));
      }
    }

    {
      auto street_areas =
          std::vector<cista::raw::vecvec<std::uint32_t, area_idx_t>>{};
      street_areas.resize(t.street_pos_.size());

      utl::parallel_for_run_threadlocal<basic_string<area_idx_t>>(
          t.street_pos_.size(),
          [&](basic_string<area_idx_t>& areas, std::size_t const i) {
            for (auto const& c : t.street_pos_[street_idx_t{i}]) {
              area_db.lookup(t, c, areas);
              street_areas[i].emplace_back(areas);
            }
          });

      for (auto const [i, x] : utl::enumerate(street_areas)) {
        t.street_areas_.add_back_sized(0);
        for (auto const a : x) {
          t.street_areas_[street_idx_t{i}].push_back(t.get_or_create_area_set(
              ctx, basic_string_view<area_idx_t>{begin(a), end(a)}));
        }
      }
    }

    {
      auto house_areas =
          std::vector<cista::raw::vecvec<std::uint32_t, area_idx_t>>{};
      house_areas.resize(t.house_coordinates_.size());
      assert(t.house_coordinates_.size() == t.house_numbers_.size());

      utl::parallel_for_run_threadlocal<basic_string<area_idx_t>>(
          t.house_coordinates_.size(),
          [&](basic_string<area_idx_t>& areas, std::size_t const i) {
            for (auto const& c : t.house_coordinates_[street_idx_t{i}]) {
              area_db.lookup(t, c, areas);
              house_areas[i].emplace_back(areas);
            }
          });

      for (auto const [i, x] : utl::enumerate(house_areas)) {
        auto const street = street_idx_t{i};
        t.house_areas_.add_back_sized(0);
        for (auto const a : x) {
          t.house_areas_[street].push_back(t.get_or_create_area_set(
              ctx, basic_string_view<area_idx_t>{begin(a), end(a)}));
        }
        assert(t.house_areas_[street].size() ==
               t.house_numbers_[street].size());
      }
    }
  }

  {  // Finalize.
    UTL_START_TIMING(trigram_index);

    t.house_numbers_[street_idx_t{t.street_names_.size() - 1}];
    t.house_coordinates_[street_idx_t{t.street_names_.size() - 1}];

    ctx.string_lookup_ = {};
    ctx.street_lookup_ = {};
    ctx.street_names_ = {};

    t.build_ngram_index();

    t.ext_start_ = t.place_names_.size();

    UTL_STOP_TIMING(trigram_index);
    std::clog << "trigram index timing: " << UTL_TIMING_MS(trigram_index)
              << "\n";
  }

  {  // Write to disk.
    auto const timer = utl::scoped_timer{"write typeahead"};
    cista::write(out_path / "t.bin", t);
  }

  {
    auto const timer = utl::scoped_timer{"build rtree"};
    r.build_rtree(t);
    r.write();
  }
}

}  // namespace adr
