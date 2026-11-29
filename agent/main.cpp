#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QStandardPaths>
#include <QTextStream>
#include <QThread>

#include "CloneUpdater.h"
#include "morfupdate/AgentConfig.h"
#include "morfupdate/LocalApiServer.h"
#include "morfupdate/OperationStore.h"
#include "morfupdate/UpdateEngine.h"

namespace {

QString defaultConfigPath() {
#ifdef Q_OS_WIN
    return QDir(qEnvironmentVariable("ProgramData")).filePath(
        QStringLiteral("morfsystem/morfupdate/morfupdate.json"));
#else
    return QStringLiteral("/etc/morfsystem/morfupdate/morfupdate.json");
#endif
}

QString stateDirectory() {
#ifdef Q_OS_WIN
    return QDir(qEnvironmentVariable("ProgramData")).filePath(
        QStringLiteral("morfsystem/morfupdate/state"));
#else
    const QString fromSystemd = qEnvironmentVariable("STATE_DIRECTORY").split(':').value(0);
    if (!fromSystemd.isEmpty())
        return fromSystemd;
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
        .filePath(QStringLiteral("morfupdate"));
#endif
}

void errorLine(const QString& value) {
    QTextStream stream(stderr);
    stream << value << '\n';
    stream.flush();
}

} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("morfUpdate"));
    QCoreApplication::setApplicationVersion(QStringLiteral(MORFUPDATE_VERSION));

    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addVersionOption();
    QCommandLineOption configOption({"c", "config"}, QStringLiteral("Agent configuration file."),
                                    QStringLiteral("path"));
    parser.addOption(configOption);
    parser.process(app);

    morfupdate::AgentConfig config;
    QString error;
    const QString configPath = parser.value(configOption).isEmpty()
        ? defaultConfigPath() : parser.value(configOption);
    if (!morfupdate::AgentConfig::load(configPath, &config, &error)) {
        errorLine(QStringLiteral("morfUpdate configuration refused: ") + error);
        return 2;
    }
    // Outils a clone git (morfTools, morfPackages) : declares a part dans
    // "clone_targets". On les inscrit aussi comme cibles (sans service ni health) pour
    // que l'API les accepte avec la meme liste blanche ; l'aiguillage ci-dessous les
    // envoie a CloneUpdater au lieu du moteur de paquets.
    QHash<QString, morfupdate::CloneTarget> cloneTargets;
    if (!morfupdate::CloneUpdater::load(configPath, &cloneTargets, &error)) {
        errorLine(QStringLiteral("morfUpdate configuration refused: ") + error);
        return 2;
    }
    for (const morfupdate::CloneTarget& clone : std::as_const(cloneTargets)) {
        if (config.targets.contains(clone.project)) {
            errorLine(QStringLiteral("morfUpdate configuration refused: %1 is both a service "
                                     "target and a clone target").arg(clone.project));
            return 2;
        }
        morfupdate::AgentTarget stub;
        stub.project = clone.project;
        stub.repository = clone.repository;
        stub.appDir = clone.cloneDir;
        stub.serviceManager = QStringLiteral("git-clone");
        config.targets.insert(stub.project, stub);
    }
    morfupdate::OperationStore operations(stateDirectory());
    if (!operations.load(&error)) {
        errorLine(QStringLiteral("morfUpdate operation journal refused: ") + error);
        return 4;
    }
    // Reprise d'une eventuelle auto-mise a jour : ce processus EST le successeur.
    // Il tranche d'apres sa propre version compilee (cible -> succes, version de
    // depart -> rollback restaure), sans jamais presumer que l'install a reussi.
    // Fait avant de servir l'API : aucune nouvelle operation ne peut demarrer
    // tant que le verdict n'est pas rendu.
    const int reconciled = operations.reconcileSelfUpdates(QStringLiteral(MORFUPDATE_VERSION), &error);
    if (reconciled < 0) {
        errorLine(QStringLiteral("morfUpdate could not reconcile a self-update: ") + error);
        return 4;
    }
    if (reconciled > 0)
        QTextStream(stdout) << "morfUpdate reconciled " << reconciled
                            << " self-update operation(s) at startup\n";
    morfupdate::LocalApiServer api(config, &operations);
    if (!api.start(&error)) {
        errorLine(QStringLiteral("morfUpdate API refused: ") + error);
        return 5;
    }
    // L'installation (dpkg, attente du redemarrage, sondes de sante) est longue et
    // bloquante. Si le moteur tournait sur le thread principal, elle gelerait le
    // serveur HTTP : /healthz et le suivi GET /api/v1/updates/<id> deviendraient
    // muets pendant toute la mise a jour, exactement au moment ou un superviseur
    // veut lire la progression. On deporte donc le moteur sur un thread worker.
    // Les connexions restent Qt::QueuedConnection : le signal est emis sur le
    // thread HTTP, le slot s'execute sur le worker (affinite du moteur). Le journal
    // partage (OperationStore) est protege par mutex, seul point de contact.
    morfupdate::UpdateEngine engine(config, &operations, stateDirectory());
    QThread worker;
    engine.moveToThread(&worker);
    worker.start();
    morfupdate::CloneUpdater cloneUpdater(cloneTargets, &operations);
    cloneUpdater.moveToThread(&worker);
    // Aiguillage : meme file, meme thread (une seule operation a la fois), deux
    // executeurs. Le contexte `engine` fait executer la lambda sur le worker.
    QObject::connect(&api, &morfupdate::LocalApiServer::operationQueued, &engine,
                     [&engine, &cloneUpdater, &operations](const QString& id) {
                         const auto op = operations.find(id);
                         if (op && cloneUpdater.handles(op->project)) cloneUpdater.run(id);
                         else engine.run(id);
                     }, Qt::QueuedConnection);
    QObject::connect(&api, &morfupdate::LocalApiServer::restartQueued,
                     &engine, &morfupdate::UpdateEngine::restart, Qt::QueuedConnection);
    QTextStream(stdout) << "morfUpdate agent listening on 127.0.0.1:" << api.port() << '\n';
    const int code = app.exec();
    // Arret propre : on stoppe la boucle du worker et on l'attend avant que
    // `engine` et `worker` ne soient detruits en fin de portee.
    worker.quit();
    worker.wait();
    return code;
}
