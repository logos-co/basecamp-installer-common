#include <logos/installer/qt/IntentConsentPresenter.h>

#include <QString>

namespace logos::installer::qt {

namespace {

QString qstr(const std::string& s) {
    return QString::fromUtf8(s.data(), static_cast<qsizetype>(s.size()));
}

}  // namespace

IntentConsentPresenter::IntentConsentPresenter(QObject* parent) : QObject(parent) {}

QVariantMap IntentConsentPresenter::toDialogModel(const logos::installer::ConsentPresentation& p) {
    QVariantList perms;
    perms.reserve(static_cast<qsizetype>(p.authenticated.permissions.size()));
    for (const auto& perm : p.authenticated.permissions) {
        // Only authenticated permission ID + normalized constraint facts go into authenticatedFacts!
        perms.append(QVariantMap{
            {QStringLiteral("permissionId"), qstr(perm.permission_id)},
            {QStringLiteral("normalizedScope"), qstr(perm.normalized_scope)},
            {QStringLiteral("isElevated"), perm.is_elevated},
        });
    }

    QVariantList reqs;
    reqs.reserve(static_cast<qsizetype>(p.authenticated.requirements.size()));
    for (const auto& req : p.authenticated.requirements) {
        reqs.append(QVariantMap{
            {QStringLiteral("moduleName"), qstr(req.module_name)},
            {QStringLiteral("contractRootHex"), qstr(req.contract_root_hex)},
            {QStringLiteral("cardinality"), qstr(req.cardinality)},
        });
    }

    QVariantMap auth{
        {QStringLiteral("packageName"), qstr(p.authenticated.package_name)},
        {QStringLiteral("version"), qstr(p.authenticated.version)},
        {QStringLiteral("fromVersion"), qstr(p.authenticated.from_version)},
        {QStringLiteral("signingProfile"), qstr(p.authenticated.signing_profile)},
        {QStringLiteral("signerKid"), qstr(p.authenticated.signer_kid)},
        {QStringLiteral("signerPublicKeyHex"), qstr(p.authenticated.signer_public_key_hex)},
        {QStringLiteral("signerFingerprint"), qstr(p.authenticated.signer_fingerprint)},
        {QStringLiteral("manifestDigest"), qstr(p.authenticated.manifest_digest)},
        {QStringLiteral("trustStatus"), qstr(p.authenticated.trust_status)},
        {QStringLiteral("trustedPublisherLabel"), qstr(p.authenticated.trusted_publisher_label)},
        {QStringLiteral("impersonates"), qstr(p.authenticated.impersonates)},
        {QStringLiteral("blocked"), p.authenticated.blocked},
        {QStringLiteral("requestedPermissions"), perms},
        {QStringLiteral("requiredContracts"), reqs},
    };

    QVariantMap reasons;
    for (const auto& [perm_id, reason_text] : p.untrusted_claims.permission_reasons) {
        reasons.insert(qstr(perm_id), qstr(reason_text));
    }

    QVariantMap claims{
        {QStringLiteral("claimedSignerName"), qstr(p.untrusted_claims.claimed_signer_name)},
        {QStringLiteral("claimedSignerUrl"), qstr(p.untrusted_claims.claimed_signer_url)},
        {QStringLiteral("claimedDisplayName"), qstr(p.untrusted_claims.claimed_display_name)},
        {QStringLiteral("claimedDescription"), qstr(p.untrusted_claims.claimed_description)},
        {QStringLiteral("permissionReasons"), reasons},
    };

    return QVariantMap{
        {QStringLiteral("authenticatedFacts"), auth},
        {QStringLiteral("untrustedPublisherClaims"), claims},
    };
}

void IntentConsentPresenter::setPresentation(const logos::installer::ConsentPresentation& presentation) {
    const QVariantMap model = toDialogModel(presentation);
    m_authenticatedFacts = model.value(QStringLiteral("authenticatedFacts")).toMap();
    m_untrustedClaims = model.value(QStringLiteral("untrustedPublisherClaims")).toMap();
    m_blocked = presentation.authenticated.blocked;
    m_hasImpersonationWarning = !presentation.authenticated.impersonates.empty();
    emit presentationChanged();
}

void IntentConsentPresenter::clear() {
    m_authenticatedFacts.clear();
    m_untrustedClaims.clear();
    m_blocked = false;
    m_hasImpersonationWarning = false;
    emit presentationChanged();
}

}  // namespace logos::installer::qt
