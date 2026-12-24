#pragma once

#include <QHash>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantList>

#include "hurukey_shared.h"

class MidiInput;

// One parameter as a QObject so QML can bind to its value individually.
// (Returning a fresh QVariantList of maps from groups() on every edit made
// the QML Repeater destroy and recreate every delegate on each knob tick,
// which breaks an in-progress drag and churns the whole panel.)
class ParamControl : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString key READ key CONSTANT)
    Q_PROPERTY(QString label READ label CONSTANT)
    Q_PROPERTY(QString kind READ kind CONSTANT)
    Q_PROPERTY(double min READ min CONSTANT)
    Q_PROPERTY(double max READ max CONSTANT)
    Q_PROPERTY(int decimals READ decimals CONSTANT)
    Q_PROPERTY(QString unit READ unit CONSTANT)
    Q_PROPERTY(bool log READ logScale CONSTANT)
    Q_PROPERTY(QStringList choices READ choices CONSTANT)
    Q_PROPERTY(double value READ value WRITE setValue NOTIFY valueChanged)
    Q_PROPERTY(double def READ def CONSTANT)

public:
    ParamControl(int idx, QString key, QString label, QString kind, double min, double max,
                 int decimals, QString unit, bool logScale, QStringList choices,
                 double def, double value, QObject *parent = nullptr);
    int index() const { return m_idx; }
    const QString &key() const { return m_key; }
    const QString &label() const { return m_label; }
    const QString &kind() const { return m_kind; }
    double min() const { return m_min; }
    double max() const { return m_max; }
    int decimals() const { return m_decimals; }
    const QString &unit() const { return m_unit; }
    bool logScale() const { return m_log; }
    const QStringList &choices() const { return m_choices; }
    double value() const { return m_value; }
    double def() const { return m_def; }
    void setValue(double v);

signals:
    void valueChanged();

private:
    int m_idx;
    QString m_key, m_label, m_kind, m_unit;
    double m_min, m_max, m_def, m_value;
    int m_decimals;
    bool m_log;
    QStringList m_choices;
};

// SynthModel — the window's view of the hurukey shared file: parameters,
// MIDI event ring, meters, and the chain button (rack-aware).
class SynthModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList groups READ groups CONSTANT)
    Q_PROPERTY(bool chainOn READ chainOn NOTIFY chainChanged)
    Q_PROPERTY(bool chainBusy READ chainBusy NOTIFY chainChanged)
    Q_PROPERTY(bool chainBypassed READ chainBypassed NOTIFY chainChanged)
    Q_PROPERTY(QStringList inputLabels READ inputLabels NOTIFY devicesChanged)
    Q_PROPERTY(QStringList outputLabels READ outputLabels NOTIFY devicesChanged)
    Q_PROPERTY(QString input READ input NOTIFY devicesChanged)
    Q_PROPERTY(QString output READ output NOTIFY devicesChanged)
    Q_PROPERTY(QString inputRaw READ inputRaw NOTIFY devicesChanged)
    Q_PROPERTY(int inputIndex READ inputIndex NOTIFY devicesChanged)
    Q_PROPERTY(int outputIndex READ outputIndex NOTIFY devicesChanged)
    Q_PROPERTY(bool racked READ racked NOTIFY chainChanged)
    Q_PROPERTY(int rackSlot READ rackSlot NOTIFY chainChanged)
    Q_PROPERTY(bool engineRunning READ engineRunning NOTIFY meterChanged)
    Q_PROPERTY(double levelIn READ levelIn NOTIFY meterChanged)
    Q_PROPERTY(double levelOut READ levelOut NOTIFY meterChanged)
    Q_PROPERTY(double limiterDb READ limiterDb NOTIFY meterChanged)
    Q_PROPERTY(int voices READ voices NOTIFY meterChanged)
    Q_PROPERTY(double lfoValue READ lfoValue NOTIFY meterChanged)
    Q_PROPERTY(QString midiStatus READ midiStatus NOTIFY midiChanged)
    Q_PROPERTY(QStringList midiPorts READ midiPorts NOTIFY midiChanged)
    Q_PROPERTY(QString status READ status WRITE setStatus NOTIFY statusChanged)
    Q_PROPERTY(QString sharedPath READ sharedPath CONSTANT)
    Q_PROPERTY(QString presetPath READ presetPath CONSTANT)
    Q_PROPERTY(QVariantList inSpectrum READ inSpectrum NOTIFY meterChanged)
    Q_PROPERTY(QVariantList outSpectrum READ outSpectrum NOTIFY meterChanged)
    Q_PROPERTY(int octave READ octave WRITE setOctave NOTIFY octaveChanged)
    Q_PROPERTY(QStringList arpPresets READ arpPresets CONSTANT)
    Q_PROPERTY(QString arpPresetName READ arpPresetName NOTIFY arpPresetChanged)
    Q_PROPERTY(int arpNote READ arpNote NOTIFY meterChanged)
    Q_PROPERTY(int arpHeld READ arpHeld NOTIFY meterChanged)
    Q_PROPERTY(bool arpOn READ arpOn NOTIFY arpStateChanged)
    // Tests / headless callers can turn off the ALSA listener.
    Q_PROPERTY(bool midiEnabled READ midiEnabled WRITE setMidiEnabled NOTIFY midiChanged)

public:
    explicit SynthModel(QObject *parent = nullptr);
    ~SynthModel() override;

    QVariantList groups() const;
    bool chainOn() const { return m_chainOn; }
    bool chainBusy() const { return m_chainBusy; }
    bool chainBypassed() const { return m_chainBypassed; }
    QStringList inputLabels() const { return m_inputLabels; }
    QStringList outputLabels() const { return m_outputLabels; }
    QString input() const
    {
        const int i = m_inputRaws.indexOf(m_inputRaw);
        return i >= 0 ? m_inputLabels.value(i) : m_inputRaw;
    }
    QString output() const
    {
        const int i = m_outputRaws.indexOf(m_outputRaw);
        if (i >= 0) return m_outputLabels.at(i);
        return m_outputRaw.isEmpty() ? QStringLiteral("(unset)") : m_outputRaw;
    }
    QString inputRaw() const { return m_inputRaw; }
    // Indices for the ComboBoxes. Binding currentIndex on a label is both
    // ambiguous (two devices can share a description) and stale after the
    // widget moves itself; the index is derived from the raw name instead.
    int inputIndex() const { return qMax(0, m_inputRaws.indexOf(m_inputRaw)); }
    int outputIndex() const { return qMax(0, m_outputRaws.indexOf(m_outputRaw)); }
    bool racked() const { return m_racked; }
    int rackSlot() const { return m_rackSlot; }
    bool engineRunning() const { return m_engineRunning; }
    double levelIn() const { return m_levelIn; }
    double levelOut() const { return m_levelOut; }
    double limiterDb() const { return m_limiterDb; }
    int voices() const { return m_voices; }
    double lfoValue() const { return m_lfo; }
    QString midiStatus() const;
    QStringList midiPorts() const;
    QString status() const { return m_status; }
    void setStatus(const QString &s);
    QString sharedPath() const { return m_sharedPath; }
    QString presetPath() const { return m_presetPath; }
    QVariantList inSpectrum() const { return m_inSpec; }
    QVariantList outSpectrum() const { return m_outSpec; }
    /* Read one meter snapshot from the shared file now (for --status, which
     * prints before the event loop / poll timer ever runs). */
    void pollNow() { poll(); }
    /* Write the current parameters to the preset file immediately. */
    void savePreset();
    int octave() const { return m_octave; }
    void setOctave(int o);
    QStringList arpPresets() const { return m_arpPresetNames; }
    QString arpPresetName() const { return m_arpPresetName; }
    int arpNote() const { return m_arpNote; }
    int arpHeld() const { return m_arpHeld; }
    bool arpOn() const { return m_p.v[HUK_P_ARP_ON] > 0.5f; }
    bool midiEnabled() const { return m_midiEnabled; }
    void setMidiEnabled(bool on);

    Q_INVOKABLE void setParam(const QString &key, double value);
    Q_INVOKABLE double param(const QString &key) const;
    Q_INVOKABLE void resetParams();
    Q_INVOKABLE void noteOn(int note, int velocity = 100);
    Q_INVOKABLE void noteOff(int note);
    Q_INVOKABLE void allNotesOff();
    Q_INVOKABLE void toggleChain();
    Q_INVOKABLE void toggleChainBypass();
    Q_INVOKABLE void setInputIndex(int index);
    Q_INVOKABLE void setOutputIndex(int index);
    Q_INVOKABLE void refreshDevices();
    Q_INVOKABLE void refreshChain();
    Q_INVOKABLE QString noteName(int note) const;
    /* Apply a built-in arpeggiator preset by index (arpPresets order);
     * switches the arp on and leaves the patch parameters untouched. */
    Q_INVOKABLE void applyArpPreset(int idx);

    // Used by MidiInput and tests.
    bool pushEvent(const HukEvent &e);
    HukParams rawParams() const { return m_p; }
    bool sharedOpen() const { return m_sh != nullptr; }

signals:
    void chainChanged();
    void devicesChanged();
    void chainReady(); /* an async refreshChain query has completed */
    void meterChanged();
    void midiChanged();
    void statusChanged();
    void octaveChanged();
    void arpPresetChanged();
    void arpStateChanged();
    void noteActivity(int note, bool on);

private slots:
    void poll();

private:
    void writeShared();
    void refreshArpPresetName();
    void connectMidi();
    void startChainQuery(const QString &prog, const QStringList &args);
    void runCtlAction(const QString &action, const QStringList &args, const QString &busyText);
    void startDeviceFetch(bool sources);
    void parseDevices(bool sources, const QString &out);

    HurukeyShared *m_sh = nullptr;
    QString m_sharedPath;
    QString m_presetPath;
    QHash<QString, ParamControl *> m_controls;
    QVariantList m_groupsCache;
    QTimer m_presetSave;
    HukParams m_p;
    QVariantList m_inSpec, m_outSpec;
    QProcess *m_chainProc = nullptr;
    int m_chainStage = 0; /* 1 = hururack --slot-of, 2 = ctl status */
    MidiInput *m_midi = nullptr;
    bool m_midiEnabled = true;

    QTimer m_poll;
    QTimer m_chainPoll;
    bool m_chainOn = false;
    bool m_chainBusy = false;
    bool m_racked = false;
    int m_rackSlot = -1; /* hururack slot index while racked, -1 standalone */
    QProcess *m_ctlProc = nullptr;
    bool m_chainBypassed = false;
    QStringList m_inputRaws{QStringLiteral("system")};
    QStringList m_inputLabels{QStringLiteral("System audio (virtual sink)")};
    QStringList m_outputRaws;
    QStringList m_outputLabels;
    QString m_inputRaw = QStringLiteral("system");
    QString m_outputRaw;
    QProcess *m_devProc = nullptr;

    bool m_engineRunning = false;
    double m_levelIn = -120.0, m_levelOut = -120.0, m_limiterDb = 0.0, m_lfo = 0.0;
    int m_voices = 0;
    unsigned long long m_frames = 0;

    QString m_status;
    int m_octave = 4;
    QStringList m_arpPresetNames;
    QString m_arpPresetName;
    int m_arpNote = -1;
    int m_arpHeld = 0;
};
