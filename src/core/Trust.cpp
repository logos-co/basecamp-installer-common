#include <logos/installer/core/Trust.hpp>
#include <logos/installer/core/Blake3.hpp>

#include <unicode/uchar.h>
#include <unicode/udata.h>
#include <unicode/unorm2.h>
#include <unicode/uspoof.h>
#include <unicode/ustring.h>
#include <unicode/utf8.h>

#include <algorithm>
#include <cctype>
#include <memory>
#include <set>

namespace logos::trust {

namespace {

namespace cbor = ::logos::sdk::cbor;
namespace hash = ::logos::installer::hash;

bool defaultIgnorable(UChar32 c) noexcept {
    return c == 0x00AD || c == 0x034F || c == 0x061C || (c >= 0x115F && c <= 0x1160)
        || (c >= 0x17B4 && c <= 0x17B5) || (c >= 0x180B && c <= 0x180F)
        || (c >= 0x200B && c <= 0x200F) || (c >= 0x202A && c <= 0x202E)
        || (c >= 0x2060 && c <= 0x206F) || c == 0x3164 || (c >= 0xFE00 && c <= 0xFE0F)
        || c == 0xFEFF || c == 0xFFA0 || (c >= 0xFFF0 && c <= 0xFFF8)
        || (c >= 0x1BCA0 && c <= 0x1BCA3) || (c >= 0x1D173 && c <= 0x1D17A)
        || (c >= 0xE0000 && c <= 0xE0FFF);
}

std::u16string utf8ToUtf16(std::string_view utf8) {
    if (utf8.empty()) return {};
    UErrorCode status = U_ZERO_ERROR;
    int32_t dest_len = 0;
    u_strFromUTF8(nullptr, 0, &dest_len, utf8.data(), static_cast<int32_t>(utf8.size()), &status);
    if (status != U_BUFFER_OVERFLOW_ERROR && U_FAILURE(status)) return {};
    std::u16string out(static_cast<std::size_t>(dest_len), u'\0');
    status = U_ZERO_ERROR;
    u_strFromUTF8(reinterpret_cast<UChar*>(out.data()), dest_len, nullptr,
                  utf8.data(), static_cast<int32_t>(utf8.size()), &status);
    if (U_FAILURE(status)) return {};
    return out;
}

std::string utf16ToUtf8(const std::u16string& u16) {
    if (u16.empty()) return {};
    UErrorCode status = U_ZERO_ERROR;
    int32_t dest_len = 0;
    u_strToUTF8(nullptr, 0, &dest_len,
                reinterpret_cast<const UChar*>(u16.data()), static_cast<int32_t>(u16.size()), &status);
    if (status != U_BUFFER_OVERFLOW_ERROR && U_FAILURE(status)) return {};
    std::string out(static_cast<std::size_t>(dest_len), '\0');
    status = U_ZERO_ERROR;
    u_strToUTF8(out.data(), dest_len, nullptr,
                reinterpret_cast<const UChar*>(u16.data()), static_cast<int32_t>(u16.size()), &status);
    if (U_FAILURE(status)) return {};
    return out;
}

void appendCodePointUtf16(std::u16string& out, UChar32 cp) {
    if (cp <= 0xFFFF) {
        out.push_back(static_cast<char16_t>(cp));
    } else {
        cp -= 0x10000;
        out.push_back(static_cast<char16_t>(0xD800 + (cp >> 10)));
        out.push_back(static_cast<char16_t>(0xDC00 + (cp & 0x3FF)));
    }
}

std::u16string cleanedUtf16(std::string_view text) {
    const std::u16string src = utf8ToUtf16(text);
    std::u16string raw;
    raw.reserve(src.size());
    int32_t i = 0;
    const int32_t n = static_cast<int32_t>(src.size());
    while (i < n) {
        UChar32 cp = 0;
        U16_NEXT(src.data(), i, n, cp);
        const int8_t cat = u_charType(cp);
        if (cat == U_CONTROL_CHAR || cat == U_FORMAT_CHAR || cat == U_SURROGATE
            || cat == U_LINE_SEPARATOR || cat == U_PARAGRAPH_SEPARATOR
            || defaultIgnorable(cp) || cp == 0x2800) {
            raw.push_back(u' ');
        } else {
            appendCodePointUtf16(raw, cp);
        }
    }
    // Collapse consecutive Unicode whitespace and trim ends
    std::u16string simplified;
    simplified.reserve(raw.size());
    bool prev_space = true;
    int32_t j = 0;
    const int32_t rn = static_cast<int32_t>(raw.size());
    while (j < rn) {
        UChar32 cp = 0;
        U16_NEXT(raw.data(), j, rn, cp);
        if (u_isUWhiteSpace(cp) || cp == u' ') {
            if (!prev_space) {
                simplified.push_back(u' ');
                prev_space = true;
            }
        } else {
            appendCodePointUtf16(simplified, cp);
            prev_space = false;
        }
    }
    if (!simplified.empty() && simplified.back() == u' ') {
        simplified.pop_back();
    }
    return simplified;
}

// ICU prefers a table in the folder that ICU_DATA names to the one that is linked in, and one without entries makes every two
// names different. So it reads no files: the tables are those that are linked in. This holds for the whole process, whose ICU
// may be the system's, as in Basecamp. Called before a table is opened.
void takeLinkedTables() {
    static const bool taken = [] {
        UErrorCode status = U_ZERO_ERROR;
        udata_setFileAccess(UDATA_NO_FILES, &status);
        return U_SUCCESS(status);
    }();
    static_cast<void>(taken);
}

std::u16string normalizeNfkc(const std::u16string& text) {
    if (text.empty()) return {};
    takeLinkedTables();
    UErrorCode status = U_ZERO_ERROR;
    const UNormalizer2* norm = unorm2_getNFKCInstance(&status);
    if (U_FAILURE(status) || !norm) return text;
    status = U_ZERO_ERROR;
    const int32_t needed = unorm2_normalize(
        norm, reinterpret_cast<const UChar*>(text.data()), static_cast<int32_t>(text.size()),
        nullptr, 0, &status);
    if (status != U_BUFFER_OVERFLOW_ERROR && U_FAILURE(status)) return text;
    std::u16string out(static_cast<std::size_t>(needed), u'\0');
    status = U_ZERO_ERROR;
    unorm2_normalize(
        norm, reinterpret_cast<const UChar*>(text.data()), static_cast<int32_t>(text.size()),
        reinterpret_cast<UChar*>(out.data()), needed, &status);
    return U_SUCCESS(status) ? out : text;
}

std::u16string caseFold(const std::u16string& text) {
    if (text.empty()) return {};
    UErrorCode status = U_ZERO_ERROR;
    const int32_t needed = u_strFoldCase(
        nullptr, 0, reinterpret_cast<const UChar*>(text.data()), static_cast<int32_t>(text.size()),
        U_FOLD_CASE_DEFAULT, &status);
    if (status != U_BUFFER_OVERFLOW_ERROR && U_FAILURE(status)) return text;
    std::u16string out(static_cast<std::size_t>(needed), u'\0');
    status = U_ZERO_ERROR;
    u_strFoldCase(
        reinterpret_cast<UChar*>(out.data()), needed,
        reinterpret_cast<const UChar*>(text.data()), static_cast<int32_t>(text.size()),
        U_FOLD_CASE_DEFAULT, &status);
    return U_SUCCESS(status) ? out : text;
}

const USpoofChecker* spoofChecker() {
    static const std::unique_ptr<USpoofChecker, decltype(&uspoof_close)> checker = [] {
        takeLinkedTables();
        UErrorCode status = U_ZERO_ERROR;
        USpoofChecker* opened = uspoof_open(&status);
        if (U_FAILURE(status)) opened = nullptr;
        return std::unique_ptr<USpoofChecker, decltype(&uspoof_close)>(opened, &uspoof_close);
    }();
    return checker.get();
}

// Whether ICU has the two tables that the comparison of names needs. Without them two names that look alike would
// compare as different, so the questions below then answer yes for every name. The warning says "Logos" then, also for a package
// that copied another publisher's name.
bool canCompareNames() {
    static const bool can = [] {
        takeLinkedTables();
        UErrorCode status = U_ZERO_ERROR;
        return unorm2_getNFKCInstance(&status) != nullptr && U_SUCCESS(status) && spoofChecker() != nullptr;
    }();
    return can;
}

std::u16string skeletonUtf16(const std::u16string& text) {
    const USpoofChecker* const checker = spoofChecker();
    if (!checker || text.empty()) return text;

    UErrorCode status = U_ZERO_ERROR;
    const int32_t needed = uspoof_getSkeleton(
        checker, 0,
        reinterpret_cast<const UChar*>(text.data()), static_cast<int32_t>(text.size()),
        nullptr, 0, &status);
    if (status != U_BUFFER_OVERFLOW_ERROR && U_FAILURE(status)) return text;
    std::u16string out(static_cast<std::size_t>(needed), u'\0');
    status = U_ZERO_ERROR;
    uspoof_getSkeleton(
        checker, 0,
        reinterpret_cast<const UChar*>(text.data()), static_cast<int32_t>(text.size()),
        reinterpret_cast<UChar*>(out.data()), needed, &status);
    return U_SUCCESS(status) ? out : text;
}

std::u16string lettersAndDigits(const std::u16string& text) {
    std::u16string out;
    out.reserve(text.size());
    int32_t i = 0;
    const int32_t n = static_cast<int32_t>(text.size());
    while (i < n) {
        UChar32 cp = 0;
        U16_NEXT(text.data(), i, n, cp);
        if (u_isalnum(cp)) {
            appendCodePointUtf16(out, cp);
        }
    }
    return out;
}

std::u16string drawnKey(const std::u16string& text) {
    return lettersAndDigits(caseFold(skeletonUtf16(caseFold(skeletonUtf16(text)))));
}

struct Readings {
    std::u16string as_drawn;
    std::u16string capital_i_as_i;
    std::u16string lowercased_first;
};

Readings readingsOfUtf16(const std::u16string& nfkc) {
    std::u16string as_i = nfkc;
    for (char16_t& c : as_i) {
        if (c == u'I' || c == u'\u0399' || c == u'\u0406' || c == u'\u04C0') {
            c = u'i';
        }
    }
    return {
        drawnKey(nfkc),
        drawnKey(as_i),
        lettersAndDigits(caseFold(skeletonUtf16(caseFold(nfkc)))),
    };
}

Readings readingsOf(std::string_view name) {
    return readingsOfUtf16(normalizeNfkc(cleanedUtf16(name)));
}

bool sameReadings(const Readings& a, const Readings& b) {
    return (!a.as_drawn.empty() && a.as_drawn == b.as_drawn)
        || (!a.capital_i_as_i.empty() && a.capital_i_as_i == b.capital_i_as_i)
        || (!a.lowercased_first.empty() && a.lowercased_first == b.lowercased_first);
}

bool containsKey(const std::vector<std::vector<std::uint8_t>>& keys,
                 std::span<const std::uint8_t> target) {
    for (const auto& k : keys) {
        if (k.size() == target.size() && std::equal(k.begin(), k.end(), target.begin())) {
            return true;
        }
    }
    return false;
}

std::string extractHostFromUrl(std::string_view url) {
    std::size_t start = 0;
    while (start < url.size() && std::isspace(static_cast<unsigned char>(url[start]))) ++start;
    url.remove_prefix(start);
    const std::size_t scheme = url.find("://");
    if (scheme != std::string_view::npos) {
        url.remove_prefix(scheme + 3);
    }
    const std::size_t slash = url.find_first_of("/?#");
    std::string_view authority = (slash == std::string_view::npos) ? url : url.substr(0, slash);
    const std::size_t at = authority.rfind('@');
    if (at != std::string_view::npos) {
        authority.remove_prefix(at + 1);
    }
    if (!authority.empty() && authority.front() == '[') {
        const std::size_t close = authority.find(']');
        if (close != std::string_view::npos) return std::string(authority.substr(1, close - 1));
    }
    const std::size_t colon = authority.find(':');
    if (colon != std::string_view::npos) authority = authority.substr(0, colon);
    return std::string(authority);
}

const cbor::Value* mapField(const cbor::Value& map, std::string_view key) {
    if (map.kind() != cbor::Kind::Map) return nullptr;
    return map.find(key);
}

bool bytesLess(const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b) {
    return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end());
}

}  // namespace

LogosKeys defaultLogosKeys() {
    // Official Logos SLH-DSA-SHA2-192s release anchors are injected via session trust.cbor;
    // defaultLogosKeys() returns empty vectors unless overridden by deployment/tests.
    return {};
}

std::string logosKeyName() { return "logos"; }
std::string logosName() { return "Logos"; }
std::string logosUrl() { return "https://logos.co"; }

std::string statusName(Status status) {
    switch (status) {
        case Status::Trusted:   return "trusted";
        case Status::Untrusted: return "untrusted";
        case Status::Unsigned:  return "unsigned";
        case Status::Unknown:   return "unknown";
        case Status::Invalid:   return "invalid";
        case Status::Bundled:   return "bundled";
    }
    return "unknown";
}

Status statusFromName(std::string_view name) {
    if (name == "trusted")   return Status::Trusted;
    if (name == "untrusted") return Status::Untrusted;
    if (name == "unsigned")  return Status::Unsigned;
    if (name == "invalid")   return Status::Invalid;
    if (name == "bundled")   return Status::Bundled;
    return Status::Unknown;
}

bool isValidProfile(std::string_view profile) noexcept {
    return profile == kSigningProfileSlhDsa192s;
}

bool isValidPublicKey(std::span<const std::uint8_t> public_key) noexcept {
    return public_key.size() == kSlhDsa192sPublicKeyBytes;
}

bool isValidKid(std::span<const std::uint8_t> kid) noexcept {
    return kid.size() >= kMinKidBytes && kid.size() <= kMaxKidBytes;
}

std::string fingerprint(std::span<const std::uint8_t> public_key) {
    if (!isValidPublicKey(public_key)) return {};
    return hash::fingerprint_64(public_key);
}

std::string formatKid(std::span<const std::uint8_t> kid) {
    if (kid.empty()) return {};
    bool printable_ascii = true;
    for (std::uint8_t b : kid) {
        if (b < 0x21 || b > 0x7e) {
            printable_ascii = false;
            break;
        }
    }
    if (printable_ascii) {
        return std::string(reinterpret_cast<const char*>(kid.data()), kid.size());
    }
    return hash::to_hex_lower(kid);
}

bool validateTrustDocument(const TrustDocument& doc, std::string* error_out) {
    auto fail = [&](std::string msg) {
        if (error_out) *error_out = std::move(msg);
        return false;
    };
    if (doc.format != kTrustFormatV2 && doc.format != kTrustFormatV1) {
        return fail("unsupported trust format: " + doc.format);
    }
    if (!isValidProfile(doc.signing_profile)) {
        return fail("unsupported signing profile: " + doc.signing_profile);
    }
    for (std::size_t i = 0; i < doc.anchors.size(); ++i) {
        const auto& a = doc.anchors[i];
        if (!isValidKid(a.kid)) {
            return fail("anchor kid must be 1..128 bytes");
        }
        if (!isValidPublicKey(a.public_key)) {
            return fail("anchor public_key must be exactly 48 bytes (SLH-DSA-SHA2-192s)");
        }
        if (i > 0 && !bytesLess(doc.anchors[i - 1].kid, a.kid)) {
            return fail("anchors must be in strictly ascending kid byte order");
        }
        if (a.packages.empty()) {
            return fail("anchor packages list must not be empty");
        }
        for (std::size_t j = 0; j < a.packages.size(); ++j) {
            if (a.packages[j].empty() || a.packages[j].size() > 128) {
                return fail("anchor package name must be 1..128 bytes");
            }
            if (j > 0 && !(a.packages[j - 1] < a.packages[j])) {
                return fail("anchor packages must be in strictly ascending UTF-8 order");
            }
        }
    }
    return true;
}

std::optional<TrustDocument> parseTrustCbor(std::span<const std::uint8_t> cbor_bytes,
                                            std::string* error_out) {
    auto fail = [&](std::string msg) -> std::optional<TrustDocument> {
        if (error_out) *error_out = std::move(msg);
        return std::nullopt;
    };
    auto dec = cbor::decode(cbor_bytes);
    if (!dec) {
        return fail(std::string("invalid CBOR in trust document: ") + dec.error().what);
    }
    if (dec->kind() != cbor::Kind::Map) {
        return fail("trust document root must be a CBOR map");
    }

    const cbor::Value* fmt = mapField(*dec, "format");
    const cbor::Value* rev = mapField(*dec, "revision");
    const cbor::Value* dev = mapField(*dec, "development");
    if (!fmt || fmt->kind() != cbor::Kind::Text) return fail("missing text field 'format'");
    if (!rev || rev->kind() != cbor::Kind::Uint) return fail("missing uint field 'revision'");
    if (!dev || dev->kind() != cbor::Kind::Bool) return fail("missing bool field 'development'");

    TrustDocument doc;
    doc.format = std::string(fmt->text_view());
    doc.revision = rev->arg();
    doc.development = dev->as_bool();

    if (doc.format == kTrustFormatV1) {
        if (dec->entries().size() != 3) {
            return fail("trust.v1 contains unknown fields");
        }
        doc.format = std::string(kTrustFormatV2);
        doc.signing_profile = std::string(kSigningProfileSlhDsa192s);
        return doc;
    }
    if (doc.format != kTrustFormatV2) {
        return fail("unsupported trust format: " + doc.format);
    }
    if (dec->entries().size() != 6) {
        return fail("trust.v2 must have exactly 6 fields (closed schema)");
    }

    const cbor::Value* signing = mapField(*dec, "signing");
    const cbor::Value* catalog = mapField(*dec, "catalog");
    const cbor::Value* provenance = mapField(*dec, "provenance");
    if (!signing || signing->kind() != cbor::Kind::Map) return fail("missing map field 'signing'");
    if (!catalog || catalog->kind() != cbor::Kind::Map) return fail("missing map field 'catalog'");
    if (!provenance || provenance->kind() != cbor::Kind::Map) return fail("missing map field 'provenance'");

    const cbor::Value* prof = mapField(*signing, "profile");
    const cbor::Value* anchors = mapField(*signing, "anchors");
    if (!prof || prof->kind() != cbor::Kind::Text) return fail("missing signing.profile");
    if (!anchors || anchors->kind() != cbor::Kind::Array) return fail("missing signing.anchors");
    doc.signing_profile = std::string(prof->text_view());

    for (const auto& item : anchors->items()) {
        if (item.kind() != cbor::Kind::Map || item.entries().size() != 4) {
            return fail("trust_anchor must be a 4-field map");
        }
        const cbor::Value* kid = mapField(item, "kid");
        const cbor::Value* pk = mapField(item, "public_key");
        const cbor::Value* pkgs = mapField(item, "packages");
        const cbor::Value* adev = mapField(item, "development");
        if (!kid || kid->kind() != cbor::Kind::Bytes) return fail("anchor missing bytes 'kid'");
        if (!pk || pk->kind() != cbor::Kind::Bytes) return fail("anchor missing bytes 'public_key'");
        if (!pkgs || pkgs->kind() != cbor::Kind::Array) return fail("anchor missing array 'packages'");
        if (!adev || adev->kind() != cbor::Kind::Bool) return fail("anchor missing bool 'development'");

        TrustAnchor anchor;
        anchor.kid.assign(kid->data().begin(), kid->data().end());
        anchor.public_key.assign(pk->data().begin(), pk->data().end());
        anchor.development = adev->as_bool();
        for (const auto& pv : pkgs->items()) {
            if (pv.kind() != cbor::Kind::Text) return fail("anchor package entry must be text");
            anchor.packages.emplace_back(pv.text_view());
        }
        doc.anchors.push_back(std::move(anchor));
    }

    if (const cbor::Value* sel = mapField(*catalog, "selected")) {
        if (sel->kind() != cbor::Kind::Text) return fail("catalog.selected must be text");
        doc.catalog_profile = std::string(sel->text_view());
    } else if (!catalog->entries().empty()) {
        return fail("catalog selection has unknown field");
    }

    if (const cbor::Value* sel = mapField(*provenance, "selected")) {
        if (sel->kind() != cbor::Kind::Text) return fail("provenance.selected must be text");
        doc.provenance_profile = std::string(sel->text_view());
    } else if (!provenance->entries().empty()) {
        return fail("provenance selection has unknown field");
    }

    std::string val_err;
    if (!validateTrustDocument(doc, &val_err)) {
        return fail(val_err);
    }
    return doc;
}

std::vector<std::uint8_t> encodeTrustCbor(const TrustDocument& doc) {
    std::vector<TrustAnchor> sorted_anchors = doc.anchors;
    std::sort(sorted_anchors.begin(), sorted_anchors.end(),
              [](const TrustAnchor& a, const TrustAnchor& b) { return bytesLess(a.kid, b.kid); });

    std::vector<cbor::Value> anchors_arr;
    anchors_arr.reserve(sorted_anchors.size());
    for (auto a : sorted_anchors) {
        std::sort(a.packages.begin(), a.packages.end());
        a.packages.erase(std::unique(a.packages.begin(), a.packages.end()), a.packages.end());
        std::vector<cbor::Value> pkgs_arr;
        pkgs_arr.reserve(a.packages.size());
        for (const auto& p : a.packages) pkgs_arr.push_back(cbor::Value::text(p));
        anchors_arr.push_back(cbor::Value::map({
            {cbor::Value::text("kid"), cbor::Value::bytes(a.kid)},
            {cbor::Value::text("public_key"), cbor::Value::bytes(a.public_key)},
            {cbor::Value::text("packages"), cbor::Value::array(std::move(pkgs_arr))},
            {cbor::Value::text("development"), cbor::Value::boolean(a.development)},
        }));
    }

    std::vector<cbor::Entry> cat_entries;
    if (doc.catalog_profile && !doc.catalog_profile->empty()) {
        cat_entries.push_back({cbor::Value::text("selected"), cbor::Value::text(*doc.catalog_profile)});
    }
    std::vector<cbor::Entry> prov_entries;
    if (doc.provenance_profile && !doc.provenance_profile->empty()) {
        prov_entries.push_back({cbor::Value::text("selected"), cbor::Value::text(*doc.provenance_profile)});
    }

    cbor::Value root = cbor::Value::map({
        {cbor::Value::text("format"), cbor::Value::text(std::string(kTrustFormatV2))},
        {cbor::Value::text("revision"), cbor::Value::uint(doc.revision)},
        {cbor::Value::text("development"), cbor::Value::boolean(doc.development)},
        {cbor::Value::text("signing"), cbor::Value::map({
            {cbor::Value::text("profile"), cbor::Value::text(doc.signing_profile)},
            {cbor::Value::text("anchors"), cbor::Value::array(std::move(anchors_arr))},
        })},
        {cbor::Value::text("catalog"), cbor::Value::map(std::move(cat_entries))},
        {cbor::Value::text("provenance"), cbor::Value::map(std::move(prov_entries))},
    });
    return cbor::encode(root);
}

ContinuityCheck checkTrustContinuity(const TrustDocument& prev,
                                     const TrustDocument& next,
                                     bool require_additive_only) {
    ContinuityCheck out;
    std::string val_err;
    if (!validateTrustDocument(next, &val_err)) {
        out.error = val_err;
        return out;
    }
    if (next.revision <= prev.revision) {
        out.error = "trust revision rollback or replay: next.revision must be > prev.revision";
        return out;
    }

    // Check whether `next` is monotonically additive over `prev` ([BC-C7], [I179]).
    bool additive = true;
    if (prev.development && !next.development) {
        additive = false;
    }
    for (const auto& pa : prev.anchors) {
        auto it = std::find_if(next.anchors.begin(), next.anchors.end(), [&](const TrustAnchor& na) {
            return na.kid == pa.kid;
        });
        if (it == next.anchors.end() || it->public_key != pa.public_key || (it->development && !pa.development)) {
            additive = false;
            break;
        }
        for (const auto& pkg : pa.packages) {
            if (!std::binary_search(it->packages.begin(), it->packages.end(), pkg)) {
                additive = false;
                break;
            }
        }
        if (!additive) break;
    }

    out.is_additive = additive;
    if (require_additive_only && !additive) {
        out.error = "trust withdrawal requires full logosd restart (BC-C7 / I179)";
        return out;
    }
    out.ok = true;
    return out;
}

std::string shown(std::string_view text) {
    const std::u16string clean = cleanedUtf16(text);
    constexpr int32_t kMaxCodePoints = 64;
    int32_t i = 0;
    const int32_t n = static_cast<int32_t>(clean.size());
    int32_t count = 0;
    int32_t cut_idx = n;
    while (i < n) {
        UChar32 cp = 0;
        const int32_t prev_i = i;
        U16_NEXT(clean.data(), i, n, cp);
        if (count == kMaxCodePoints - 1) {
            cut_idx = prev_i;
        }
        ++count;
        if (count > kMaxCodePoints) {
            std::u16string truncated = clean.substr(0, static_cast<std::size_t>(cut_idx));
            truncated.push_back(u'\u2026');
            return utf16ToUtf8(truncated);
        }
    }
    return utf16ToUtf8(clean);
}

bool namesLookAlike(std::string_view a, std::string_view b) {
    if (!canCompareNames()) return true;
    return sameReadings(readingsOf(a), readingsOf(b));
}

bool claimsLogos(std::string_view name) {
    if (!canCompareNames()) return true;
    static const Readings kLogos = readingsOf(logosName());
    const std::u16string text = normalizeNfkc(cleanedUtf16(name));
    std::vector<std::u16string> words;
    std::u16string cur;
    int32_t i = 0;
    const int32_t n = static_cast<int32_t>(text.size());
    while (i < n) {
        UChar32 cp = 0;
        U16_NEXT(text.data(), i, n, cp);
        if (u_isalnum(cp)) {
            appendCodePointUtf16(cur, cp);
        } else if (!cur.empty()) {
            words.push_back(std::move(cur));
            cur.clear();
        }
    }
    if (!cur.empty()) words.push_back(std::move(cur));

    for (std::size_t w = 0; w < words.size(); ++w) {
        std::u16string joined;
        for (std::size_t k = w; k < words.size(); ++k) {
            if (k > w) joined.push_back(u' ');
            joined.append(words[k]);
        }
        const Readings r = readingsOfUtf16(joined);
        if (r.as_drawn.starts_with(kLogos.as_drawn)
            || r.capital_i_as_i.starts_with(kLogos.capital_i_as_i)
            || r.lowercased_first.starts_with(kLogos.lowercased_first)) {
            return true;
        }
    }
    return false;
}

std::string publisherName(std::string_view display_name,
                          std::span<const std::uint8_t> public_key,
                          const LogosKeys& logos) {
    if (containsKey(logos.public_keys, public_key) || containsKey(logos.revoked, public_key)) {
        return logosName();
    }
    const std::string sanitized = shown(display_name);
    if (claimsLogos(display_name) || claimsLogos(sanitized)) return {};
    return sanitized;
}

std::string publisherUrl(std::string_view url,
                         std::span<const std::uint8_t> public_key,
                         const LogosKeys& logos) {
    if (containsKey(logos.public_keys, public_key) || containsKey(logos.revoked, public_key)) {
        return logosUrl();
    }
    if (claimsLogos(extractHostFromUrl(url))) return {};
    return shown(url);
}

bool isTrustedForPackage(const TrustDocument& doc,
                         std::span<const std::uint8_t> public_key,
                         std::string_view package_name,
                         const LogosKeys& logos) {
    if (!isValidPublicKey(public_key)) return false;
    if (containsKey(logos.revoked, public_key)) return false;
    for (const auto& anchor : doc.anchors) {
        if (anchor.development && !doc.development) continue;
        const bool key_matches =
            (anchor.public_key.size() == public_key.size()
             && std::equal(anchor.public_key.begin(), anchor.public_key.end(), public_key.begin()))
            || (containsKey(logos.public_keys, anchor.public_key)
                && containsKey(logos.public_keys, public_key));
        if (!key_matches) continue;
        if (std::find(anchor.packages.begin(), anchor.packages.end(), package_name) != anchor.packages.end()) {
            return true;
        }
    }
    return false;
}

Package fromVerifiedPackage(std::string_view name,
                            std::string_view version,
                            std::string_view signing_profile,
                            std::span<const std::uint8_t> signer_kid,
                            std::span<const std::uint8_t> signer_public_key,
                            std::string_view blake3_digest,
                            bool signature_valid,
                            const TrustDocument& trust_doc,
                            std::string_view claimed_signer_name,
                            std::string_view claimed_signer_url,
                            const LogosKeys& logos) {
    Package pkg;
    pkg.name = std::string(name);
    pkg.version = std::string(version);
    pkg.signing_profile = std::string(signing_profile);
    pkg.signer_kid.assign(signer_kid.begin(), signer_kid.end());
    pkg.signer_public_key.assign(signer_public_key.begin(), signer_public_key.end());
    pkg.blake3_digest = std::string(blake3_digest);
    pkg.claimed_signer_name = std::string(claimed_signer_name);
    pkg.claimed_signer_url = std::string(claimed_signer_url);

    if (signer_public_key.empty()) {
        pkg.status = signature_valid ? Status::Unsigned : Status::Invalid;
        return pkg;
    }
    if (!signature_valid || !isValidProfile(signing_profile)
        || !isValidPublicKey(signer_public_key)
        || containsKey(logos.revoked, signer_public_key)) {
        pkg.status = Status::Invalid;
        return pkg;
    }
    pkg.status = isTrustedForPackage(trust_doc, signer_public_key, name, logos)
        ? Status::Trusted
        : Status::Untrusted;
    return pkg;
}

Package fromInstalledPackage(std::string_view name,
                             std::string_view version,
                             std::string_view install_type,
                             std::string_view signing_profile,
                             std::span<const std::uint8_t> signer_kid,
                             std::span<const std::uint8_t> signer_public_key,
                             std::string_view blake3_digest,
                             const TrustDocument& trust_doc,
                             const LogosKeys& logos) {
    Package pkg;
    pkg.name = std::string(name);
    pkg.version = std::string(version);
    pkg.installed = true;
    pkg.signing_profile = std::string(signing_profile);
    pkg.signer_kid.assign(signer_kid.begin(), signer_kid.end());
    pkg.signer_public_key.assign(signer_public_key.begin(), signer_public_key.end());
    pkg.blake3_digest = std::string(blake3_digest);

    if (install_type == "embedded") {
        pkg.status = Status::Bundled;
        return pkg;
    }
    if (signer_public_key.empty()) {
        pkg.status = Status::Unsigned;
        return pkg;
    }
    if (!isValidProfile(signing_profile) || !isValidPublicKey(signer_public_key)) {
        pkg.status = Status::Unknown;
        return pkg;
    }
    if (containsKey(logos.revoked, signer_public_key)) {
        pkg.status = Status::Invalid;
        return pkg;
    }
    pkg.status = isTrustedForPackage(trust_doc, signer_public_key, name, logos)
        ? Status::Trusted
        : Status::Untrusted;
    return pkg;
}

TrustSummary summarize(const std::vector<Package>& packages,
                       const TrustDocument& trust_doc,
                       std::string_view about,
                       const LogosKeys& logos) {
    struct Claim {
        Readings readings;
        std::vector<std::uint8_t> public_key;
        std::string name;
    };

    std::vector<Claim> claimed;
    claimed.push_back({readingsOf(logosName()), {}, logosName()});
    for (const auto& pk : logos.public_keys) {
        claimed.push_back({readingsOf(logosName()), pk, logosName()});
    }
    for (const auto& anchor : trust_doc.anchors) {
        const std::string label = publisherName(anchor.display_name, anchor.public_key, logos);
        if (!label.empty() && label != logosName()) {
            claimed.push_back({readingsOf(label), anchor.public_key, label});
        }
    }

    auto impersonated = [&](const Package& p) -> std::string {
        const Readings written = readingsOf(p.claimed_signer_name);
        const Readings drawn = readingsOf(shown(p.claimed_signer_name));
        std::string copied;
        for (const auto& c : claimed) {
            if (!sameReadings(c.readings, written) && !sameReadings(c.readings, drawn)) continue;
            if (!c.public_key.empty() && c.public_key == p.signer_public_key) return {};
            if (copied.empty()) copied = c.name;
        }
        if (copied.empty() && !containsKey(logos.public_keys, p.signer_public_key)
            && (claimsLogos(p.claimed_signer_name) || claimsLogos(shown(p.claimed_signer_name)))) {
            copied = logosName();
        }
        return copied;
    };

    auto trustedName = [&](std::span<const std::uint8_t> pk) -> std::string {
        if (containsKey(logos.public_keys, pk)) return logosName();
        for (const auto& a : trust_doc.anchors) {
            if (a.public_key.size() == pk.size()
                && std::equal(a.public_key.begin(), a.public_key.end(), pk.begin())) {
                const std::string label = publisherName(a.display_name, pk, logos);
                if (!label.empty()) return label;
                if (!a.kid.empty()) return formatKid(a.kid);
            }
        }
        return "key " + fingerprint(pk);
    };

    TrustSummary out;
    std::optional<Package> about_pkg;

    for (Package p : packages) {
        if (!p.signer_public_key.empty() && containsKey(logos.revoked, p.signer_public_key)) {
            p.status = Status::Invalid;
        }
        if (p.built_in || p.reserved || p.backend_taken || p.check_failed) {
            p.status = Status::Invalid;
        }

        PackageVerdict v;
        v.name = shown(p.name);
        v.version = shown(p.version);
        v.status = p.status;
        v.signer_kid = formatKid(p.signer_kid);
        v.signer_public_key_hex = hash::to_hex_lower(p.signer_public_key);
        v.signer_fingerprint = fingerprint(p.signer_public_key);
        v.blake3_digest = p.blake3_digest;
        v.claimed_signer_name = shown(p.claimed_signer_name);
        v.claimed_signer_url = shown(p.claimed_signer_url);
        v.built_in = p.built_in;
        v.reserved = p.reserved;
        v.backend_taken = p.backend_taken;
        v.check_failed = p.check_failed;
        v.replaces = p.replaces_signed_by.empty() ? std::string{} : trustedName(p.replaces_signed_by);
        v.replaces_unverified = p.replaces_unverified;
        v.installed = p.installed;
        v.offered = p.offered;

        if (p.status == Status::Trusted) {
            v.publisher = trustedName(p.signer_public_key);
        } else if (p.status == Status::Untrusted) {
            v.publisher = v.claimed_signer_name;
            v.impersonates = impersonated(p);
        }

        out.by_name[p.name] = v;

        const bool changes_hands = !v.replaces.empty() || v.replaces_unverified;
        if ((p.status == Status::Trusted && !changes_hands) || p.installed || p.offered) {
            continue;
        }

        out.blocked = out.blocked || (p.status == Status::Invalid);
        const bool is_untrusted = (p.status == Status::Untrusted);
        if (is_untrusted && p.name == about && !changes_hands) {
            about_pkg = p;
        }

        out.attention_packages.push_back(v);
        if (!is_untrusted) continue;

        auto it = std::find_if(out.untrusted_publishers.begin(), out.untrusted_publishers.end(),
                               [&](const PublisherVerdict& pv) {
                                   return pv.public_key_hex == v.signer_public_key_hex;
                               });
        if (it == out.untrusted_publishers.end()) {
            PublisherVerdict pv;
            pv.kid = v.signer_kid;
            pv.public_key_hex = v.signer_public_key_hex;
            pv.fingerprint = v.signer_fingerprint;
            pv.claimed_name = v.claimed_signer_name;
            pv.claimed_url = v.claimed_signer_url;
            pv.packages.push_back(v.name);
            pv.impersonates = v.impersonates;
            out.untrusted_publishers.push_back(std::move(pv));
        } else {
            it->packages.push_back(v.name);
            if (it->claimed_name.empty()) it->claimed_name = v.claimed_signer_name;
            if (it->impersonates.empty()) it->impersonates = v.impersonates;
        }
    }

    if (about_pkg) {
        const std::string about_hex = hash::to_hex_lower(about_pkg->signer_public_key);
        for (const auto& pv : out.untrusted_publishers) {
            if (pv.public_key_hex == about_hex && pv.impersonates.empty()) {
                PublisherVerdict candidate = pv;
                candidate.claimed_name = shown(about_pkg->claimed_signer_name);
                candidate.claimed_url = shown(about_pkg->claimed_signer_url);
                out.trust_candidate = std::move(candidate);
                break;
            }
        }
    }

    out.needs_prompt = !out.attention_packages.empty();
    out.can_trust = out.trust_candidate.has_value();
    bool covers_all = out.can_trust;
    if (out.can_trust) {
        const std::string& cand_hex = out.trust_candidate->public_key_hex;
        for (const auto& att : out.attention_packages) {
            const bool same_key = (att.signer_public_key_hex == cand_hex);
            if (!same_key || !att.replaces.empty() || att.replaces_unverified) {
                covers_all = false;
                break;
            }
        }
    }
    out.trust_covers_all = covers_all;
    return out;
}

std::vector<Package> unchecked(std::vector<Package> packages) {
    for (auto& p : packages) {
        if (p.status == Status::Trusted || p.status == Status::Untrusted) {
            p.status = Status::Unknown;
        }
    }
    return packages;
}

std::string keyNameFor(std::span<const std::uint8_t> public_key, const LogosKeys& logos) {
    if (containsKey(logos.public_keys, public_key)) return logosKeyName();
    const auto d = hash::blake3_256(public_key);
    return "publisher-" + hash::to_hex_lower(std::span<const std::uint8_t>(d.data(), 8));
}

cbor::Value toCbor(const TrustSummary& s) {
    std::vector<cbor::Value> att_arr;
    for (const auto& p : s.attention_packages) {
        att_arr.push_back(cbor::Value::map({
            {cbor::Value::text("name"), cbor::Value::text(p.name)},
            {cbor::Value::text("version"), cbor::Value::text(p.version)},
            {cbor::Value::text("status"), cbor::Value::text(statusName(p.status))},
            {cbor::Value::text("signer_kid"), cbor::Value::text(p.signer_kid)},
            {cbor::Value::text("fingerprint"), cbor::Value::text(p.signer_fingerprint)},
            {cbor::Value::text("blake3_digest"), cbor::Value::text(p.blake3_digest)},
            {cbor::Value::text("claimed_signer_name"), cbor::Value::text(p.claimed_signer_name)},
            {cbor::Value::text("claimed_signer_url"), cbor::Value::text(p.claimed_signer_url)},
            {cbor::Value::text("impersonates"), cbor::Value::text(p.impersonates)},
        }));
    }

    std::vector<cbor::Entry> by_name_entries;
    for (const auto& [name, v] : s.by_name) {
        by_name_entries.push_back({
            cbor::Value::text(name),
            cbor::Value::map({
                {cbor::Value::text("status"), cbor::Value::text(statusName(v.status))},
                {cbor::Value::text("publisher"), cbor::Value::text(v.publisher)},
                {cbor::Value::text("impersonates"), cbor::Value::text(v.impersonates)},
                {cbor::Value::text("installed"), cbor::Value::boolean(v.installed)},
                {cbor::Value::text("signer_kid"), cbor::Value::text(v.signer_kid)},
                {cbor::Value::text("fingerprint"), cbor::Value::text(v.signer_fingerprint)},
            }),
        });
    }

    return cbor::Value::map({
        {cbor::Value::text("needs_prompt"), cbor::Value::boolean(s.needs_prompt)},
        {cbor::Value::text("blocked"), cbor::Value::boolean(s.blocked)},
        {cbor::Value::text("can_trust"), cbor::Value::boolean(s.can_trust)},
        {cbor::Value::text("trust_covers_all"), cbor::Value::boolean(s.trust_covers_all)},
        {cbor::Value::text("packages"), cbor::Value::array(std::move(att_arr))},
        {cbor::Value::text("by_name"), cbor::Value::map(std::move(by_name_entries))},
    });
}

}  // namespace logos::trust
