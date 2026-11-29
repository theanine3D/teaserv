#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace teaserv::extensions {

// CSV for package data files (extensions.csv_rows; the pets package's pets.csv), as spreadsheets write it
// (RFC 4180 in practice): comma separator; a field that starts with a double quote is quoted and may hold commas,
// line breaks and doubled quotes (""); CRLF, LF or CR line ends; a leading UTF-8 byte order mark is ignored.
// Empty lines are skipped; every other record is returned with the line number it starts on, so scripts can
// report bad rows. No Lua or Newserv dependency.
struct CsvRow {
  size_t line = 0;
  std::vector<std::string> fields;
};

struct CsvResult {
  std::vector<CsvRow> rows;
  std::string error; // empty, or why parsing stopped early ("line 7: a quoted field is not closed")
};

constexpr size_t CSV_MAX_ROWS = 4096;
constexpr size_t CSV_MAX_FIELDS = 64;

CsvResult parse_csv(std::string_view text, size_t max_rows = CSV_MAX_ROWS, size_t max_fields = CSV_MAX_FIELDS);

} // namespace teaserv::extensions
