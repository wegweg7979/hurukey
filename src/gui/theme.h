#pragma once

#include <QFileSystemWatcher>
#include <QHash>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QTimer>

// Follows the live Omarchy theme: the few colours this window needs plus
// Hyprland's window rounding. Omarchy replaces the theme directory's contents on
// a switch (files rewritten and re-symlinked), so the watcher is re-armed on
// every change instead of trusted to keep firing.
class Theme : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString name READ name NOTIFY changed)
    Q_PROPERTY(QString accent READ accent NOTIFY changed)
    Q_PROPERTY(QString background READ background NOTIFY changed)
    Q_PROPERTY(QString darkBackground READ darkBackground NOTIFY changed)
    Q_PROPERTY(QString darkerBackground READ darkerBackground NOTIFY changed)
    Q_PROPERTY(QString lighterBackground READ lighterBackground NOTIFY changed)
    Q_PROPERTY(QString foreground READ foreground NOTIFY changed)
    Q_PROPERTY(QString brightForeground READ brightForeground NOTIFY changed)
    Q_PROPERTY(QString muted READ muted NOTIFY changed)
    Q_PROPERTY(QString red READ red NOTIFY changed)
    Q_PROPERTY(QString yellow READ yellow NOTIFY changed)
    Q_PROPERTY(QString green READ green NOTIFY changed)
    Q_PROPERTY(QString fontFamily READ fontFamily NOTIFY changed)
    // The image's pixel face for the wordmark; falls back to fontFamily on a
    // machine that does not have it. No NOTIFY: Qt caches its font database per
    // process, so nothing installed at runtime can appear until the next start.
    // CONSTANT, not NOTIFY-less-and-mutable: the value is resolved once in the
    // constructor and a binding on it must not warn.
    Q_PROPERTY(QString pixelFontFamily READ pixelFontFamily CONSTANT)
    Q_PROPERTY(int radius READ radius NOTIFY changed)

public:
    explicit Theme(const QString &currentDirectory = {}, QObject *parent = nullptr,
                   const QString &hyprctl = {});
    ~Theme() override;

    QString name() const { return m_name; }
    QString accent() const { return m_accent; }
    QString background() const { return m_background; }
    QString darkBackground() const { return m_darkBackground; }
    QString darkerBackground() const { return m_darkerBackground; }
    QString lighterBackground() const { return m_lighterBackground; }
    QString foreground() const { return m_foreground; }
    QString brightForeground() const { return m_brightForeground; }
    QString muted() const { return m_muted; }
    QString red() const { return m_red; }
    QString yellow() const { return m_yellow; }
    QString green() const { return m_green; }
    QString fontFamily() const { return m_fontFamily; }
    QString pixelFontFamily() const { return m_pixelFontFamily; }
    int radius() const { return m_radius; }

    // Omarchy's colors.toml is a flat `key = "#rrggbb"` list, so a line parser is
    // enough and keeps TOML out of the build. Static for the headless tests.
    static QHash<QString, QString> readColors(const QString &path);
    static QString pixelFamily(const QString &fallback);

signals:
    void changed();

private:
    void reload();
    void rearmWatcher();
    void refreshRounding();

    QString m_currentDirectory;
    QString m_hyprctl;
    QFileSystemWatcher m_watcher;
    QTimer m_debounce;
    QTimer m_roundingPoll;
    QProcess *m_roundProc = nullptr;

    QString m_name = QStringLiteral("omarchy");
    QString m_accent = QStringLiteral("#7aa2f7");
    QString m_background = QStringLiteral("#1a1b26");
    QString m_darkBackground = QStringLiteral("#13141c");
    QString m_darkerBackground = QStringLiteral("#0e0e14");
    QString m_lighterBackground = QStringLiteral("#24283b");
    QString m_foreground = QStringLiteral("#a9b1d6");
    QString m_brightForeground = QStringLiteral("#c0caf5");
    QString m_muted = QStringLiteral("#414868");
    QString m_red = QStringLiteral("#f7768e");
    QString m_yellow = QStringLiteral("#e0af68");
    QString m_green = QStringLiteral("#9ece6a");
    QString m_fontFamily = QStringLiteral("monospace");
    QString m_pixelFontFamily = QStringLiteral("monospace");
    int m_radius = 0;
};
