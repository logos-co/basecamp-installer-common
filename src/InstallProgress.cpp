#include "logos/installer/InstallProgress.h"

#include <algorithm>

namespace logos::installer {

namespace {

using Ops = QHash<QString, InstallProgress::Entry>;

quint64 sumOverPlan(const Ops& ops, const QString& topLevel,
                    quint64 (*pick)(const InstallProgress::Entry&))
{
    quint64 sum = 0;
    bool matched = false;
    for (auto it = ops.cbegin(); it != ops.cend(); ++it) {
        if (!it->topLevels.contains(topLevel)) continue;
        matched = true;
        sum += pick(*it);
    }
    if (matched) return sum;
    const auto own = ops.constFind(topLevel);
    return own == ops.cend() ? 0 : pick(*own);
}

const InstallProgress::Entry* onTheWire(const Ops& ops, const QString& topLevel)
{
    for (auto it = ops.cbegin(); it != ops.cend(); ++it) {
        if (it->topLevels.contains(topLevel) && it->stage == InstallStage::Downloading)
            return &*it;
    }
    const auto own = ops.constFind(topLevel);
    return own == ops.cend() ? nullptr : &*own;
}

}  // namespace

InstallProgress::InstallProgress(QObject* parent) : QObject(parent) {}

bool InstallProgress::belongsTo(const QString& name, const QString& repositoryUrl) const
{
    const auto it = m_ops.constFind(name);
    if (it == m_ops.cend() || it->repositoryUrl.isEmpty()) return true;
    return it->repositoryUrl == repositoryUrl;
}

bool InstallProgress::hasPlan(const QString& topLevel) const
{
    return std::any_of(m_ops.cbegin(), m_ops.cend(),
                       [&topLevel](const Entry& e) { return e.topLevels.contains(topLevel); });
}

bool InstallProgress::planBelongsTo(const QString& topLevel, const QString& repositoryUrl) const
{
    // The plan's own, not that of an entry of the same name.
    const QString planned = m_planRepositories.value(topLevel);
    if (!planned.isEmpty()) return planned == repositoryUrl;
    return belongsTo(topLevel, repositoryUrl);
}

InstallStage InstallProgress::stage(const QString& name) const
{
    const auto it = m_ops.constFind(name);
    return it == m_ops.cend() ? InstallStage::None : it->stage;
}

bool InstallProgress::isInFlight(const QString& name) const
{
    switch (stage(name)) {
    case InstallStage::Downloading:
    case InstallStage::Downloaded:
    case InstallStage::Queued:
    case InstallStage::Installing:
        return true;
    default:
        return false;
    }
}

bool InstallProgress::isRemoving(const QString& name) const
{
    const auto it = m_ops.constFind(name);
    return it != m_ops.cend() && !it->settled
        && (it->stage == InstallStage::UninstallQueued || it->stage == InstallStage::Uninstalling);
}

bool InstallProgress::isWaiting(const QString& name) const
{
    const auto it = m_ops.constFind(name);
    return it != m_ops.cend() && it->stage == InstallStage::Queued && it->waiting;
}

quint64 InstallProgress::removalOwner(const QString& name) const
{
    const auto it = m_ops.constFind(name);
    return it == m_ops.cend() || !isRemoving(name) ? 0 : it->removalOwner;
}

QString InstallProgress::error(const QString& name) const
{
    const auto it = m_ops.constFind(name);
    return it == m_ops.cend() ? QString() : it->error;
}

QString InstallProgress::targetVersion(const QString& name) const
{
    const auto it = m_ops.constFind(name);
    return it == m_ops.cend() ? QString() : it->targetVersion;
}

QString InstallProgress::targetHash(const QString& name) const
{
    const auto it = m_ops.constFind(name);
    return it == m_ops.cend() ? QString() : it->targetHash;
}

QString InstallProgress::targetSigner(const QString& name) const
{
    const auto it = m_ops.constFind(name);
    return it == m_ops.cend() ? QString() : it->targetSigner;
}

QString InstallProgress::repositoryUrl(const QString& name) const
{
    const auto it = m_ops.constFind(name);
    return it == m_ops.cend() ? QString() : it->repositoryUrl;
}

quint64 InstallProgress::downloadReceived(const QString& name) const
{
    const auto it = m_ops.constFind(name);
    return it == m_ops.cend() ? 0 : it->downloadReceived;
}

quint64 InstallProgress::downloadTotal(const QString& name) const
{
    const auto it = m_ops.constFind(name);
    return it == m_ops.cend() ? 0 : it->downloadTotal;
}

QString InstallProgress::downloadTransport(const QString& name) const
{
    const auto it = m_ops.constFind(name);
    return it == m_ops.cend() ? QString() : it->transport;
}

bool InstallProgress::downloadFellBack(const QString& name) const
{
    const auto it = m_ops.constFind(name);
    return it != m_ops.cend() && it->fellBackFromStorage;
}

quint64 InstallProgress::planDownloadReceived(const QString& name) const
{
    return sumOverPlan(m_ops, name, [](const Entry& e) { return e.downloadReceived; });
}

quint64 InstallProgress::planDownloadTotal(const QString& name) const
{
    return sumOverPlan(m_ops, name, [](const Entry& e) { return e.downloadTotal; });
}

InstallStage InstallProgress::planStage(const QString& name) const
{
    const InstallStage own = stage(name);
    if (own == InstallStage::UninstallQueued || own == InstallStage::Uninstalling) return own;
    bool matched = false, failed = false, installing = false, onWire = false,
         fetched = false, installed = false, waiting = false;
    int count = 0, installedCount = 0;
    for (auto it = m_ops.cbegin(); it != m_ops.cend(); ++it) {
        if (!it->topLevels.contains(name)) continue;
        matched = true;
        ++count;
        switch (it->stage) {
        case InstallStage::Failed:      failed = true;     break;
        case InstallStage::Installing:  installing = true; break;
        case InstallStage::Queued:
            // Its turn hasn't come: nothing of it is on its way.
            if (it->waiting) waiting = true;
            else onWire = true;
            break;
        case InstallStage::Downloading: onWire = true;     break;
        case InstallStage::Downloaded:  fetched = true;    break;
        case InstallStage::Installed:   installed = true; ++installedCount; break;
        case InstallStage::UninstallQueued:
        case InstallStage::Uninstalling:
        case InstallStage::None:                           break;
        }
    }
    if (!matched) return stage(name);
    if (failed) return InstallStage::Failed;
    if (onWire) return InstallStage::Downloading;
    if (waiting && !installing && !installed && !fetched) return InstallStage::Queued;
    // Between two packages nothing is on the wire: still one install.
    if (installing || installed)
        return installedCount == count ? InstallStage::Installed : InstallStage::Installing;
    if (fetched) return InstallStage::Downloading;
    return InstallStage::None;
}

QString InstallProgress::planDownloadTransport(const QString& name) const
{
    const Entry* e = onTheWire(m_ops, name);
    return e ? e->transport : QString();
}

bool InstallProgress::planDownloadFellBack(const QString& name) const
{
    const Entry* e = onTheWire(m_ops, name);
    return e && e->fellBackFromStorage;
}

void InstallProgress::announceStage(const Entry& e)
{
    emit stageChanged(e.name);
    for (const QString& t : e.topLevels) emit planStageChanged(t);
}

void InstallProgress::begin(const QString& name, const QString& targetVersion,
                            const QString& targetHash, const QString& startedByTopLevel,
                            const QString& repositoryUrl)
{
    if (name.isEmpty()) return;
    dropSettled(name);
    const bool added = !m_ops.contains(name);
    Entry& e = m_ops[name];
    e.name              = name;
    e.repositoryUrl     = repositoryUrl;
    e.targetVersion     = targetVersion;
    e.targetHash        = targetHash;
    e.stage             = InstallStage::Downloading;
    e.waiting           = false;
    e.error.clear();
    e.startedByTopLevel = startedByTopLevel;
    if (!startedByTopLevel.isEmpty()) e.topLevels.insert(startedByTopLevel);
    announceStage(e);
    if (added) emit activeNamesChanged();
}

void InstallProgress::beginOrTrack(const QString& name, const QString& targetVersion,
                                   const QString& targetHash,
                                   const QString& startedByTopLevel,
                                   const QString& repositoryUrl)
{
    if (name.isEmpty()) return;
    dropSettled(name);
    // What an earlier attempt left (it failed, or installed) is no part of it.
    if (has(name) && !isInFlight(name) && !isRemoving(name)) clear(name);
    if (!m_ops.contains(name)) {
        begin(name, targetVersion, targetHash, startedByTopLevel, repositoryUrl);
        return;
    }
    Entry& e = m_ops[name];
    // Fill in what a plan's seed lacked; never re-point an attributed entry.
    if (e.repositoryUrl.isEmpty()) e.repositoryUrl = repositoryUrl;
    if (!targetVersion.isEmpty()) e.targetVersion = targetVersion;
    if (!targetHash.isEmpty()) e.targetHash = targetHash;
    if (!startedByTopLevel.isEmpty() && !e.topLevels.contains(startedByTopLevel)) {
        e.topLevels.insert(startedByTopLevel);
        emit downloadProgressChanged(startedByTopLevel);
    }
}

void InstallProgress::beginPlan(const QString& topLevel, const QList<PlannedPackage>& plan,
                                const QString& repositoryUrl)
{
    if (topLevel.isEmpty()) return;
    // A new attempt: what one before it left (it failed, or installed) is no
    // part of it: the request's own row, its packages', and the finished
    // entries that still count toward it (an earlier run's whose cleanup a
    // newer request skipped). All of it first: clear() forgets a plan's
    // repository once nothing of it is left, and this plan's is recorded after.
    if (has(topLevel) && !isInFlight(topLevel)) clear(topLevel);
    for (const PlannedPackage& p : plan)
        if (!p.name.isEmpty() && has(p.name) && !isInFlight(p.name)) clear(p.name);
    QStringList leftover;
    for (auto it = m_ops.cbegin(); it != m_ops.cend(); ++it)
        if (it->topLevels.contains(topLevel) && !isInFlight(it.key())) leftover.append(it.key());
    for (const QString& name : leftover) {
        Entry& e = m_ops[name];
        e.topLevels.remove(topLevel);
        if (e.topLevels.isEmpty()) clear(name);
        else if (e.startedByTopLevel == topLevel) e.startedByTopLevel = *e.topLevels.cbegin();
    }
    m_planRepositories.insert(topLevel, repositoryUrl);
    bool added = false;
    for (const PlannedPackage& p : plan) {
        if (p.name.isEmpty()) continue;
        if (!m_ops.contains(p.name)) {
            added = true;
            Entry& e = m_ops[p.name];
            e.name              = p.name;
            e.repositoryUrl     = p.repositoryUrl;
            e.targetVersion     = p.version;
            e.targetHash        = p.rootHash;
            e.targetSigner      = p.signer;
            e.stage             = InstallStage::Queued;
            e.startedByTopLevel = topLevel;
            e.downloadTotal     = p.size;
            e.topLevels.insert(topLevel);
            emit stageChanged(p.name);
        } else {
            // Joining an install already running must not rewind it.
            Entry& e = m_ops[p.name];
            e.topLevels.insert(topLevel);
            // An approved plan brings it now.
            if (e.waiting) e.targetSigner = p.signer;
            e.waiting = false;
            if (e.downloadTotal == 0 && p.size > 0) e.downloadTotal = p.size;
        }
        emit downloadProgressChanged(p.name);
    }
    if (added) emit activeNamesChanged();
    emit downloadProgressChanged(topLevel);
    emit planStageChanged(topLevel);
}

void InstallProgress::setStage(const QString& name, InstallStage stage)
{
    const auto it = m_ops.find(name);
    if (it == m_ops.end() || it->stage == stage) return;
    it->stage = stage;
    it->waiting = false;
    announceStage(*it);
}

void InstallProgress::markRemoval(const QString& name, InstallStage stage, quint64 owner)
{
    if (name.isEmpty() || owner == 0) return;
    if (stage != InstallStage::UninstallQueued && stage != InstallStage::Uninstalling) return;
    dropSettled(name);
    const auto found = m_ops.constFind(name);
    const Entry prior = found == m_ops.cend() ? Entry{} : *found;
    const bool wasRemoving = isRemoving(name);
    const bool waitingInstall = !wasRemoving && prior.stage == InstallStage::Queued && prior.waiting;
    // An install of it in flight says so; one only waiting its turn gives
    // way to an uninstall removing it now, and says so again after.
    if (isInFlight(name) && !(waitingInstall && stage == InstallStage::Uninstalling)) return;
    // Another uninstall's: it says so until it ends, unless this one removes
    // it now and that one only waits.
    if (wasRemoving && prior.removalOwner != owner
        && !(stage == InstallStage::Uninstalling && prior.stage == InstallStage::UninstallQueued))
        return;
    if (wasRemoving && prior.removalOwner == owner && prior.stage == stage) return;

    // What an install left of it (failed, or installed) goes; what waits
    // behind it stays, whatever this uninstall's stage.
    Entry e;
    e.name = name;
    e.stage = stage;
    e.removalOwner = owner;
    e.queuedOwner = !wasRemoving ? 0 : prior.removalOwner != owner ? prior.removalOwner : prior.queuedOwner;
    if (wasRemoving) {
        e.waitingInstall = prior.waitingInstall;
        e.waitingVersion = prior.waitingVersion;
        e.waitingRepository = prior.waitingRepository;
    } else if (waitingInstall) {
        e.waitingInstall = true;
        e.waitingVersion = prior.targetVersion;
        e.waitingRepository = prior.repositoryUrl;
    }
    e.startedByTopLevel = name;
    e.topLevels.insert(name);
    const bool added = found == m_ops.cend();
    m_ops.insert(name, e);
    // Its row is any of that name: a waiting install's repository comes back
    // with it.
    if (waitingInstall) m_planRepositories.remove(name);
    announceStage(e);
    emit downloadProgressChanged(name);
    if (added) emit activeNamesChanged();
}

void InstallProgress::clearRemoval(const QString& name, quint64 owner)
{
    const auto it = m_ops.find(name);
    if (owner == 0 || it == m_ops.end() || !isRemoving(name)) return;
    if (it->removalOwner != owner) {
        if (it->queuedOwner == owner) it->queuedOwner = 0;
        return;
    }
    // The one it took over from still waits: it says so again.
    if (it->queuedOwner != 0) {
        it->removalOwner = it->queuedOwner;
        it->queuedOwner = 0;
        it->stage = InstallStage::UninstallQueued;
        announceStage(*it);
        emit downloadProgressChanged(name);
        return;
    }
    if (it->waitingInstall) {
        const QString version = it->waitingVersion;
        const QString repositoryUrl = it->waitingRepository;
        clear(name);
        beginWaiting(name, version, repositoryUrl);
        return;
    }
    clear(name);
}

bool InstallProgress::settleRemoval(const QString& name, quint64 owner)
{
    const auto it = m_ops.find(name);
    if (owner == 0 || it == m_ops.end() || it->stage != InstallStage::Uninstalling
        || it->removalOwner != owner || it->queuedOwner != 0 || it->waitingInstall)
        return false;
    it->settled = true;
    return true;
}

void InstallProgress::clearSettled(const QString& name, quint64 owner)
{
    const auto it = m_ops.constFind(name);
    if (it != m_ops.cend() && it->settled && it->removalOwner == owner) clear(name);
}

void InstallProgress::dropSettled(const QString& name)
{
    const auto it = m_ops.constFind(name);
    if (it != m_ops.cend() && it->settled) clear(name);
}

void InstallProgress::forgetWaiting(const QString& name, const QString& version,
                                    const QString& repositoryUrl)
{
    const auto it = m_ops.find(name);
    if (it == m_ops.end() || !isRemoving(name) || !it->waitingInstall) return;
    if (it->waitingVersion == version && it->waitingRepository == repositoryUrl) it->waitingInstall = false;
}

void InstallProgress::beginWaiting(const QString& name, const QString& version,
                                   const QString& repositoryUrl)
{
    if (name.isEmpty()) return;
    dropSettled(name);
    if (isInFlight(name)) return;
    // Being removed: that says so until it ends, then this.
    if (isRemoving(name)) {
        Entry& e = m_ops[name];
        e.waitingInstall = true;
        e.waitingVersion = version;
        e.waitingRepository = repositoryUrl;
        return;
    }
    // Another plan of that name on its way, from another repository: that
    // one's row shows it, until it ends.
    const QString running = m_planRepositories.value(name);
    if (!running.isEmpty() && running != repositoryUrl && hasPlan(name)) return;
    // A retry: what the attempt before it left goes.
    if (has(name)) clear(name);
    m_planRepositories.insert(name, repositoryUrl);
    Entry& e = m_ops[name];
    e.name              = name;
    e.repositoryUrl     = repositoryUrl;
    e.targetVersion     = version;
    e.stage             = InstallStage::Queued;
    e.startedByTopLevel = name;
    e.waiting           = true;
    e.topLevels.insert(name);
    emit stageChanged(name);
    emit activeNamesChanged();
    emit downloadProgressChanged(name);
    emit planStageChanged(name);
}

void InstallProgress::setDownloadProgress(const QString& name, quint64 received,
                                          quint64 total, const QString& transport)
{
    const auto it = m_ops.find(name);
    if (it == m_ops.end()) return;
    // A queued package starts downloading with its first sample; one already
    // past its download ignores a late one.
    if (it->stage == InstallStage::Queued && !it->downloadComplete) {
        it->stage = InstallStage::Downloading;
        it->waiting = false;
        announceStage(*it);
    }
    if (it->stage != InstallStage::Downloading) return;

    if (!transport.isEmpty() && transport != it->transport) {
        if (it->transport == QLatin1String("logos") && transport == QLatin1String("http"))
            it->fellBackFromStorage = true;
        it->transport = transport;
    }
    it->downloadReceived = received;
    if (total > 0) it->downloadTotal = total;
    if (it->downloadTotal > 0 && it->downloadReceived >= it->downloadTotal) {
        it->downloadComplete = true;
        it->stage = InstallStage::Downloaded;
        announceStage(*it);
    }

    emit downloadProgressChanged(name);
    for (const QString& t : it->topLevels) {
        if (t != name) emit downloadProgressChanged(t);
    }
}

void InstallProgress::fail(const QString& name, const QString& error)
{
    const auto it = m_ops.find(name);
    if (it == m_ops.end()) return;
    const bool stageMoved = it->stage != InstallStage::Failed;
    it->stage = InstallStage::Failed;
    it->error = error;
    if (stageMoved) announceStage(*it);
    emit errorChanged(name);
}

void InstallProgress::markFailed(const QString& name, const QString& error,
                                 const QString& repositoryUrl)
{
    if (name.isEmpty()) return;
    const bool added = !m_ops.contains(name);
    Entry& e = m_ops[name];
    e = Entry{};
    e.name = name;
    e.repositoryUrl = repositoryUrl;
    e.stage = InstallStage::Failed;
    e.error = error;
    e.startedByTopLevel = name;
    e.topLevels.insert(name);
    announceStage(e);
    emit errorChanged(name);
    emit downloadProgressChanged(name);
    if (added) emit activeNamesChanged();
}

void InstallProgress::finish(const QString& name)
{
    setStage(name, InstallStage::Installed);
}

void InstallProgress::clear(const QString& name)
{
    const auto it = m_ops.find(name);
    if (it == m_ops.end()) return;
    const QSet<QString> topLevels = it->topLevels;
    m_ops.erase(it);
    // A plan with nothing left of it has no repository to remember either.
    for (const QString& t : topLevels)
        if (!hasPlan(t)) m_planRepositories.remove(t);
    emit stageChanged(name);
    emit errorChanged(name);
    emit downloadProgressChanged(name);
    for (const QString& t : topLevels) {
        if (t != name) {
            emit downloadProgressChanged(t);
            emit planStageChanged(t);
        }
    }
    emit activeNamesChanged();
}

void InstallProgress::clearByTopLevel(const QString& topLevel)
{
    if (topLevel.isEmpty()) return;
    m_planRepositories.remove(topLevel);
    bool touched = false;
    QStringList removed;
    for (auto it = m_ops.begin(); it != m_ops.end();) {
        if (!it->topLevels.contains(topLevel)) { ++it; continue; }
        // An uninstall's, set after that install: not the install's to clear.
        if (it->stage == InstallStage::UninstallQueued || it->stage == InstallStage::Uninstalling) {
            ++it;
            continue;
        }
        touched = true;
        it->topLevels.remove(topLevel);
        // Another install still needs it.
        if (!it->topLevels.isEmpty()) {
            if (it->startedByTopLevel == topLevel)
                it->startedByTopLevel = *it->topLevels.cbegin();
            ++it;
            continue;
        }
        removed.append(it.key());
        it = m_ops.erase(it);
    }
    if (!touched) return;
    for (const QString& name : removed) {
        emit stageChanged(name);
        emit errorChanged(name);
        if (name != topLevel) emit downloadProgressChanged(name);
    }
    emit downloadProgressChanged(topLevel);
    emit planStageChanged(topLevel);
    if (!removed.isEmpty()) emit activeNamesChanged();
}

}  // namespace logos::installer
