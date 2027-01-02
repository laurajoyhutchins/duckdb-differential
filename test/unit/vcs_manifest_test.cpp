#include "differential_vcs/manifest.hpp"
#include <algorithm>
#include <iostream>
#include <stdexcept>
using namespace differential::vcs;
void Check(bool b) { if (!b) throw std::runtime_error("manifest invariant"); }
template<class F> void Reject(F f) {
    bool rejected = false;
    try { f(); } catch (const std::exception &) { rejected = true; }
    Check(rejected);
}
std::string Id(char c) { return std::string(64,c); }
int main() {
    StateManifest base{{{Id('a'),"main"}},
        {{Id('b'),Id('a'),"people",{{Id('c'),"id","BIGINT"},{Id('d'),"name","VARCHAR"}},
        {Id('c')},"constraints-v1",Id('1')},
        {Id('e'),Id('a'),"notes",{{Id('f'),"text","VARCHAR"}},{},"",Id('2')}}};
    auto encoded = EncodeManifest(base);
    Check(EncodeManifest(DecodeManifest(encoded)) == encoded);
    auto reordered = base;
    std::reverse(reordered.tables.begin(),reordered.tables.end());
    Check(ManifestId(base)==ManifestId(reordered));
    auto changed = base;
    changed.tables[0].name = "persons";
    changed.tables[0].columns[1].name = "full_name";
    changed.tables[0].content_id = Id('3');
    changed.tables[1].content_id = Id('4');
    auto selected = SelectTables(base,changed,{Id('b')});
    Check(selected.tables[0].name=="persons" && selected.tables[0].content_id==Id('3'));
    Check(selected.tables[1].content_id==Id('2'));
    auto dropped=base;
    dropped.tables.erase(dropped.tables.begin());
    Check(SelectTables(base,dropped,{Id('b')}).tables.size()==1);
    Check(ManifestId(SelectTables(dropped,base,{Id('b')}))==ManifestId(base));
    auto renamed_schema=base;
    renamed_schema.schemas[0].name="other";
    Reject([&]{SelectTables(base,renamed_schema,{Id('b')});});
    auto content_only=base;
    content_only.tables[0].content_id=Id('8');
    Check(DiffSchema(base,content_only).empty());
    Check(ManifestId(base)!=ManifestId(content_only));
    auto diff = DiffSchema(base, selected);
    Check(diff.size()==2 && diff[0].id==Id('b') && diff[1].id==Id('d'));
    Check(diff[0].before=="people" && diff[0].after=="persons");
    auto recreated = base;
    recreated.tables[0].columns[1].id=Id('9');
    auto replacement = DiffSchema(base,recreated);
    Check(replacement.size()==2 && replacement[0].before.empty() && replacement[1].after.empty());
    auto invalid=base;
    invalid.tables[1].columns[0].id=Id('c');
    Reject([&]{EncodeManifest(invalid);});
    invalid=base;
    invalid.tables[0].key={Id('f')};
    Reject([&]{EncodeManifest(invalid);});
    invalid=base;
    invalid.tables[0].schema_id=Id('9');
    Reject([&]{EncodeManifest(invalid);});
    invalid=base;
    invalid.tables[1].name="PEOPLE";
    Reject([&]{EncodeManifest(invalid);});
    Reject([&]{DecodeManifest(encoded+"x");});
    for(size_t i=0;i<encoded.size();++i) Reject([&]{DecodeManifest(encoded.substr(0,i));});
    Reject([&]{SelectTables(base, changed, {Id('9')});});
    Check(NewObjectId().size()==64 && NewObjectId()!=NewObjectId());
    std::cout<<"manifest identity, selection, schema diff and malformed input checks passed\n";
}
