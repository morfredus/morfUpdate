/*
 * morfUpdate - mise a jour d'un outil par fast-forward de son clone git
 * Copyright (C) 2026 morfredus
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "CloneUpdater.h"

#include "morfupdate/OperationStore.h"
#include "morfupdate/UpdateOperation.h"
#include "morfupdate/Version.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>

#include <optional>

namespace morfupdate {
namespace {

// Resultat d'une commande git : sortie standard nettoyee, ou message d'erreur.
struct GitResult {
    bool ok = false;
    QString out;
    QString err;
};

// Git ne doit JAMAIS attendre un humain : l'agent n'a pas de terminal. Sans ces
// variables, un depot en SSH dont la cle n'est pas chargee, ou un mot de passe
// HTTPS demande, figerait le thread des mises a jour. L'echec est franc a la place.
GitResult git(const QString& dir, const QStringList& args, int timeoutMs = 120000) {
    QProcess process;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    env.insert(QStringLiteral("GIT_SSH_COMMAND"),
               QStringLiteral("ssh -o BatchMode=yes -o ConnectTimeout=15"));
    process.setProcessEnvironment(env);
    process.setProgram(QStringLiteral("git"));
    process.setArguments(QStringList{QStringLiteral("-C"), dir} + args);
    process.start();
    GitResult result;
    if (!process.waitForStarted(10000)) {
        result.err = QStringLiteral("git cannot be started");
        return result;
    }
    if (!process.waitForFinished(timeoutMs)) {
        process.kill();
        process.waitForFinished(5000);
        result.err = QStringLiteral("git %1 timed out").arg(args.value(0));
        return result;
    }
    result.out = QString::fromUtf8(process.readAllStandardOutput()).trimmed();
    result.err = QString::fromUtf8(process.readAllStandardError()).trimmed();
    result.ok = process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
    if (!result.ok && result.err.isEmpty())
        result.err = QStringLiteral("git %1 failed").arg(args.value(0));
    return result;
}

QString expandHome(const QString& path) {
    if (path == QLatin1String("~"))
        return QDir::homePath();
    if (path.startsWith(QLatin1String("~/")))
        return QDir(QDir::homePath()).filePath(path.mid(2));
    return path;
}

QString readVersionFile(const QString& dir) {
    QFile file(QDir(dir).filePath(QStringLiteral("VERSION")));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(file.readLine()).trimmed();
}

// L'origine du clone doit designer le depot declare (owner/repo), en SSH comme en
// HTTPS, avec ou sans ".git" : sans ce controle, un clone qui pointerait ailleurs
// serait avance vers un tag qui n'est pas celui de la release du projet.
bool originMatches(const QString& url, const QString& repository) {
    QString normalized = url.trimmed();
    if (normalized.endsWith(QLatin1String(".git")))
        normalized.chop(4);
    return normalized.endsWith(QLatin1Char('/') + repository)
        || normalized.endsWith(QLatin1Char(':') + repository);
}

} // namespace

CloneUpdater::CloneUpdater(QHash<QString, CloneTarget> targets, OperationStore* operations,
                           QObject* parent)
    : QObject(parent), m_targets(std::move(targets)), m_operations(operations) {}

bool CloneUpdater::load(const QString& configPath, QHash<QString, CloneTarget>* targets,
                        QString* error) {
    QFile file(configPath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = file.errorString();
        return false;
    }
    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    QHash<QString, CloneTarget> parsed;
    for (const QJsonValue& value : root.value(QStringLiteral("clone_targets")).toArray()) {
        const QJsonObject obj = value.toObject();
        CloneTarget target{obj.value(QStringLiteral("project")).toString(),
                           obj.value(QStringLiteral("repository")).toString(),
                           expandHome(obj.value(QStringLiteral("clone_dir")).toString())};
        if (target.project.isEmpty() || target.repository.isEmpty() || target.cloneDir.isEmpty()
            || parsed.contains(target.project)) {
            if (error) *error = QStringLiteral("clone target declarations are invalid");
            return false;
        }
        parsed.insert(target.project, target);
    }
    *targets = std::move(parsed);
    return true;
}

bool CloneUpdater::fail(const QString& operationId, const QString& detail) {
    QString ignored;
    return m_operations->transition(operationId, UpdateState::Failed, detail, &ignored);
}

void CloneUpdater::run(const QString& operationId) {
    const std::optional<UpdateOperation> found = m_operations->find(operationId);
    if (!found || found->state != UpdateState::Queued)
        return;
    const UpdateOperation operation = *found;
    const auto it = m_targets.constFind(operation.project);
    if (it == m_targets.constEnd()) {
        fail(operationId, QStringLiteral("project is not configured"));
        return;
    }
    const CloneTarget target = *it;
    const QString dir = target.cloneDir;
    const QString tag = QStringLiteral("v") + operation.toVersion;
    QString error;

    if (!m_operations->transition(operationId, UpdateState::Downloading,
                                  QStringLiteral("fetching tags from origin"), &error))
        return;
    if (!QFile::exists(QDir(dir).filePath(QStringLiteral(".git")))) {
        fail(operationId, QStringLiteral("the declared directory is not a git clone"));
        return;
    }
    const GitResult origin = git(dir, {QStringLiteral("remote"), QStringLiteral("get-url"),
                                       QStringLiteral("origin")});
    if (!origin.ok || !originMatches(origin.out, target.repository)) {
        fail(operationId, QStringLiteral("origin of the clone is not %1").arg(target.repository));
        return;
    }
    const GitResult fetched = git(dir, {QStringLiteral("fetch"), QStringLiteral("--tags"),
                                        QStringLiteral("--prune"), QStringLiteral("origin")});
    if (!fetched.ok) {
        fail(operationId, QStringLiteral("git fetch failed: ") + fetched.err);
        return;
    }

    if (!m_operations->transition(operationId, UpdateState::Verifying,
                                  QStringLiteral("checking tag, working tree and version"), &error))
        return;
    // Version installee = fichier VERSION du clone (meme source que la colonne
    // « version locale » de morfMonitor). Illisible : on ne bloque pas a l'aveugle.
    const QString installed = readVersionFile(dir);
    if (!operation.allowDowngrade && isNotNewer(installed, operation.toVersion)) {
        fail(operationId, QStringLiteral("downgrade refused: installed %1, requested %2 "
                                         "(set allow_downgrade to override)")
                              .arg(installed, operation.toVersion));
        return;
    }
    // Un arbre modifie a la main ne doit jamais etre ecrase ni melange a une release.
    const GitResult status = git(dir, {QStringLiteral("status"), QStringLiteral("--porcelain")});
    if (!status.ok || !status.out.isEmpty()) {
        fail(operationId, status.ok
                              ? QStringLiteral("working tree has local changes; refusing to update")
                              : QStringLiteral("git status failed: ") + status.err);
        return;
    }
    const QString tagRef = QStringLiteral("refs/tags/") + tag;
    // rev-list -n 1 plutot que "rev-parse tag^{commit}" : meme resultat (commit pointe,
    // tag annote ou leger) sans accolades ni accent circonflexe, que le git de MSYS2
    // (runner Windows) ne recevait pas intacts. Le motif git est conserve dans le message.
    const GitResult tagCommit = git(dir, {QStringLiteral("rev-list"), QStringLiteral("-n"),
                                          QStringLiteral("1"), tagRef});
    if (!tagCommit.ok || tagCommit.out.size() != 40) {
        fail(operationId, QStringLiteral("tag %1 not found on origin (%2)")
                              .arg(tag, tagCommit.ok ? tagCommit.out : tagCommit.err));
        return;
    }
    const GitResult head = git(dir, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    if (!head.ok) {
        fail(operationId, QStringLiteral("git rev-parse failed: ") + head.err);
        return;
    }
    // Fast-forward seulement : un clone divergent (commits locaux non publies)
    // est signale, jamais fusionne ni reecrit.
    if (!operation.allowDowngrade
        && !git(dir, {QStringLiteral("merge-base"), QStringLiteral("--is-ancestor"),
                      QStringLiteral("HEAD"), tagRef}).ok) {
        fail(operationId, QStringLiteral("clone cannot be fast-forwarded to %1 "
                                         "(diverged or ahead of the release)").arg(tag));
        return;
    }

    if (!m_operations->transition(operationId, UpdateState::Installing,
                                  QStringLiteral("fast-forwarding the clone"), &error))
        return;
    const GitResult merged = operation.allowDowngrade
        ? git(dir, {QStringLiteral("reset"), QStringLiteral("--hard"), tagRef})
        : git(dir, {QStringLiteral("merge"), QStringLiteral("--ff-only"), tagRef});
    // Succes constate, pas suppose : le VERSION du clone doit annoncer la version
    // demandee. Sinon retour exact au commit de depart (arbre propre verifie plus
    // haut, donc sans perte).
    const QString now = readVersionFile(dir);
    if (!merged.ok || now != operation.toVersion) {
        const GitResult back = git(dir, {QStringLiteral("reset"), QStringLiteral("--hard"), head.out});
        const QString cause = merged.ok
            ? QStringLiteral("VERSION file announces %1 instead of %2").arg(now, operation.toVersion)
            : QStringLiteral("git merge failed: ") + merged.err;
        fail(operationId, cause + (back.ok ? QStringLiteral("; clone restored")
                                           : QStringLiteral("; clone could NOT be restored: ")
                                                 + back.err));
        return;
    }
    // Pas de service a relancer : on traverse les deux etats du contrat pour que le
    // suivi (morfMonitor) voie la meme progression que pour un service.
    if (!m_operations->transition(operationId, UpdateState::Restarting,
                                  QStringLiteral("no service to restart"), &error)
        || !m_operations->transition(operationId, UpdateState::HealthCheck,
                                     QStringLiteral("checking the installed VERSION"), &error))
        return;
    m_operations->transition(operationId, UpdateState::Succeeded,
                             QStringLiteral("clone fast-forwarded to %1 (%2)")
                                 .arg(tag, tagCommit.out.left(8)),
                             &error);
}

} // namespace morfupdate
