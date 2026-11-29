#include "Csv.hh"

namespace teaserv::extensions {

CsvResult parse_csv(std::string_view text, size_t max_rows, size_t max_fields) {
  CsvResult result;
  if (text.starts_with("\xEF\xBB\xBF")) {
    text.remove_prefix(3);
  }
  size_t z = 0;
  size_t line = 1;
  while (z < text.size()) {
    // One record, starting on `line`
    size_t start_line = line;
    if (text[z] == '\n' || text[z] == '\r') {
      // An empty line
      z += (text[z] == '\r' && z + 1 < text.size() && text[z + 1] == '\n') ? 2 : 1;
      line++;
      continue;
    }
    CsvRow row;
    row.line = start_line;
    std::string field;
    bool quoted = false; // inside a quoted field
    bool field_start = true;
    bool record_done = false;
    while (!record_done) {
      if (z >= text.size()) {
        if (quoted) {
          result.error = "line " + std::to_string(start_line) + ": a quoted field is not closed";
          return result;
        }
        record_done = true;
        break;
      }
      char ch = text[z];
      if (quoted) {
        if (ch == '"') {
          if (z + 1 < text.size() && text[z + 1] == '"') {
            field.push_back('"');
            z += 2;
          } else {
            quoted = false; // text after the closing quote, up to the next comma, is kept as is
            z++;
          }
        } else {
          if (ch == '\n' || (ch == '\r' && !(z + 1 < text.size() && text[z + 1] == '\n'))) {
            line++;
          }
          field.push_back(ch);
          z++;
        }
        continue;
      }
      if (ch == '"' && field_start) {
        quoted = true;
        field_start = false;
        z++;
      } else if (ch == ',') {
        row.fields.emplace_back(std::move(field));
        field.clear();
        field_start = true;
        z++;
      } else if (ch == '\n' || ch == '\r') {
        z += (ch == '\r' && z + 1 < text.size() && text[z + 1] == '\n') ? 2 : 1;
        line++;
        record_done = true;
      } else {
        field.push_back(ch);
        field_start = false;
        z++;
      }
      if (row.fields.size() >= max_fields) {
        result.error = "line " + std::to_string(start_line) + ": more than " + std::to_string(max_fields) + " fields";
        return result;
      }
    }
    row.fields.emplace_back(std::move(field));
    if (result.rows.size() >= max_rows) {
      result.error = "more than " + std::to_string(max_rows) + " rows";
      return result;
    }
    result.rows.emplace_back(std::move(row));
  }
  return result;
}

} // namespace teaserv::extensions
