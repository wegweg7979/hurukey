#pragma once

#include <QObject>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantList>

#include "hurukey_shared.h"

class MidiInput;

// SynthModel — the window's view of the hurukey shared file: parameters,
// MIDI event ring, meters, and the chain button (rack-aware).
class SynthModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList groups READ groups NOTIFY paramsChanged)
    Q_PROPERTY(bool chainOn READ chainOn NOTIFY chainChanged)
    Q_PROPERTY(bool chainBusy READ chainBusy NOTIFY chainChanged)
    Q_PROPERTY(bool racked READ racked NOTIFY chainChanged)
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
    Q_PROPERTY(int octave READ octave WRITE setOctave NOTIFY octaveChanged)
    // Tests / headless callers can turn off the ALSA listener.
    Q_PROPERTY(bool midiEnabled READ midiEnabled WRITE setMidiEnabled NOTIFY midiChanged)

public:
    explicit SynthModel(QObject *parent = nullptr);
    ~SynthModel() override;

    QVariantList groups() const;
    bool chainOn() const { return m_chainOn; }
    bool chainBusy() const { return m_chainBusy; }
    bool racked() const { return m_racked; }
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
    int octave() const { return m_octave; }
    void setOctave(int o);
    bool midiEnabled() const { return m_midiEnabled; }
    void setMidiEnabled(bool on);

    Q_INVOKABLE void setParam(const QString &key, double value);
    Q_INVOKABLE double param(const QString &key) const;
    Q_INVOKABLE void resetParams();
    Q_INVOKABLE void noteOn(int note, int velocity = 100);
    Q_INVOKABLE void noteOff(int note);
    Q_INVOKABLE void allNotesOff();
    Q_INVOKABLE void toggleChain();
    Q_INVOKABLE void refreshChain();
    Q_INVOKABLE QString noteName(int note) const;

    // Used by MidiInput and tests.
    bool pushEvent(const HukEvent &e);
    HukParams rawParams() const { return m_p; }
    bool sharedOpen() const { return m_sh != nullptr; }

signals:
    void paramsChanged();
    void chainChanged();
    void meterChanged();
    void midiChanged();
    void statusChanged();
    void octaveChanged();
    void noteActivity(int note, bool on);

private slots:
    void poll();

private:
    void writeShared();
    void connectMidi();

    HurukeyShared *m_sh = nullptr;
    QString m_sharedPath;
    HukParams m_p;
    MidiInput *m_midi = nullptr;
    bool m_midiEnabled = true;

    QTimer m_poll;
    QTimer m_chainPoll;
    bool m_chainOn = false;
    bool m_chainBusy = false;
    bool m_racked = false;
    QProcess *m_ctlProc = nullptr;

    bool m_engineRunning = false;
    double m_levelIn = -120.0, m_levelOut = -120.0, m_limiterDb = 0.0, m_lfo = 0.0;
    int m_voices = 0;
    unsigned long long m_frames = 0;

    QString m_status;
    int m_octave = 4;
};
