#pragma once

#include <bitset>

#include "utl/parser/cstr.h"

#include "adr/normalize.h"
#include "adr/sift4.h"
#include "adr/types.h"

// #define ADR_DEBUG_SCORE 1

namespace adr {

inline edit_dist_t levenshtein_distance(std::string_view source,
                                        std::string_view target,
                                        std::vector<edit_dist_t>& lev_dist) {
  if (source.size() > target.size()) {
    std::swap(source, target);
  }

  auto const min_size = source.size();
  auto const max_size = target.size();
  auto const limit = (min_size / 2) + 2;
  lev_dist.resize(min_size + 1);

  for (auto i = 0U; i <= min_size; ++i) {
    lev_dist[i] = static_cast<edit_dist_t>(i);
  }

  for (auto j = 1U; j <= max_size; ++j) {
    auto previous_diagonal = lev_dist[0];
    auto previous_diagonal_save = edit_dist_t{0U};
    ++lev_dist[0];

    for (auto i = 1U; i <= min_size; ++i) {
      previous_diagonal_save = lev_dist[i];
      if (source[i - 1] == target[j - 1]) {
        lev_dist[i] = previous_diagonal;
      } else {
        lev_dist[i] = std::min(
            std::min(
                static_cast<edit_dist_t>(lev_dist[i - 1] + 1U /* delete */),
                static_cast<edit_dist_t>(lev_dist[i] + 1U /* insert */)),
            static_cast<edit_dist_t>(previous_diagonal + 1U /* replace */));
      }

      previous_diagonal = previous_diagonal_save;
    }

    if (lev_dist[std::min(min_size, static_cast<std::size_t>(j - 1))] > limit) {
      return std::numeric_limits<edit_dist_t>::max();
    }
  }

  return lev_dist[min_size];
}

inline score_t get_token_match_score(
    std::string_view dataset_token,
    std::string_view p,
    std::vector<sift_offset>& sift4_offset_arr) {
  if (dataset_token == p) {
    auto const score = -2.0F - p.size() * 0.75F;
#if ADR_DEBUG_SCORE
    std::cout << "    exact match: " << score << "\n";
#endif
    return score;
  }

  auto const cut_normalized_str =
      dataset_token.substr(0U, std::min(dataset_token.size(), p.size()));
  //  std::vector<edit_dist_t> lev_dist;
  //  auto const dist = levenshtein_distance(cut_normalized_str, p, lev_dist);
  auto const dist =
      sift4(cut_normalized_str, p, 3,
            static_cast<edit_dist_t>(
                std::min(dataset_token.size(), p.size()) / 2U + 2U),
            sift4_offset_arr);

  if (dist >= cut_normalized_str.size()) {
#ifdef ADR_DEBUG_SCORE
    std::cout << "    dist=" << static_cast<int>(dist) << " > "
              << cut_normalized_str.size() << "\n";
#endif
    return kNoMatch;
  }
  auto const overhang_penality = std::min(
      4.0F, static_cast<float>(dataset_token.size() -
                               std::min(dataset_token.size(), p.size())) /
                4.0F);
  auto const relative_coverage =
      6.0F * (static_cast<float>(dist) /
              static_cast<float>(cut_normalized_str.size()));

  auto common_prefix_bonus = 0.0F;
  auto const end = std::min(cut_normalized_str.size(), p.size());
  for (auto i = 0U; i != end; ++i) {
    if (cut_normalized_str[i] != p[i]) {
      break;
    }
    common_prefix_bonus -= 0.25F;
  }

  auto const first_letter_mismatch_penality =
      cut_normalized_str[0] != p[0] ? 2.0F : -0.5F;
  auto const second_letter_mismatch_penality =
      cut_normalized_str.size() > 1 && p.size() > 1
          ? cut_normalized_str[1] != p[1] ? 1.0F : -0.25F
          : -0.25F;

  auto score = dist + first_letter_mismatch_penality +
               second_letter_mismatch_penality + overhang_penality +
               relative_coverage + common_prefix_bonus;

#ifdef ADR_DEBUG_SCORE
  std::cout << "  " << dataset_token << " vs " << p
            << ": dist=" << static_cast<int>(dist)
            << ", size=" << cut_normalized_str.size()
            << ", overhang_penality=" << overhang_penality
            << ", relative_coverage=" << relative_coverage
            << ", first_letter_mismatch_penality="
            << first_letter_mismatch_penality
            << ", second_letter_mismatch_penality="
            << second_letter_mismatch_penality
            << ", common_prefix_bonus=" << common_prefix_bonus
            << ", score=" << score
            << ", max=" << (std::ceil(cut_normalized_str.size() / 2.0F))
            << "\n";
#endif

  return score > std::ceil(static_cast<float>(cut_normalized_str.size()) / 2.0F)
             ? kNoMatch
             : score;
}

template <typename... Delimiter>
std::string_view get_until(std::string_view s, Delimiter&&... d) {
  auto const it = std::find_if(begin(s), end(s),
                               [&](auto&& c) { return ((c == d) || ...); });
  return (it == end(s))
             ? s
             : std::string_view{s.data(), static_cast<std::size_t>(
                                              std::distance(begin(s), it))};
}

template <typename Fn, typename... Delimiter>
void for_each_token(std::string_view s, Fn&& f, Delimiter&&... d) {
  while (!s.empty()) {
    auto const token = get_until(s, std::forward<Delimiter>(d)...);
    if (!token.empty() && f(token) == utl::continue_t::kBreak) {
      break;
    }
    s = s.substr(token.length());
    // skip separator
    if (!s.empty()) {
      s = s.substr(1U);
    }
  }
}

inline score_t get_match_score(
    std::string_view s,  // name from dataset - will be normalized!
    std::string_view p_token,  // input phrase - won't be normalized!
    std::vector<sift_offset>& sift4_offset_arr,
    utf8_normalize_buf_t& tmp,
    std::string& mem,
    std::vector<std::string_view>& s_tokens_mem,
    std::vector<std::string_view>& q_tokens) {
  if (s.empty() || p_token.empty()) {
    return kNoMatch;
  }

  auto normalized_str = normalize(s, tmp);

  s_tokens_mem.clear();
  for_each_token(
      normalized_str,
      [&, c = 0U](std::string_view s_token) mutable {
        if (++c > kMaxTokens) {
          return utl::continue_t::kBreak;
        }
#ifdef ADR_DEBUG_SCORE
        std::cout << "token: " << s_token << "\n";
#endif
        s_tokens_mem.emplace_back(s_token);
        return utl::continue_t::kContinue;
      },
      ' ', '-', ',', ';', '-', '/', '(', ')', '.');

  q_tokens.clear();
  for_each_token(
      p_token,
      [&, c = 0U](std::string_view q) mutable {
        if (++c > kMaxTokens) {
          return utl::continue_t::kBreak;
        }
        if (!q.empty()) {
          q_tokens.emplace_back(q);
        }
        return utl::continue_t::kContinue;
      },
      ' ', '-', ',', ';', '-', '/', '(', ')', '.');

  auto const fallback =
      get_token_match_score(normalized_str, p_token, sift4_offset_arr);

  // more query tokens than the name has words
  if (q_tokens.size() > s_tokens_mem.size()) {
    return fallback +
           static_cast<float>((q_tokens.size() - s_tokens_mem.size()) * 2U);
  }

  if (q_tokens.size() == 1U && s_tokens_mem.size() == 1U) {
    return fallback;
  }

#ifdef ADR_DEBUG_SCORE
  std::cout << s << " vs " << p_token << "\n";
#endif

  auto covered = token_bitmask_t{0U};
  auto sum = 0.0F;
  auto any = false;
  for (auto j = 0U; j != q_tokens.size(); ++j) {
    auto best = kNoMatch;
    auto best_bits = token_bitmask_t{0U};
    for_each_phrase(s_tokens_mem, mem,
                    [&](token_bitmask_t const bits, std::string_view s_phrase) {
                      if ((bits & covered) != 0U) {
                        return;
                      }
                      auto const sc = get_token_match_score(
                          s_phrase, q_tokens[j], sift4_offset_arr);
                      if (best > sc) {
                        best = sc;
                        best_bits = bits;
                      }
                    });
    if (best == kNoMatch) {
      // original charge for a query token nothing matched
      sum += static_cast<float>(q_tokens.size()) * 2.0F;
      continue;
    }
#ifdef ADR_DEBUG_SCORE
    std::cout << "  MATCHED: " << q_tokens[j] << ": " << best << "\n";
#endif
    sum += best;
    covered |= best_bits;
    any = true;
  }

  if (!any) {
    return kNoMatch;
  }

  auto n_not_matched = 0U;
  for (auto s_idx = 0U; s_idx != s_tokens_mem.size(); ++s_idx) {
    if ((covered & (1U << s_idx)) == 0U) {
      ++n_not_matched;
      sum += std::clamp(static_cast<float>(s_tokens_mem[s_idx].size()) / 4.0F,
                        0.75F, 3.0F);
    }
  }

  if (n_not_matched == s_tokens_mem.size()) {
    return kNoMatch;
  }

  auto const max =
      std::ceil(static_cast<float>(std::min(s.size(), p_token.size())) / 2.0F);
  auto const score = std::min(fallback, sum);
#ifdef ADR_DEBUG_SCORE
  std::cout << "  SUM: " << sum << ", FALLBACK=" << fallback << ", MAX=" << max
            << ", SCORE=" << score << "\n";
#endif

  return score >= max ? kNoMatch : score;
}

}  // namespace adr
