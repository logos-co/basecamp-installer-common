#include "logos/installer/CatalogClient.h"

#include "logos/installer/PackageModel.h"
#include "logos/installer/PackageModules.h"
#include "logos/installer/RepositoryLabels.h"

#include <QDebug>
#include <QPointer>
#include <QSet>
#include <QTimer>

#include <utility>

namespace logos::installer {

CatalogClient::CatalogClient(PackageModules* modules, PackageModel* model, QObject* parent)
    : QObject(parent), m_modules(modules), m_model(model), m_debounce(new QTimer(this)),
      m_retry(new QTimer(this))
{
    m_debounce->setSingleShot(true);
    m_debounce->setInterval(150);
    connect(m_debounce, &QTimer::timeout, this, [this] { reload(); });
    // As load() does, the downloader's start too: it may have been refused.
    m_retry->setSingleShot(true);
    connect(m_retry, &QTimer::timeout, this, [this] {
        whenStarted([this] {
            readDownloadSource();
            readStorageState();
            reload(true);
        });
    });
}

void CatalogClient::setDebounceInterval(int ms)
{
    m_debounce->setInterval(ms);
}

void CatalogClient::whenStarted(std::function<void()> then)
{
    if (m_started) {
        then();
        return;
    }
    m_waitingForStart.append(std::move(then));
    if (m_starting) return;
    m_starting = true;
    QPointer<CatalogClient> self(this);
    m_modules->startDownloader([self](bool started) {
        if (!self) return;
        self->m_starting = false;
        // Not started: the next load asks again. What waits goes on either
        // way, and says what it couldn't read.
        self->m_started = started;
        const auto waiting = std::exchange(self->m_waitingForStart, {});
        for (const auto& call : waiting) call();
    });
}

void CatalogClient::load()
{
    whenStarted([this] {
        readDownloadSource();
        readStorageState();
        reload();
    });
}

void CatalogClient::refresh()
{
    m_retry->stop();
    // The person asked: if this fails too, the waits start again.
    m_retries = 0;
    setLoading(true);
    QPointer<CatalogClient> self(this);
    whenStarted([self] {
        if (!self) return;
        // The downloader serves each repository's index from a cache for its
        // life: only this makes the next load a fetch.
        self->m_modules->refreshCatalog([self](const QString& error) {
            if (!self) return;
            if (!error.isEmpty()) qWarning() << "package_downloader.refreshCatalog:" << error;
            self->reload();
        });
    });
}

void CatalogClient::onPackagesChanged()
{
    m_debounce->start();
}

void CatalogClient::onCatalogChanged()
{
    m_debounce->start();
    readDownloadSource();
}

void CatalogClient::onStorageStateChanged(const QString& state, const QString& error)
{
    setStorage(state, error);
}

void CatalogClient::onSubscriptionArmed()
{
    readStorageState();
}

void CatalogClient::reload(bool quietly)
{
    m_debounce->stop();
    m_retry->stop();
    const int generation = ++m_generation;
    if (!quietly) setLoading(true);
    QPointer<CatalogClient> self(this);
    const auto current = [self, generation] { return self && self->m_generation == generation; };

    // A read that failed keeps what was shown: a module that didn't answer
    // is not an empty catalog. With nothing shown yet, it loads again later.
    const auto failed = [self, current](const char* what) {
        if (!current()) return;
        qWarning() << "CatalogClient: could not read" << what << "- keeping the last list";
        self->m_loadError = QString::fromLatin1(what);
        self->setLoading(false);
        if (!self->m_hasLoaded) self->retryLater();
        emit self->loadFailed();
    };

    // The catalog first: getCatalog fetches the index of a repository the
    // user just added or enabled. listRepositories knows where that index
    // came from only after that.
    m_modules->getCatalog([self, current, failed](const QVariantList& catalog, bool read) {
        if (!current()) {
            return;
        }

        if (!read) {
            return failed("the catalog");
        }

        self->m_modules->listRepositories([self, current, failed, catalog](const QVariantList& repositories, bool read) {
            if (!current()) {
                return;
            }

            if (!read) {
                return failed("the repositories");
            }

            // Read after the catalog, which teaches them; one that fails keeps the last.
            self->m_modules->getLogosNames([self, current, failed, repositories, catalog](const QStringList& names,
                                                                                       bool namesRead) {
                if (!current()) return;
                if (namesRead) self->addLogosNames(names);
                self->m_modules->getInstalledPackages(
                    [self, current, failed, repositories, catalog](const QVariantList& installed, bool read) {
                        if (!current()) return;
                        if (!read) return failed("the installed packages");
                        self->m_modules->getValidVariants(
                            [self, current, failed, repositories, catalog, installed](const QStringList& variants,
                                                                                    bool read) {
                                if (!current()) return;
                                if (!read) return failed("this host's variants");
                                self->applyRepositories(repositories);
                                self->m_model->update(catalog, installed, variants);
                                self->m_hasLoaded = true;
                                self->m_loadError.clear();
                                self->setLoading(false);
                                emit self->loaded();
                            });
                    });
            });
        });
    });
}

void CatalogClient::retryLater()
{
    if (m_retryDelaysMs.isEmpty()) return;
    if (m_retries >= m_retryDelaysMs.size()) {
        qInfo() << "CatalogClient: nothing loaded after" << m_retries << "more tries - waiting for Try again";
        return;
    }
    const int ms = m_retryDelaysMs.at(m_retries++);
    qInfo() << "CatalogClient: nothing loaded yet - loading again in" << ms << "ms";
    m_retry->start(ms);
}

void CatalogClient::applyRepositories(const QVariantList& repositories)
{
    QString defaultUrl;
    for (const QVariant& v : repositories) {
        const QVariantMap r = v.toMap();
        if (r.value(QStringLiteral("isDefault")).toBool()) {
            defaultUrl = r.value(QStringLiteral("url")).toString();
            break;
        }
    }
    QVariantMap labels = logos::installer::repositoryLabels(repositories);
    labels.insert(QStringLiteral("local"), localRepositoryLabel());
    const QStringList order = logos::installer::sourceOrder(repositories);
    if (repositories == m_repositories && labels == m_repositoryLabels && order == m_sourceOrder
        && defaultUrl == m_defaultRepositoryUrl)
        return;
    m_repositories = repositories;
    m_repositoryLabels = labels;
    m_sourceOrder = order;
    m_defaultRepositoryUrl = defaultUrl;
    emit repositoriesChanged();
}

// Each once, case-insensitively, as a file system matches them.
void CatalogClient::addLogosNames(const QStringList& names)
{
    QSet<QString> seen;
    for (const QString& name : std::as_const(m_logosNames)) seen.insert(name.toCaseFolded());
    for (const QString& name : names) {
        if (name.isEmpty() || seen.contains(name.toCaseFolded())) continue;
        seen.insert(name.toCaseFolded());
        m_logosNames << name;
    }
}

void CatalogClient::readDownloadSource()
{
    QPointer<CatalogClient> self(this);
    m_modules->getDownloadSource([self](const QString& source) {
        if (!self || source == self->m_downloadSource) return;
        self->m_downloadSource = source;
        emit self->downloadSourceChanged();
    });
}

void CatalogClient::readStorageState()
{
    QPointer<CatalogClient> self(this);
    m_modules->getStorageState([self](const QVariantMap& result) {
        if (!self || result.isEmpty()) return;
        self->setStorage(result.value(QStringLiteral("state")).toString(),
                         result.value(QStringLiteral("error")).toString());
    });
}

void CatalogClient::setStorage(const QString& state, const QString& error)
{
    if (state != m_storageState || error != m_storageError) {
        m_storageState = state;
        m_storageError = error;
        emit storageStateChanged();
    }
    // On its way up: asked again until it settles, in case an event is lost.
    const bool settling = state == QLatin1String("waiting") || state == QLatin1String("starting");
    if (!settling || m_storagePollPending) return;
    m_storagePollPending = true;
    QPointer<CatalogClient> self(this);
    QTimer::singleShot(m_storagePollMs, this, [self] {
        if (!self) return;
        self->m_storagePollPending = false;
        self->readStorageState();
    });
}

void CatalogClient::setLoading(bool loading)
{
    if (loading == m_loading) return;
    m_loading = loading;
    emit loadingChanged();
}

}  // namespace logos::installer
