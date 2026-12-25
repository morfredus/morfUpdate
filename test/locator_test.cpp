// URL de sante : port configure, port reattribue annonce par le heartbeat, port vole.
#include "morfupdate/UpdateEngine.h"

#include <QCoreApplication>
#include <QHostInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUdpSocket>
#include <cstdio>

#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    // Faux service : /status dit toujours "morfSensor".
    QTcpServer server;
    CHECK(server.listen(QHostAddress::LocalHost, 0));
    QObject::connect(&server, &QTcpServer::newConnection, [&]() {
        QTcpSocket* s = server.nextPendingConnection();
        QObject::connect(s, &QTcpSocket::readyRead, s, [s]() {
            const QByteArray body = "{\"app\":\"morfSensor\"}";
            s->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: "
                     + QByteArray::number(body.size()) + "\r\n\r\n" + body);
            s->disconnectFromHost();
        });
    });
    const quint16 udp = 45999;
    const QString url = QStringLiteral("http://127.0.0.1:%1/healthz").arg(server.serverPort());

    morfupdate::AgentTarget target;
    target.project = QStringLiteral("morfSensor");
    target.healthUrl = url;
    CHECK(morfupdate::serviceHealthUrl(target, 300, udp) == url);

    // Un autre programme occupe le port et personne ne s'annonce : rien a interroger.
    target.project = QStringLiteral("morfNotify");
    CHECK(morfupdate::serviceHealthUrl(target, 300, udp).isEmpty());

    // Le service s'annonce sur son nouveau port ; l'homonyme d'une autre machine est ignore.
    QUdpSocket sender;
    QTimer::singleShot(200, [&]() {
        const auto send = [&](const QString& host, int port) {
            sender.writeDatagram(QJsonDocument(QJsonObject{{"app", "morfNotify"},
                {"host", host}, {"status_port", port}}).toJson(QJsonDocument::Compact),
                QHostAddress::LocalHost, udp);
        };
        send(QStringLiteral("elsewhere"), 9001);
        send(QHostInfo::localHostName(), 9002);
    });
    CHECK(morfupdate::serviceHealthUrl(target, 3000, udp)
          == QStringLiteral("http://127.0.0.1:9002/healthz"));
    std::printf("locator: OK\n");
    return 0;
}
