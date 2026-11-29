#include "Text.hh"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <phosg/Filesystem.hh>
#include <algorithm>
#include <phosg/Strings.hh>
#include <vector>

const iconv_t TextTranscoder::INVALID_IC = (iconv_t)(-1);
const size_t TextTranscoder::FAILURE_RESULT = static_cast<size_t>(-1);

TextTranscoder::TextTranscoder(const char* to, const char* from) : ic(iconv_open(to, from)) {
  if (ic == this->INVALID_IC) {
    throw std::runtime_error(std::format("failed to initialize {} -> {} text converter: {}",
        from, to, phosg::string_for_error(errno)));
  }
}

TextTranscoder::~TextTranscoder() {
  iconv_close(this->ic);
}

size_t TextTranscoder::bytes_before_custom(const void*, size_t size) const {
  return size;
}

size_t TextTranscoder::convert(char** dest, size_t* dest_bytes, const void** src, size_t* src_bytes) {
  // Some iconv implementations accept Sega's custom bytes as private-use
  // Unicode. Stop before them so the existing custom handler takes precedence.
  size_t prefix_bytes = this->bytes_before_custom(*src, *src_bytes);
  if (!prefix_bytes) {
    errno = EILSEQ;
    return this->FAILURE_RESULT;
  }
  size_t remaining = prefix_bytes;
  size_t result = iconv(this->ic, reinterpret_cast<char**>(const_cast<void**>(src)),
      &remaining, dest, dest_bytes);
  *src_bytes -= prefix_bytes - remaining;
  return result;
}

TextTranscoder::Result TextTranscoder::operator()(
    void* dest, size_t dest_bytes, const void* src, size_t src_bytes, bool truncate_oversize_result) {
  // Clear any conversion state left over from the previous call
  iconv(this->ic, nullptr, nullptr, nullptr, nullptr);

  void* orig_dest = dest;
  const void* orig_src = src;
  while (src_bytes > 0) {
    size_t src_bytes_before = src_bytes;
    size_t ret = this->convert(
        reinterpret_cast<char**>(&dest),
        &dest_bytes, &src, &src_bytes);

    size_t bytes_read = reinterpret_cast<const char*>(src) - reinterpret_cast<const char*>(orig_src);
    if (ret == this->FAILURE_RESULT) {
      switch (errno) {
        case EILSEQ: {
          std::string custom_result = this->on_untranslatable(&src, &src_bytes);
          if (custom_result.empty()) {
            throw std::runtime_error(std::format("untranslatable character at position 0x{:X}", bytes_read));
          } else if (custom_result.size() <= dest_bytes) {
            memcpy(dest, custom_result.data(), custom_result.size());
            dest = reinterpret_cast<char*>(dest) + custom_result.size();
            dest_bytes -= custom_result.size();
          } else if (!truncate_oversize_result) {
            throw std::runtime_error("string does not fit in buffer");
          }
          break;
        }
        case EINVAL:
          throw std::runtime_error(std::format("incomplete multibyte sequence at position 0x{:X}", bytes_read));
        case E2BIG:
          if (!truncate_oversize_result) {
            throw std::runtime_error("string does not fit in buffer");
          } else {
            src_bytes = 0;
            break;
          }
        default:
          throw std::runtime_error("transcoding failed: " + phosg::string_for_error(errno));
      }
    } else if (src_bytes_before == src_bytes) {
      throw std::runtime_error("could not transcode any characters");
    }
  }

  size_t bytes_read = reinterpret_cast<const char*>(src) - reinterpret_cast<const char*>(orig_src);
  size_t bytes_written = reinterpret_cast<char*>(dest) - reinterpret_cast<char*>(orig_dest);
  return Result{.bytes_read = bytes_read, .bytes_written = bytes_written};
}

std::string TextTranscoder::operator()(const void* src, size_t src_bytes) {
  // Clear any conversion state left over from the previous call
  iconv(this->ic, nullptr, nullptr, nullptr, nullptr);

  const void* orig_src = src;
  std::deque<std::string> blocks;
  while (src_bytes > 0) {
    // Assume 2x input size on average, but always allocate at least 8 bytes
    std::string& block = blocks.emplace_back(std::max<size_t>((src_bytes << 1), 8), '\0');
    char* dest = block.data();
    size_t dest_size = block.size();
    size_t src_bytes_before = src_bytes;
    size_t ret = this->convert(&dest, &dest_size, &src, &src_bytes);
    block.resize(block.size() - dest_size);

    size_t bytes_read = reinterpret_cast<const char*>(src) - reinterpret_cast<const char*>(orig_src);
    if (ret == this->FAILURE_RESULT) {
      switch (errno) {
        case EILSEQ: {
          std::string custom_result = this->on_untranslatable(&src, &src_bytes);
          if (custom_result.empty()) {
            throw std::runtime_error(std::format("untranslatable character at position {}", bytes_read));
          }
          blocks.emplace_back(std::move(custom_result));
          break;
        }
        case EINVAL:
          throw std::runtime_error(std::format("incomplete multibyte sequence at position {}", bytes_read));
        case E2BIG:
          break;
        default:
          throw std::runtime_error("transcoding failed: " + phosg::string_for_error(errno));
      }
    } else if (src_bytes_before == src_bytes) {
      throw std::runtime_error("could not transcode any characters");
    }
  }

  return phosg::join(blocks, "");
}

std::string TextTranscoder::operator()(std::string_view data) {
  return this->operator()(data.data(), data.size());
}

std::string TextTranscoder::on_untranslatable(const void**, size_t*) const {
  return "";
}

TextTranscoderCustomSJISToUTF8::TextTranscoderCustomSJISToUTF8() : TextTranscoder("UTF-8", "SHIFT_JIS") {}

size_t TextTranscoderCustomSJISToUTF8::bytes_before_custom(const void* vsrc, size_t size) const {
  const auto* src = reinterpret_cast<const uint8_t*>(vsrc);
  for (size_t offset = 0; offset < size;) {
    uint8_t ch = src[offset];
    if (ch == 0xF0 && offset + 1 < size && src[offset + 1] >= 0x40 && src[offset + 1] <= 0x64) {
      return offset;
    }
    // Do not mistake a trail byte for the start of a custom character.
    bool lead = (ch >= 0x81 && ch <= 0x9F) || (ch >= 0xE0 && ch <= 0xFC);
    offset += lead && offset + 1 < size ? 2 : 1;
  }
  return size;
}

std::string encode_utf8_char(uint32_t ch) {
  std::string ret;
  if (ch < 0x80) {
    ret.push_back(ch);
  } else if (ch < 0x800) {
    ret.push_back(0xC0 | (ch >> 6));
    ret.push_back(0x80 | (ch & 0x3F));
  } else if (ch < 0x10000) {
    ret.push_back(0xE0 | (ch >> 12));
    ret.push_back(0x80 | ((ch >> 6) & 0x3F));
    ret.push_back(0x80 | (ch & 0x3F));
  } else if (ch < 0x110000) {
    ret.push_back(0xF0 | (ch >> 18));
    ret.push_back(0x80 | ((ch >> 12) & 0x3F));
    ret.push_back(0x80 | ((ch >> 6) & 0x3F));
    ret.push_back(0x80 | (ch & 0x3F));
  } else {
    throw std::runtime_error("unencodable Unicode code point");
  }
  return ret;
}

uint32_t decode_utf8_char(const void** vdata, size_t* size) {
  if (*size == 0) {
    throw std::runtime_error("incomplete UTF-8 character");
  }

  const uint8_t* data = reinterpret_cast<const uint8_t*>(*vdata);
  if (!(data[0] & 0x80)) {
    (*size)--;
    *vdata = data + 1;
    return *data;
  } else if ((data[0] & 0xE0) == 0xC0) {
    if ((*size < 2) || ((data[1] & 0xC0) != 0x80)) {
      throw std::runtime_error("incomplete UTF-8 character");
    }
    (*size) -= 2;
    *vdata = data + 2;
    return ((data[0] & 0x1F) << 6) | (data[1] & 0x3F);
  } else if ((data[0] & 0xF0) == 0xE0) {
    if ((*size < 3) || ((data[1] & 0xC0) != 0x80) || ((data[2] & 0xC0) != 0x80)) {
      throw std::runtime_error("incomplete UTF-8 character");
    }
    (*size) -= 3;
    *vdata = data + 3;
    return ((data[0] & 0x0F) << 12) | ((data[1] & 0x3F) << 6) | (data[2] & 0x3F);
  } else if ((data[0] & 0xF8) == 0xF0) {
    if ((*size < 4) || ((data[1] & 0xC0) != 0x80) || ((data[2] & 0xC0) != 0x80) || ((data[3] & 0xC0) != 0x80)) {
      throw std::runtime_error("incomplete UTF-8 character");
    }
    (*size) -= 4;
    *vdata = data + 4;
    return ((data[0] & 0x07) << 18) | ((data[1] & 0x3F) << 12) | ((data[2] & 0x3F) << 6) | (data[3] & 0x3F);
  } else {
    throw std::runtime_error("invalid UTF-8 character");
  }
}

std::string TextTranscoderCustomSJISToUTF8::on_untranslatable(const void** vsrc, size_t* size) const {
  // Sega implemented some nonstandard Shift-JIS characters on PSO GC (and probably XB as well): the heart symbol,
  // encoded as F040, and the PSO font, encoded as F041-F064. Some iconv implementations map these to private-use
  // Unicode, so we intercept them before conversion and handle them manually here. We convert them to
  // actual UTF-8 symbols:
  //   F040 (heart symbol) -> U+2665 (heart suit symbol)
  //   F041 (PSO font number 0) -> 24EA (circled digit zero)
  //   F042-F04A (PSO font numbers 1-9) -> 2460-2468 (circled digits 1-9)
  //   F04B-F064 (PSO font letters) -> 1D4D0-1D4E9 (script letters A-Z)

  const uint8_t* src = reinterpret_cast<const uint8_t*>(*vsrc);
  if ((*size < 2) || (src[0] != 0xF0)) {
    return "";
  }

  std::string ret;
  if (src[1] < 0x40) {
    return "";
  } else if (src[1] == 0x40) { // F040 -> U+2665
    ret = encode_utf8_char(0x2665);
  } else if (src[1] == 0x41) { // F041 -> U+24EA
    ret = encode_utf8_char(0x24EA);
  } else if (src[1] <= 0x4A) { // F042-F04A -> U+2460-U+2468
    ret = encode_utf8_char(0x2460 + (src[1] - 0x42));
  } else if (src[1] <= 0x64) { // F04B-F064 -> U+1D4D0-U+1D4E9
    ret = encode_utf8_char(0x1D4D0 + (src[1] - 0x4B));
  } else {
    return "";
  }

  *vsrc = src + 2;
  (*size) -= 2;
  return ret;
}

TextTranscoderUTF8ToCustomSJIS::TextTranscoderUTF8ToCustomSJIS() : TextTranscoder("SHIFT_JIS", "UTF-8") {}

std::string TextTranscoderUTF8ToCustomSJIS::on_untranslatable(const void** src, size_t* size) const {
  const void* orig_src = *src;
  size_t orig_size = *size;
  uint32_t ch;
  try {
    ch = decode_utf8_char(src, size);
  } catch (const std::runtime_error&) {
    return "";
  }

  if (ch == 0x2665) { // U+2665 -> F040
    return "\xF0\x40";
  } else if (ch == 0x24EA) { // U+24EA -> F041
    return "\xF0\x41";
  } else if (ch >= 0x2460 && ch <= 0x2468) { // U+2460-U+2468 -> F042-F04A
    std::string ret("\xF0");
    ret.push_back(0x42 + (ch - 0x2460));
    return ret;
  } else if (ch >= 0x1D4D0 && ch <= 0x1D4E9) { // U+1D4D0-U+1D4E9 -> F04B-F064
    std::string ret("\xF0");
    ret.push_back(0x4B + (ch - 0x1D4D0));
    return ret;
  } else {
    *src = orig_src;
    *size = orig_size;
    return "";
  }
}

// iconv_t is not thread-safe, so we need a separate one of these for each thread
thread_local TextTranscoder tt_8859_to_utf8("UTF-8", "ISO-8859-1");
thread_local TextTranscoder tt_utf8_to_8859("ISO-8859-1", "UTF-8");
thread_local TextTranscoder tt_standard_sjis_to_utf8("UTF-8", "SHIFT_JIS");
thread_local TextTranscoder tt_utf8_to_standard_sjis("SHIFT_JIS", "UTF-8");
thread_local TextTranscoderCustomSJISToUTF8 tt_sega_sjis_to_utf8;
thread_local TextTranscoderUTF8ToCustomSJIS tt_utf8_to_sega_sjis;
thread_local TextTranscoder tt_utf16_to_utf8("UTF-8", "UTF-16LE");
thread_local TextTranscoder tt_utf8_to_utf16("UTF-16LE", "UTF-8");
thread_local TextTranscoder tt_ascii_to_utf8("UTF-8", "ASCII");
thread_local TextTranscoder tt_utf8_to_ascii("ASCII", "UTF-8");

std::string tt_encode_marked_optional(std::string_view utf8, Language default_language, bool is_utf16) {
  if (is_utf16) {
    return tt_utf8_to_utf16(utf8);
  } else {
    if (default_language == Language::JAPANESE) {
      try {
        return tt_utf8_to_sega_sjis(utf8);
      } catch (const std::exception& e) {
        return "\tE" + tt_utf8_to_8859(utf8);
      }
    } else {
      try {
        return tt_utf8_to_8859(utf8);
      } catch (const std::exception& e) {
        return "\tJ" + tt_utf8_to_sega_sjis(utf8);
      }
    }
  }
}

std::string tt_encode_marked(std::string_view utf8, Language default_language, bool is_utf16) {
  if (is_utf16) {
    std::string to_encode = "\t";
    to_encode += marker_for_language(default_language);
    to_encode += utf8;
    return tt_utf8_to_utf16(to_encode);
  } else {
    if (default_language == Language::JAPANESE) {
      try {
        return "\tJ" + tt_utf8_to_sega_sjis(utf8);
      } catch (const std::exception& e) {
        return "\tE" + tt_utf8_to_8859(utf8);
      }
    } else {
      try {
        return "\tE" + tt_utf8_to_8859(utf8);
      } catch (const std::exception& e) {
        return "\tJ" + tt_utf8_to_sega_sjis(utf8);
      }
    }
  }
}

std::string tt_decode_marked(std::string_view data, Language default_language, bool is_utf16) {
  if (is_utf16) {
    std::string ret = tt_utf16_to_utf8(data);
    if (ret.size() >= 2 && ret[0] == '\t' && is_language_marker_utf16(ret[1])) {
      ret = ret.substr(2);
    }
    return ret;
  } else {
    if (data.size() >= 2 && data[0] == '\t') {
      if (data[1] == 'J') {
        return tt_sega_sjis_to_utf8(data.substr(2));
      } else if (data[1] == 'E') {
        return tt_8859_to_utf8(data.substr(2));
      }
    }
    return (default_language == Language::JAPANESE) ? tt_sega_sjis_to_utf8(data) : tt_8859_to_utf8(data);
  }
}

void replace_char_inplace(char* a, char f, char r) {
  while (*a) {
    if (*a == f) {
      *a = r;
    }
    a++;
  }
}

size_t add_color_inplace(char* a, size_t max_chars) {
  char* d = a;
  char* orig_d = d;

  for (size_t x = 0; (x < max_chars) && *a; x++) {
    if (*a == '$') {
      *(d++) = '\t';
    } else if (*a == '#') {
      *(d++) = '\n';
    } else if (*a == '%') {
      a++;
      x++;
      if (*a == 's') {
        *(d++) = '$';
      } else if (*a == '%') {
        *(d++) = '%';
      } else if (*a == 'n') {
        *(d++) = '#';
      } else if (*a == '\0') {
        break;
      } else {
        *(d++) = *a;
      }
    } else {
      *(d++) = *a;
    }
    a++;
  }
  *d = 0;
  // TODO: we should clear the chars after the null if the new string is shorter than the original

  return d - orig_d;
}

void add_color_inplace(std::string& s) {
  s.resize(add_color_inplace(s.data(), s.size()));
}

void add_color(phosg::StringWriter& w, const char* src, size_t max_input_chars) {
  for (size_t x = 0; (x < max_input_chars) && *src; x++) {
    if (*src == '$') {
      w.put<char>('\t');
    } else if (*src == '#') {
      w.put<char>('\n');
    } else if (*src == '%') {
      src++;
      x++;
      if (*src == 's') {
        w.put<char>('$');
      } else if (*src == '%') {
        w.put<char>('%');
      } else if (*src == 'n') {
        w.put<char>('#');
      } else if (*src == '\0') {
        break;
      } else {
        w.put<char>(*src);
      }
    } else {
      w.put<char>(*src);
    }
    src++;
  }
}

std::string add_color(std::string_view s) {
  phosg::StringWriter w;
  add_color(w, s.data(), s.size());
  return std::move(w.str());
}

void remove_color(phosg::StringWriter& w, const char* src, size_t max_input_chars) {
  for (size_t x = 0; (x < max_input_chars) && *src; x++) {
    if (*src == '$') {
      w.put<char>('%');
      w.put<char>('s');
    } else if (*src == '%') {
      w.put<char>('%');
      w.put<char>('%');
    } else if (*src == '#') {
      w.put<char>('%');
      w.put<char>('n');
    } else if (*src == '\t') {
      w.put<char>('$');
    } else if (*src == '\n') {
      w.put<char>('#');
    } else {
      w.put<char>(*src);
    }
    src++;
  }
}

std::string remove_color(std::string_view s) {
  phosg::StringWriter w;
  remove_color(w, s.data(), s.size());
  return std::move(w.str());
}

std::string strip_color(std::string_view s) {
  std::string ret;
  for (size_t r = 0; r < s.size(); r++) {
    if ((s[r] == '$' || s[r] == '\t') &&
        (s[r + 1] == 'C') && (((s[r + 2] >= '0') && (s[r + 2] <= '9')) || (s[r + 2] == 'G') || (s[r + 2] == 'a'))) {
      r += 2;
    } else {
      ret.push_back(s[r]);
    }
  }
  return ret;
}

std::string escape_player_name(std::string_view name) {
  if (name.size() > 2 && name[0] == '\t' && name[1] != 'C') {
    return remove_color(name.substr(2));
  } else {
    return remove_color(name);
  }
}

bool is_unsafe_filename_char(char ch) {
  unsigned char uch = static_cast<unsigned char>(ch);
  if (uch < 0x20 || uch == 0x7F) {
    return true;
  }
  switch (ch) {
    case '/':
    case '\\':
    case ':':
    case '*':
    case '?':
    case '"':
    case '<':
    case '>':
    case '|':
      return true;
    default:
      return false;
  }
}

bool is_safe_filename_component(std::string_view name) {
  if (name.empty() || name.front() == '.' || name.back() == '.' || name.back() == ' ') {
    return false;
  }
  if (name.find("..") != std::string_view::npos) {
    return false;
  }
  for (char ch : name) {
    if (is_unsafe_filename_char(ch)) {
      return false;
    }
  }
  return true;
}

namespace {

// GAME_CHAR_WIDTH_CLASS (PsoV3.dol, PAL, 0x80446EE8; u32[0xBF], low byte): advance widths of glyphs 0x21..0xDF.
// Bytes 0x21..0x7E are glyphs 0x21..0x7E; Latin-1 bytes 0xA0..0xFF are glyphs 0x80..0xDF (byte - 0x20).
// Dumped by temp/teaserv_wordwrap/dump_widths.py in the Caelum workspace.
constexpr uint8_t EP3_GLYPH_WIDTHS[0xBF] = {
    7, 9, 13, 11, 15, 14, 7, 8, 8, 11, 11, 7, 11, 7, 11, 12,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 7, 7, 9, 11, 9, 10, 15,
    13, 12, 13, 12, 11, 11, 13, 12, 8, 11, 12, 11, 15, 12, 13, 11,
    13, 12, 11, 13, 12, 13, 15, 12, 13, 11, 8, 11, 8, 8, 9, 8,
    12, 11, 12, 11, 12, 10, 12, 11, 6, 9, 11, 6, 14, 11, 12, 11,
    11, 9, 11, 10, 11, 12, 15, 11, 11, 11, 9, 8, 9, 9, 9, 12,
    7, 10, 13, 10, 10, 7, 10, 8, 17, 9, 12, 11, 9, 17, 9, 7,
    11, 8, 8, 8, 11, 11, 8, 7, 6, 9, 12, 13, 13, 13, 10, 13,
    13, 13, 13, 13, 13, 17, 13, 11, 11, 11, 11, 8, 8, 8, 8, 12,
    12, 13, 13, 13, 13, 13, 11, 13, 12, 12, 12, 12, 15, 11, 10, 12,
    12, 12, 12, 12, 12, 17, 12, 12, 12, 12, 12, 6, 6, 6, 6, 11,
    11, 12, 12, 12, 12, 12, 11, 12, 11, 11, 11, 11, 11, 11, 11};

constexpr size_t EP3_SPACE_WIDTH = 9;
constexpr size_t EP3_FULL_WIDTH = 18; // Shift-JIS two-byte characters and \t symbol glyphs

size_t ep3_codepoint_width(uint32_t cp) {
  if (cp == ' ') {
    return EP3_SPACE_WIDTH;
  }
  if (cp >= 0x21 && cp <= 0x7E) {
    return EP3_GLYPH_WIDTHS[cp - 0x21];
  }
  if (cp >= 0xA0 && cp <= 0xFF) {
    return EP3_GLYPH_WIDTHS[cp - 0x20 - 0x21];
  }
  if (cp < 0xA0) {
    return 9; // control characters and C1 codes are drawn with the default width
  }
  return EP3_FULL_WIDTH; // sent as Shift-JIS; never narrower than this, so the estimate errs on the safe side
}

enum class WrapUnitKind { CHARACTER, SPACE, NEWLINE };
struct WrapUnit {
  std::string_view bytes;
  size_t width;
  WrapUnitKind kind;
};

// Splits displayed text into units: one character (with any zero-width escape codes before it), a space, or '\n'.
// Escape codes follow the client's ParseEscapeCodes (0x800A2068): \tC + 0-9/G/a and \tE/\tJ have no width;
// \t + B S R I M F X O D u d l r is a full-width symbol; \t + anything else drops the tab.
std::vector<WrapUnit> ep3_wrap_units(std::string_view text) {
  std::vector<WrapUnit> units;
  size_t pending_start = std::string_view::npos; // zero-width codes waiting for the next character
  auto begin = [&](size_t z) { return pending_start == std::string_view::npos ? z : pending_start; };
  size_t z = 0;
  while (z < text.size()) {
    char ch = text[z];
    if (ch == '\t') {
      char next = (z + 1 < text.size()) ? text[z + 1] : '\0';
      if (next == 'C') {
        char color = (z + 2 < text.size()) ? text[z + 2] : '\0';
        bool valid = (color >= '0' && color <= '9') || color == 'G' || color == 'a';
        if (pending_start == std::string_view::npos) pending_start = z;
        z += valid ? 3 : 2; // an unknown colour character is drawn as itself
        continue;
      }
      if (next == 'E' || next == 'J') {
        if (pending_start == std::string_view::npos) pending_start = z;
        z += 2;
        continue;
      }
      if (next && std::string_view("BSRIMFXODudlr").find(next) != std::string_view::npos) {
        size_t start = begin(z);
        units.push_back({text.substr(start, z + 2 - start), EP3_FULL_WIDTH, WrapUnitKind::CHARACTER});
        pending_start = std::string_view::npos;
        z += 2;
        continue;
      }
      if (pending_start == std::string_view::npos) pending_start = z;
      z += 1; // the tab disappears; the next character is drawn normally
      continue;
    }
    // One UTF-8 code point
    uint8_t lead = static_cast<uint8_t>(ch);
    size_t length = (lead < 0x80) ? 1 : ((lead >> 5) == 0x06) ? 2 : ((lead >> 4) == 0x0E) ? 3 : ((lead >> 3) == 0x1E) ? 4 : 1;
    length = std::min(length, text.size() - z);
    uint32_t cp = lead;
    if (length > 1) {
      cp = lead & (0x7F >> length);
      for (size_t y = 1; y < length; y++) {
        cp = (cp << 6) | (static_cast<uint8_t>(text[z + y]) & 0x3F);
      }
    }
    size_t start = begin(z);
    WrapUnitKind kind = (ch == '\n') ? WrapUnitKind::NEWLINE : (ch == ' ') ? WrapUnitKind::SPACE : WrapUnitKind::CHARACTER;
    if (kind != WrapUnitKind::CHARACTER && start != z) {
      // Codes before a space or line break stay where they are, as a zero-width character
      units.push_back({text.substr(start, z - start), 0, WrapUnitKind::CHARACTER});
      start = z;
    }
    units.push_back({text.substr(start, z + length - start), kind == WrapUnitKind::NEWLINE ? 0 : ep3_codepoint_width(cp), kind});
    pending_start = std::string_view::npos;
    z += length;
  }
  if (pending_start != std::string_view::npos) {
    units.push_back({text.substr(pending_start), 0, WrapUnitKind::CHARACTER});
  }
  return units;
}

} // namespace

size_t ep3_text_width(std::string_view text) {
  size_t width = 0, line = 0;
  for (const auto& unit : ep3_wrap_units(text)) {
    if (unit.kind == WrapUnitKind::NEWLINE) {
      width = std::max(width, line);
      line = 0;
    } else {
      line += unit.width;
    }
  }
  return std::max(width, line);
}

std::string word_wrap_ep3_text(std::string_view text, size_t line_width) {
  auto units = ep3_wrap_units(text);
  std::string out;
  size_t line = 0; // width used on the current output line
  bool line_has_text = false; // something other than leading spaces is on this line
  size_t z = 0;
  while (z < units.size()) {
    const auto& unit = units[z];
    if (unit.kind == WrapUnitKind::NEWLINE) {
      out += unit.bytes;
      line = 0;
      line_has_text = false;
      z++;
      continue;
    }
    // Gather the spaces before the next word, then the word itself
    size_t spaces_end = z;
    size_t spaces_width = 0;
    while (spaces_end < units.size() && units[spaces_end].kind == WrapUnitKind::SPACE) {
      spaces_width += units[spaces_end].width;
      spaces_end++;
    }
    size_t word_end = spaces_end;
    size_t word_width = 0;
    while (word_end < units.size() && units[word_end].kind == WrapUnitKind::CHARACTER) {
      word_width += units[word_end].width;
      word_end++;
    }
    if (word_end == spaces_end) {
      // Spaces before a line break or the end: they cannot push anything over, but a long run would itself wrap
      for (size_t y = z; y < spaces_end; y++) {
        if (line + units[y].width <= line_width) {
          out += units[y].bytes;
          line += units[y].width;
        }
      }
      z = spaces_end;
      continue;
    }
    if (line_has_text && line + spaces_width + word_width > line_width) {
      // The word does not fit after the spaces: break the line there and drop the spaces
      out.push_back('\n');
      line = 0;
    } else {
      for (size_t y = z; y < spaces_end; y++) {
        out += units[y].bytes;
      }
      line += spaces_width;
    }
    // Place the word; one longer than the rest of an empty line is broken where the client would break it
    for (size_t y = spaces_end; y < word_end; y++) {
      if (line > 0 && line + units[y].width > line_width) {
        out.push_back('\n');
        line = 0;
      }
      out += units[y].bytes;
      line += units[y].width;
    }
    line_has_text = true;
    z = word_end;
  }
  return out;
}

char marker_for_language(Language language) {
  switch (language) {
    case Language::JAPANESE:
      return 'J';
    case Language::ENGLISH:
    case Language::GERMAN:
    case Language::FRENCH:
    case Language::SPANISH:
      return 'E';
    case Language::SIMPLIFIED_CHINESE:
      return 'B';
    case Language::TRADITIONAL_CHINESE:
      return 'T';
    case Language::KOREAN:
      return 'K';
    default:
      return 'E';
  }
}

bool is_language_marker_sjis_8859(char marker) {
  return (marker == 'J' || marker == 'E');
}

bool is_language_marker_utf16(char marker) {
  return (marker == 'J' || marker == 'E' || marker == 'B' || marker == 'T' || marker == 'K');
}
