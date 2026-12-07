// tests/cpp/tst_installer_qt.cpp — Offscreen Qt6 unit tests for `basecamp_installer_qt`
// (`IntentConsentPresenter` BC-C5 anti-spoofing separation & `PagingProxy`).
#include <logos/installer/qt/IntentConsentPresenter.h>
#include <logos/installer/qt/PagingProxy.h>

#include <logos/sdk/cbor.hpp>

#include <QCoreApplication>
#include <QStringListModel>

#include <iostream>
#include <vector>

namespace {

using namespace logos::installer;
using namespace logos::installer::qt;
namespace trust = logos::trust;
namespace cbor = logos::sdk::cbor;

int g_failures = 0;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " #cond << "\n"; \
            ++g_failures;                                                                \
        }                                                                                \
    } while (0)

std::vector<std::uint8_t> makePubKey48(std::uint8_t seed) {
    std::vector<std::uint8_t> pk(48);
    for (std::size_t i = 0; i < 48; ++i) pk[i] = static_cast<std::uint8_t>((seed * 17u + i) & 0xffu);
    return pk;
}

void testIntentConsentPresenterSeparation() {
    const auto pk = makePubKey48(11);
    trust::TrustDocument doc;
    doc.revision = 1;

    ModuleDeclarationInfo mod;
    mod.module_name = "demo_backend";
    RequestedPermissionInfo p;
    p.permission = "fs-read";
    p.constraints_cbor = cbor::encode(cbor::Value::map({
        {cbor::Value::text("paths"), cbor::Value::array({cbor::Value::text("/data/store")})},
    }));
    p.reason = "Read local catalog files";
    mod.requested_permissions.push_back(p);

    const std::vector<std::uint8_t> kid{'k', 'e', 'y', '-', '1'};
    const auto pkg = trust::fromVerifiedPackage(
        "demo-app", "0.2.0", trust::kSigningProfileSlhDsa192s,
        kid, pk, "deadbeef1234", true, doc,
        "L\xD0\xBEg\xD0\xBEs Fake", "https://fake.example");

    const auto consent = buildConsentPresentation(pkg, {mod}, doc, {}, "Demo App", "Untrusted blurb");

    IntentConsentPresenter presenter;
    int signals_emitted = 0;
    QObject::connect(&presenter, &IntentConsentPresenter::presentationChanged,
                     [&] { ++signals_emitted; });
    presenter.setPresentation(consent);

    CHECK(signals_emitted == 1);
    CHECK(presenter.hasImpersonationWarning());
    CHECK(!presenter.blocked());

    const QVariantMap auth = presenter.authenticatedFacts();
    const QVariantMap claims = presenter.untrustedPublisherClaims();

    // Authenticated facts MUST carry package identity, signer kid, fingerprint, digest, permissions,
    // and NEVER publisher display/reason strings.
    CHECK(auth.value(QStringLiteral("packageName")).toString() == QStringLiteral("demo-app"));
    CHECK(auth.value(QStringLiteral("version")).toString() == QStringLiteral("0.2.0"));
    CHECK(auth.value(QStringLiteral("signerKid")).toString() == QStringLiteral("key-1"));
    CHECK(!auth.value(QStringLiteral("signerFingerprint")).toString().isEmpty());
    CHECK(auth.value(QStringLiteral("manifestDigest")).toString() == QStringLiteral("deadbeef1234"));
    CHECK(auth.value(QStringLiteral("impersonates")).toString() == QStringLiteral("Logos"));
    CHECK(!auth.contains(QStringLiteral("claimedSignerName")));
    CHECK(!auth.contains(QStringLiteral("claimedDescription")));

    const QVariantList perms = auth.value(QStringLiteral("requestedPermissions")).toList();
    CHECK(perms.size() == 1);
    const QVariantMap perm0 = perms.at(0).toMap();
    CHECK(perm0.value(QStringLiteral("permissionId")).toString() == QStringLiteral("fs-read"));
    CHECK(!perm0.contains(QStringLiteral("reason")));

    // Untrusted claims stay cleanly isolated:
    CHECK(claims.value(QStringLiteral("claimedDisplayName")).toString() == QStringLiteral("Demo App"));
    CHECK(claims.value(QStringLiteral("claimedDescription")).toString() == QStringLiteral("Untrusted blurb"));
    const QVariantMap reasons = claims.value(QStringLiteral("permissionReasons")).toMap();
    CHECK(reasons.value(QStringLiteral("fs-read")).toString() == QStringLiteral("Read local catalog files"));
}

void testPagingProxy() {
    QStringList items;
    for (int i = 0; i < 25; ++i) items << QStringLiteral("pkg-%1").arg(i);
    QStringListModel source(items);

    PagingProxy proxy;
    proxy.setPageSize(10);
    proxy.setSourceModel(&source);

    CHECK(proxy.totalCount() == 25);
    CHECK(proxy.pageCount() == 3);
    CHECK(proxy.currentPage() == 1);
    CHECK(proxy.rowCount() == 10);
    CHECK(proxy.data(proxy.index(0, 0), Qt::DisplayRole).toString() == QStringLiteral("pkg-0"));

    proxy.setCurrentPage(3);
    CHECK(proxy.rowCount() == 5);
    CHECK(proxy.data(proxy.index(0, 0), Qt::DisplayRole).toString() == QStringLiteral("pkg-20"));

    // Source structural change resets to page 1
    source.insertRow(0);
    CHECK(proxy.currentPage() == 1);
    CHECK(proxy.totalCount() == 26);
}

}  // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    testIntentConsentPresenterSeparation();
    testPagingProxy();
    if (g_failures != 0) {
        std::cerr << "INSTALLER_QT_TESTS_FAILED: " << g_failures << " assertion(s)\n";
        return 1;
    }
    std::cout << "INSTALLER_QT_TESTS_OK\n";
    return 0;
}
