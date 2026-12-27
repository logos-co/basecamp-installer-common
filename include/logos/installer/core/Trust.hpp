// logos/installer/core/Trust.hpp — Post-quantum package signer trust, trust.cbor v2 continuity,
// and ICU UTS #39 confusable/impersonation detection (Qt-free C++20).
//
// Upgrades legacy Ed25519 did:jwk trust checking to Logos Core LGX v1:
//   - Signing profile: `logos.package-signing.cose-sign1-slh-dsa-sha2-192s`
//   - Raw public key:  48 bytes (`bstr .size 48`)
//   - Key identifier:  1..128 bytes (`bstr .size (1..128)`)
//   - Digests:         BLAKE3-256 (`bstr .size 32`)
//   - Trust store:     `logos-core-nim.trust.v2` (`trust.cbor`) with monotonic revision continuity
//                      and additive-only live reload validation ([BC-C7], [I179]).
//   - Impersonation:   ICU `uspoof` UTS #39 skeleton + NFKC + 3-reading lookalike checks.
//   - Anti-spoofing:   Separates authenticated Runtime/PM facts from untrusted publisher claims
//                      ([BC-C5], BCP §5.4 l.386).
#pragma once

#include <logos/sdk/cbor.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace logos::trust {

inline constexpr std::string_view kSigningProfileSlhDsa192s =
    "logos.package-signing.cose-sign1-slh-dsa-sha2-192s";
inline constexpr std::string_view kTrustFormatV2 = "logos-core-nim.trust.v2";
inline constexpr std::string_view kTrustFormatV1 = "logos-core-nim.trust.v1";
inline constexpr std::size_t kSlhDsa192sPublicKeyBytes = 48;
inline constexpr std::size_t kMinKidBytes = 1;
inline constexpr std::size_t kMaxKidBytes = 128;

// One signer anchor in `logos-core-nim.trust.v2` (`trustdoc.cddl`).
struct TrustAnchor {
    std::vector<std::uint8_t> kid;          // 1..128 bytes
    std::vector<std::uint8_t> public_key;   // exactly 48 bytes (SLH-DSA-SHA2-192s)
    std::vector<std::string> packages;      // non-empty, strictly ascending UTF-8 order
    bool development = false;
    // Optional local UI display metadata (never stored inside trust.cbor, never authoritative).
    std::string display_name;
    std::string url;
};

struct TrustDocument {
    std::string format = std::string(kTrustFormatV2);
    std::uint64_t revision = 0;
    bool development = false;
    std::string signing_profile = std::string(kSigningProfileSlhDsa192s);
    std::vector<TrustAnchor> anchors;
    std::optional<std::string> catalog_profile;
    std::optional<std::string> provenance_profile;
};

struct ContinuityCheck {
    bool ok = false;
    bool is_additive = false;  // true iff every previous anchor+package remains present with same key
    std::string error;
};

// Built-in Logos release keys (SLH-DSA-SHA2-192s 48-byte public keys + revoked keys).
struct LogosKeys {
    std::vector<std::vector<std::uint8_t>> public_keys;  // current active key first, then older active
    std::vector<std::vector<std::uint8_t>> revoked;      // revoked keys: always Status::Invalid
};

LogosKeys defaultLogosKeys();
std::string logosKeyName();
std::string logosName();
std::string logosUrl();

enum class Status : std::uint8_t {
    Trusted,    // signed by a trusted anchor authorized for this package
    Untrusted,  // valid SLH-DSA-SHA2-192s key, not trusted for this package yet
    Unsigned,   // no signer present
    Unknown,    // signer could not be checked / ambiguous
    Invalid,    // malformed key/profile, failed signature, revoked key, or blocked rule
    Bundled,    // shipped with Logos Basecamp itself
};

std::string statusName(Status status);
Status statusFromName(std::string_view name);

// Strict validators for SLH-DSA-SHA2-192s signing material.
bool isValidProfile(std::string_view profile) noexcept;
bool isValidPublicKey(std::span<const std::uint8_t> public_key) noexcept;
bool isValidKid(std::span<const std::uint8_t> kid) noexcept;

// First 64 bits of BLAKE3-256(public_key), formatted as "7F3A 91C2 0B4D E8A6".
// Empty if `public_key` is not a valid 48-byte SLH-DSA-SHA2-192s key.
std::string fingerprint(std::span<const std::uint8_t> public_key);

// Formats a `kid` as printable ASCII if safe, otherwise lowercase hex.
std::string formatKid(std::span<const std::uint8_t> kid);

// Canonical `trust.cbor` v2 (and legacy v1 read-only) parsing, validation, encoding,
// and revision continuity checking ([BC-C7], [I179]).
std::optional<TrustDocument> parseTrustCbor(std::span<const std::uint8_t> cbor_bytes,
                                            std::string* error_out = nullptr);
std::vector<std::uint8_t> encodeTrustCbor(const TrustDocument& doc);
bool validateTrustDocument(const TrustDocument& doc, std::string* error_out = nullptr);

// Verifies revision monotonicity (`next.revision > prev.revision`) and validates `next`.
// When `require_additive_only` is true (live `reload-package-trust` per [BC-C7] / [O-BC1]),
// rejects any removal or key-change of previously trusted anchors/packages (withdrawals
// require a full `logosd` restart per [I179]).
ContinuityCheck checkTrustContinuity(const TrustDocument& prev,
                                     const TrustDocument& next,
                                     bool require_additive_only = false);

// Scrubs control, format, bidirectional override, Default_Ignorable, and Braille blank
// characters into spaces, collapses whitespace, and caps length to 64 Unicode code points
// with trailing '…' (U+2026).
std::string shown(std::string_view text);

// ICU prefers a table in the folder that ICU_DATA names to the one that is linked in, and one without entries makes every two
// names different. After this call it reads no files: the tables are those that are linked in. This holds for the whole process,
// whose ICU may be the system's, as in Basecamp. A program calls it at its start: ICU asks for it before the first use, while no
// other thread runs. The questions below call it too, for a program that did not.
void takeLinkedTables();

// ICU UTS #39 confusable & lookalike helpers. Both answer true when ICU's tables for it are missing.
bool claimsLogos(std::string_view name);
bool namesLookAlike(std::string_view a, std::string_view b);

std::string publisherName(std::string_view display_name,
                          std::span<const std::uint8_t> public_key,
                          const LogosKeys& logos = defaultLogosKeys());
std::string publisherUrl(std::string_view url,
                         std::span<const std::uint8_t> public_key,
                         const LogosKeys& logos = defaultLogosKeys());

// Per-package trust input with strict separation of authenticated facts vs untrusted claims.
struct Package {
    // --- Authenticated Runtime / Package Manager facts ---
    std::string name;
    std::string version;
    Status status = Status::Unsigned;
    std::string signing_profile = std::string(kSigningProfileSlhDsa192s);
    std::vector<std::uint8_t> signer_kid;
    std::vector<std::uint8_t> signer_public_key;   // 48 bytes when signed
    std::string blake3_digest;                      // 64-hex BLAKE3-256 of archive/manifest commitment
    bool installed = false;
    bool offered = false;

    // Host-shell policy rules:
    bool built_in = false;
    bool reserved = false;
    bool backend_taken = false;
    bool check_failed = false;
    std::vector<std::uint8_t> replaces_signed_by;  // previous 48-byte pubkey when signer changes
    bool replaces_unverified = false;

    // --- Untrusted publisher-supplied claims (shown clearly separated, never authoritative) ---
    std::string claimed_signer_name;
    std::string claimed_signer_url;
};

// Evaluates whether `public_key` is authorized in `doc` to sign `package_name`.
bool isTrustedForPackage(const TrustDocument& doc,
                         std::span<const std::uint8_t> public_key,
                         std::string_view package_name,
                         const LogosKeys& logos = defaultLogosKeys());

// Judges a verified inspection record from `logos_package_manager.inspect_package`.
Package fromVerifiedPackage(std::string_view name,
                            std::string_view version,
                            std::string_view signing_profile,
                            std::span<const std::uint8_t> signer_kid,
                            std::span<const std::uint8_t> signer_public_key,
                            std::string_view blake3_digest,
                            bool signature_valid,
                            const TrustDocument& trust_doc,
                            std::string_view claimed_signer_name = {},
                            std::string_view claimed_signer_url = {},
                            const LogosKeys& logos = defaultLogosKeys());

// Judges an installed package record (`logos_package_manager.installed_package_record`).
Package fromInstalledPackage(std::string_view name,
                             std::string_view version,
                             std::string_view install_type,
                             std::string_view signing_profile,
                             std::span<const std::uint8_t> signer_kid,
                             std::span<const std::uint8_t> signer_public_key,
                             std::string_view blake3_digest,
                             const TrustDocument& trust_doc,
                             const LogosKeys& logos = defaultLogosKeys());

struct PublisherVerdict {
    std::string kid;
    std::string public_key_hex;
    std::string fingerprint;
    std::string claimed_name;
    std::string claimed_url;
    std::vector<std::string> packages;
    std::string impersonates;
};

struct PackageVerdict {
    std::string name;
    std::string version;
    Status status = Status::Unknown;
    std::string signer_kid;
    std::string signer_public_key_hex;
    std::string signer_fingerprint;
    std::string blake3_digest;
    std::string publisher;           // trusted anchor label or sanitized claimed name
    std::string claimed_signer_name;
    std::string claimed_signer_url;
    std::string impersonates;
    bool built_in = false;
    bool reserved = false;
    bool backend_taken = false;
    bool check_failed = false;
    std::string replaces;
    bool replaces_unverified = false;
    bool installed = false;
    bool offered = false;
};

struct TrustSummary {
    bool needs_prompt = false;
    bool blocked = false;
    bool can_trust = false;
    bool trust_covers_all = false;
    std::optional<PublisherVerdict> trust_candidate;
    std::vector<PackageVerdict> attention_packages;
    std::vector<PublisherVerdict> untrusted_publishers;
    std::map<std::string, PackageVerdict> by_name;
};

TrustSummary summarize(const std::vector<Package>& packages,
                       const TrustDocument& trust_doc,
                       std::string_view about = {},
                       const LogosKeys& logos = defaultLogosKeys());

// Marks Trusted/Untrusted entries as Unknown when trust.cbor could not be loaded.
std::vector<Package> unchecked(std::vector<Package> packages);

// Deterministic key alias derived from BLAKE3-256(public_key).
std::string keyNameFor(std::span<const std::uint8_t> public_key,
                       const LogosKeys& logos = defaultLogosKeys());

// Encodes TrustSummary into canonical CBOR map matching UI verdict conventions.
logos::sdk::cbor::Value toCbor(const TrustSummary& summary);

}  // namespace logos::trust
