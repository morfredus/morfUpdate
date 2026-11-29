/*
 * morfUpdate - tests de la mise a jour d'un outil par clone git (CloneUpdater)
 * Copyright (C) 2026 morfredus
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * Banc reel : un depot nu local fait office d'origine (son chemin finit par
 * <owner>/<repo>.git, comme une URL GitHub), un depot de travail y publie des
 * tags, un clone reçoit les mises a jour. Necessite git dans le PATH.
 */

#include "CloneUpdater.h"
#include "morfupdate/OperationStore.h"
#include "morfupdate/UpdateOperation.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>

#include <cstdio>

namespace {

int g_failures = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                                        \
        }                                                                        \
    } while (0)

using namespace morfupdate;

bool git(const QString& dir, const QStringList& args) {
    QProcess p;
    p.setProgram(QStringLiteral("git"));
    p.setArguments(QStringList{QStringLiteral("-C"), dir,
                               QStringLiteral("-c"), QStringLiteral("user.name=test"),
                               QStringLiteral("-c"), QStringLiteral("user.email=t@example.invalid"),
                               QStringLiteral("-c"), QStringLiteral("commit.gpgsign=false")}
                   + args);
    p.start();
    const bool ok = p.waitForFinished(60000) && p.exitCode() == 0;
    if (!ok)
        std::fprintf(stderr, "git %s failed: %s\n", qPrintable(args.join(' ')),
                     qPrintable(QString::fromUtf8(p.readAllStandardError())));
    return ok;
}

void writeVersion(const QString& dir, const QString& version) {
    QFile f(QDir(dir).filePath(QStringLiteral("VERSION")));
    CHECK(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write(version.toUtf8() + "\n");
}

// Publie une version depuis le depot de travail : commit, tag vX, push du tout.
void publish(const QString& work, const QString& version) {
    writeVersion(work, version);
    CHECK(git(work, {QStringLiteral("add"), QStringLiteral("-A")}));
    CHECK(git(work, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("v") + version}));
    CHECK(git(work, {QStringLiteral("tag"), QStringLiteral("v") + version}));
    CHECK(git(work, {QStringLiteral("push"), QStringLiteral("origin"), QStringLiteral("HEAD"),
                     QStringLiteral("--tags")}));
}

// Lance une operation de mise a jour et renvoie son etat final.
UpdateOperation runUpdate(OperationStore& store, CloneUpdater& updater, const QString& version,
                          bool allowDowngrade = false) {
    QString error;
    const UpdateOperation op = store.create(QStringLiteral("morfTools"), QString(), version,
                                            QStringLiteral("test"), false, &error, allowDowngrade);
    CHECK(!op.id.isEmpty());
    updater.run(op.id);
    const UpdateOperation done = *store.find(op.id);
    // Cause visible dans le journal ctest (--output-on-failure) : sans elle, un echec sur
    // un autre git (MSYS2 en CI) ne montrerait que les assertions, jamais le motif du refus.
    std::fprintf(stderr, "update to %s: state=%d detail=%s\n", qPrintable(version),
                 static_cast<int>(done.state), qPrintable(done.detail));
    return done;
}

QString readVersion(const QString& dir) {
    QFile f(QDir(dir).filePath(QStringLiteral("VERSION")));
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readLine()).trimmed() : QString();
}

} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir tmp;
    CHECK(tmp.isValid());
    const QString base = tmp.path();
    const QString origin = base + QStringLiteral("/morfredus/morfTools.git");
    const QString work = base + QStringLiteral("/work");
    const QString clone = base + QStringLiteral("/clone");
    QDir().mkpath(origin);
    QDir().mkpath(work);
    CHECK(git(origin, {QStringLiteral("init"), QStringLiteral("--bare"), QStringLiteral("-b"),
                       QStringLiteral("main")}));
    CHECK(git(work, {QStringLiteral("init"), QStringLiteral("-b"), QStringLiteral("main")}));
    CHECK(git(work, {QStringLiteral("remote"), QStringLiteral("add"), QStringLiteral("origin"),
                     origin}));
    publish(work, QStringLiteral("1.0.0"));
    CHECK(git(base, {QStringLiteral("clone"), origin, clone}));

    QHash<QString, CloneTarget> targets;
    targets.insert(QStringLiteral("morfTools"),
                   {QStringLiteral("morfTools"), QStringLiteral("morfredus/morfTools"), clone});
    OperationStore store(base + QStringLiteral("/state"));
    CloneUpdater updater(targets, &store);

    // 1. Mise a jour nominale : fast-forward, VERSION = 1.1.0, etat Succeeded.
    publish(work, QStringLiteral("1.1.0"));
    UpdateOperation op = runUpdate(store, updater, QStringLiteral("1.1.0"));
    CHECK(op.state == UpdateState::Succeeded);
    CHECK(readVersion(clone) == QStringLiteral("1.1.0"));

    // 2. Reinstallation / downgrade refuses sans allow_downgrade.
    op = runUpdate(store, updater, QStringLiteral("1.0.0"));
    CHECK(op.state == UpdateState::Failed);
    CHECK(op.detail.contains(QStringLiteral("downgrade refused")));
    CHECK(readVersion(clone) == QStringLiteral("1.1.0"));

    // 3. Tag absent de l'origine : echec franc, clone intact.
    op = runUpdate(store, updater, QStringLiteral("9.9.9"));
    CHECK(op.state == UpdateState::Failed);
    CHECK(op.detail.contains(QStringLiteral("not found")));

    // 4. Arbre modifie a la main : refus, rien n'est ecrase.
    publish(work, QStringLiteral("1.2.0"));
    writeVersion(clone, QStringLiteral("1.1.0-local"));
    op = runUpdate(store, updater, QStringLiteral("1.2.0"));
    CHECK(op.state == UpdateState::Failed);
    CHECK(op.detail.contains(QStringLiteral("local changes")));
    CHECK(readVersion(clone) == QStringLiteral("1.1.0-local"));
    CHECK(git(clone, {QStringLiteral("checkout"), QStringLiteral("--"), QStringLiteral("VERSION")}));

    // 5. Clone divergent (commit local non publie) : pas de fusion.
    writeVersion(clone, QStringLiteral("1.1.0"));
    QFile extra(clone + QStringLiteral("/LOCAL.txt"));
    CHECK(extra.open(QIODevice::WriteOnly));
    extra.write("local");
    extra.close();
    CHECK(git(clone, {QStringLiteral("add"), QStringLiteral("-A")}));
    CHECK(git(clone, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("local")}));
    op = runUpdate(store, updater, QStringLiteral("1.2.0"));
    CHECK(op.state == UpdateState::Failed);
    CHECK(op.detail.contains(QStringLiteral("fast-forwarded")));
    CHECK(readVersion(clone) == QStringLiteral("1.1.0"));
    // Retour sur l'historique publie pour la suite.
    CHECK(git(clone, {QStringLiteral("reset"), QStringLiteral("--hard"), QStringLiteral("v1.1.0")}));

    // 6. Origine qui n'est pas le depot declare.
    QHash<QString, CloneTarget> wrong;
    wrong.insert(QStringLiteral("morfTools"),
                 {QStringLiteral("morfTools"), QStringLiteral("morfredus/autreDepot"), clone});
    CloneUpdater wrongUpdater(wrong, &store);
    op = runUpdate(store, wrongUpdater, QStringLiteral("1.2.0"));
    CHECK(op.state == UpdateState::Failed);
    CHECK(op.detail.contains(QStringLiteral("origin of the clone")));

    // 7. Apres ces refus, la mise a jour nominale suivante passe toujours.
    op = runUpdate(store, updater, QStringLiteral("1.2.0"));
    CHECK(op.state == UpdateState::Succeeded);
    CHECK(readVersion(clone) == QStringLiteral("1.2.0"));

    if (g_failures == 0)
        std::printf("clone_test: OK\n");
    return g_failures == 0 ? 0 : 1;
}
