// MidiInput — listens to ALSA sequencer MIDI (keyboards, virtual ports) and
// turns note / bend / CC events into HukEvents on the shared event ring.
//
// No libasound: /dev/snd/seq is driven with the kernel uapi ioctls
// (<sound/asequencer.h>). The client creates a "hurukey in" port, subscribes
// itself to every source port (hardware keyboards, Midi Through, other apps),
// and rescans every couple of seconds so hot-plugged keyboards are picked up.
#pragma once

#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QTimer>
#include <QVector>

#include <sound/asequencer.h>

#include "hurukey_shared.h"

class QSocketNotifier;

class MidiInput : public QObject
{
    Q_OBJECT
public:
    explicit MidiInput(QObject *parent = nullptr);
    ~MidiInput() override;

    // Open /dev/snd/seq, create the port and subscribe. Returns false (and
    // leaves status() saying why) when there is no sequencer.
    bool start();
    void stop();
    bool running() const { return m_fd >= 0; }
    QString status() const { return m_status; }
    QStringList ports() const { return m_ports; }
    int lastNote() const { return m_lastNote; }
    bool lastNoteOn() const { return m_lastOn; }
    int clientId() const { return m_client; }
    int portId() const { return m_port; }

    // Pure conversion, unit-testable: an ALSA sequencer event -> HukEvent.
    static bool eventFromSeq(const snd_seq_event &ev, HukEvent *out);

public slots:
    void rescan();

signals:
    void changed();
    void eventReady(const HukEvent &ev);
    void activity(int note, bool on, int velocity);

private slots:
    void onReadable();

private:
    void closeSeq();
    void setStatus(const QString &s);
    void subscribe(int client, int port);
    bool isSubscribed(int client, int port) const;

    int m_fd = -1;
    bool m_destroying = false; /* suppress stop() emissions during teardown */
    int m_client = 0;
    int m_port = 0;
    QSocketNotifier *m_notifier = nullptr;
    QTimer m_rescan;
    struct Sub { int client; int port; };
    QVector<Sub> m_subs;
    QStringList m_ports;
    QString m_status = QStringLiteral("MIDI: not started");
    int m_lastNote = -1;
    bool m_lastOn = false;
};
