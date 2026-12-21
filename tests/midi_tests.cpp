// Real ALSA sequencer round trip: MidiInput creates a "hurukey in" port,
// auto-subscribes to a source port, and receives notes/bend/CC sent directly
// and via subscriber broadcast. Skips when /dev/snd/seq is unavailable.
#include <QtTest>

#include <cstring>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <vector>

#include <sound/asequencer.h>

#include "midiinput.h"

static int openTestSender(int *clientOut, int *portOut)
{
    int fd = ::open("/dev/snd/seq", O_RDWR | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return -1;
    int cid = 0;
    if (::ioctl(fd, SNDRV_SEQ_IOCTL_CLIENT_ID, &cid) < 0) { ::close(fd); return -1; }
    snd_seq_client_info ci;
    std::memset(&ci, 0, sizeof(ci));
    ci.client = cid;
    ci.type = USER_CLIENT;
    std::strncpy(ci.name, "hurukey-test", sizeof(ci.name) - 1);
    ci.midi_version = SNDRV_SEQ_CLIENT_LEGACY_MIDI;
    if (::ioctl(fd, SNDRV_SEQ_IOCTL_SET_CLIENT_INFO, &ci) < 0) { ::close(fd); return -1; }
    snd_seq_port_info pi;
    std::memset(&pi, 0, sizeof(pi));
    pi.addr.client = (unsigned char)cid;
    pi.addr.port = 0;
    pi.capability = SNDRV_SEQ_PORT_CAP_READ | SNDRV_SEQ_PORT_CAP_SUBS_READ;
    pi.type = SNDRV_SEQ_PORT_TYPE_MIDI_GENERIC | SNDRV_SEQ_PORT_TYPE_APPLICATION;
    pi.midi_channels = 16;
    pi.direction = SNDRV_SEQ_PORT_DIR_OUTPUT;
    std::strncpy(pi.name, "test out", sizeof(pi.name) - 1);
    if (::ioctl(fd, SNDRV_SEQ_IOCTL_CREATE_PORT, &pi) < 0) { ::close(fd); return -1; }
    *clientOut = cid;
    *portOut = pi.addr.port;
    return fd;
}

class MidiTests : public QObject
{
    Q_OBJECT
private slots:
    void sequencerRoundTrip();
};

void MidiTests::sequencerRoundTrip()
{
    qunsetenv("HURUKEY_NO_MIDI");
    int sc = 0, sp = 0;
    int sfd = openTestSender(&sc, &sp);
    if (sfd < 0) QSKIP("no /dev/snd/seq on this machine");

    MidiInput midi;
    if (!midi.start()) {
        ::close(sfd);
        QSKIP(qPrintable(QStringLiteral("sequencer not usable here: ") + midi.status()));
    }
    QVERIFY(midi.running());
    QVERIFY(midi.clientId() > 0);
    QVERIFY(midi.portId() >= 0);

    midi.rescan();
    bool found = false;
    for (const QString &p : midi.ports())
        if (p.contains(QStringLiteral("test out"))) found = true;
    QVERIFY2(found, qPrintable(QStringLiteral("auto-subscribe missed the test port; ports: ") + midi.ports().join(QStringLiteral(" | "))));

    std::vector<HukEvent> got;
    QObject::connect(&midi, &MidiInput::eventReady, [&got](const HukEvent &e) { got.push_back(e); });

    auto send = [&](snd_seq_event_type_t type, unsigned char note, unsigned char vel, int ctrl,
                    int value, bool subscribers, int channel = 0) {
        snd_seq_event ev;
        std::memset(&ev, 0, sizeof(ev));
        ev.type = type;
        ev.queue = SNDRV_SEQ_QUEUE_DIRECT; /* queue 0/unspecified is rejected */
        ev.source.client = (unsigned char)sc;
        ev.source.port = (unsigned char)sp;
        if (subscribers) {
            ev.dest.client = SNDRV_SEQ_ADDRESS_SUBSCRIBERS;
            ev.dest.port = 0;
        } else {
            ev.dest.client = (unsigned char)midi.clientId();
            ev.dest.port = (unsigned char)midi.portId();
        }
        if (type == SNDRV_SEQ_EVENT_NOTEON || type == SNDRV_SEQ_EVENT_NOTEOFF) {
            ev.data.note.channel = (unsigned char)channel;
            ev.data.note.note = note;
            ev.data.note.velocity = vel;
        } else {
            ev.data.control.channel = (unsigned char)channel;
            ev.data.control.param = (unsigned)ctrl;
            ev.data.control.value = value;
        }
        const ssize_t w = ::write(sfd, &ev, sizeof(ev));
        QCOMPARE(w, (ssize_t)sizeof(ev));
    };

    // direct addressing
    send(SNDRV_SEQ_EVENT_NOTEON, 60, 100, 0, 0, false);
    QTRY_COMPARE(got.size(), (size_t)1);
    QCOMPARE(got[0].type, (uint32_t)HUK_EV_NOTE_ON);
    QCOMPARE(got[0].a, 60u);
    QCOMPARE(got[0].b, 100u);

    // through the subscription (dest = subscribers)
    send(SNDRV_SEQ_EVENT_NOTEON, 64, 90, 0, 0, true);
    QTRY_COMPARE(got.size(), (size_t)2);
    QCOMPARE(got[1].type, (uint32_t)HUK_EV_NOTE_ON);
    QCOMPARE(got[1].a, 64u);

    send(SNDRV_SEQ_EVENT_NOTEOFF, 64, 0, 0, 0, true);
    QTRY_COMPARE(got.size(), (size_t)3);
    QCOMPARE(got[2].type, (uint32_t)HUK_EV_NOTE_OFF);

    send(SNDRV_SEQ_EVENT_CONTROLLER, 0, 0, 64, 127, false);
    QTRY_COMPARE(got.size(), (size_t)4);
    QCOMPARE(got[3].type, (uint32_t)HUK_EV_CONTROL);
    QCOMPARE(got[3].a, 64u);
    QCOMPARE(got[3].b, 127u);

    send(SNDRV_SEQ_EVENT_PITCHBEND, 0, 0, 0, -8192, false);
    QTRY_COMPARE(got.size(), (size_t)5);
    QCOMPARE(got[4].type, (uint32_t)HUK_EV_PITCH_BEND);
    QCOMPARE(got[4].a, 0u);

    // the MIDI channel is carried through to the HukEvent
    send(SNDRV_SEQ_EVENT_NOTEON, 65, 90, 0, 0, false, 5);
    QTRY_COMPARE(got.size(), (size_t)6);
    QCOMPARE(got[5].type, (uint32_t)HUK_EV_NOTE_ON);
    QCOMPARE(got[5].a, 65u);
    QCOMPARE(got[5].ch, 5u);

    snd_seq_port_info dpi;
    std::memset(&dpi, 0, sizeof(dpi));
    dpi.addr.client = (unsigned char)sc;
    dpi.addr.port = (unsigned char)sp;
    ::ioctl(sfd, SNDRV_SEQ_IOCTL_DELETE_PORT, &dpi);
    ::close(sfd);
    midi.stop();
}

QTEST_MAIN(MidiTests)
#include "midi_tests.moc"
