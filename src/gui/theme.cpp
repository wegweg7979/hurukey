#include "theme.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QRegularExpression>
#include <QTextStream>

#include <algorithm>

namespace {

const QRegularExpression &colorLine()
{
    static const QRegularExpression re(
        QStringLiteral(R"re(^\s*([A-Za-z_][A-Za-z0-9_]*)\s*=\s*"([^"]*)"\s*$)re"));
    return re;
}

QString valueFor(const QHash<QString, QString> &colors, const QString &key,
                 const QString &fallback)
{
    const QString value = colors.value(key);
    return value.isEmpty() ? fallback : value;
}

}  // namespace

Theme::Theme(const QString &currentDirectory, QObject *parent, const QString &hyprctl)
    : QObject(parent),
      m_currentDirectory(currentDirectory),
      m_hyprctl(hyprctl.isEmpty() ? QStringLiteral("hyprctl") : hyprctl)
{
    if (m_currentDirectory.isEmpty()) {
        m_currentDirectory = qEnvironmentVariable("HURUKEY_THEME_DIR");
        if (m_currentDirectory.isEmpty())
            /* Legacy name from the hurusat copy this class came from. */
            m_currentDirectory = qEnvironmentVariable("HURUSAT_THEME_DIR");
        if (m_currentDirectory.isEmpty())
            m_currentDirectory = QDir::homePath() +
                                 QStringLiteral("/.local/state/omarchy/current/theme");
    }

    m_debounce.setSingleShot(true);
    m_debounce.setInterval(120);
    connect(&m_debounce, &QTimer::timeout, this, &Theme::reload);
    /* The other half of live theming: actually react to watcher events.
     * (Previously paths were armed but nothing was connected, so a theme
     * switch while the window was open never took effect.) reload()
     * re-arms the watcher, hence the debounce absorbing the burst of
     * file+directory signals a theme swap produces. */
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this,
            [this](const QString &) { m_debounce.start(); });
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this,
            [this](const QString &) { m_debounce.start(); });

    // Rounding can change at runtime (a theme may set it) and lives behind
    // `hyprctl`, so poll rather than watch a file.
    m_roundingPoll.setInterval(5000);
    connect(&m_roundingPoll, &QTimer::timeout, this, &Theme::refreshRounding);
    m_roundingPoll.start();

    m_pixelFontFamily = pixelFamily(m_fontFamily);

    reload();
    refreshRounding();
}

Theme::~Theme() = default;

QHash<QString, QString> Theme::readColors(const QString &path)
{
    QHash<QString, QString> colors;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return colors;
    QTextStream stream(&file);
    while (!stream.atEnd()) {
        const auto match = colorLine().match(stream.readLine());
        if (match.hasMatch())
            colors.insert(match.captured(1), match.captured(2));
    }
    return colors;
}

QString Theme::pixelFamily(const QString &fallback)
{
    // HuruPixel ships in the image, but this app can also be installed on a
    // machine without it, so ask the font database instead of naming it blindly.
    // A headless run has no GUI application and QFontDatabase would only warn.
    if (!qobject_cast<QGuiApplication *>(QCoreApplication::instance()))
        return fallback;
    const QStringList families = QFontDatabase::families();
    for (const QString &family : families) {
        if (family.compare(QStringLiteral("HuruPixel"), Qt::CaseInsensitive) == 0)
            return family;
    }
    return fallback;
}

void Theme::rearmWatcher()
{
    if (!m_watcher.files().isEmpty())
        m_watcher.removePaths(m_watcher.files());
    if (!m_watcher.directories().isEmpty())
        m_watcher.removePaths(m_watcher.directories());

    if (!m_watcher.directories().contains(m_currentDirectory)
        && QFileInfo(m_currentDirectory).isDir())
        m_watcher.addPath(m_currentDirectory);

    const QString colors = m_currentDirectory + QStringLiteral("/colors.toml");
    if (QFileInfo::exists(colors))
        m_watcher.addPath(colors);
}

void Theme::reload()
{
    const QHash<QString, QString> colors =
        readColors(m_currentDirectory + QStringLiteral("/colors.toml"));

    m_accent = valueFor(colors, QStringLiteral("accent"), m_accent);
    m_background = valueFor(colors, QStringLiteral("background"), m_background);
    m_darkBackground = valueFor(colors, QStringLiteral("dark_background"), m_darkBackground);
    m_darkerBackground = valueFor(colors, QStringLiteral("darker_background"), m_darkerBackground);
    m_lighterBackground = valueFor(colors, QStringLiteral("lighter_background"), m_lighterBackground);
    m_foreground = valueFor(colors, QStringLiteral("foreground"), m_foreground);
    m_brightForeground = valueFor(colors, QStringLiteral("bright_foreground"), m_brightForeground);
    m_muted = valueFor(colors, QStringLiteral("muted"), m_muted);
    m_red = valueFor(colors, QStringLiteral("red"), m_red);
    m_yellow = valueFor(colors, QStringLiteral("yellow"), m_yellow);
    m_green = valueFor(colors, QStringLiteral("green"), m_green);

    // Omarchy records the theme by name beside the directory it links to.
    const QString themeName =
        QFileInfo(m_currentDirectory).dir().absoluteFilePath(QStringLiteral("theme.name"));
    QFile nameFile(themeName);
    if (nameFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        const QString name = QString::fromUtf8(nameFile.readAll()).trimmed();
        if (!name.isEmpty())
            m_name = name;
    }

    // The shell's own font is what the bar is drawn in; a monospace fallback is
    // the honest default when the setting is missing.
    QString shellToml = qEnvironmentVariable("HURUKEY_SHELL_TOML");
    if (shellToml.isEmpty())
        shellToml = qEnvironmentVariable("FLEXEQ_SHELL_TOML"); /* legacy name */
    if (shellToml.isEmpty())
        shellToml = QDir::homePath() + QStringLiteral("/.config/omarchy/shell.toml");
    QFile toml(shellToml);
    if (toml.open(QIODevice::ReadOnly | QIODevice::Text)) {
        static const QRegularExpression fontRe(
            QStringLiteral(R"re(^\s*font\s*=\s*"([^"]+)")re"),
            QRegularExpression::MultilineOption);
        const auto match = fontRe.match(QString::fromUtf8(toml.readAll()));
        if (match.hasMatch())
            m_fontFamily = match.captured(1);
    }

    rearmWatcher();
    emit changed();
}

void Theme::refreshRounding()
{
    /* Async: this runs on a 5 s GUI-thread timer, and a synchronous
     * waitForFinished here froze the window whenever hyprctl was slow. */
    if (m_roundProc) return;
    QProcess *proc = new QProcess(this);
    m_roundProc = proc;
    connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this, proc](int, QProcess::ExitStatus status) {
                if (m_roundProc == proc) m_roundProc = nullptr;
                const QString out = QString::fromUtf8(proc->readAllStandardOutput());
                proc->deleteLater();
                if (status != QProcess::NormalExit)
                    return;
                static const QRegularExpression intRe(
                    QStringLiteral(R"re("int"\s*:\s*(-?\d+))re"));
                const auto match = intRe.match(out);
                if (!match.hasMatch())
                    return;
                const int radius = std::max(0, match.captured(1).toInt());
                if (radius == m_radius)
                    return;
                m_radius = radius;
                emit changed();
            });
    proc->start(m_hyprctl, {QStringLiteral("-j"), QStringLiteral("getoption"),
                            QStringLiteral("decoration:rounding")});
}
