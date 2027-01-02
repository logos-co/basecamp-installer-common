// Installing what Basecamp approves, and nothing else, with fake package
// modules and a fake Basecamp. The fake's package files hold what they are
// ("name|version|rootHash|signer"), so what inspect and verify read follows
// the file's content, as package_manager's do.

#include "check.h"
#include "fixtures.h"

#include <logos/installer/Approval.h>
#include <logos/installer/Consent.h>
#include <logos/installer/InstallModules.h>
#include <logos/installer/InstallProgress.h>
#include <logos/installer/Installer.h>
#include <logos/installer/PackageModel.h>

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QTemporaryDir>

#include <tuple>
#include <utility>

using namespace logos::installer;

namespace {

const QString kRepo = QStringLiteral("https://repo.example");

QVariantMap release(const QString& name, const QString& version, const QString& rootHash,
                    const QString& signer = {}, bool optional = false)
{
    QVariantMap r{{"name", name}, {"version", version}, {"rootHash", rootHash}, {"repositoryUrl", kRepo}};
    if (!signer.isEmpty()) r.insert("signer", signer);
    if (optional) r.insert("optional", true);
    return r;
}

QVariantMap withDigest(QVariantMap row, const QString& sha256)
{
    row.insert("sha256", sha256);
    return row;
}

QVariantMap planOf(const QVariantList& rows)
{
    return {{"plan", rows}};
}

struct FakeModules : InstallModules {
    QTemporaryDir files;
    QStringList calls;
    // What the downloader serves, keyed "name@version".
    QHash<QString, QString> served;          // -> "name|version|rootHash|signer"
    QHash<QString, QString> downloadErrors;  // name -> error
    QHash<QString, QString> verifyErrors;    // name -> error
    // Downloads answered only once released, to watch one under way.
    bool holdDownloads = false;
    QList<std::function<void()>> heldDownloads;
    QHash<QString, QVariantMap> installed;   // name -> record
    QStringList installFails, uninstallFails;
    QString installCallError;
    bool installedAnyway = false;            // a call that failed, but the files landed
    int readFails = 0;                       // the next reads of the installed packages that fail
    int readFailsAfterInstall = 0;           // readFails, once an install was asked for
    QSet<int> failingReads;                  // reads that fail, counted from 1
    int readCount = 0;
    QHash<QString, QString> diskHashOverride;
    // What getInstalledPackages reports after an install, when not what it wrote.
    QHash<QString, QString> diskVersionOverride;
    QStringList installedPaths;

    void serve(const QString& name, const QString& version, const QString& rootHash,
               const QString& signer = {})
    {
        served.insert(name + "@" + version, QStringList{name, version, rootHash, signer}.join('|'));
    }
    QString writeFile(const QString& fileName, const QString& content)
    {
        const QString path = QDir(files.path()).filePath(fileName);
        QFile f(path);
        f.open(QIODevice::WriteOnly);
        f.write(content.toUtf8());
        return path;
    }
    static QStringList read(const QString& path)
    {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) return {};
        return QString::fromUtf8(f.readAll()).split('|');
    }
    void addInstalled(const QString& name, const QString& version, const QString& rootHash,
                      const QString& type = QStringLiteral("user"))
    {
        installed.insert(name, {{"name", name}, {"version", version}, {"installType", type},
                                {"hashes", QVariantMap{{"root", rootHash}}}});
    }

    void downloadPinned(const QString& repositoryUrl, const QString& name, const QString& version,
                        const QString& rootHash, std::function<void(const QVariantMap&)> done) override
    {
        calls << "download " + name;
        if (holdDownloads) {
            heldDownloads.append([this, repositoryUrl, name, version, rootHash, done] {
                answerDownload(repositoryUrl, name, version, rootHash, done);
            });
            return;
        }
        answerDownload(repositoryUrl, name, version, rootHash, done);
    }
    void releaseDownloads()
    {
        holdDownloads = false;
        for (const auto& download : std::exchange(heldDownloads, {})) download();
    }
    void answerDownload(const QString& repositoryUrl, const QString& name, const QString& version,
                        const QString& rootHash, const std::function<void(const QVariantMap&)>& done)
    {
        if (downloadErrors.contains(name)) {
            done({{"name", name}, {"error", downloadErrors.value(name)}});
            return;
        }
        const QString content = served.value(name + "@" + version);
        if (content.isEmpty()) {
            done({{"name", name}, {"error", "no such release"}});
            return;
        }
        const QStringList parts = content.split('|');
        // The reply says what the catalog entry says; the file holds what it is.
        done({{"name", name}, {"version", version}, {"rootHash", rootHash == parts.value(2) ? rootHash : parts.value(2)},
              {"repositoryUrl", repositoryUrl}, {"source", "https://repo.example/" + name + ".lgx"},
              {"path", writeFile(name + "-" + version + ".lgx", content)}});
    }
    void verifyPackage(const QString& path, std::function<void(const QVariantMap&)> done) override
    {
        const QStringList p = read(path);
        calls << "verify " + p.value(0);
        if (verifyErrors.contains(p.value(0))) {
            done({{"error", verifyErrors.value(p.value(0))}});
            return;
        }
        done({{"packageValid", p.size() == 4}, {"isSigned", !p.value(3).isEmpty()},
              {"signatureValid", !p.value(3).isEmpty()}, {"signerDid", p.value(3)}});
    }
    void inspectPackage(const QString& path, std::function<void(const QVariantMap&)> done) override
    {
        const QStringList p = read(path);
        calls << "inspect " + p.value(0);
        if (p.size() != 4) {
            done({{"error", "Failed to load LGX package"}});
            return;
        }
        done({{"name", p.value(0)}, {"version", p.value(1)}, {"rootHash", p.value(2)},
              {"signatureStatus", p.value(3).isEmpty() ? "unsigned" : "signed"}, {"signerDid", p.value(3)},
              {"isAlreadyInstalled", installed.contains(p.value(0))},
              {"installedVersion", installed.value(p.value(0)).value("version")}});
    }
    void installPlugin(const QString& path, const QString&,
                       std::function<void(const QVariantMap&, const QString&)> done) override
    {
        const QStringList p = read(path);
        calls << "install " + p.value(0);
        installedPaths << path;
        readFails = readFailsAfterInstall;
        if (!installCallError.isEmpty()) {
            if (installedAnyway) addInstalled(p.value(0), p.value(1), p.value(2));
            done({}, installCallError);
            return;
        }
        if (installFails.contains(p.value(0))) {
            done({{"name", p.value(0)}, {"path", ""}, {"error", "no variant for this platform"}}, {});
            return;
        }
        addInstalled(p.value(0), p.value(1), p.value(2));
        done({{"name", p.value(0)}, {"path", "/modules/" + p.value(0)}}, {});
    }
    // Uninstalls answered only once released, to watch one under way.
    bool holdUninstalls = false;
    QList<std::function<void()>> heldUninstalls;
    void releaseUninstalls()
    {
        holdUninstalls = false;
        for (const auto& uninstall : std::exchange(heldUninstalls, {})) uninstall();
    }
    void uninstallPackage(const QString& name, std::function<void(const QVariantMap&)> done) override
    {
        if (holdUninstalls) {
            heldUninstalls.append([this, name, done] {
                holdUninstalls = false;
                uninstallPackage(name, done);
                holdUninstalls = true;
            });
            return;
        }
        calls << "uninstall " + name;
        if (uninstallFails.contains(name)) {
            done({{"success", false}, {"error", "busy"}});
            return;
        }
        installed.remove(name);
        done({{"success", true}});
    }
    void readInstalledPackages(std::function<void(const QVariantList&, bool)> done) override
    {
        calls << "read";
        if (failingReads.contains(++readCount)) {
            done({}, false);
            return;
        }
        if (readFails > 0) {
            --readFails;
            done({}, false);
            return;
        }
        QVariantList list;
        for (auto it = installed.cbegin(); it != installed.cend(); ++it) {
            QVariantMap record = it.value();
            if (diskVersionOverride.contains(it.key()))
                record.insert("version", diskVersionOverride.value(it.key()));
            if (diskHashOverride.contains(it.key()))
                record.insert("hashes", QVariantMap{{"root", diskHashOverride.value(it.key())}});
            list.append(record);
        }
        done(list, true);
    }
};

struct FakeBasecamp : Consent {
    struct Asked { QString intent; QVariantMap params; };
    QList<Asked> asked;
    bool hold = false;
    QList<std::function<void(const Answer&)>> waiting;
    std::function<Answer(const QString&, const QVariantMap&)> decide;

    void ask(const QString& intent, const QVariantMap& params,
             std::function<void(const Answer&)> answered) override
    {
        asked.append({intent, params});
        if (hold) {
            waiting.append(std::move(answered));
            return;
        }
        answered(decide ? decide(intent, params) : Answer{});
    }
    void answerNext(const Answer& a)
    {
        if (!waiting.isEmpty()) waiting.takeFirst()(a);
    }
};

Consent::Answer approve(const QVariantMap& data)
{
    Consent::Answer a;
    a.approved = true;
    a.data = data;
    return a;
}

Consent::Answer refuse(const QString& error)
{
    Consent::Answer a;
    a.error = error;
    return a;
}

struct Run {
    FakeModules modules;
    FakeBasecamp basecamp;
    InstallProgress progress;
    Installer installer{&modules, &basecamp, &progress};
    QList<std::tuple<QString, Installer::Outcome, QString>> finished;
    QStringList changesEnded;

    Run()
    {
        installer.setClearDelay(10);
        installer.setConfirmRetries(3, 5);
        QObject::connect(&installer, &Installer::changeEnded, &installer,
                         [this](const QString& change) { changesEnded << change; });
        QObject::connect(&installer, &Installer::finished, &installer,
                         [this](const QString& name, Installer::Outcome o, const QString& e) {
                             finished.append({name, o, e});
                         });
    }
    QStringList installs() const { return modules.calls.filter(QRegularExpression("^(install|uninstall) ")); }
    QStringList actions() const { return modules.calls.filter(QRegularExpression("^(download|verify|inspect|install|uninstall) ")); }
    Installer::Outcome outcome() const { return finished.isEmpty() ? Installer::Outcome(-1) : std::get<1>(finished.last()); }
    QString error() const { return finished.isEmpty() ? QString() : std::get<2>(finished.last()); }
};

// Removed: Uninstalling until the clear delay (kSettleMs, set by the test),
// then nothing.
constexpr int kSettleMs = 200;

bool settlesThenGoes(Run& r, const QString& name)
{
    if (r.progress.stage(name) != InstallStage::Uninstalling) return false;
    SPIN(kSettleMs + 50);
    return !r.progress.has(name);
}

}  // namespace

// ── Installed only as approved ───────────────────────────────────────────

TEST(installs_exactly_what_basecamp_approved) {
    Run r;
    r.modules.serve("dep", "1.0.0", "d");
    r.modules.serve("app", "2.0.0", "a", "did:jwk:pub");
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("dep", "1.0.0", "d"), release("app", "2.0.0", "a", "did:jwk:pub")}));
    };
    r.installer.install("app", "2.0.0", kRepo);

    CHECK_EQ(r.basecamp.asked.size(), 1);
    CHECK_EQ(r.basecamp.asked.value(0).intent, QString::fromLatin1(Consent::kConfirmInstall));
    CHECK_EQ(r.basecamp.asked.value(0).params.value("name").toString(), QStringLiteral("app"));
    CHECK_EQ(r.basecamp.asked.value(0).params.value("repositoryUrl").toString(), kRepo);
    CHECK_EQ(r.actions(), (QStringList{"download dep", "download app", "verify dep", "inspect dep",
                                           "verify app", "inspect app", "install dep", "install app"}));
    CHECK(r.outcome() == Installer::Outcome::Done);
    CHECK_EQ(r.progress.stage("app"), InstallStage::Installed);
    SPIN(40);
    CHECK(!r.progress.has("app"));
    CHECK(!r.progress.has("dep"));
}

// Who signed it is judged against the signer approved, so an install under way
// has to know it.
TEST(a_download_knows_the_signer_basecamp_approved) {
    Run r;
    r.modules.serve("dep", "1.0.0", "d");
    r.modules.serve("app", "2.0.0", "a", "did:jwk:pub");
    r.modules.holdDownloads = true;
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("dep", "1.0.0", "d"), release("app", "2.0.0", "a", "did:jwk:pub")}));
    };
    r.installer.install("app", "2.0.0", kRepo);
    r.progress.setDownloadProgress("app", 10, 100);

    CHECK_EQ(r.progress.stage("app"), InstallStage::Downloading);
    CHECK_EQ(r.progress.targetSigner("app"), QStringLiteral("did:jwk:pub"));
    CHECK(r.progress.has("dep"));
    CHECK_EQ(r.progress.targetSigner("dep"), QString());
    r.modules.releaseDownloads();
    CHECK(r.outcome() == Installer::Outcome::Done);
}

// The person's picks go to Basecamp with the request, to plan with; what it
// approves is still all that installs.
TEST(the_versions_and_optional_packages_picked_go_with_the_request) {
    Run r;
    r.basecamp.hold = true;
    const QVariantMap versions{{"dep", "0.9.0"}};
    const QVariantMap optional{{"extra", true}, {"other", false}};
    r.installer.install("app", "2.0.0", kRepo, {{"versions", versions}, {"optional", optional}});
    CHECK_EQ(r.basecamp.asked.value(0).params.value("versions").toMap(), versions);
    CHECK_EQ(r.basecamp.asked.value(0).params.value("optional").toMap(), optional);
    r.basecamp.answerNext(refuse("cancelled"));
    SPIN(10);

    r.installer.upgrade("app", "2.0.0", 0, kRepo, {{"versions", versions}});
    CHECK_EQ(r.basecamp.asked.value(1).intent, QString::fromLatin1(Consent::kConfirmUpgrade));
    CHECK_EQ(r.basecamp.asked.value(1).params.value("versions").toMap(), versions);
    CHECK(!r.basecamp.asked.value(1).params.contains("optional"));
    r.basecamp.answerNext(refuse("cancelled"));
    SPIN(10);

    // None picked: nothing added.
    r.installer.install("app", "2.0.0", kRepo);
    CHECK(!r.basecamp.asked.value(2).params.contains("versions"));
    CHECK(!r.basecamp.asked.value(2).params.contains("optional"));
}

// The copies are this backend's own: another download of the release can't
// change them midway.
TEST(installs_from_private_copies) {
    Run r;
    r.modules.serve("app", "2.0.0", "a");
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("app", "2.0.0", "a")}));
    };
    r.installer.install("app", "2.0.0", kRepo);
    CHECK_EQ(r.modules.installedPaths.size(), 1);
    CHECK(!r.modules.installedPaths.value(0).startsWith(r.modules.files.path()));
}

TEST(nothing_changes_when_the_person_cancels) {
    Run r;
    r.basecamp.decide = [](const QString&, const QVariantMap&) { return refuse("cancelled"); };
    r.installer.install("app", "2.0.0", kRepo);
    CHECK(r.modules.calls.isEmpty());
    CHECK(r.outcome() == Installer::Outcome::Cancelled);
    CHECK(!r.progress.has("app"));
}

TEST(no_answer_from_basecamp_is_a_failure_and_changes_nothing) {
    Run r;
    r.basecamp.decide = [](const QString&, const QVariantMap&) { return refuse("unavailable"); };
    r.installer.install("app", "2.0.0", kRepo);
    CHECK(r.modules.calls.isEmpty());
    CHECK(r.outcome() == Installer::Outcome::Failed);
    CHECK(r.error().contains("unavailable"));
}

TEST(an_approval_without_a_plan_installs_nothing) {
    for (const QVariantMap& data : {QVariantMap{},
                                    QVariantMap{{"optionalPackages", QVariantList{QVariantMap{{"name", "x"}}}}},
                                    QVariantMap{{"plan", QVariantList{release("other", "1.0.0", "o")}}},
                                    QVariantMap{{"plan", QVariantList{QVariantMap{{"name", "app"}}}}},
                                    QVariantMap{{"file", QVariantMap{{"rootHash", "a"}}}}}) {
        Run r;
        r.basecamp.decide = [data](const QString&, const QVariantMap&) { return approve(data); };
        r.installer.install("app", "2.0.0", kRepo);
        CHECK(r.modules.calls.isEmpty());
        CHECK(r.outcome() == Installer::Outcome::Failed);
        CHECK_EQ(r.progress.stage("app"), InstallStage::Failed);
        CHECK(!r.progress.error("app").isEmpty());
    }
}

// The downloader served another build than the one approved.
TEST(a_download_outside_the_approval_installs_nothing) {
    Run r;
    r.modules.serve("app", "2.0.0", "rebuilt");
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("app", "2.0.0", "a")}));
    };
    r.installer.install("app", "2.0.0", kRepo);
    CHECK(r.installs().isEmpty());
    CHECK(r.outcome() == Installer::Outcome::Failed);
    CHECK(r.error().contains("changed after you approved it"));
}

// All or nothing, and nothing more is fetched once a required package failed.
TEST(a_required_package_that_failed_installs_nothing) {
    Run r;
    r.modules.downloadErrors.insert("dep", "timed out");
    r.modules.serve("app", "2.0.0", "a");
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("dep", "1.0.0", "d"), release("app", "2.0.0", "a")}));
    };
    r.installer.install("app", "2.0.0", kRepo);
    CHECK_EQ(r.actions(), QStringList{"download dep"});
    CHECK(r.outcome() == Installer::Outcome::Failed);
    CHECK_EQ(r.error(), QStringLiteral("dep: timed out"));
    CHECK_EQ(r.progress.stage("app"), InstallStage::Failed);
    // Its own row says so, as one that didn't install does.
    CHECK_EQ(r.progress.stage("dep"), InstallStage::Failed);
    CHECK_EQ(r.progress.error("dep"), QStringLiteral("timed out"));
}

TEST(an_optional_package_that_failed_is_left_out) {
    Run r;
    r.modules.downloadErrors.insert("extra", "no peers");
    r.modules.serve("app", "2.0.0", "a");
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("extra", "1.0.0", "e", {}, true), release("app", "2.0.0", "a")}));
    };
    r.installer.install("app", "2.0.0", kRepo);
    CHECK(r.outcome() == Installer::Outcome::Done);
    CHECK_EQ(r.installs(), QStringList{"install app"});
    CHECK_EQ(r.progress.stage("extra"), InstallStage::Failed);
}

TEST(a_copy_signed_by_someone_else_installs_nothing) {
    Run r;
    r.modules.serve("app", "2.0.0", "a", "did:jwk:mallory");
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("app", "2.0.0", "a", "did:jwk:pub")}));
    };
    r.installer.install("app", "2.0.0", kRepo);
    CHECK(r.installs().isEmpty());
    CHECK(r.error().contains("not signed as you approved it"));
}

// A verify that never answered installs nothing, and says it couldn't check.
TEST(a_check_that_did_not_run_installs_nothing_and_says_so) {
    Run r;
    r.modules.serve("app", "2.0.0", "a", "did:jwk:pub");
    r.modules.verifyErrors.insert("app", "package_manager did not answer within 2 min.");
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("app", "2.0.0", "a", "did:jwk:pub")}));
    };
    r.installer.install("app", "2.0.0", kRepo);
    CHECK(r.installs().isEmpty());
    CHECK(r.error().contains("could not be checked"));
    CHECK(r.error().contains("did not answer within 2 min."));
}

// The reply named the approved build; the file holds another.
TEST(a_copy_that_isnt_the_approved_release_installs_nothing) {
    struct Lying : FakeModules {
        void downloadPinned(const QString& repositoryUrl, const QString& name, const QString& version,
                            const QString& rootHash, std::function<void(const QVariantMap&)> done) override
        {
            calls << "download " + name;
            done({{"name", name}, {"version", version}, {"rootHash", rootHash}, {"repositoryUrl", repositoryUrl},
                  {"path", writeFile(name + ".lgx", QStringList{name, version, "other", ""}.join('|'))}});
        }
    } modules;
    FakeBasecamp basecamp;
    basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("app", "2.0.0", "a")}));
    };
    InstallProgress progress;
    Installer installer(&modules, &basecamp, &progress);
    QString error;
    QObject::connect(&installer, &Installer::finished, &installer,
                     [&](const QString&, Installer::Outcome, const QString& e) { error = e; });
    installer.install("app", "2.0.0", kRepo);
    CHECK(modules.calls.filter("install ").isEmpty());
    CHECK(error.contains("not the release you approved"));
}

// Unsigned, only the catalog's digest of its file pins its manifest: the copy
// is held to the one Basecamp approved.
TEST(a_copy_that_isnt_the_approved_file_installs_nothing) {
    Run r;
    r.modules.serve("app", "2.0.0", "a");
    const QString file = QString::fromLatin1(
        QCryptographicHash::hash("app|2.0.0|a|", QCryptographicHash::Sha256).toHex());
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({withDigest(release("app", "2.0.0", "a"), "not-this-file")}));
    };
    r.installer.install("app", "2.0.0", kRepo);
    CHECK(r.installs().isEmpty());
    CHECK(r.error().contains("not the file you approved"));

    Run same;
    same.modules.serve("app", "2.0.0", "a");
    same.basecamp.decide = [file](const QString&, const QVariantMap&) {
        return approve(planOf({withDigest(release("app", "2.0.0", "a"), file)}));
    };
    same.installer.install("app", "2.0.0", kRepo);
    CHECK(same.outcome() == Installer::Outcome::Done);
}

TEST(what_is_on_disk_already_is_not_fetched_again) {
    Run r;
    r.modules.addInstalled("dep", "1.0.0", "d");
    r.modules.serve("app", "2.0.0", "a");
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("dep", "1.0.0", "d"), release("app", "2.0.0", "a")}));
    };
    r.installer.install("app", "2.0.0", kRepo);
    CHECK(!r.modules.calls.contains("download dep"));
    CHECK_EQ(r.installs(), QStringList{"install app"});
}

// An app as it is on disk, under a dependency that changed (#427): only the
// dependency is fetched and installed.
TEST(an_install_of_whats_current_fetches_only_what_drifted) {
    Run r;
    r.modules.addInstalled("app", "2.0.0", "a");
    r.modules.addInstalled("dep_a", "1.0.0", "da");
    r.modules.addInstalled("dep_b", "1.0.0", "db1");
    r.modules.serve("dep_b", "1.0.0", "db2");
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("dep_a", "1.0.0", "da"), release("dep_b", "1.0.0", "db2"),
                               release("app", "2.0.0", "a")}));
    };
    r.installer.install("app", "2.0.0", kRepo);
    CHECK_EQ(r.modules.calls.filter("download "), QStringList{"download dep_b"});
    CHECK_EQ(r.installs(), (QStringList{"uninstall dep_b", "install dep_b"}));
    CHECK(r.outcome() == Installer::Outcome::Done);
}

// Installed meanwhile, all of it as approved: nothing to fetch, and done.
TEST(an_install_of_what_is_on_disk_already_is_done) {
    Run r;
    r.modules.addInstalled("app", "2.0.0", "a");
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("app", "2.0.0", "a")}));
    };
    r.installer.install("app", "2.0.0", kRepo);
    CHECK(r.modules.calls.filter("download ").isEmpty());
    CHECK(r.installs().isEmpty());
    CHECK(r.outcome() == Installer::Outcome::Done);
}

// The same version again is what was asked for: it is fetched as it is.
TEST(a_reinstall_fetches_its_package_even_as_it_is) {
    Run r;
    r.modules.addInstalled("app", "2.0.0", "a");
    r.modules.serve("app", "2.0.0", "a");
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("app", "2.0.0", "a")}));
    };
    r.installer.upgrade("app", "2.0.0", 2, kRepo);
    CHECK_EQ(r.modules.calls.filter("download "), QStringList{"download app"});
    CHECK(r.outcome() == Installer::Outcome::Done);
}

// ── Replacing a copy ─────────────────────────────────────────────────────

// Nothing is removed until its replacement is here and checked.
TEST(an_upgrade_removes_the_users_copy_only_after_its_replacement_is_checked) {
    Run r;
    r.modules.addInstalled("app", "1.0.0", "a1");
    r.modules.serve("app", "2.0.0", "a2");
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("app", "2.0.0", "a2")}));
    };
    r.installer.upgrade("app", "2.0.0", 0, kRepo);
    CHECK_EQ(r.basecamp.asked.value(0).intent, QString::fromLatin1(Consent::kConfirmUpgrade));
    CHECK_EQ(r.basecamp.asked.value(0).params.value("mode").toInt(), 0);
    CHECK_EQ(r.actions(), (QStringList{"download app", "verify app", "inspect app",
                                           "uninstall app", "install app"}));
    CHECK(r.outcome() == Installer::Outcome::Done);
}

TEST(a_replacement_that_fails_its_checks_leaves_the_old_copy) {
    Run r;
    r.modules.addInstalled("app", "1.0.0", "a1");
    r.modules.serve("app", "2.0.0", "a2", "did:jwk:mallory");
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("app", "2.0.0", "a2", "did:jwk:pub")}));
    };
    r.installer.upgrade("app", "2.0.0", 0, kRepo);
    CHECK(r.installs().isEmpty());
    CHECK(r.modules.installed.contains("app"));
}

TEST(an_embedded_copy_stays_and_its_replacement_goes_beside_it) {
    Run r;
    r.modules.addInstalled("app", "1.0.0", "a1", "embedded");
    r.modules.serve("app", "2.0.0", "a2");
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("app", "2.0.0", "a2")}));
    };
    r.installer.upgrade("app", "2.0.0", 0, kRepo);
    CHECK_EQ(r.installs(), QStringList{"install app"});
}

TEST(a_copy_that_wont_go_stops_the_install) {
    Run r;
    r.modules.addInstalled("app", "1.0.0", "a1");
    r.modules.uninstallFails << "app";
    r.modules.serve("app", "2.0.0", "a2");
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("app", "2.0.0", "a2")}));
    };
    r.installer.upgrade("app", "2.0.0", 0, kRepo);
    CHECK_EQ(r.installs(), QStringList{"uninstall app"});
    CHECK(r.error().contains("Could not remove the installed version: busy"));
}

// ── After installPlugin ──────────────────────────────────────────────────

TEST(an_install_that_didnt_reach_the_disk_fails) {
    Run r;
    r.modules.serve("app", "2.0.0", "a");
    r.modules.diskVersionOverride.insert("app", "1.0.0");
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("app", "2.0.0", "a")}));
    };
    r.installer.install("app", "2.0.0", kRepo);
    CHECK(r.outcome() == Installer::Outcome::Failed);
    CHECK(r.error().contains("v1.0.0 is still on disk"));
}

TEST(a_failed_dependency_fails_the_app_and_says_which) {
    Run r;
    r.modules.serve("dep", "1.0.0", "d");
    r.modules.serve("app", "2.0.0", "a");
    r.modules.installFails << "dep";
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("dep", "1.0.0", "d"), release("app", "2.0.0", "a")}));
    };
    r.installer.install("app", "2.0.0", kRepo);
    CHECK_EQ(r.installs(), QStringList{"install dep"});
    CHECK_EQ(r.error(), QStringLiteral("dep: no variant for this platform"));
    CHECK_EQ(r.progress.stage("app"), InstallStage::Failed);
    CHECK_EQ(r.progress.stage("dep"), InstallStage::Failed);
}

// A dependency that doesn't download fails its row too, with why: only the
// app's row said so, and the dependency's still offered Install.
TEST(a_dependency_that_doesnt_download_fails_and_says_why) {
    Run r;
    r.modules.serve("app", "2.0.0", "a");
    r.modules.downloadErrors.insert("dep", "HTTP 404");
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("dep", "1.0.0", "d"), release("app", "2.0.0", "a")}));
    };
    r.installer.install("app", "2.0.0", kRepo);
    CHECK(r.installs().isEmpty());
    CHECK(r.outcome() == Installer::Outcome::Failed);
    CHECK_EQ(r.progress.stage("app"), InstallStage::Failed);
    CHECK_EQ(r.progress.stage("dep"), InstallStage::Failed);
    CHECK_EQ(r.progress.error("dep"), QStringLiteral("HTTP 404"));
    CHECK(r.progress.belongsTo("dep", kRepo));
}

// Retried without a reload, the failed attempt's row is no part of the new
// one: it was left Failed, with its error, and the retry's download samples
// went unseen.
TEST(a_retry_without_a_reload_shows_its_own_download) {
    Run r;
    r.modules.downloadErrors.insert("app", "timed out");
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("app", "2.0.0", "a")}));
    };
    r.installer.install("app", "2.0.0", kRepo);
    CHECK(r.outcome() == Installer::Outcome::Failed);
    CHECK_EQ(r.progress.stage("app"), InstallStage::Failed);
    SPIN(10);

    r.modules.downloadErrors.clear();
    r.modules.serve("app", "2.0.0", "a");
    r.modules.holdDownloads = true;
    r.installer.install("app", "2.0.0", kRepo);
    CHECK_EQ(r.progress.stage("app"), InstallStage::Queued);
    CHECK_EQ(r.progress.error("app"), QString());
    r.progress.setDownloadProgress("app", 10, 100);
    CHECK_EQ(r.progress.stage("app"), InstallStage::Downloading);
    CHECK_EQ(r.progress.downloadReceived("app"), quint64(10));
    CHECK_EQ(r.progress.planStage("app"), InstallStage::Downloading);
    r.modules.releaseDownloads();
    CHECK(r.outcome() == Installer::Outcome::Done);
}

// The dependency whose install failed is fetched again with the retry, and
// says so.
TEST(a_retry_after_a_dependency_failed_shows_it_on_its_way) {
    Run r;
    r.modules.serve("dep", "1.0.0", "d");
    r.modules.serve("app", "2.0.0", "a");
    r.modules.installFails << "dep";
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("dep", "1.0.0", "d"), release("app", "2.0.0", "a")}));
    };
    r.installer.install("app", "2.0.0", kRepo);
    CHECK_EQ(r.progress.stage("dep"), InstallStage::Failed);
    SPIN(10);

    r.modules.installFails.clear();
    r.modules.holdDownloads = true;
    r.installer.install("app", "2.0.0", kRepo);
    CHECK_EQ(r.progress.stage("dep"), InstallStage::Queued);
    CHECK_EQ(r.progress.error("dep"), QString());
    CHECK_EQ(r.progress.planStage("app"), InstallStage::Downloading);
    r.modules.releaseDownloads();
    CHECK(r.outcome() == Installer::Outcome::Done);
}

// Waiting its turn, a retry says Queued, not the Failed it left.
TEST(a_retry_behind_another_request_is_queued) {
    Run r;
    r.modules.downloadErrors.insert("app", "timed out");
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("app", "2.0.0", "a")}));
    };
    r.installer.install("app", "2.0.0", kRepo);
    CHECK_EQ(r.progress.stage("app"), InstallStage::Failed);
    SPIN(10);

    r.basecamp.hold = true;
    r.installer.install("other", "1.0.0", kRepo);
    r.installer.install("app", "2.0.0", kRepo);
    CHECK_EQ(r.progress.stage("app"), InstallStage::Queued);
    CHECK_EQ(r.progress.planStage("app"), InstallStage::Queued);
    CHECK_EQ(r.progress.error("app"), QString());
}

// The deadline cancels nothing: say the package may be there.
TEST(a_call_that_timed_out_says_the_package_may_be_installed) {
    Run r;
    r.modules.serve("app", "2.0.0", "a");
    r.modules.installCallError = "package_manager did not reply within 300 s";
    r.modules.readFailsAfterInstall = 100;
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("app", "2.0.0", "a")}));
    };
    r.installer.install("app", "2.0.0", kRepo);
    SPIN(60);
    CHECK(r.error().contains("may in fact be installed"));
}

// package_manager runs one call at a time: a read that answers came after
// the install ended, so what it shows is the outcome.
TEST(a_call_that_timed_out_is_settled_by_the_next_read_that_answers) {
    Run r;
    r.installer.setConfirmRetries(3, 1000);
    r.modules.serve("app", "2.0.0", "a");
    r.modules.installCallError = "package_manager did not reply within 300 s";
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("app", "2.0.0", "a")}));
    };
    r.installer.install("app", "2.0.0", kRepo);
    CHECK(r.outcome() == Installer::Outcome::Failed);
    CHECK(r.error().contains("not installed on disk"));
}

// Basecamp's own copy of the same release is not the install landing.
TEST(an_embedded_copy_of_the_release_doesnt_confirm_a_timed_out_install) {
    Run r;
    r.modules.addInstalled("app", "2.0.0", "a", "embedded");
    r.modules.serve("app", "2.0.0", "a");
    r.modules.installCallError = "package_manager did not reply within 300 s";
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("app", "2.0.0", "a")}));
    };
    r.installer.upgrade("app", "2.0.0", 2, kRepo);
    CHECK(r.outcome() == Installer::Outcome::Failed);
    CHECK(r.error().contains("not installed on disk"));
}

// Not knowing what is on disk installs nothing.
TEST(a_failed_read_before_planning_installs_nothing) {
    Run r;
    r.modules.serve("app", "2.0.0", "a");
    r.modules.readFails = 1;
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("app", "2.0.0", "a")}));
    };
    r.installer.install("app", "2.0.0", kRepo);
    CHECK(r.actions().isEmpty());
    CHECK(r.outcome() == Installer::Outcome::Failed);
    CHECK(r.error().contains("could not be read"));
}

// Not knowing whether the user's copy is there: it isn't replaced blind.
TEST(a_failed_read_before_installing_installs_nothing) {
    Run r;
    r.modules.addInstalled("app", "1.0.0", "old");
    r.modules.serve("app", "2.0.0", "a");
    r.modules.failingReads = {2};   // the plan's read answers; the one before installing doesn't
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("app", "2.0.0", "a")}));
    };
    r.installer.upgrade("app", "2.0.0", 0, kRepo);
    CHECK(r.installs().isEmpty());
    CHECK(r.outcome() == Installer::Outcome::Failed);
    CHECK(r.error().contains("could not be read"));
    CHECK_EQ(r.modules.installed.value("app").value("version").toString(), QStringLiteral("1.0.0"));
}

// Until the disk says, the request keeps its turn and its files.
TEST(a_call_that_timed_out_holds_its_turn_and_files_until_the_disk_says) {
    Run r;
    r.installer.setConfirmRetries(3, 20);
    r.modules.serve("app", "2.0.0", "a");
    r.modules.serve("next", "1.0.0", "n");
    r.modules.installCallError = "package_manager did not reply within 300 s";
    r.modules.readFailsAfterInstall = 100;
    // The next is approved for its turn, then cancelled at it.
    r.basecamp.decide = [](const QString&, const QVariantMap& params) {
        if (params.value("name") == "app") return approve(planOf({release("app", "2.0.0", "a")}));
        return params.contains("ticket") ? refuse("cancelled") : approve({{"ticket", "t1"}});
    };
    r.installer.install("app", "2.0.0", kRepo);
    r.installer.install("next", "1.0.0", kRepo);
    CHECK(r.finished.isEmpty());
    CHECK(r.installer.isBusy());
    CHECK_EQ(r.basecamp.asked.size(), 2);
    CHECK(QFile::exists(r.modules.installedPaths.value(0)));
    SPIN(150);
    CHECK_EQ(std::get<0>(r.finished.value(0)), QStringLiteral("app"));
    CHECK(std::get<1>(r.finished.value(0)) == Installer::Outcome::Failed);
    // Never confirmed: the install may still be reading its copy.
    CHECK(QFile::exists(r.modules.installedPaths.value(0)));
    // The next's turn came only then.
    CHECK_EQ(r.basecamp.asked.size(), 3);
    CHECK_EQ(r.basecamp.asked.value(2).params.value("ticket").toString(), QStringLiteral("t1"));
}

TEST(a_call_that_timed_out_but_landed_is_done) {
    Run r;
    r.modules.serve("app", "2.0.0", "a");
    r.modules.installCallError = "package_manager did not reply within 300 s";
    r.modules.installedAnyway = true;
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("app", "2.0.0", "a")}));
    };
    r.installer.install("app", "2.0.0", kRepo);
    SPIN(20);
    CHECK(r.outcome() == Installer::Outcome::Done);
}

// A reinstall of the same version that left the old build in place.
TEST(an_install_whose_build_on_disk_isnt_the_approved_one_fails) {
    Run r;
    r.modules.addInstalled("app", "2.0.0", "old");
    r.modules.serve("app", "2.0.0", "new");
    r.modules.diskHashOverride.insert("app", "old");
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("app", "2.0.0", "new")}));
    };
    r.installer.upgrade("app", "2.0.0", 2, kRepo);
    CHECK(r.outcome() == Installer::Outcome::Failed);
    CHECK(r.error().contains("not the release you approved"));
}

TEST(an_install_that_cant_be_read_back_is_read_again) {
    Run r;
    r.modules.serve("app", "2.0.0", "a");
    r.modules.readFailsAfterInstall = 2;
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("app", "2.0.0", "a")}));
    };
    r.installer.install("app", "2.0.0", kRepo);
    CHECK(r.finished.isEmpty());
    SPIN(40);
    CHECK(r.outcome() == Installer::Outcome::Done);
}

// Not Done on the installer's word alone.
TEST(an_install_that_never_reads_back_fails) {
    Run r;
    r.modules.serve("app", "2.0.0", "a");
    r.modules.readFailsAfterInstall = 100;
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("app", "2.0.0", "a")}));
    };
    r.installer.install("app", "2.0.0", kRepo);
    SPIN(60);
    CHECK(r.outcome() == Installer::Outcome::Failed);
    CHECK(r.error().contains("could not be read to confirm it"));
}

// ── One at a time ────────────────────────────────────────────────────────

// Installed one at a time, in the order asked; one asked for while another
// runs is put to Basecamp at once, saying it can wait.
TEST(each_installs_in_turn_and_the_next_is_asked_about_at_once) {
    Run r;
    r.basecamp.hold = true;
    r.modules.serve("a", "1.0.0", "ha");
    r.modules.serve("b", "1.0.0", "hb");
    r.installer.install("a", "1.0.0", kRepo);
    r.installer.install("b", "1.0.0", kRepo);
    CHECK_EQ(r.basecamp.asked.size(), 2);
    CHECK(r.basecamp.asked.value(1).params.value("waits").toBool());
    CHECK(r.installer.isBusy());
    CHECK_EQ(r.installer.waiting(), QStringList{"b"});
    // Approved at once (a Basecamp with nothing to wait for): its turn first.
    r.basecamp.answerNext(approve(planOf({release("a", "1.0.0", "ha")})));
    r.basecamp.answerNext(approve(planOf({release("b", "1.0.0", "hb")})));
    CHECK_EQ(r.installs(), QStringList{"install a"});
    SPIN(5);
    CHECK_EQ(r.installs(), (QStringList{"install a", "install b"}));
    CHECK_EQ(r.basecamp.asked.size(), 2);
    CHECK(!r.installer.isBusy());
}

// Approved for its turn: it waits, then hands its ticket back, and installs
// what that answer approves. Its row says Queued until then.
TEST(a_request_approved_for_its_turn_installs_what_its_ticket_then_buys) {
    Run r;
    r.basecamp.hold = true;
    r.modules.serve("a", "1.0.0", "ha");
    r.modules.serve("b", "1.0.0", "hb");
    r.installer.install("a", "1.0.0", kRepo);
    r.installer.install("b", "1.0.0", kRepo);
    r.basecamp.answerNext(approve(planOf({release("a", "1.0.0", "ha")})));
    r.basecamp.answerNext(approve({{"ticket", "t1"}}));
    CHECK_EQ(r.progress.planStage("b"), InstallStage::Queued);
    CHECK_EQ(r.basecamp.asked.size(), 2);
    SPIN(5);
    CHECK_EQ(r.basecamp.asked.size(), 3);
    // Queued still, until Basecamp says to go ahead.
    CHECK_EQ(r.progress.planStage("b"), InstallStage::Queued);
    CHECK_EQ(r.basecamp.asked.value(2).params.value("ticket").toString(), QStringLiteral("t1"));
    CHECK_EQ(r.basecamp.asked.value(2).params.value("name").toString(), QStringLiteral("b"));
    CHECK_EQ(r.installs(), QStringList{"install a"});
    r.basecamp.answerNext(approve(planOf({release("b", "1.0.0", "hb")})));
    SPIN(5);
    CHECK_EQ(r.installs(), (QStringList{"install a", "install b"}));
}

// Declined before its turn: out of the queue at once; the one running goes on.
TEST(a_request_declined_before_its_turn_leaves_the_queue) {
    Run r;
    r.basecamp.hold = true;
    r.modules.serve("a", "1.0.0", "ha");
    r.installer.install("a", "1.0.0", kRepo);
    r.installer.install("b", "1.0.0", kRepo);
    CHECK_EQ(r.progress.stage("b"), InstallStage::Queued);
    // Its plan too, which its tile shows: it read Downloading.
    CHECK_EQ(r.progress.planStage("b"), InstallStage::Queued);
    CHECK(r.progress.belongsTo("b", kRepo));
    CHECK(!r.progress.belongsTo("b", "https://other.example/logos-repo.json"));
    r.basecamp.waiting.takeLast()(refuse("cancelled"));
    CHECK(r.installer.waiting().isEmpty());
    CHECK(!r.progress.has("b"));
    CHECK_EQ(std::get<0>(r.finished.last()), QStringLiteral("b"));
    CHECK_EQ(r.outcome(), Installer::Outcome::Cancelled);
    CHECK(r.installer.isBusy());
    r.basecamp.answerNext(approve(planOf({release("a", "1.0.0", "ha")})));
    SPIN(5);
    CHECK_EQ(r.installs(), QStringList{"install a"});
    CHECK_EQ(r.basecamp.asked.size(), 2);
}

// Basecamp's change is the running one's: one declined before its turn ends
// no change, and the running one's ends once it has.
TEST(only_an_approved_change_says_it_ended) {
    Run r;
    r.basecamp.hold = true;
    r.modules.serve("a", "1.0.0", "ha");
    r.modules.serve("b", "1.0.0", "hb");
    r.installer.install("a", "1.0.0", kRepo);
    r.installer.install("b", "1.0.0", kRepo);
    r.installer.install("c", "1.0.0", kRepo);
    QVariantMap plan = planOf({release("a", "1.0.0", "ha")});
    plan.insert("change", "change-a");
    r.modules.holdDownloads = true;
    r.basecamp.answerNext(approve(plan));
    r.basecamp.waiting.takeLast()(refuse("cancelled"));
    r.basecamp.answerNext(approve({{"ticket", "t1"}}));
    CHECK_EQ(std::get<0>(r.finished.last()), QStringLiteral("c"));
    CHECK(r.changesEnded.isEmpty());
    r.modules.releaseDownloads();
    SPIN(5);
    CHECK_EQ(r.changesEnded, QStringList{"change-a"});
    // b's go-ahead: approved for its turn first, its change named now.
    QVariantMap goAhead = planOf({release("b", "1.0.0", "hb")});
    goAhead.insert("change", "change-b");
    r.basecamp.answerNext(approve(goAhead));
    SPIN(5);
    CHECK_EQ(r.installs(), (QStringList{"install a", "install b"}));
    CHECK_EQ(r.changesEnded, (QStringList{"change-a", "change-b"}));
}

// A change that fails still ends, once, whatever it is.
TEST(a_change_that_fails_says_it_ended_once) {
    {
        Run r;
        r.modules.downloadErrors.insert("a", "gone");
        r.basecamp.decide = [](const QString&, const QVariantMap&) {
            QVariantMap plan = planOf({release("a", "1.0.0", "ha")});
            plan.insert("change", "c1");
            return approve(plan);
        };
        r.installer.install("a", "1.0.0", kRepo);
        CHECK(r.outcome() == Installer::Outcome::Failed);
        CHECK_EQ(r.changesEnded, QStringList{"c1"});
    }
    {
        Run r;
        r.modules.addInstalled("app", "1.0.0", "ha");
        r.modules.addInstalled("dep", "1.0.0", "hd");
        r.basecamp.decide = [](const QString&, const QVariantMap&) {
            return approve({{"names", QStringList{"app", "dep"}}, {"change", "c2"}});
        };
        r.installer.uninstall({"app"});
        CHECK_EQ(r.finished.size(), 2);
        CHECK_EQ(r.changesEnded, QStringList{"c2"});
    }
    {
        Run r;
        const QString picked = r.modules.writeFile("picked.lgx", "tool|1.0.0|t|did:jwk:me");
        r.basecamp.decide = [](const QString&, const QVariantMap&) {
            return approve({{"file", QVariantMap{{"rootHash", "t"}}}, {"change", "c3"}});
        };
        r.installer.installFile(picked);
        CHECK(r.outcome() == Installer::Outcome::Failed);
        CHECK_EQ(r.changesEnded, QStringList{"c3"});
    }
}

// At its turn Basecamp asks again, as what it planned on changed, and the
// person cancels: nothing installs.
TEST(a_ticket_basecamp_then_declines_installs_nothing) {
    Run r;
    r.basecamp.hold = true;
    r.modules.serve("a", "1.0.0", "ha");
    r.installer.install("a", "1.0.0", kRepo);
    r.installer.install("b", "1.0.0", kRepo);
    r.basecamp.answerNext(approve(planOf({release("a", "1.0.0", "ha")})));
    r.basecamp.answerNext(approve({{"ticket", "t1"}}));
    SPIN(5);
    r.basecamp.answerNext(refuse("cancelled"));
    SPIN(5);
    CHECK_EQ(r.installs(), QStringList{"install a"});
    CHECK_EQ(r.outcome(), Installer::Outcome::Cancelled);
    CHECK(!r.progress.has("b"));
    CHECK(!r.installer.isBusy());
}

// Approved for later while another app's change is made, a request its app
// runs now waits for Basecamp's go-ahead: Queued till then. Its row said
// nothing, and asking again did nothing.
TEST(a_request_approved_for_later_is_queued_until_it_goes_ahead) {
    Run r;
    r.basecamp.hold = true;
    r.modules.serve("b", "1.0.0", "hb");
    r.installer.install("b", "1.0.0", kRepo);
    CHECK_EQ(r.progress.stage("b"), InstallStage::None);
    r.basecamp.answerNext(approve({{"ticket", "t1"}}));
    CHECK_EQ(r.basecamp.asked.size(), 2);
    CHECK_EQ(r.basecamp.asked.value(1).params.value("ticket").toString(), QStringLiteral("t1"));
    CHECK_EQ(r.progress.stage("b"), InstallStage::Queued);
    CHECK_EQ(r.progress.planStage("b"), InstallStage::Queued);
    r.basecamp.answerNext(approve(planOf({release("b", "1.0.0", "hb")})));
    CHECK_EQ(r.installs(), QStringList{"install b"});
    CHECK(r.outcome() == Installer::Outcome::Done);
}

TEST(a_go_ahead_refused_leaves_no_queued_row) {
    Run r;
    r.basecamp.hold = true;
    r.installer.install("b", "1.0.0", kRepo);
    r.basecamp.answerNext(approve({{"ticket", "t1"}}));
    CHECK_EQ(r.progress.stage("b"), InstallStage::Queued);
    r.basecamp.answerNext(refuse("cancelled"));
    CHECK(!r.progress.has("b"));
    CHECK(r.outcome() == Installer::Outcome::Cancelled);
}

// A go-ahead answered with another ticket is no go-ahead.
TEST(a_ticket_answered_with_another_ticket_installs_nothing) {
    Run r;
    r.basecamp.hold = true;
    r.installer.install("b", "1.0.0", kRepo);
    r.basecamp.answerNext(approve({{"ticket", "t1"}}));
    r.basecamp.answerNext(approve({{"ticket", "t2"}}));
    SPIN(5);
    CHECK(r.installs().isEmpty());
    CHECK_EQ(r.outcome(), Installer::Outcome::Failed);
}

// A local file is asked about at its turn; it can't wait for it.
TEST(a_local_file_is_asked_about_at_its_turn) {
    Run r;
    r.basecamp.hold = true;
    r.modules.serve("a", "1.0.0", "ha");
    const QString picked = r.modules.writeFile("picked.lgx", "tool|1.0.0|t|did:jwk:me");
    r.installer.install("a", "1.0.0", kRepo);
    r.installer.installFile(picked);
    CHECK_EQ(r.basecamp.asked.size(), 1);
    r.basecamp.answerNext(refuse("cancelled"));
    SPIN(5);
    CHECK_EQ(r.basecamp.asked.size(), 2);
    CHECK(!r.basecamp.asked.value(1).params.contains("waits"));
}

// ── An uninstall behind another request ──────────────────────────────────

// Asked about at once, saying it can wait, and nothing goes before its turn.
// It used to be asked about only at its turn: the click seemed to do nothing.
TEST(an_uninstall_behind_another_is_asked_about_at_once) {
    Run r;
    r.installer.setClearDelay(kSettleMs);
    r.basecamp.hold = true;
    r.modules.serve("a", "1.0.0", "ha");
    r.modules.addInstalled("old", "1.0.0", "ho");
    r.installer.install("a", "1.0.0", kRepo);
    r.installer.uninstall({"old"});
    CHECK_EQ(r.basecamp.asked.size(), 2);
    CHECK_EQ(r.basecamp.asked.value(1).intent, QString::fromLatin1(Consent::kConfirmUninstall));
    CHECK_EQ(r.basecamp.asked.value(1).params.value("names").toStringList(), QStringList{"old"});
    CHECK(r.basecamp.asked.value(1).params.value("waits").toBool());
    CHECK_EQ(r.installer.waiting(), QStringList{"old"});
    // Approved at once (nothing for Basecamp to wait for): still its turn first.
    r.basecamp.answerNext(approve(planOf({release("a", "1.0.0", "ha")})));
    r.basecamp.answerNext(approve({{"names", QStringList{"old"}}}));
    CHECK_EQ(r.installs(), QStringList{"install a"});
    CHECK_EQ(r.progress.stage("old"), InstallStage::UninstallQueued);
    SPIN(5);
    CHECK_EQ(r.installs(), (QStringList{"install a", "uninstall old"}));
    CHECK_EQ(r.basecamp.asked.size(), 2);
    CHECK(!r.installer.isBusy());
    CHECK(settlesThenGoes(r, "old"));
}

// Approved for its turn: it hands its ticket back then, and removes what
// that answer names.
TEST(an_uninstall_approved_for_its_turn_removes_what_its_ticket_then_buys) {
    Run r;
    r.installer.setClearDelay(kSettleMs);
    r.basecamp.hold = true;
    r.modules.serve("a", "1.0.0", "ha");
    r.modules.addInstalled("app", "1.0.0", "hp");
    r.modules.addInstalled("dep", "1.0.0", "hd");
    r.modules.holdDownloads = true;
    r.installer.install("a", "1.0.0", kRepo);
    r.installer.uninstall({"app"});
    r.basecamp.answerNext(approve(planOf({release("a", "1.0.0", "ha")})));
    r.basecamp.answerNext(approve({{"ticket", "t1"}}));
    SPIN(5);
    CHECK_EQ(r.basecamp.asked.size(), 2);
    CHECK(r.finished.isEmpty());
    // Its row says so until its turn: the click did something.
    CHECK_EQ(r.progress.stage("app"), InstallStage::UninstallQueued);
    CHECK_EQ(r.progress.planStage("app"), InstallStage::UninstallQueued);
    r.modules.releaseDownloads();
    SPIN(5);
    CHECK_EQ(r.basecamp.asked.size(), 3);
    CHECK_EQ(r.basecamp.asked.value(2).intent, QString::fromLatin1(Consent::kConfirmUninstall));
    CHECK_EQ(r.basecamp.asked.value(2).params.value("ticket").toString(), QStringLiteral("t1"));
    CHECK_EQ(r.basecamp.asked.value(2).params.value("names").toStringList(), QStringList{"app"});
    CHECK_EQ(r.installs(), QStringList{"install a"});
    CHECK_EQ(r.progress.stage("app"), InstallStage::UninstallQueued);
    QStringList seen;
    QObject::connect(&r.progress, &InstallProgress::stageChanged, &r.progress, [&](const QString& name) {
        seen << name + ":" + stageName(r.progress.stage(name));
    });
    QVariantMap goAhead{{"names", QStringList{"app", "dep"}}, {"change", "change-app"}};
    r.basecamp.answerNext(approve(goAhead));
    SPIN(5);
    CHECK_EQ(r.installs(), (QStringList{"install a", "uninstall app", "uninstall dep"}));
    CHECK(r.changesEnded.contains("change-app"));
    CHECK(r.outcome() == Installer::Outcome::Done);
    // Uninstalling while it removes, every package that goes, until the
    // clear delay; then nothing.
    CHECK(seen.contains("app:uninstalling"));
    CHECK(seen.contains("dep:uninstalling"));
    CHECK_EQ(r.progress.stage("dep"), InstallStage::Uninstalling);
    CHECK(settlesThenGoes(r, "app"));
    CHECK(!r.progress.has("dep"));
}

// Declined before its turn: out of the queue at once; the one running goes on.
TEST(an_uninstall_declined_before_its_turn_leaves_the_queue) {
    Run r;
    r.basecamp.hold = true;
    r.modules.serve("a", "1.0.0", "ha");
    r.modules.addInstalled("app", "1.0.0", "hp");
    r.installer.install("a", "1.0.0", kRepo);
    r.installer.uninstall({"app"});
    r.basecamp.waiting.takeLast()(refuse("cancelled"));
    CHECK(r.installer.waiting().isEmpty());
    CHECK(!r.progress.has("app"));
    CHECK_EQ(std::get<0>(r.finished.last()), QStringLiteral("app"));
    CHECK(r.outcome() == Installer::Outcome::Cancelled);
    CHECK(r.installer.isBusy());
    r.basecamp.answerNext(approve(planOf({release("a", "1.0.0", "ha")})));
    SPIN(5);
    CHECK_EQ(r.installs(), QStringList{"install a"});
    CHECK_EQ(r.basecamp.asked.size(), 2);
}

// A second uninstall with a package in common, asked for while the first
// removes it: that package says Uninstalling until the first ends, then the
// second's Uninstall queued. It said Uninstall queued while being removed,
// and the first's end cleared the second's.
TEST(overlapping_uninstalls_keep_each_others_rows) {
    Run r;
    r.installer.setClearDelay(kSettleMs);
    r.basecamp.hold = true;
    r.modules.holdUninstalls = true;
    r.modules.addInstalled("x", "1.0.0", "hx");
    r.modules.addInstalled("y", "1.0.0", "hy");
    r.modules.addInstalled("shared", "1.0.0", "hs");
    r.installer.uninstall({"x"});
    r.basecamp.answerNext(approve({{"names", QStringList{"x", "shared"}}}));
    CHECK_EQ(r.progress.stage("shared"), InstallStage::Uninstalling);
    r.installer.uninstall({"y", "shared"});
    r.basecamp.answerNext(approve({{"ticket", "t2"}}));
    CHECK_EQ(r.progress.stage("y"), InstallStage::UninstallQueued);
    CHECK_EQ(r.progress.stage("shared"), InstallStage::Uninstalling);
    // Removed one at a time: x, then shared.
    r.modules.releaseUninstalls();
    r.modules.releaseUninstalls();
    SPIN(5);
    CHECK_EQ(r.progress.stage("y"), InstallStage::UninstallQueued);
    CHECK_EQ(r.progress.stage("shared"), InstallStage::UninstallQueued);
    CHECK(settlesThenGoes(r, "x"));
    CHECK_EQ(r.progress.stage("shared"), InstallStage::UninstallQueued);
}

// An install's rows clear a moment after it succeeds; an uninstall of it
// queued meanwhile, behind another install, keeps saying so. The cleanup
// cleared it.
TEST(an_install_s_cleanup_leaves_a_later_uninstall_alone) {
    Run r;
    r.installer.setClearDelay(30);
    r.basecamp.hold = true;
    r.modules.serve("a", "1.0.0", "ha");
    r.modules.serve("b", "1.0.0", "hb");
    r.installer.install("a", "1.0.0", kRepo);
    r.basecamp.answerNext(approve(planOf({release("a", "1.0.0", "ha")})));
    CHECK(r.outcome() == Installer::Outcome::Done);
    r.modules.holdDownloads = true;
    r.installer.install("b", "1.0.0", kRepo);
    SPIN(1);
    r.installer.uninstall({"a"});
    r.basecamp.answerNext(approve(planOf({release("b", "1.0.0", "hb")})));
    r.basecamp.answerNext(approve({{"ticket", "t1"}}));
    CHECK_EQ(r.progress.stage("a"), InstallStage::UninstallQueued);
    SPIN(60);
    CHECK_EQ(r.progress.stage("a"), InstallStage::UninstallQueued);
}

// A waiting uninstall asked for a package first; the one removing it now
// says Uninstalling, and the waiting one's Uninstall queued comes back once
// it ends. It said Uninstall queued while the package was being removed.
TEST(an_uninstall_removing_a_package_goes_ahead_of_one_waiting_for_it) {
    Run r;
    r.installer.setClearDelay(kSettleMs);
    r.basecamp.hold = true;
    r.modules.holdDownloads = true;
    r.modules.holdUninstalls = true;
    r.modules.serve("a", "1.0.0", "ha");
    r.modules.addInstalled("app_b", "1.0.0", "hb");
    r.modules.addInstalled("shared", "1.0.0", "hs");
    r.installer.install("a", "1.0.0", kRepo);
    r.installer.uninstall({"app_b"});
    r.installer.uninstall({"shared"});
    r.basecamp.answerNext(approve(planOf({release("a", "1.0.0", "ha")})));
    r.basecamp.answerNext(approve({{"names", QStringList{"app_b", "shared"}}}));
    r.basecamp.answerNext(approve({{"ticket", "t2"}}));
    CHECK_EQ(r.progress.stage("shared"), InstallStage::UninstallQueued);
    r.modules.releaseDownloads();
    SPIN(5);
    CHECK_EQ(r.progress.stage("shared"), InstallStage::Uninstalling);
    r.modules.releaseUninstalls();
    r.modules.releaseUninstalls();
    SPIN(5);
    CHECK_EQ(r.progress.stage("shared"), InstallStage::UninstallQueued);
    CHECK(settlesThenGoes(r, "app_b"));
    CHECK_EQ(r.progress.stage("shared"), InstallStage::UninstallQueued);
}

// An uninstall that removes C, and an install of C waiting behind it: while
// C is removed it says Uninstalling, then Queued for the install again. It
// said Queued while being removed.
TEST(an_uninstall_removing_a_package_goes_ahead_of_an_install_waiting) {
    Run r;
    r.installer.setClearDelay(kSettleMs);
    r.basecamp.hold = true;
    r.modules.holdDownloads = true;
    r.modules.holdUninstalls = true;
    r.modules.serve("a", "1.0.0", "ha");
    r.modules.addInstalled("b", "1.0.0", "hb");
    r.modules.addInstalled("c", "1.0.0", "hc");
    r.installer.install("a", "1.0.0", kRepo);
    r.installer.uninstall({"b"});
    r.installer.install("c", "2.0.0", kRepo);
    r.basecamp.answerNext(approve(planOf({release("a", "1.0.0", "ha")})));
    r.basecamp.answerNext(approve({{"names", QStringList{"b", "c"}}}));
    CHECK_EQ(r.progress.stage("c"), InstallStage::Queued);
    r.modules.releaseDownloads();
    SPIN(5);
    CHECK_EQ(r.progress.stage("c"), InstallStage::Uninstalling);
    r.modules.releaseUninstalls();
    r.modules.releaseUninstalls();
    SPIN(5);
    CHECK_EQ(r.progress.stage("c"), InstallStage::Queued);
    CHECK(settlesThenGoes(r, "b"));
    CHECK_EQ(r.progress.stage("c"), InstallStage::Queued);
}

// The install waiting behind C's removal is cancelled meanwhile: once the
// removal ends nothing comes back. It came back as Queued with no request
// behind it, for good.
TEST(an_install_cancelled_while_its_package_is_removed_leaves_no_row) {
    Run r;
    r.installer.setClearDelay(kSettleMs);
    r.basecamp.hold = true;
    r.modules.holdDownloads = true;
    r.modules.holdUninstalls = true;
    r.modules.serve("a", "1.0.0", "ha");
    r.modules.addInstalled("b", "1.0.0", "hb");
    r.modules.addInstalled("c", "1.0.0", "hc");
    r.installer.install("a", "1.0.0", kRepo);
    r.installer.uninstall({"b"});
    r.installer.install("c", "2.0.0", kRepo);
    r.basecamp.answerNext(approve(planOf({release("a", "1.0.0", "ha")})));
    r.basecamp.answerNext(approve({{"names", QStringList{"b", "c"}}}));
    r.modules.releaseDownloads();
    SPIN(5);
    CHECK_EQ(r.progress.stage("c"), InstallStage::Uninstalling);
    r.basecamp.answerNext(refuse("cancelled"));
    CHECK(r.outcome() == Installer::Outcome::Cancelled);
    r.modules.releaseUninstalls();
    r.modules.releaseUninstalls();
    SPIN(5);
    CHECK(settlesThenGoes(r, "c"));
}

// An install asked for while its package's removal waits: Queued once that
// removal ends. It was never shown.
TEST(an_install_asked_for_during_a_removal_shows_once_it_ends) {
    Run r;
    r.basecamp.hold = true;
    r.modules.holdDownloads = true;
    r.modules.holdUninstalls = true;
    r.modules.serve("a", "1.0.0", "ha");
    r.modules.addInstalled("b", "1.0.0", "hb");
    r.installer.install("a", "1.0.0", kRepo);
    r.installer.uninstall({"b"});
    r.basecamp.answerNext(approve(planOf({release("a", "1.0.0", "ha")})));
    r.basecamp.answerNext(approve({{"names", QStringList{"b"}}}));
    CHECK_EQ(r.progress.stage("b"), InstallStage::UninstallQueued);
    r.installer.install("b", "2.0.0", kRepo);
    CHECK_EQ(r.progress.stage("b"), InstallStage::UninstallQueued);
    r.modules.releaseDownloads();
    SPIN(5);
    CHECK_EQ(r.progress.stage("b"), InstallStage::Uninstalling);
    r.modules.releaseUninstalls();
    SPIN(5);
    CHECK_EQ(r.progress.stage("b"), InstallStage::Queued);
    CHECK_EQ(r.progress.targetVersion("b"), QStringLiteral("2.0.0"));
}

// A queued install of c cancelled after a running plan brought c too: the
// plan's row for c stays. It was cleared, and c dropped out of the plan.
TEST(cancelling_a_queued_install_leaves_a_running_plans_row) {
    Run r;
    r.basecamp.hold = true;
    r.modules.holdDownloads = true;
    r.modules.serve("x", "1.0.0", "hx");
    r.modules.serve("c", "1.0.0", "hc");
    r.installer.install("x", "1.0.0", kRepo);
    r.installer.install("c", "1.0.0", kRepo);
    CHECK(r.progress.isWaiting("c"));
    r.basecamp.answerNext(approve(planOf({release("c", "1.0.0", "hc"), release("x", "1.0.0", "hx")})));
    CHECK(!r.progress.isWaiting("c"));
    r.basecamp.answerNext(refuse("cancelled"));
    CHECK(r.outcome() == Installer::Outcome::Cancelled);
    CHECK(r.progress.has("c"));
    CHECK(r.progress.planStage("x") != InstallStage::None);
    r.modules.releaseDownloads();
    SPIN(10);
    CHECK_EQ(r.installs(), (QStringList{"install c", "install x"}));
}

// An install asked for while an uninstall of it waits its turn: the row keeps
// saying the uninstall is queued. It said Queued, as if installing.
TEST(an_install_doesnt_take_over_a_waiting_uninstalls_row) {
    Run r;
    r.basecamp.hold = true;
    r.modules.holdDownloads = true;
    r.modules.serve("a", "1.0.0", "ha");
    r.installer.install("a", "1.0.0", kRepo);
    r.installer.uninstall({"b"});
    r.basecamp.answerNext(approve(planOf({release("a", "1.0.0", "ha")})));
    r.basecamp.answerNext(approve({{"ticket", "t1"}}));
    CHECK_EQ(r.progress.stage("b"), InstallStage::UninstallQueued);
    r.installer.install("b", "1.0.0", kRepo);
    CHECK_EQ(r.progress.stage("b"), InstallStage::UninstallQueued);
}

// At its turn Basecamp asks again, as what it planned on changed, and the
// person cancels: nothing goes.
TEST(an_uninstall_ticket_basecamp_then_declines_removes_nothing) {
    Run r;
    r.basecamp.hold = true;
    r.modules.addInstalled("app", "1.0.0", "hp");
    r.installer.uninstall({"app"});
    r.basecamp.answerNext(approve({{"ticket", "t1"}}));
    CHECK_EQ(r.basecamp.asked.size(), 2);
    CHECK_EQ(r.progress.stage("app"), InstallStage::UninstallQueued);
    r.basecamp.answerNext(refuse("cancelled"));
    SPIN(5);
    CHECK(r.installs().isEmpty());
    CHECK(r.outcome() == Installer::Outcome::Cancelled);
    CHECK(!r.progress.has("app"));
    CHECK(!r.installer.isBusy());
}

// A go-ahead answered with another ticket is no go-ahead.
TEST(an_uninstall_ticket_answered_with_another_ticket_removes_nothing) {
    Run r;
    r.basecamp.hold = true;
    r.modules.addInstalled("app", "1.0.0", "hp");
    r.installer.uninstall({"app"});
    r.basecamp.answerNext(approve({{"ticket", "t1"}}));
    r.basecamp.answerNext(approve({{"ticket", "t2"}}));
    SPIN(5);
    CHECK(r.installs().isEmpty());
    CHECK(r.outcome() == Installer::Outcome::Failed);
    CHECK(r.error().contains("did not say to go ahead"));
    CHECK(!r.progress.has("app"));
}

TEST(asking_twice_asks_once) {
    Run r;
    r.basecamp.hold = true;
    r.installer.install("a", "1.0.0", kRepo);
    r.installer.install("a", "1.0.0", kRepo);
    CHECK_EQ(r.basecamp.asked.size(), 1);
    CHECK(r.installer.waiting().isEmpty());
}

// Another version, source or pick is not a double click.
TEST(asking_for_something_else_is_another_request) {
    Run r;
    r.basecamp.hold = true;
    r.installer.install("a", "1.0.0", kRepo);
    r.installer.install("a", "2.0.0", kRepo);
    r.installer.install("a", "2.0.0", "https://other.example");
    r.installer.install("a", "2.0.0", "https://other.example", {{"optional", QVariantMap{{"x", true}}}});
    r.installer.install("a", "2.0.0", "https://other.example", {{"optional", QVariantMap{{"x", true}}}});
    CHECK_EQ(r.installer.waiting(), (QStringList{"a", "a", "a"}));
}

// ── A local file ─────────────────────────────────────────────────────────

TEST(a_local_file_is_installed_from_a_private_copy_as_approved) {
    Run r;
    const QString picked = r.modules.writeFile("picked.lgx", "tool|1.0.0|t|did:jwk:me");
    QString stagedAsked;
    r.basecamp.decide = [&](const QString&, const QVariantMap& params) {
        stagedAsked = params.value("localPath").toString();
        return approve({{"file", QVariantMap{{"rootHash", "t"}, {"signer", "did:jwk:me"},
                                             {"sha256", sha256Of(stagedAsked)}}}});
    };
    r.installer.installFile(picked);
    CHECK(!stagedAsked.isEmpty());
    CHECK(stagedAsked != picked);
    CHECK_EQ(r.basecamp.asked.value(0).params.value("name").toString(), QStringLiteral("tool"));
    CHECK_EQ(r.installs(), QStringList{"install tool"});
    CHECK_EQ(r.modules.installedPaths.value(0), stagedAsked);
    CHECK(r.outcome() == Installer::Outcome::Done);
    CHECK(!QFile::exists(stagedAsked));
}

// An install that never confirmed may still read the staged copy.
TEST(a_local_file_whose_install_never_confirmed_keeps_its_copy) {
    Run r;
    r.modules.installCallError = "package_manager did not reply within 300 s";
    r.modules.readFailsAfterInstall = 100;
    const QString picked = r.modules.writeFile("picked.lgx", "tool|1.0.0|t|");
    r.basecamp.decide = [](const QString&, const QVariantMap& params) {
        const QString staged = params.value("localPath").toString();
        return approve({{"file", QVariantMap{{"rootHash", "t"}, {"signer", ""}, {"sha256", sha256Of(staged)}}}});
    };
    r.installer.installFile(picked);
    SPIN(60);
    CHECK(r.outcome() == Installer::Outcome::Failed);
    CHECK(QFile::exists(r.modules.installedPaths.value(0)));
}

// A file that can't be read is reported by the name it was picked by, not
// its private copy's: Basecamp's Install Failed notice named a UUID.
TEST(a_local_file_that_cant_be_read_is_reported_by_its_own_name) {
    Run r;
    r.installer.installFile(r.modules.writeFile("broken-0.1.0.lgx", "not a package"));
    CHECK(r.outcome() == Installer::Outcome::Failed);
    CHECK_EQ(std::get<0>(r.finished.last()), QStringLiteral("broken-0.1.0.lgx"));
    CHECK(r.basecamp.asked.isEmpty());
}

TEST(a_local_file_that_changed_after_approval_installs_nothing) {
    Run r;
    const QString picked = r.modules.writeFile("picked.lgx", "tool|1.0.0|t|");
    r.basecamp.decide = [&](const QString&, const QVariantMap&) {
        return approve({{"file", QVariantMap{{"rootHash", "t"}, {"signer", ""}, {"sha256", "not-this-file"}}}});
    };
    r.installer.installFile(picked);
    CHECK(r.installs().isEmpty());
    CHECK(r.error().contains("The file changed after you approved it"));
}

TEST(a_local_file_approved_without_its_digest_installs_nothing) {
    Run r;
    const QString picked = r.modules.writeFile("picked.lgx", "tool|1.0.0|t|");
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve({{"file", QVariantMap{{"rootHash", "t"}, {"signer", ""}}}});
    };
    r.installer.installFile(picked);
    CHECK(r.installs().isEmpty());
    CHECK(r.error().contains("The file changed after you approved it"));
}

TEST(a_local_file_approved_as_a_catalog_release_installs_nothing) {
    Run r;
    const QString picked = r.modules.writeFile("picked.lgx", "tool|1.0.0|t|");
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve(planOf({release("tool", "1.0.0", "t")}));
    };
    r.installer.installFile(picked);
    CHECK(r.modules.calls.filter("download ").isEmpty());
    CHECK(r.installs().isEmpty());
    CHECK(r.outcome() == Installer::Outcome::Failed);
}

TEST(a_local_file_for_an_installed_package_asks_for_an_upgrade) {
    Run r;
    r.modules.addInstalled("tool", "1.0.0", "t1");
    const QString picked = r.modules.writeFile("picked.lgx", "tool|0.9.0|t0|");
    r.basecamp.decide = [](const QString&, const QVariantMap&) { return refuse("cancelled"); };
    r.installer.installFile(picked);
    CHECK_EQ(r.basecamp.asked.value(0).intent, QString::fromLatin1(Consent::kConfirmUpgrade));
    CHECK_EQ(r.basecamp.asked.value(0).params.value("mode").toInt(), 1);
}

TEST(only_a_readable_lgx_is_offered) {
    Run r;
    r.installer.installFile(r.modules.writeFile("notes.txt", "x"));
    CHECK(r.basecamp.asked.isEmpty());
    CHECK(r.error().contains("not a .lgx package"));
    SPIN(5);
    r.installer.installFile(r.modules.writeFile("broken.lgx", "x"));
    CHECK(r.basecamp.asked.isEmpty());
    CHECK(r.outcome() == Installer::Outcome::Failed);
}

// ── Uninstalling ─────────────────────────────────────────────────────────

TEST(uninstalling_asks_first_and_reports_each_package) {
    Run r;
    r.modules.addInstalled("a", "1.0.0", "ha");
    r.modules.addInstalled("b", "1.0.0", "hb");
    r.modules.uninstallFails << "b";
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve({{"names", QStringList{"a", "b"}}});
    };
    r.installer.uninstall({"a", "b"});
    CHECK_EQ(r.basecamp.asked.value(0).intent, QString::fromLatin1(Consent::kConfirmUninstall));
    CHECK_EQ(r.basecamp.asked.value(0).params.value("names").toStringList(), (QStringList{"a", "b"}));
    CHECK(r.basecamp.asked.value(0).params.value("waits").toBool());
    CHECK_EQ(r.installs(), (QStringList{"uninstall a", "uninstall b"}));
    CHECK_EQ(r.finished.size(), 2);
    CHECK(std::get<1>(r.finished.value(0)) == Installer::Outcome::Done);
    CHECK(std::get<1>(r.finished.value(1)) == Installer::Outcome::Failed);
    CHECK_EQ(std::get<2>(r.finished.value(1)), QStringLiteral("busy"));
}

// One that runs at once says Uninstalling while it removes, and nothing
// once it ends, failed or not.
TEST(an_uninstall_says_uninstalling_while_it_removes) {
    Run r;
    r.modules.addInstalled("app", "1.0.0", "hp");
    r.modules.uninstallFails << "app";
    QStringList seen;
    QObject::connect(&r.progress, &InstallProgress::stageChanged, &r.progress, [&](const QString& name) {
        seen << name + ":" + stageName(r.progress.stage(name));
    });
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve({{"names", QStringList{"app"}}});
    };
    r.installer.uninstall({"app"});
    CHECK_EQ(seen, (QStringList{"app:uninstalling", "app:"}));
    CHECK(!r.progress.has("app"));
    CHECK(r.outcome() == Installer::Outcome::Failed);
}

// A package removed says Uninstalling for as long as one installed says
// Installed: until the installed packages were read again, its row showed it
// installed, Uninstall and all. One that failed shows as it is at once.
TEST(a_removed_package_says_so_for_the_clear_delay) {
    Run r;
    r.installer.setClearDelay(kSettleMs);
    r.modules.addInstalled("app", "1.0.0", "ha");
    r.modules.addInstalled("dep", "1.0.0", "hd");
    r.modules.uninstallFails << "dep";
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve({{"names", QStringList{"app", "dep"}}});
    };
    r.installer.uninstall({"app"});
    CHECK_EQ(r.finished.size(), 2);
    CHECK(!r.progress.has("dep"));
    CHECK(settlesThenGoes(r, "app"));
}

// Nothing waits for it: the request behind the uninstall goes ahead at once,
// and Basecamp hears the change ended.
TEST(the_request_after_an_uninstall_goes_at_once) {
    Run r;
    r.installer.setClearDelay(kSettleMs);
    r.basecamp.hold = true;
    r.modules.holdUninstalls = true;
    r.modules.addInstalled("app", "1.0.0", "ha");
    r.modules.serve("b", "1.0.0", "hb");
    r.installer.uninstall({"app"});
    r.basecamp.answerNext(approve({{"names", QStringList{"app"}}, {"change", "change-app"}}));
    r.installer.install("b", "1.0.0", kRepo);
    r.basecamp.answerNext(approve(planOf({release("b", "1.0.0", "hb")})));
    r.modules.releaseUninstalls();
    SPIN(5);
    CHECK(r.changesEnded.contains("change-app"));
    CHECK_EQ(r.installs(), (QStringList{"uninstall app", "install b"}));
    CHECK_EQ(r.progress.stage("app"), InstallStage::Uninstalling);
}

// An install of the package asked for just after its removal shows at once,
// and the removal's clear leaves it.
TEST(an_install_just_after_a_removal_shows_and_stays) {
    Run r;
    r.installer.setClearDelay(kSettleMs);
    r.modules.holdDownloads = true;
    r.modules.addInstalled("app", "1.0.0", "ha");
    r.modules.serve("app", "1.0.0", "ha");
    r.basecamp.decide = [](const QString& intent, const QVariantMap&) {
        return intent == QLatin1String(Consent::kConfirmUninstall)
            ? approve({{"names", QStringList{"app"}}})
            : approve(planOf({release("app", "1.0.0", "ha")}));
    };
    r.installer.uninstall({"app"});
    CHECK_EQ(r.progress.stage("app"), InstallStage::Uninstalling);
    r.installer.install("app", "1.0.0", kRepo);
    SPIN(5);
    CHECK(r.progress.isInFlight("app"));
    SPIN(kSettleMs + 50);
    CHECK(r.progress.isInFlight("app"));
}

// Basecamp's answer names what goes: an app and what only it needed.
TEST(an_uninstall_removes_what_basecamp_approved) {
    Run r;
    r.modules.addInstalled("app", "1.0.0", "ha");
    r.modules.addInstalled("dep", "1.0.0", "hd");
    r.basecamp.decide = [](const QString&, const QVariantMap&) {
        return approve({{"names", QStringList{"app", "dep"}}});
    };
    r.installer.uninstall({"app"});
    CHECK_EQ(r.basecamp.asked.value(0).params.value("names").toStringList(), QStringList{"app"});
    CHECK_EQ(r.installs(), (QStringList{"uninstall app", "uninstall dep"}));
    CHECK_EQ(r.finished.size(), 2);
}

// An approval that doesn't name what goes removes nothing.
TEST(an_uninstall_approved_without_names_removes_nothing) {
    for (const QVariantMap& data : {QVariantMap{}, QVariantMap{{"names", QStringList{}}},
                                    QVariantMap{{"names", QStringList{"app", ""}}}}) {
        Run r;
        r.modules.addInstalled("app", "1.0.0", "ha");
        r.basecamp.decide = [data](const QString&, const QVariantMap&) { return approve(data); };
        r.installer.uninstall({"app"});
        CHECK(r.installs().isEmpty());
        CHECK(r.outcome() == Installer::Outcome::Failed);
        CHECK(r.error().contains("did not say what to remove"));
    }
}

TEST(a_cancelled_uninstall_removes_nothing) {
    Run r;
    r.modules.addInstalled("a", "1.0.0", "ha");
    r.basecamp.decide = [](const QString&, const QVariantMap&) { return refuse("cancelled"); };
    r.installer.uninstall({"a"});
    CHECK(r.installs().isEmpty());
    CHECK(r.outcome() == Installer::Outcome::Cancelled);
}

// ── Progress ─────────────────────────────────────────────────────────────

// The catalog's sizes, so a tile's total is right before a byte moves.
TEST(a_plans_total_comes_from_the_catalog) {
    Run r;
    PackageModel packages;
    QVariantMap dep = fixtures::catalogRow(kRepo, "dep", "1.0.0", "d");
    QVariantMap app = fixtures::catalogRow(kRepo, "app", "2.0.0", "a");
    for (QVariantMap* row : {&dep, &app}) {
        QVariantList versions = row->value("versions").toList();
        QVariantMap v = versions.first().toMap();
        v.insert("size", row == &dep ? 3000 : 1000);
        versions[0] = v;
        row->insert("versions", versions);
    }
    packages.setCatalog({dep, app});
    r.installer.setPackages(&packages);
    r.basecamp.hold = true;
    r.installer.install("app", "2.0.0", kRepo);
    r.modules.serve("dep", "1.0.0", "d");
    r.modules.serve("app", "2.0.0", "a");
    // The download answers synchronously in the fake, so watch the plan
    // being registered instead.
    quint64 total = 0;
    QObject::connect(&r.progress, &InstallProgress::planStageChanged, &r.progress,
                     [&](const QString& name) { if (name == "app" && !total) total = r.progress.planDownloadTotal("app"); });
    r.basecamp.answerNext(approve(planOf({release("dep", "1.0.0", "d"), release("app", "2.0.0", "a")})));
    CHECK_EQ(total, quint64(4000));
}

CHECK_MAIN()
