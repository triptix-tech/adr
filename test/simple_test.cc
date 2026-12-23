#include "gtest/gtest.h"

#include "utl/to_vec.h"

#include "fmt/core.h"

#include "adr/adr.h"
#include "adr/ngram.h"
#include "adr/normalize.h"
#include "adr/score.h"
#include "adr/sift4.h"

using adr::basic_string;

TEST(adr, simple) {
  adr::extract("test/Darmstadt.osm.pbf", "adr_darmstadt.cista", "/tmp");
}

TEST(adr, for_each_trigram) {
  constexpr auto const in = std::string_view{"Landwehrstraße"};
  std::vector<std::string> v;
  auto s = std::string{};
  auto decomposed_buf = basic_string<utf8proc_int32_t>{};
  auto const normalized = adr::normalize(in, decomposed_buf);
  adr::for_each_trigram(normalized,
                        [&](std::string_view s) { v.emplace_back(s); });
  EXPECT_EQ((std::vector<std::string>{{"lan", "and", "ndw", "dwe", "weh", "ehr",
                                       "hrs", "rst", "str", "tra", "ras", "ass",
                                       "sse"}}),
            v);
}

TEST(adr, for_each_bigram) {
  constexpr auto const in = std::string_view{"Landwehrstraße"};
  std::vector<adr::ngram_t> v;
  auto s = std::string{};
  adr::for_each_bigram(adr::normalize(in), [&](std::string_view s) {
    v.emplace_back(adr::compress_bigram(s));
  });
  EXPECT_EQ(
      (std::vector<std::string>{{"la", "an", "nd", "dw", "we", "eh", "hr", "rs",
                                 "st", "tr", "ra", "as", "ss", "se"}}),
      utl::to_vec(v, [](adr::ngram_t const ngram) {
        return adr::decompress_bigram(ngram);
      }));
}

TEST(adr, phrase) {
  auto const phrases = adr::get_sorted_phrases<std::string_view>(
      {"willy", "brandt", "platz", "abert", "ainstein", "illme"});
  auto const expected = std::vector<std::pair<std::string, std::string>>{
      {"willy", "10000000"},
      {"willy brandt", "11000000"},
      {"willy brandt platz", "11100000"},
      {"brandt", "01000000"},
      {"brandt platz", "01100000"},
      {"brandt platz abert", "01110000"},
      {"platz", "00100000"},
      {"platz abert", "00110000"},
      {"platz abert ainstein", "00111000"},
      {"abert", "00010000"},
      {"abert ainstein", "00011000"},
      {"abert ainstein illme", "00011100"},
      {"ainstein", "00001000"},
      {"ainstein illme", "00001100"},
      {"illme", "00000100"}};
  auto i = 0U;
  for (auto const& p : phrases) {
    EXPECT_EQ((std::pair{p.s_, adr::bit_mask_to_str(p.token_bits_)}),
              (expected.at(i)))
        << "computed phrase: " << p.s_;
    ++i;
  }
}

TEST(adr, alt_string) {
  auto const phrases = adr::get_sorted_phrases<std::string_view>(
      {"hauptbahnhof", "darmstadt", "abc"});
  auto const expected = std::vector<std::pair<std::string, std::string>>{
      {"hauptbahnhof darmstadt abc", "11100000"},
      {"hauptbahnhof darmstadt", "11000000"},
      {"hbf darmstadt abc", "11100000"},
      {"hbf darmstadt", "11000000"},
      {"darmstadt abc", "01100000"},
      {"hauptbahnhof", "10000000"},
      {"darmstadt", "01000000"},
      {"hbf", "10000000"},
      {"abc", "00100000"}};
  auto i = 0U;
  for (auto const& p : phrases) {
    std::cout << "\"" << p.s_ << "\", \"" << adr::bit_mask_to_str(p.token_bits_)
              << "\"\n";
  }

  for (auto const& p : phrases) {
    ASSERT_GT(expected.size(), i);
    EXPECT_EQ((std::pair{p.s_, adr::bit_mask_to_str(p.token_bits_)}),
              (expected[i]));
    ++i;
  }
}

// TEST(adr, numeric_tokens) {
//   EXPECT_EQ("01100000", adr::bit_mask_to_str(adr::get_numeric_tokens_mask(
//                             {"abc", "98", "9a", "0aa"})));
// }

TEST(adr, score_test) {
  auto lev_dist = std::vector<adr::edit_dist_t>{};
  auto sift4_dist = std::vector<adr::sift_offset>{};
  auto tmp = std::string{};
  //  EXPECT_EQ(
  //      1, adr::get_match_score("Spießstraße", "spessartrasse", lev_dist,
  //      tmp));
  //  EXPECT_EQ(1, adr::get_match_score("Spessartstraße", "spessartrasse",
  //  lev_dist,
  //                                    tmp));
  //  EXPECT_EQ(1, adr::get_match_score("64747", "647", lev_dist, tmp));
  //  EXPECT_EQ(1, adr::get_match_score("76437", "647", lev_dist, tmp));

  //  EXPECT_EQ(1, adr::get_match_score("Albert-Einstein-Straße", "abert
  //  einstein",
  //                                    lev_dist, tmp));
  //  EXPECT_EQ(1, adr::get_match_score("Rennsteig", "einstein", lev_dist,
  //  tmp));

  //  EXPECT_EQ(1, adr::get_match_score("Albert-Einstein-Straße",
  //                                    "abert einstein ilmenau", lev_dist,
  //                                    tmp));
  //  EXPECT_EQ(1, adr::get_match_score("Albert-Einstein-Straße", "abert
  //  einstein",
  //                                    lev_dist, tmp));

  //  EXPECT_EQ(1, adr::get_match_score("Almere", "ilme", lev_dist, tmp));

  //  EXPECT_EQ(1, adr::get_match_score("Landwehrstraße", "ladnwerhstrae",
  //  lev_dist,
  //                                    tmp));

  //  EXPECT_EQ(1, adr::get_match_score("Darmstadt", "dar", lev_dist, tmp));

  //  EXPECT_EQ(1,
  //            adr::get_match_score("Froschgraben", "frochgabe", lev_dist,
  //            tmp));

  //  EXPECT_EQ(1, adr::get_match_score("Darmstadt", "damrstadt", lev_dist,
  //                                    ctx.normalize_buf_));
  //  EXPECT_EQ(1, adr::get_match_score("Darmstadt", "damrstadt", lev_dist,
  //  tmp));

  auto buf = adr::utf8_normalize_buf_t{};
  auto mem = std::string{};
  auto s_tokens_mem = std::vector<std::string_view>{};
  auto q_tokens_mem = std::vector<std::string_view>{};
  //  EXPECT_EQ(1,
  //            adr::get_match_score("Landkreis Aschaffenburg",
  //                                 "mainaschaff aschaffenburg", sift4_dist,
  //                                 buf));
  //  EXPECT_EQ(1,
  //            adr::get_match_score("Odenwaldkreis", "odewnadl", sift4_dist,
  //            buf));
  //  EXPECT_EQ(1, adr::get_match_score("Zur Werft", "Werft", sift4_dist, buf));
  //  EXPECT_EQ(1, adr::get_match_score("Musikhaus Thomann", "thomann
  //  musikladen",
  //                                    sift4_dist, buf));
  //  EXPECT_EQ(1, adr::get_match_score("Musikhaus Thomann", "musikladen",
  //                                    sift4_dist, buf));
  //  EXPECT_EQ(
  //      1, adr::get_match_score("Musikhaus Thomann", "thomann", sift4_dist,
  //      buf));
  //  EXPECT_EQ(1, adr::get_match_score("Werne", "werft", sift4_dist, buf));
  //  EXPECT_EQ(1, adr::get_match_score("erlenbachtalweg", "erlenbach werft",
  //                                    sift4_dist, buf));
  //  EXPECT_EQ(1, adr::get_match_score("Erlenbach-Center", "erlenbach werft",
  //                                    sift4_dist, buf));
  //  EXPECT_EQ(1, adr::get_match_score("erdbeerhof munch", "erberhof munch",
  //                                    sift4_dist, buf));
  //  EXPECT_EQ(1, adr::get_match_score("Werthhoven", "werft", sift4_dist,
  //  buf));
  //  EXPECT_EQ(1, adr::get_match_score("Werthhoven", "werft", sift4_dist,
  //  buf));
  //  EXPECT_EQ(1, adr::get_match_score("Bartholomäus-Kirche",
  //  "bartholomauskirche",
  //                                    sift4_dist, buf));
  //  EXPECT_EQ(1, adr::get_match_score(
  //                   "Landwirtschafts- und Heimatmuseum Zappendorf",
  //                   "landwirtschafrtsmuseum zappendorf", sift4_dist, buf));
  //  EXPECT_EQ(1, adr::get_match_score("Darmstädter Waffel Oase",
  //                                    "waffeloase darmstadt", sift4_dist,
  //                                    buf));
  //  EXPECT_EQ(1, adr::get_match_score("Bas-Rhin", "zappendorf", sift4_dist,
  //  buf));
  //  EXPECT_EQ(1, adr::get_match_score("Darmstädter Waffel Oase", "waffeloase",
  //                                    sift4_dist, buf));
  //  EXPECT_EQ(1, adr::get_match_score("Darmstädter Waffel Oase", "waffel
  //  oase",
  //                                    sift4_dist, buf));

  //  EXPECT_EQ(1, adr::get_match_score("Bar 59", "bar", sift4_dist, buf));
  //  EXPECT_EQ(1, adr::get_match_score("Bar", "bar", sift4_dist, buf));

  //  EXPECT_EQ(1, adr::get_match_score("Île-de-France", "de", sift4_dist,
  //  buf)); EXPECT_EQ(
  //      1, adr::get_match_score("Celsiusstr. Süd (Berlin)",
  //                              "S Lichterfelde Süd (Berlin)", sift4_dist,
  //                              buf));
  //  EXPECT_EQ(
  //      1, adr::get_match_score("S Lichterfelde Süd (Berlin)",
  //                              "S Lichterfelde Süd (Berlin)", sift4_dist,
  //                              buf));
  //  EXPECT_EQ(1, adr::get_match_score("de", "Île-de-France", sift4_dist,
  //  buf));

  //  EXPECT_EQ(1, adr::get_match_score("Darmstadt Berliner Allee",
  //                                    "berliner allee", sift4_dist, buf));
  //  EXPECT_EQ(1, adr::get_match_score("Berliner Allee 8 bis 8f", "berliner
  //  allee",
  //                                    sift4_dist, buf));
  // EXPECT_EQ(1, adr::get_match_score("Berliner Allee", "berliner allee",
  //                                   sift4_dist, buf));
  // EXPECT_EQ(1, adr::get_match_score("D-Berliner Allee", "berliner allee",
  //                                   sift4_dist, buf));

  // EXPECT_EQ(1, adr::get_match_score("s+u berlin hauptbahnhof", "berlin",
  //                                   sift4_dist, buf));
  // EXPECT_EQ(
  //     1, adr::get_match_score("darmstadt merck", "darmstadt", sift4_dist,
  //     buf));
  // EXPECT_EQ(1, adr::get_match_score("darmstadt hauptbahnhof", "darmstadt",
  //                                   sift4_dist, buf));
  // EXPECT_EQ(1, adr::get_match_score("Lichterfelde West", "lichterfelde ost",
  //                                   sift4_dist, buf));
  // EXPECT_EQ(1, adr::get_match_score("S Lichterfelde Ost Bhf (Berlin)",
  //                                   "lichterfelde ost", sift4_dist, buf));

  // EXPECT_EQ(1, adr::get_match_score("S Lichterfelde West (Berlin)",
  // "lichterfelde west", sift4_dist, buf));

  // EXPECT_EQ(1,
  //           adr::get_match_score("Groß-Umstadt", "umstadt", sift4_dist,
  //           buf));

  EXPECT_EQ(1, adr::get_match_score("Darmstadt", "darmstadt", sift4_dist, buf,
                                    mem, s_tokens_mem, q_tokens_mem));

  EXPECT_EQ(1, adr::get_match_score("Darmstadt,ZOB Zweifalltorweg", "darmstadt",
                                    sift4_dist, buf, mem, s_tokens_mem,
                                    q_tokens_mem));

  // EXPECT_EQ(1, adr::get_match_score("bikebox arnulf-klett-platz anlage a",
  //                                   "arnulf klett platz", sift4_dist, buf));
  // EXPECT_EQ(1, adr::get_match_score("hauptbf arnulf klett platz",
  //                                   "arnulf klett platz", sift4_dist, buf));
}

TEST(adr, for_each_token) {
  adr::for_each_token(
      "Groß-Umstadt An der Pfalz",
      [](std::string_view s) {
        std::cout << s << "\n";
        return utl::continue_t::kContinue;
      },
      ' ', '-', 'z');
}

TEST(adr, sift4) {
  auto offset_arr = std::vector<adr::sift_offset>{};
  std::cout << static_cast<int>(adr::sift4("Landkreis Aschaffenburg",
                                           "mainaschaff aschaffenburg", 4U, 10U,
                                           offset_arr))
            << "\n";
}
