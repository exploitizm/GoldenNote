// youtube-tv - The signature/"n" descrambler and the cipher-only format parser.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The player JS comes in two shapes. A plain build names its helpers directly
// from the "signature"/"n" setters. Today's TV build obfuscates them: a
// ";".split(";") string table, an operation table of splice/reverse/swap, and
// one dispatcher that drives them. A helper only counts as the throttle when
// an "n" call site reaches it; the TV build's dispatcher is reached from the
// cipher setter, so its "n" value is left alone. Both are pinned here without
// a network, with scripts we wrote ourselves in those two shapes.

#include "yt/decipher.hpp"
#include "yt/innertube.hpp"

#include "core/save_file.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cctype>
#include <chrono>
#include <random>
#include <string>
#include <string_view>

namespace
{

const char *const kPlayerJs = R"JS(
var jZ={Xq:function(a,b){a.splice(0,b)},Mv:function(a,b){var c=a[0];a[0]=a[b%a.length];a[b%a.length]=c}};
var ns=function(a){a=a.split("");jZ.Xq(a,2);a=a.reverse();jZ.Mv(a,3);a=a.slice(1);return a.join("")};
var Th=function(a){a=a.split("");a=a.slice(1);a=a.reverse();return a.join("")};
function url(a){a.set("signature",encodeURIComponent(ns(decodeURIComponent(a.get("s")))));a.set("n",Th(a.get("n")))}
)JS";

std::string fixture(const char *name)
{
    std::string data;
    const std::string path = std::string(HUI_SOURCE_DIR) + "/tests/fixtures/" + name;
    EXPECT_TRUE(hui::save::read_file(path, &data)) << path;
    return data;
}

TEST(Decipher, DescramblesTheSignatureAndTheThrottle)
{
    yt::Descrambler descrambler;
    std::string error;
    ASSERT_TRUE(descrambler.prepare_js(kPlayerJs, &error)) << error;
    EXPECT_TRUE(descrambler.ready());

    const std::string url =
        "https://rr1---sn-example.googlevideo.com/videoplayback?itag=137&n=abcdef";

    // splice(0,2) + reverse + swap(0, 3) + slice(1).
    const std::string first = descrambler.descramble(url, "abcdef", "sig", &error);
    EXPECT_EQ(first,
              "https://rr1---sn-example.googlevideo.com/videoplayback?itag=137&n=fedcb&sig=edf")
        << error;

    const std::string second = descrambler.descramble(url, "0123456789", "sig", &error);
    EXPECT_EQ(second,
              "https://rr1---sn-example.googlevideo.com/videoplayback?itag=137&n=fedcb&sig=8795432")
        << error;
}

TEST(Decipher, RefusesAnUnknownOperationWithItsText)
{
    const char *const hostile = R"JS(
var ns=function(a){a=a.split("");a=a.map(a);return a.join("")};
function url(a){a.set("signature",ns(a.get("s")));a.set("n",ns(a.get("n")))}
)JS";
    yt::Descrambler descrambler;
    std::string error;
    EXPECT_FALSE(descrambler.prepare_js(hostile, &error));
    EXPECT_NE(error.find("unsupported"), std::string::npos) << error;
    EXPECT_NE(error.find(".map("), std::string::npos) << error;
    EXPECT_FALSE(descrambler.ready());
}

TEST(Decipher, RunsTheSignatureHelperHiddenInTablesAndLeavesTheThrottleAlone)
{
    yt::Descrambler descrambler;
    std::string error;
    ASSERT_TRUE(descrambler.prepare_js(fixture("player_js_tables.js"), &error)) << error;
    EXPECT_TRUE(descrambler.ready());

    // The script's dispatcher is reached from the signature setter, not from an "n" call
    // site, and what reads "n" is nothing this subset can run. No throttle helper is proven,
    // so the URL stays byte-for-byte what it was, the path segment and the query included.
    const std::string url = "https://rr1---sn-example.googlevideo.com/n/abcdefghij/videoplayback"
                            "?itag=137&n=abcdefghij";
    EXPECT_EQ(descrambler.descramble(url, "", "", &error), url);
    EXPECT_TRUE(error.empty()) << error;

    // Worked out by hand from the script, whose only call is Mixer(13,413,...):
    //     0123456789abcdef=
    //     3456789abcdef=       chop 3
    //     8456739abcdef=       swap the first with number 5
    //     =fedcba9376548       flip
    //     afedcb=9376548       swap the first with number 20, which is 6 of 14
    //     fedcb=9376548        chop 1
    // The "=" is escaped in a URL.
    EXPECT_EQ(descrambler.descramble(url, "0123456789abcdef=", "sig", &error),
              url + "&sig=fedcb%3D9376548")
        << error;
    // Another length takes another letter in the second swap: 20 is 6 of 7.
    //     abcdefghij, defghij, iefghdj, jdhgfei, idhgfej, dhgfej
    EXPECT_EQ(descrambler.descramble(url, "abcdefghij", "sig", &error), url + "&sig=dhgfej")
        << error;
}

// Every "from" that stands as a whole name.
std::string renamed(const std::string &script, std::string_view from, std::string_view to)
{
    const auto part_of_name = [&script](std::size_t at)
    {
        const std::string_view more = "_$";
        return at < script.size() && (std::isalnum(static_cast<unsigned char>(script[at])) != 0 ||
                                      more.find(script[at]) != std::string_view::npos);
    };
    std::string out;
    std::size_t at = 0;
    while (at < script.size())
    {
        if (script.compare(at, from.size(), from) == 0 && (at == 0 || !part_of_name(at - 1)) &&
            !part_of_name(at + from.size()))
        {
            out += to;
            at += from.size();
        }
        else
            out += script[at++];
    }
    return out;
}

std::string replaced(std::string script, std::string_view from, std::string_view to)
{
    const std::size_t at = script.find(from);
    EXPECT_NE(at, std::string::npos) << from;
    return at == std::string::npos ? script : script.replace(at, from.size(), to);
}

constexpr const char *kAddress = "https://x.example/v?a=1";

// What the script makes of a signature; the reason in brackets when nothing.
std::string signature(std::string_view script, std::string_view s)
{
    yt::Descrambler descrambler;
    std::string error;
    if (!descrambler.prepare_js(script, &error))
        return "[" + error + "]";
    const std::string url = descrambler.descramble(kAddress, s, "sig", &error);
    const std::string front = std::string(kAddress) + "&sig=";
    return url.compare(0, front.size(), front) == 0 ? url.substr(front.size()) : "[" + error + "]";
}

// The two answers of player_js_tables.js that are worked out by hand above.
void expect_the_answers(std::string_view script)
{
    EXPECT_EQ(signature(script, "0123456789abcdef="), "fedcb%3D9376548");
    EXPECT_EQ(signature(script, "abcdefghij"), "dhgfej");
}

TEST(Decipher, FindsTheHelperWhateverItsTablesAreCalled)
{
    // The string table, the operation table, the dispatcher.
    constexpr std::array<std::array<const char *, 3>, 14> kNames = {{{"e", "Ue", "We"},
                                                                     {"k", "qo", "vu"},
                                                                     {"$", "_", "a$"},
                                                                     {"_", "$", "$_"},
                                                                     {"D", "ND", "zND"},
                                                                     {"ND", "D", "DN"},
                                                                     {"$$", "$", "$$$"},
                                                                     {"_$1", "$_1", "_1"},
                                                                     {"Q", "b", "c"},
                                                                     {"cu", "k7", "Po"},
                                                                     {"aaa", "aa", "a"},
                                                                     {"T9", "T", "T99"},
                                                                     {"words", "Ops", "Dispatch"},
                                                                     {"split", "join", "e"}}};
    const std::string script = fixture("player_js_tables.js");
    for (const auto &names : kNames)
    {
        SCOPED_TRACE(std::string(names[0]) + " " + names[1] + " " + names[2]);
        std::string other = renamed(script, "Mixer", names[2]);
        other = renamed(other, "Deck", names[1]);
        expect_the_answers(renamed(other, "tape", names[0]));
    }
}

TEST(Decipher, ReadsTheStringTableInAnyQuotesAndWithAnySeparator)
{
    const std::string script = fixture("player_js_tables.js");
    const std::string table = "'join;;flip;n;swap;signature;get;chop;s;split;set'";
    for (const char separator : {';', ',', '{', '}', '|', ' '})
    {
        for (const char quote : {'"', '\''})
        {
            SCOPED_TRACE(std::string(1, separator) + quote);
            std::string words = table;
            for (char &ch : words)
                ch = ch == ';' ? separator : (ch == '\'' ? quote : ch);
            const std::string other = quote == '"' ? "'" : "\"";
            expect_the_answers(
                replaced(script, table + ".split(\";\")",
                         words + ".split(" + other + std::string(1, separator) + other + ")"));
        }
    }
    // Another list in front of it is not the table.
    expect_the_answers("var list=\"a;b;c\".split(\";\");" + script);
}

TEST(Decipher, FindsTheHelperDeclaredOrCalledInAnotherWay)
{
    const std::string script = fixture("player_js_tables.js");
    expect_the_answers(replaced(replaced(script, "var Mixer=function(", "function Mixer("),
                                "return text};\n", "return text}\n"));
    // 13,1E3: the minifier shortens round numbers.
    expect_the_answers(replaced(replaced(script, "Mixer(13,413,", "Mixer(13,1E3,"),
                                "(job,key,text){var row;", "(job,key,text){var row;key-=587;"));
    // No selector at all.
    expect_the_answers(replaced(replaced(script, "Mixer(13,413,", "Mixer("), "(job,key,text){",
                                "(text){var job=13,key=413;"));
    // Through a variable, under a name that only the answer knows.
    expect_the_answers(replaced(
        script, "address[tape[10]](tape[5],Mixer(13,413,address[tape[6]](tape[8])));",
        "var v=Mixer(13,413,address.s);address[tape[10]](address.sp,encodeURIComponent(v));"));
}

// A second function that fits: it only turns the letters round.
const char *const kSecond = "var Other=function(job,key,text){var row=text[tape[9]](tape[1]);"
                            "Deck[tape[2]](row);return row[tape[0]](tape[1])};";

TEST(Decipher, TakesTheOneTheSignatureSetterCallsWhenTwoFit)
{
    const std::string script = fixture("player_js_tables.js");
    for (const char *use : {
             "",                                                      // never called
             "function more(a){a.keep(Other(1,2,a.s))}",              // not set
             "function more(a){a.set(\"n\",Other(1,2,a.s))}",         // set as something else
             "function more(a){a.set(a.sp,Other(1,2,a.s))}",          // set as who knows what
             "function more(a){var b=Other(1,2,a.s);a.set(a.sp,b)}",  // the same in two steps
             "function more(a){a[tape[10]](tape[3],Other(1,2,a.s))}", // "n", in the table
         })
    {
        SCOPED_TRACE(use);
        expect_the_answers(std::string(kSecond) + use + script);
        expect_the_answers(script + kSecond + use);
    }
    // Two that always agree are one.
    const std::size_t begin = script.find("var Mixer=");
    const std::string copy = script.substr(begin, script.find("function load") - begin);
    expect_the_answers(renamed(copy, "Mixer", "Twin") + script +
                       "function more(a){a.set(\"signature\",Twin(13,413,a.s))}");
}

TEST(Decipher, RefusesToGuessBetweenTwo)
{
    const std::string script = fixture("player_js_tables.js");
    const std::string both =
        script + kSecond + "function more(a){a.set(\"signature\",Other(1,2,a.s))}";
    EXPECT_NE(signature(both, "abcdefghij").find("none is certain"), std::string::npos)
        << signature(both, "abcdefghij");
    const std::string neither = replaced(script, "address[tape[10]](tape[5],", "address.keep(") +
                                kSecond + "function more(a){a.keep(Other(1,2,a.s))}";
    EXPECT_NE(signature(neither, "abcdefghij").find("none is certain"), std::string::npos)
        << signature(neither, "abcdefghij");
}

TEST(Decipher, SaysWhyWhenNothingFits)
{
    const std::string script = fixture("player_js_tables.js");
    // Its branch is never taken: the text comes back as it was.
    const std::string idle =
        signature(replaced(script, "(job&6)===4", "(job&6)===5"), "abcdefghij");
    EXPECT_NE(idle.find("none works"), std::string::npos) << idle;
    // A name that only ends like the table's is another one.
    const std::string answer = signature(replaced(script, "Deck={", "eck={"), "abcdefghij");
    EXPECT_EQ(answer.front(), '[') << answer;

    // With a throttle helper the script is of use, but not for a locked address.
    yt::Descrambler descrambler;
    std::string error;
    ASSERT_TRUE(
        descrambler.prepare_js("var nt=function(a){for(var b=0;b<2;b++)a=a.slice(1);return a};"
                               "function fix(u){u.set(\"n\",nt(u.get(\"n\")))}",
                               &error))
        << error;
    EXPECT_EQ(descrambler.descramble("https://x.example/v?n=abcd", "", "", &error),
              "https://x.example/v?n=cd");
    EXPECT_EQ(descrambler.descramble("https://x.example/v?n=abcd", "abcd", "sig", &error), "");
    EXPECT_NE(error.find("signature"), std::string::npos) << error;
}

TEST(Decipher, SurvivesAScriptThatIsCutOff)
{
    const std::string script = fixture("player_js_tables.js");
    const std::size_t dispatcher_end = script.find("function load");
    for (std::size_t length = 0; length <= script.size(); ++length)
    {
        const std::string answer = signature(script.substr(0, length), "abcdefghij");
        // Either the right answer or none.
        if (answer.empty() || answer.front() != '[')
        {
            EXPECT_EQ(answer, "dhgfej") << length;
            EXPECT_GT(length, dispatcher_end);
        }
    }
}

TEST(Decipher, SurvivesRandomChangesOfTheScript)
{
    // Pieces that mean something to the parser, next to any byte.
    constexpr std::array<std::string_view, 30> kPieces = {
        "(",         ")",       "[",      "]",        "{",       "}",         "\"",   "'",
        "`",         "//",      "/*",     ";",        ",",       "=",         "+=",   "!",
        "-",         "%-1",     "1E99",   "while(1)", "for(;;)", "return ",   "var ", "function",
        "row+=row;", "tape[9]", "Mixer(", "Deck[",    "\\",      "=function("};
    const std::string tables = fixture("player_js_tables.js");
    const std::string plain = kPlayerJs;
    std::mt19937 random(60);
    const auto below = [&random](std::size_t limit) { return random() % limit; };
    const auto start = std::chrono::steady_clock::now();
    for (int round = 0; round < 6000; ++round)
    {
        std::string script = round % 3 == 0 ? plain : tables;
        for (std::size_t changes = 1 + below(4); changes > 0; --changes)
        {
            const std::size_t at = below(script.size());
            switch (below(5))
            {
            case 0:
                script[at] = static_cast<char>(below(256));
                break;
            case 1:
                script.erase(at, 1 + below(20));
                break;
            case 2:
                script.insert(at, kPieces[below(kPieces.size())]);
                break;
            case 3:
                script.insert(at, script.substr(below(script.size()), below(200)));
                break;
            default:
                script[at] = script[below(script.size())];
                break;
            }
        }
        signature(script, "0123456789abcdef=");
    }
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(60));
}

std::string repeated(std::string_view piece, std::size_t size)
{
    std::string out;
    while (out.size() + piece.size() <= size)
        out += piece;
    return out;
}

TEST(Decipher, SurvivesAHostileScript)
{
    const auto helper = [](const std::string &body)
    { return "var f=function(a){" + body + "};function u(a){a.set(\"signature\",f(a.s))}"; };
    const std::string split = "a=a.split(\"\");a.join(\"\");";
    const std::string x = "var b=a;";
    const std::size_t large = 100000; // twice fits the longest helper
    const std::size_t file = 3u << 20;
    const std::string tables = fixture("player_js_tables.js");
    const std::array<std::string, 24> kScripts = {
        // Too deep for the stack.
        helper(split + "return " + repeated("(", large) + "a" + repeated(")", large)),
        helper(split + "return " + repeated("!", large) + "a"),
        helper(split + repeated("{", large) + repeated("}", large)),
        helper(split + repeated("if(1)", large) + "a=a"),
        helper(split + repeated("a[", large) + "0" + repeated("]", large)),
        helper(split + "return f(\"a\")"),
        // Without an end.
        helper(split + "while(1){}"), helper(split + "for(;;);"),
        helper(split + "while(1)" + repeated(" ", large) + "a"),
        helper(split + "while(1){a.b" + repeated("z", large) + "}"),
        // Growing.
        helper(split + x + "b=\"ab\";while(1)b+=b;"), helper(split + x + "b=\"ab\";while(1)b=b+b;"),
        helper(split + x + "b=\"%%\";while(1)b=escape(b);"),
        helper(split + x + "b=\"ab\";while(1)b=b.replace(\"a\",b);"),
        helper(split + x + "b=\"ab\";while(1)b=b.split(\"\").join(b);"),
        // Numbers that no integer holds.
        helper(split + "var c=1E300*1E300;c=c%-1;c=(0-1E300)%-1;c=(c-c)|1E99;c=c<<31;"
                       "return String.fromCharCode(1E300)"),
        // Long to search.
        repeated("a={", file), repeated("function a(){", file), repeated("a=function(){", file),
        repeated("Mixer(", file / 2) + tables, repeated("a=\"", file),
        tables + repeated("var Mixer=function(a,b,c){Deck[tape[0]](c)};", file),
        tables + repeated("b={a:function(a){a[0]%1}};", file),
        tables + repeated("function u(a){a.set(\"signature\",q(Mixer(1,2,a)))}", file)};
    for (std::size_t index = 0; index < kScripts.size(); ++index)
    {
        SCOPED_TRACE(index);
        const auto start = std::chrono::steady_clock::now();
        signature(kScripts[index], "0123456789abcdef=");
        const auto took = std::chrono::steady_clock::now() - start;
        EXPECT_LT(took, std::chrono::seconds(20));
    }
}

TEST(Decipher, ThrottlesTheQueryAndThePathOnlyWhenTheNHelperIsProven)
{
    // A build whose "n" setter reaches an interpretable helper: only then does
    // descramble touch the throttle value, in whichever shape it is served.
    const char *const throttled = R"JS(
var nt=function(a){a=a.split("");a=a.reverse();a=a.slice(1);return a.join("")};
function fix(u){u.set("n",nt(u.get("n")))}
)JS";
    yt::Descrambler descrambler;
    std::string error;
    ASSERT_TRUE(descrambler.prepare_js(throttled, &error)) << error;

    const std::string url =
        "https://rr1---sn-example.googlevideo.com/n/abcdef/videoplayback?itag=137&n=abcdef";
    std::string throttle_error;
    const std::string out = descrambler.descramble(url, "", "", &throttle_error);
    ASSERT_TRUE(throttle_error.empty()) << throttle_error;
    // reverse("abcdef") = "fedcba", then slice(1) = "edcba": both the query
    // parameter and the path segment carry the transformed value.
    EXPECT_EQ(out,
              "https://rr1---sn-example.googlevideo.com/n/edcba/videoplayback?itag=137&n=edcba");
}

TEST(Decipher, PlayerResponseKeepsACipheredFormatAndTheJsUrl)
{
    yt::VideoInfo info;
    ASSERT_TRUE(yt::parse_video_info(fixture("player_cipher.json"), &info)) << info.error;
    ASSERT_EQ(info.formats.size(), 3u);

    // The cipher-only video format is kept: base URL, s/sp and the marker.
    const yt::Format *ciphered = nullptr;
    for (const yt::Format &format : info.formats)
    {
        if (format.ciphered)
        {
            ciphered = &format;
            break; // the first ciphered format is the one described below
        }
    }
    ASSERT_NE(ciphered, nullptr);
    EXPECT_EQ(ciphered->itag, 137);
    EXPECT_EQ(ciphered->codec, yt::Codec::avc);
    EXPECT_EQ(ciphered->url,
              "https://rr1---sn-example.googlevideo.com/videoplayback?itag=137&n=abcdef");
    EXPECT_EQ(ciphered->cipher_url, ciphered->url);
    EXPECT_EQ(ciphered->cipher_s, "abcdef");
    EXPECT_EQ(ciphered->cipher_sp, "sig");

    // A plain format next to it stays plain.
    EXPECT_FALSE(info.formats[2].ciphered);
    EXPECT_EQ(info.formats[2].codec, yt::Codec::opus);

    EXPECT_EQ(info.player_js_url,
              "https://www.youtube.com/s/player/abc123/tv-player-ias.vflset/tv-player-ias.js");

    EXPECT_EQ(yt::format_summary(info.formats),
              "3 formats: 1 avc, 1 vp9, 0 av1, 1 other, 1 plain, 2 ciphered, max 1080p, "
              "host rr1---sn-example.googlevideo.com");

    // The parsed cipher and the trimmed player JS descramble end to end.
    yt::Descrambler descrambler;
    std::string error;
    ASSERT_TRUE(descrambler.prepare_js(kPlayerJs, &error)) << error;
    EXPECT_EQ(
        descrambler.descramble(ciphered->url, ciphered->cipher_s, ciphered->cipher_sp, &error),
        "https://rr1---sn-example.googlevideo.com/videoplayback?itag=137&n=fedcb&sig=edf")
        << error;
}

TEST(Decipher, ReadsTheLegacyCipherFieldAndBuildsTheJsHashUrl)
{
    const std::string json =
        R"({"playabilityStatus":{"status":"OK"},"assets":{"jsUrlHash":"hash7"},)"
        R"("streamingData":{"adaptiveFormats":[{"itag":248,)"
        R"("cipher":"url=https%3A%2F%2Fx.googlevideo.com%2Fv%3Fitag%3D248&s=zz&sp=signature",)"
        R"("mimeType":"video/webm; codecs=\"vp9\"","width":1920,"height":1080}]}})";
    yt::VideoInfo info;
    ASSERT_TRUE(yt::parse_video_info(json, &info)) << info.error;
    ASSERT_EQ(info.formats.size(), 1u);
    EXPECT_TRUE(info.formats[0].ciphered);
    EXPECT_EQ(info.formats[0].url, "https://x.googlevideo.com/v?itag=248");
    EXPECT_EQ(info.formats[0].cipher_s, "zz");
    EXPECT_EQ(info.formats[0].cipher_sp, "signature");
    EXPECT_EQ(info.player_js_url,
              "https://www.youtube.com/s/player/hash7/tv-player-ias.vflset/tv-player-ias.js");
}

} // namespace
