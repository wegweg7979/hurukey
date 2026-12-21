// hurukey-gui — the synth window.
//
//   hurukey-gui                 the window (raises the running one)
//   hurukey-gui --shot FILE     render the window offscreen to FILE and exit
//   hurukey-gui --status        one line of state
//   hurukey-gui --no-midi       do not open the ALSA sequencer
#include <QCoreApplication>
#include <QEventLoop>
#include <QGuiApplication>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickWindow>
#include <QStandardPaths>
#include <QTextStream>
#include <QTimer>

#include <unistd.h>

#include "synthmodel.h"
#include "theme.h"

namespace {

struct Options {
    QString shotPath;
    bool status = false;
    bool noMidi = false;
    bool help = false;
    bool version = false;
    bool unknown = false;
};

Options parseOptions(int argc, char *argv[])
{
    Options o;
    for (int i = 1; i < argc; ++i) {
        const QString a = QString::fromLocal8Bit(argv[i]);
        if (a == QLatin1String("--shot") && i + 1 < argc) o.shotPath = QString::fromLocal8Bit(argv[++i]);
        else if (a == QLatin1String("--status")) o.status = true;
        else if (a == QLatin1String("--no-midi")) o.noMidi = true;
        else if (a == QLatin1String("--help") || a == QLatin1String("-h")) o.help = true;
        else if (a == QLatin1String("--version")) o.version = true;
        else o.unknown = true;
    }
    return o;
}

void printUsage()
{
    QTextStream out(stdout);
    out << "Usage: hurukey-gui [options]\n\n"
           "  (no options)        the window\n"
           "  --status            one line of state\n"
           "  --shot FILE         render the window offscreen to FILE and exit\n"
           "  --no-midi           do not open the ALSA sequencer\n"
           "  --help, --version\n";
    out.flush();
}

QString instanceSocketPath()
{
    const QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (runtime.isEmpty()) return {};
    return runtime + QStringLiteral("/hurukey-gui-%1.sock").arg(QString::number(::getuid()));
}

void connectRaiseHandler(QLocalServer &server, QGuiApplication &app)
{
    QObject::connect(&server, &QLocalServer::newConnection, &app, [&server, &app]() {
        while (QLocalSocket *socket = server.nextPendingConnection()) {
            QObject::connect(socket, &QLocalSocket::disconnected, socket, &QLocalSocket::deleteLater);
            QObject::connect(socket, &QLocalSocket::readyRead, socket, [&app, socket]() {
                socket->readAll();
                socket->disconnectFromServer();
                for (QObject *root : app.topLevelWindows()) {
                    if (auto *w = qobject_cast<QQuickWindow *>(root)) {
                        w->show(); w->raise(); w->requestActivate();
                    }
                }
            });
        }
    });
}

bool raiseRunningInstance(const QString &path)
{
    QLocalSocket socket;
    socket.connectToServer(path);
    if (!socket.waitForConnected(300)) return false;
    socket.write("raise\n");
    socket.flush();
    socket.waitForBytesWritten(300);
    socket.disconnectFromServer();
    return true;
}

}  // namespace

int main(int argc, char *argv[])
{
    const Options options = parseOptions(argc, argv);
    if (options.help || options.unknown) {
        QCoreApplication app(argc, argv);
        if (options.unknown) QTextStream(stderr) << "hurukey-gui: unknown argument\n";
        QTextStream(stderr).flush();
        printUsage();
        return options.unknown ? 2 : 0;
    }
    if (options.version) {
        QCoreApplication app(argc, argv);
        QTextStream(stdout) << "hurukey-gui " << HURUKEY_GUI_VERSION << '\n';
        return 0;
    }
    if (options.noMidi) qputenv("HURUKEY_NO_MIDI", "1");
    if (options.status) {
        QCoreApplication app(argc, argv);
        SynthModel synth;
        /* No exec() in this mode: poll once for real meters, start MIDI
         * synchronously (its normal start is deferred to the event loop),
         * and spin a bounded nested loop until the async chain query lands
         * so the printed line reflects actual state instead of defaults. */
        synth.pollNow();
        if (synth.midiEnabled()) synth.setMidiEnabled(true);
        {
            QEventLoop loop;
            QObject::connect(&synth, &SynthModel::chainReady, &loop, &QEventLoop::quit);
            QTimer::singleShot(4000, &loop, &QEventLoop::quit);
            loop.exec();
        }
        synth.pollNow();
        QTextStream out(stdout);
        out << "synth · voices " << synth.voices()
            << " · chain " << (synth.chainOn() ? "on" : "off")
            << " · " << synth.midiStatus()
            << " · shared " << synth.sharedPath() << '\n';
        out.flush();
        return 0;
    }

    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName(QStringLiteral("hurukey-gui"));
    QGuiApplication::setApplicationVersion(QStringLiteral(HURUKEY_GUI_VERSION));
    app.setDesktopFileName(QStringLiteral("hurukey-gui"));

    const QString socketPath = instanceSocketPath();
    QLocalServer server;
    if (options.shotPath.isEmpty() && !socketPath.isEmpty()) {
        if (server.listen(socketPath)) {
            connectRaiseHandler(server, app);
        } else if (raiseRunningInstance(socketPath)) {
            return 0;
        } else {
            /* Stale socket from a crashed instance: reclaim it and make
             * sure the raise handler is installed on this path too. */
            QLocalServer::removeServer(socketPath);
            if (server.listen(socketPath)) connectRaiseHandler(server, app);
        }
    }

    Theme theme;
    SynthModel synth;

    QQmlApplicationEngine engine;
    QObject::connect(&engine, &QQmlApplicationEngine::warnings, &app,
                     [](const QList<QQmlError> &warnings) {
                         for (const QQmlError &w : warnings)
                             QTextStream(stderr) << "qml: " << w.toString() << '\n';
                     });
    engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
    engine.rootContext()->setContextProperty(QStringLiteral("synth"), &synth);
    engine.loadFromModule("HuruKey", "Main");
    if (engine.rootObjects().isEmpty()) {
        QTextStream(stderr) << "error: the window failed to load (see the QML errors above)\n";
        return 1;
    }

    if (!options.shotPath.isEmpty()) {
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
        window->setVisible(true);
        QTimer::singleShot(1400, &app, [window, shot = options.shotPath]() {
            const bool saved = window->grabWindow().save(shot);
            QTextStream(stderr) << (saved ? "saved " : "could not save ") << shot << '\n';
            QGuiApplication::quit();
        });
    }
    return app.exec();
}
