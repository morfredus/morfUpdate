/*
 * morfUpdate - mise a jour d'un outil par fast-forward de son clone git
 * Copyright (C) 2026 morfredus
 * SPDX-License-Identifier: GPL-3.0-only
 */

#pragma once

#include <QHash>
#include <QObject>
#include <QString>

namespace morfupdate {

class OperationStore;

// Un outil du parc (morfTools, morfPackages) n'a ni service ni paquet : il vit
// sous la forme d'un clone git sur l'hote. Sa mise a jour est un fast-forward
// vers le tag de la release. Le client HTTP ne fournit JAMAIS de chemin ni de
// depot : tout vient de la configuration locale de l'agent.
struct CloneTarget {
    QString project;     // identifiant envoye par le client (ex. morfTools)
    QString repository;  // owner/repo attendu sur l'origine du clone
    QString cloneDir;    // dossier du clone, "~/" = dossier de l'utilisateur de l'agent
};

class CloneUpdater final : public QObject {
    Q_OBJECT
public:
    CloneUpdater(QHash<QString, CloneTarget> targets, OperationStore* operations,
                 QObject* parent = nullptr);

    // Lit la cle "clone_targets" du fichier de configuration de l'agent. Une
    // declaration invalide (champ manquant, doublon) refuse toute la liste.
    static bool load(const QString& configPath, QHash<QString, CloneTarget>* targets,
                     QString* error);

    bool handles(const QString& project) const { return m_targets.contains(project); }
    const QHash<QString, CloneTarget>& targets() const { return m_targets; }

public slots:
    // Execute une operation deja acceptee (etat Queued) du journal partage.
    void run(const QString& operationId);

private:
    bool fail(const QString& operationId, const QString& detail);

    QHash<QString, CloneTarget> m_targets;
    OperationStore* m_operations;
};

} // namespace morfupdate
