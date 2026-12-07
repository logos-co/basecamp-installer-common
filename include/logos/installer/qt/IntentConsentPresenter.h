// logos/installer/qt/IntentConsentPresenter.h — Host-shell Qt6 presenter helper for
// Logos Basecamp's OverlayDialogs.qml ([BC-C5], BCP §5.4 l.386).
//
// Strictly separates authenticated Runtime/Package-Manager facts (signer kid, 48-byte
// SLH-DSA-SHA2-192s fingerprint, package@version, BLAKE3-256 manifest digest, canonical
// permission-profile.v2 IDs & constraints, required contract roots) from untrusted
// publisher-supplied display strings (claimed name, URL, display name, reason text).
#pragma once

#include <logos/installer/core/PackageTrust.hpp>

#include <QObject>
#include <QVariantList>
#include <QVariantMap>

namespace logos::installer::qt {

class IntentConsentPresenter : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantMap authenticatedFacts READ authenticatedFacts NOTIFY presentationChanged)
    Q_PROPERTY(QVariantMap untrustedPublisherClaims READ untrustedPublisherClaims NOTIFY presentationChanged)
    Q_PROPERTY(bool blocked READ blocked NOTIFY presentationChanged)
    Q_PROPERTY(bool hasImpersonationWarning READ hasImpersonationWarning NOTIFY presentationChanged)

public:
    explicit IntentConsentPresenter(QObject* parent = nullptr);

    void setPresentation(const logos::installer::ConsentPresentation& presentation);
    void clear();

    QVariantMap authenticatedFacts() const { return m_authenticatedFacts; }
    QVariantMap untrustedPublisherClaims() const { return m_untrustedClaims; }
    bool blocked() const { return m_blocked; }
    bool hasImpersonationWarning() const { return m_hasImpersonationWarning; }

    // Pure conversion helper producing `{ authenticatedFacts: {...}, untrustedPublisherClaims: {...} }`.
    static QVariantMap toDialogModel(const logos::installer::ConsentPresentation& presentation);

signals:
    void presentationChanged();

private:
    QVariantMap m_authenticatedFacts;
    QVariantMap m_untrustedClaims;
    bool m_blocked = false;
    bool m_hasImpersonationWarning = false;
};

}  // namespace logos::installer::qt
