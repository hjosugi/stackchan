#pragma once
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <string>
#include <string_view>

// UTF-8 記事の表示専用。スクリプト、リンク、外部画像は実行・取得しない。
namespace reader {
using View = std::string_view;

inline char lower(char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; }
inline bool equal(View a, View b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) if (lower(a[i]) != lower(b[i])) return false;
  return true;
}

inline bool httpsSource(View url) {
  if (url.size() > 2048 || url.substr(0, 8) != "https://") return false;
  for (unsigned char c : url) if (c <= 32 || c == 127 || c == '\\') return false;
  auto host = url.substr(8);
  host = host.substr(0, host.find_first_of("/?#"));
  return !host.empty() && host.front() != ':' && host.find('@') == View::npos;
}

inline size_t utf8Length(View text) {
  const unsigned char first = text[0];
  if (first < 128) return 1;
  size_t n = first < 0xc2 ? 0 : first < 0xe0 ? 2 : first < 0xf0 ? 3 : first < 0xf5 ? 4 : 0;
  if (!n || n > text.size()) return 0;
  for (size_t i = 1; i < n; ++i)
    if ((static_cast<unsigned char>(text[i]) & 0xc0) != 0x80) return 0;
  const unsigned char next = text[1];
  if ((first == 0xe0 && next < 0xa0) || (first == 0xed && next >= 0xa0) ||
      (first == 0xf0 && next < 0x90) || (first == 0xf4 && next >= 0x90)) return 0;
  return n;
}

inline bool validUtf8(View text, bool clipped) {
  while (!text.empty()) {
    const size_t n = utf8Length(text);
    if (!n) {
      // 受信上限が文字の途中なら、不完全な末尾だけを「extract」で落とす。
      const unsigned char first = text.front();
      const size_t expected = first < 0xc2 ? 0 : first < 0xe0 ? 2 : first < 0xf0 ? 3 : first < 0xf5 ? 4 : 0;
      if (!clipped || text.size() >= expected) return false;
      for (size_t i = 1; i < text.size(); ++i)
        if ((static_cast<unsigned char>(text[i]) & 0xc0) != 0x80) return false;
      return true;
    }
    if (text.front() == 0) return false;
    text.remove_prefix(n);
  }
  return true;
}

// 字句の終端を探す。引用符付き属性に含まれる「>」を読み飛ばす。
inline size_t tagEnd(View s) {
  char quote = 0;
  for (size_t i = 1; i < s.size(); ++i) {
    char c = s[i];
    if (quote) { if (c == quote) quote = 0; }
    else if (c == '"' || c == '\'') quote = c;
    else if (c == '>') return i;
  }
  return View::npos;
}

inline uint32_t entity(View name) {
  if (name == "lt") return '<';
  if (name == "gt") return '>';
  if (name == "amp") return '&';
  if (name == "quot") return '"';
  if (name == "apos") return '\'';
  if (name == "nbsp") return ' ';
  if (name.size() < 2 || name.front() != '#') return 0;
  name.remove_prefix(1);
  bool hex = lower(name.front()) == 'x';
  if (hex) name.remove_prefix(1);
  uint32_t code = 0;
  auto end = name.data() + name.size();
  auto result = std::from_chars(name.data(), end, code, hex ? 16 : 10);
  if (result.ec != std::errc{} || result.ptr != end || code < 32 || code > 0x10ffff ||
      (code >= 0xd800 && code <= 0xdfff) || (code >= 0x7f && code < 0xa0)) return 0;
  return code;
}

inline size_t encode(uint32_t cp, char* buf) {
  if (cp < 128) { buf[0] = char(cp); return 1; }
  size_t n = cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
  for (size_t i = n - 1; i; --i) { buf[i] = char(0x80 | (cp & 63)); cp >>= 6; }
  buf[0] = char((n == 2 ? 0xc0 : n == 3 ? 0xe0 : 0xf0) | cp);
  return n;
}

inline bool hiddenTag(View tag) {
  return equal(tag,"head") || equal(tag,"script") || equal(tag,"style") ||
         equal(tag,"noscript") || equal(tag,"template") || equal(tag,"svg");
}

inline bool blockTag(View tag) {
  return equal(tag,"p") || equal(tag,"br") || equal(tag,"div") || equal(tag,"li") ||
         equal(tag,"tr") || equal(tag,"article") || equal(tag,"section") ||
         (tag.size() == 2 && lower(tag[0]) == 'h' && tag[1] >= '1' && tag[1] <= '6');
}

inline size_t afterHidden(View source, View tag) {
  size_t pos = 0;
  while ((pos = source.find("</", pos)) != View::npos) {
    pos += 2;
    const size_t end = pos + tag.size();
    if (end < source.size() && equal(source.substr(pos, tag.size()), tag) &&
        (source[end] == '>' || static_cast<unsigned char>(source[end]) <= ' ')) {
      size_t close = source.find('>', end);
      if (close != View::npos) return close + 1;
    }
  }
  return source.size();
}

inline std::string extract(View source, bool html, size_t limit, bool& clipped) {
  std::string out;
  out.reserve(std::min(limit, source.size()));
  char gap = 0;
  while (!source.empty()) {
    if (html && source.substr(0, 4) == "<!--") {
      auto end = source.find("-->", 4);
      if (end == View::npos) break;
      source.remove_prefix(end + 3);
      continue;
    }
    if (html && source.size() > 1 && source[0] == '<' &&
        (source[1] == '/' || source[1] == '!' || (lower(source[1]) >= 'a' && lower(source[1]) <= 'z'))) {
      size_t end = tagEnd(source);
      if (end == View::npos) break;
      bool closing = source[1] == '/';
      auto tag = source.substr(1 + closing, end - 1 - closing);
      tag = tag.substr(0, tag.find_first_of(" \n\t\r/"));
      source.remove_prefix(end + 1);
      if (!closing && hiddenTag(tag)) source.remove_prefix(afterHidden(source, tag));
      if (blockTag(tag)) gap = '\n';
      continue;
    }
    size_t n = utf8Length(source);
    if (!n) { source.remove_prefix(1); continue; }
    char decoded[4];
    View glyph = source.substr(0, n);
    if (html && glyph == "&") {
      size_t semi = source.substr(0, 14).find(';');
      auto cp = semi == View::npos ? 0 : entity(source.substr(1, semi - 1));
      if (cp) { glyph = View(decoded, encode(cp, decoded)); n = semi + 1; }
    }
    source.remove_prefix(n);
    if (glyph == " " || glyph == "\n" || glyph == "\r" || glyph == "\t" || glyph == "\xc2\xa0") {
      if (!html && glyph == "\n") gap = '\n';
      else if (!gap) gap = ' ';
      continue;
    }
    if (static_cast<unsigned char>(glyph[0]) < 32 || glyph[0] == 127) continue;
    bool insertGap = gap && !out.empty();
    if (out.size() + insertGap + glyph.size() > limit) { clipped = true; break; }
    if (insertGap) out.push_back(gap);
    gap = 0;
    out.append(glyph);
  }
  return out;
}
}  // namespace reader
