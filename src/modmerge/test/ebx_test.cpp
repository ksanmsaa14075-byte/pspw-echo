// SPDX-License-Identifier: GPL-3.0-or-later
// Host check of the ported EBX reader and writer on the game's own files. The console check writes, for EBX whose
// rewrite differs from the shipped bytes, a pair <n>_shipped.ebx / <n>_rewritten.ebx in /data/OrbiSkate/probe/ebx/.
// Each shipped file must read, its rewrite must read back to the same instances, imports and values, and the host
// writer must give the bytes the console one gave.
//   make modmerge-ebx-test EBX="<dir>/*_shipped.ebx"
#include "modmerge/resource/ebx_document.h"
#include "modmerge/resource/ebx_writer.h"
#include <cstdio>
#include <fstream>
#include <iterator>
#include <sstream>

using namespace dingosdk::frostbite;
using namespace dingosdk::frostbite::ebx;

static std::vector<std::byte> load(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    std::vector<char> c{std::istreambuf_iterator<char>(in), {}};
    return {reinterpret_cast<std::byte *>(c.data()), reinterpret_cast<std::byte *>(c.data()) + c.size()};
}

static std::string type_name(const Document &d, std::int32_t i) {
    return i >= 0 && static_cast<std::size_t>(i) < d.types.size() ? d.types[i].name : "#" + std::to_string(i);
}

static void dump(std::ostream &o, const Document &d, const Value &v, int depth);

static void dump(std::ostream &o, const Document &d, const Object &obj, int depth) {
    o << type_name(d, obj.descriptor) << " {\n";
    for (const auto &f : obj.fields) {
        o << std::string(depth * 2 + 2, ' ') << f.name << " = ";
        dump(o, d, f.value, depth + 1);
        o << "\n";
    }
    o << std::string(depth * 2, ' ') << "}";
}

static void dump(std::ostream &o, const Document &d, const Value &v, int depth) {
    std::visit(
        [&](const auto &x) {
            using T = std::decay_t<decltype(x)>;
            if constexpr (std::is_same_v<T, std::monostate>) o << "none";
            else if constexpr (std::is_same_v<T, bool> || std::is_same_v<T, std::int64_t> ||
                               std::is_same_v<T, std::uint64_t> || std::is_same_v<T, double> ||
                               std::is_same_v<T, std::string>)
                o << x;
            else if constexpr (std::is_same_v<T, Guid>) o << "guid " << x.string();
            else if constexpr (std::is_same_v<T, Sha1>) {
                o << "sha1 ";
                for (auto b : x.bytes) o << std::hex << static_cast<int>(b) << std::dec;
            } else if constexpr (std::is_same_v<T, ResourceReference>) o << "resource " << x.id;
            else if constexpr (std::is_same_v<T, PointerReference>)
                o << "pointer " << static_cast<int>(x.kind) << ":" << x.index;
            else if constexpr (std::is_same_v<T, TypeReference>)
                o << "type " << (x.primitive ? "prim " + std::to_string(static_cast<int>(x.primitiveType))
                                             : type_name(d, x.descriptor));
            else if constexpr (std::is_same_v<T, BoxedReference>)
                o << "boxed " << x.encodedType << (x.dataOffset >= 0 ? " set" : " null");
            else if constexpr (std::is_same_v<T, std::shared_ptr<Object>>) {
                if (x) dump(o, d, *x, depth);
                else o << "null object";
            } else {
                o << "[" << x.size() << "]";
                for (const auto &e : x) {
                    o << "\n" << std::string(depth * 2 + 2, ' ');
                    dump(o, d, e, depth + 1);
                }
            }
        },
        v.data);
}

static std::string dump(const Document &d) {
    std::ostringstream o;
    o << "file " << d.fileGuid.string() << " root " << d.rootType << "\n";
    for (const auto &i : d.imports) o << "import " << i.fileGuid.string() << " " << i.classGuid.string() << "\n";
    for (const auto &i : d.instances) {
        o << "instance " << i.instanceGuid.string() << (i.exported ? " exported " : " ");
        if (i.object) dump(o, d, *i.object, 0);
        else o << "raw " << i.rawImage.size();
        o << "\n";
    }
    return o.str();
}

static std::string first_difference(const std::string &a, const std::string &b) {
    std::istringstream x(a), y(b);
    std::string l, r;
    for (int n = 1;; ++n) {
        const bool ga = static_cast<bool>(std::getline(x, l)), gb = static_cast<bool>(std::getline(y, r));
        if (!ga && !gb) return {};
        if (!ga || !gb || l != r) return "line " + std::to_string(n) + ": '" + l + "' vs '" + r + "'";
    }
}

int main(int argc, char **argv) {
    int failed = 0;
    for (int i = 1; i < argc; ++i) {
        const std::string path = argv[i];
        try {
            const auto shipped = load(path);
            const auto doc = read_document(shipped);
            const auto written = write_document(doc);
            const auto again = read_document(written);
            const auto diff = first_difference(dump(doc), dump(again));
            std::string console = path;
            console.replace(console.rfind("_shipped"), 8, "_rewritten");
            const auto theirs = load(console);
            const char *same_bytes = theirs.empty() ? "no console rewrite" : theirs == written ? "same as console"
                                                                                               : "DIFFERS from console";
            std::printf("%s (%s): %zu -> %zu bytes, %s, values %s\n", path.c_str(), doc.rootType.c_str(),
                        shipped.size(), written.size(), same_bytes, diff.empty() ? "kept" : diff.c_str());
            failed += !diff.empty() || (!theirs.empty() && theirs != written);
        } catch (const std::exception &e) {
            std::printf("%s: %s\n", path.c_str(), e.what());
            ++failed;
        }
    }
    std::printf("%d failed\n", failed);
    return failed != 0;
}
