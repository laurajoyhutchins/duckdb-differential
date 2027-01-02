#pragma once
#include <string>
#include <vector>

namespace differential::vcs {
// Stable IDs are random 256-bit tokens, never derived from names, positions
// or DuckDB OIDs. Only a verified catalog mutation may assign/reuse an ID.
struct SchemaIdentity { std::string id, name; };
struct ColumnIdentity { std::string id, name, type; };
struct TableIdentity {
    std::string id, schema_id, name;
    std::vector<ColumnIdentity> columns; // SQL ordinal order
    std::vector<std::string> key; // ordered stable column IDs
    std::string definition, content_id; // canonical constraints/metadata; typed content digest
};
struct StateManifest {
    std::vector<SchemaIdentity> schemas;
    std::vector<TableIdentity> tables;
};
struct SchemaChange {
    std::string id, kind, before, after;
};
std::string NewObjectId();
std::string EncodeManifest(const StateManifest &);
StateManifest DecodeManifest(const std::string &);
std::string ManifestId(const StateManifest &);
// Table-level projection only. Schema registry changes are rejected; dependency
// and native checkpoint validation are separate caller obligations.
StateManifest SelectTables(const StateManifest &staged, const StateManifest &working,
                           const std::vector<std::string> &table_ids);
// Identity/name changes (including parent or definition changes); not row diffs.
std::vector<SchemaChange> DiffSchema(const StateManifest &, const StateManifest &);
} // namespace differential::vcs
