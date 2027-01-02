#include "differential_vcs/manifest.hpp"
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <algorithm>
#include <map>
#include <set>
#include <stdexcept>

namespace differential::vcs {
namespace {
constexpr char MAGIC[] = "differential-vcs-manifest-v1";
constexpr size_t MAX_BYTES = 16 * 1024 * 1024, MAX_FIELD = 1024 * 1024, MAX_ITEMS = 100000;
[[noreturn]] void Bad(const char *msg) {
    throw std::runtime_error(std::string("[differential:vcs_manifest] ") + msg);
}
bool Hash(const std::string &s) {
    return s.size()==64 && std::all_of(s.begin(),s.end(),[](char c){
        return (c>='0'&&c<='9')||(c>='a'&&c<='f');
    });
}
std::string Hex(const unsigned char *bytes, size_t n) {
    const char *digits="0123456789abcdef";
    std::string out;
    for(size_t i=0;i<n;++i) { out+=digits[bytes[i]>>4]; out+=digits[bytes[i]&15]; }
    return out;
}
void Add(std::string &out,const std::string &s) {
    if(s.size()>MAX_BYTES-out.size()) Bad("manifest exceeds byte limit");
    out+=s;
}
void Number(std::string &out,size_t n) {
    if(n>MAX_FIELD) Bad("field exceeds limit");
    std::string b;
    for(int shift=24;shift>=0;shift-=8) b+=char((n>>shift)&255);
    Add(out,b);
}
void Count(std::string &out,size_t n) {
    if(n>MAX_ITEMS) Bad("too many items");
    Number(out,n);
}
void Field(std::string &out,const std::string &s) { Number(out,s.size()); Add(out,s); }
std::string Fold(std::string s) {
    for(auto &c:s) if(c>='A'&&c<='Z') c=char(c-'A'+'a');
    return s;
}
void Name(const std::string &s) {
    if(s.empty()||s.find('\0')!=std::string::npos) Bad("invalid catalog name");
}
template<class T> std::vector<T> Sorted(const std::vector<T> &items) {
    if(items.size()>MAX_ITEMS) Bad("too many items");
    auto copy=items;
    std::sort(copy.begin(),copy.end(),[](const T &a,const T &b){return a.id<b.id;});
    return copy;
}
struct Reader {
    const std::string &bytes;
    size_t pos=0;
    std::string Take(size_t n) {
        if(n>bytes.size()-pos) Bad("truncated manifest");
        auto s=bytes.substr(pos,n); pos+=n; return s;
    }
    size_t Number(size_t limit) {
        size_t n=0;
        for(unsigned char c:Take(4)) n=(n<<8)|c;
        if(n>limit) Bad("manifest field exceeds limit");
        return n;
    }
    std::string Field() { return Take(Number(MAX_FIELD)); }
    size_t Count() { return Number(MAX_ITEMS); }
};
void Unique(std::set<std::string> &ids,const std::string &id) {
    if(!Hash(id)||!ids.insert(id).second) Bad("invalid or duplicate stable identity");
}
std::string SchemaBytes(const StateManifest &m) {
    std::string out;
    for(const auto &s:Sorted(m.schemas)) { Field(out,s.id); Field(out,s.name); }
    return out;
}
struct Entry { std::string kind,name,signature; };
std::map<std::string,Entry> Entries(const StateManifest &m) {
    std::map<std::string,Entry> out;
    for(const auto &s:m.schemas) out.emplace(s.id,Entry{"schema",s.name,""});
    for(const auto &t:m.tables) {
        std::string signature;
        Field(signature,t.schema_id); Field(signature,t.definition);
        for(const auto &k:t.key) Field(signature,k);
        out.emplace(t.id,Entry{"table",t.name,signature});
        for(size_t i=0;i<t.columns.size();++i) {
            const auto &c=t.columns[i];
            std::string sig;
            Field(sig,t.id); Field(sig,c.type); Number(sig,i);
            out.emplace(c.id,Entry{"column",c.name,sig});
        }
    }
    return out;
}
} // namespace
std::string NewObjectId() {
    unsigned char bytes[32];
    if(RAND_bytes(bytes,sizeof bytes)!=1) Bad("random identity generation failed");
    return Hex(bytes,sizeof bytes);
}
std::string EncodeManifest(const StateManifest &m) {
    std::string out=MAGIC;
    std::set<std::string> ids,schemas,schema_names;
    std::set<std::pair<std::string,std::string>> table_names;
    Count(out,m.schemas.size());
    for(const auto &s:Sorted(m.schemas)) {
        Unique(ids,s.id); Name(s.name);
        if(!schema_names.insert(Fold(s.name)).second) Bad("duplicate schema name");
        schemas.insert(s.id); Field(out,s.id); Field(out,s.name);
    }
    Count(out,m.tables.size());
    for(const auto &t:Sorted(m.tables)) {
        Unique(ids,t.id); Name(t.name);
        if(!schemas.count(t.schema_id)||!table_names.emplace(t.schema_id,Fold(t.name)).second)
            Bad("missing schema or duplicate table name");
        if(!Hash(t.content_id)) Bad("invalid content identity");
        Field(out,t.id); Field(out,t.schema_id); Field(out,t.name);
        Count(out,t.columns.size());
        std::set<std::string> columns,names;
        for(const auto &c:t.columns) {
            Unique(ids,c.id); Name(c.name);
            if(c.type.empty()||!names.insert(Fold(c.name)).second) Bad("invalid column type or duplicate name");
            columns.insert(c.id);
            Field(out,c.id); Field(out,c.name); Field(out,c.type);
        }
        Count(out,t.key.size());
        for(const auto &k:t.key) {
            if(!columns.erase(k)) Bad("missing or repeated key column");
            Field(out,k);
        }
        Field(out,t.definition); Field(out,t.content_id);
    }
    return out;
}
StateManifest DecodeManifest(const std::string &bytes) {
    if(bytes.size()>MAX_BYTES) Bad("manifest exceeds byte limit");
    Reader r{bytes};
    if(r.Take(sizeof(MAGIC)-1)!=MAGIC) Bad("unknown manifest encoding");
    StateManifest m;
    auto n=r.Count();
    while(n--) m.schemas.push_back({r.Field(),r.Field()});
    n=r.Count();
    while(n--) {
        TableIdentity t;
        t.id=r.Field(); t.schema_id=r.Field(); t.name=r.Field();
        auto c=r.Count();
        while(c--) t.columns.push_back({r.Field(),r.Field(),r.Field()});
        c=r.Count();
        while(c--) t.key.push_back(r.Field());
        t.definition=r.Field(); t.content_id=r.Field();
        m.tables.push_back(std::move(t));
    }
    if(r.pos!=bytes.size()||EncodeManifest(m)!=bytes) Bad("noncanonical manifest");
    return m;
}
std::string ManifestId(const StateManifest &m) {
    auto bytes=EncodeManifest(m);
    unsigned char hash[EVP_MAX_MD_SIZE]; unsigned int n=0;
    if(EVP_Digest(bytes.data(),bytes.size(),hash,&n,EVP_sha256(),nullptr)!=1||n!=32) Bad("digest failed");
    return Hex(hash,n);
}
StateManifest SelectTables(const StateManifest &staged,const StateManifest &working,
                           const std::vector<std::string> &table_ids) {
    EncodeManifest(staged); EncodeManifest(working);
    if(SchemaBytes(staged)!=SchemaBytes(working)) Bad("schema registry changed; table selection unsupported");
    std::map<std::string,TableIdentity> result,source;
    for(const auto &t:staged.tables) result.emplace(t.id,t);
    for(const auto &t:working.tables) source.emplace(t.id,t);
    std::set<std::string> selected;
    for(const auto &id:table_ids) {
        if(!selected.insert(id).second) Bad("duplicate selection");
        auto it=source.find(id);
        if(it!=source.end()) result[id]=it->second;
        else if(!result.erase(id)) Bad("unknown selected table");
    }
    StateManifest m; m.schemas=staged.schemas;
    for(const auto &p:result) m.tables.push_back(p.second);
    EncodeManifest(m);
    return m;
}
std::vector<SchemaChange> DiffSchema(const StateManifest &before,const StateManifest &after) {
    EncodeManifest(before); EncodeManifest(after);
    auto old=Entries(before), next=Entries(after);
    std::set<std::string> ids;
    for(const auto &p:old) ids.insert(p.first);
    for(const auto &p:next) ids.insert(p.first);
    std::vector<SchemaChange> diff;
    for(const auto &id:ids) {
        auto a=old.find(id),b=next.find(id);
        if(a==old.end()) diff.push_back({id,b->second.kind,"",b->second.name});
        else if(b==next.end()) diff.push_back({id,a->second.kind,a->second.name,""});
        else {
            if(a->second.kind!=b->second.kind) Bad("identity changed object kind");
            if(a->second.name!=b->second.name||a->second.signature!=b->second.signature)
                diff.push_back({id,a->second.kind,a->second.name,b->second.name});
        }
    }
    return diff;
}
} // namespace differential::vcs
