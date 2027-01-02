#include "gtest/gtest.h"

#include <string>
#include <string_view>

#include "utl/helpers/algorithm.h"

#include "adr/adr.h"
#include "adr/guess_context.h"
#include "adr/import_context.h"
#include "adr/normalize.h"
#include "adr/score.h"
#include "adr/typeahead.h"

// Letters with a canonical decomposition (base letter + combining mark) lose
// the mark, upper case becomes lower case.
TEST(adr, normalize_decomposable) {
  EXPECT_EQ("munchen", adr::normalize("München"));
  EXPECT_EQ("plzen", adr::normalize("Plzeň"));
  EXPECT_EQ("strasse", adr::normalize("STRAẞE"));
  // Same name, "ü" given as "u" + combining diaeresis.
  EXPECT_EQ("munchen", adr::normalize("Mu\u0308nchen"));
}

// Latin letters without Unicode decomposition: a stroke, hook or missing dot
// is part of the letter, ligatures are letters of their own.
TEST(adr, normalize_latin_without_decomposition) {
  EXPECT_EQ("lodz", adr::normalize("Łódź"));
  EXPECT_EQ("ostergade", adr::normalize("Østergade"));
  EXPECT_EQ("laerkevej", adr::normalize("Lærkevej"));
  EXPECT_EQ("da nang", adr::normalize("Đà Nẵng"));
  EXPECT_EQ("sudurlandsvegur", adr::normalize("Suðurlandsvegur"));
  EXPECT_EQ("thingvellir", adr::normalize("Þingvellir"));
  EXPECT_EQ("chaussee du roeulx", adr::normalize("Chaussée du Rœulx"));
  EXPECT_EQ("ghadira", adr::normalize("Għadira"));
  EXPECT_EQ("cingkarassa", adr::normalize("Čiŋkarášša"));
  EXPECT_EQ("gence", adr::normalize("Gəncə"));
  // Turkish dotted and dotless i, lower and upper case.
  EXPECT_EQ("kadikoy", adr::normalize("Kadıköy"));
  EXPECT_EQ("kadikoy", adr::normalize("KADIKÖY"));
  EXPECT_EQ("istanbul", adr::normalize("İstanbul"));
  // "ǿ" decomposes to "ø" + mark: the remaining "ø" has to be folded, too.
  EXPECT_EQ("o", adr::normalize("Ǿ"));
}

// Alphabets with upper and lower case are transliterated. Apostrophes that only
// exist in the transliteration (here: for the soft sign) are dropped.
TEST(adr, normalize_alphabets) {
  EXPECT_EQ("beograd", adr::normalize("Београд"));
  EXPECT_EQ("karadordeva", adr::normalize("Karađorđeva"));
  EXPECT_EQ("lviv", adr::normalize("Львів"));
  EXPECT_EQ("gete", adr::normalize("Ґете"));
  EXPECT_EQ("molodezhnaya ulitsa", adr::normalize("Молодёжная улица"));
  EXPECT_EQ("egnatia odos", adr::normalize("Εγνατία Οδός"));
  EXPECT_EQ("tbilisi", adr::normalize("თბილისი"));
}

// Scripts without case keep their letters: a transliteration would lose
// information (Arabic: no vowels, Japanese: Chinese readings).
TEST(adr, normalize_other_scripts) {
  EXPECT_EQ("東京", adr::normalize("東京"));
  EXPECT_EQ("شارع", adr::normalize("شارع"));
  EXPECT_EQ("תל אביב", adr::normalize("תל אביב"));
}

// Typographic variants of the same text: ligatures, full width letters,
// ordinal indicators, roman numerals, digits of other scripts, invisible
// characters (soft hyphen, zero width space).
TEST(adr, normalize_compatibility) {
  EXPECT_EQ("ijsselstraat", adr::normalize("Ĳsselstraat"));
  EXPECT_EQ("offenbach", adr::normalize("Oﬀenbach"));
  EXPECT_EQ("tokyo 12", adr::normalize("Ｔｏｋｙｏ　１２"));
  EXPECT_EQ("rua 1o de maio", adr::normalize("Rua 1º de Maio"));
  EXPECT_EQ("karl iii", adr::normalize("Karl Ⅲ"));
  EXPECT_EQ("2047", adr::normalize("٢٠٤٧"));
  EXPECT_EQ("2047", adr::normalize("۲۰۴۷"));
  EXPECT_EQ("hauptstrasse", adr::normalize("Haupt\u00ADstra\u200Bße"));
}

// Apostrophes all become the ASCII apostrophe. Other punctuation and symbols
// separate words, like the ASCII separators in for_each_token do. Separators
// are merged and removed at both ends.
TEST(adr, normalize_punctuation) {
  for (auto const apostrophe : {"'", "’", "‘", "ʼ", "´", "`"}) {
    EXPECT_EQ("l'aquila",
              adr::normalize(std::string{"L"} + apostrophe + "Aquila"))
        << apostrophe;
  }
  EXPECT_EQ("hannover wurzburg", adr::normalize("Hannover–Würzburg"));
  EXPECT_EQ("a b", adr::normalize("A → B"));
  EXPECT_EQ("st. valentin", adr::normalize("St.\u00A0Valentin"));
  EXPECT_EQ("aleja solidarnosci", adr::normalize("Aleja „Solidarności”"));
  EXPECT_EQ("aleja solidarnosci", adr::normalize("Aleja \"Solidarności\""));
  EXPECT_EQ("poshta 1", adr::normalize("Пошта №1"));
  // Catalan "l·l" is one letter, commonly typed as "ll".
  EXPECT_EQ("avinguda del parallel", adr::normalize("Avinguda del Paral·lel"));
}

// ASCII punctuation stays: it is handled by for_each_token / erase_fillers.
TEST(adr, normalize_ascii) {
  EXPECT_EQ("foo-bar, baz (1/2) a.b;c_d+e",
            adr::normalize("Foo-Bar, BAZ (1/2) a.b;c_d+e"));
}

TEST(adr, normalize_edge_cases) {
  EXPECT_EQ("", adr::normalize(""));
  EXPECT_EQ("", adr::normalize(" "));
  EXPECT_EQ("", adr::normalize("★ „”"));
  // 4 byte characters need the whole buffer.
  EXPECT_EQ("𐍈𐍈𐍈𐍈", adr::normalize("𐍈𐍈𐍈𐍈"));
  // Longest compatibility decomposition: 1 -> 18 code points (3 -> 33 bytes).
  EXPECT_EQ(33U, adr::normalize("\uFDFA").size());
  // Invalid UTF-8 is skipped: Latin-1 "ü", cut off "ł", encoded surrogate.
  EXPECT_EQ("mnchen", adr::normalize("M\xFCnchen"));
  EXPECT_EQ("pa", adr::normalize("Pa\xC5"));
  EXPECT_EQ("ab", adr::normalize("a\xED\xA0\x80\x62"));
}

// Two strings that only differ in letters without decomposition. Typing the
// ASCII version has to find the name and has to score like an exact match.
TEST(adr, guess_ascii_query) {
  struct test_case {
    std::string_view name_, query_;
  };

  auto t = adr::typeahead{};
  auto ictx = adr::import_context{};
  auto const cases =
      std::vector<test_case>{{"Pałac Prezydencki", "palac prezydencki"},
                             {"Nørrebro", "norrebro"},
                             {"Kadıköy", "kadikoy"},
                             {"Đà Nẵng", "da nang"},
                             {"Hannover–Würzburg", "hannover wurzburg"}};
  auto indices = std::vector<adr::string_idx_t>{};
  for (auto const& c : cases) {
    indices.emplace_back(t.get_or_create_string(ictx, c.name_));
  }
  t.build_ngram_index();

  auto ctx = adr::guess_context{};
  ctx.resize(t);

  for (auto i = 0U; i != cases.size(); ++i) {
    auto const& [name, query] = cases[i];

    t.guess<false>(query, ctx);
    EXPECT_TRUE(utl::any_of(ctx.string_matches_, [&](auto const& m) {
      return m.idx_ == indices[i];
    })) << name;

    auto const get_score = [&](std::string_view s) {
      return adr::get_match_score(s, query, ctx.sift4_offset_arr_,
                                  ctx.normalize_buf_, ctx.phrase_mem_,
                                  ctx.s_tokens_mem_, ctx.q_tokens_mem_);
    };
    EXPECT_EQ(get_score(query), get_score(name)) << name;
  }
}
