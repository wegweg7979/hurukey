#include "midiinput.h"

#include <QSocketNotifier>

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace {

constexpr int kRescanMs = 2000;

QString clientName(int client)
{
    return QStringLiteral("client %1").arg(client);
}

}  // namespace

MidiInput::MidiInput(QObject *parent) : QObject(parent)
{
    m_rescan.setInterval(kRescanMs);
    connect(&m_rescan, &QTimer::timeout, this, &MidiInput::rescan);
}

MidiInput::~MidiInput()
{
    /* Receivers of eventReady/activity may already be destroyed (e.g. a
     * test's capture lambda outliving this object in declaration order);
     * emitting from stop() here would be use-after-free. Explicit stop()
     * calls from a still-living owner still flush the all-off. */
    m_destroying = true;
    stop();
}

void MidiInput::setStatus(const QString &s)
{
    if (m_status == s) return;
    m_status = s;
    emit changed();
}

bool MidiInput::eventFromSeq(const snd_seq_event &ev, HukEvent *out)
{
    if (!out) return false;
    switch (ev.type) {
    case SNDRV_SEQ_EVENT_NOTEON:
        out->ch = ev.data.note.channel & 0x0f;
        if (ev.data.note.velocity == 0) {
            out->type = HUK_EV_NOTE_OFF;
            out->a = ev.data.note.note;
            out->b = 0;
        } else {
            out->type = HUK_EV_NOTE_ON;
            out->a = ev.data.note.note;
            out->b = ev.data.note.velocity;
        }
        return true;
    case SNDRV_SEQ_EVENT_NOTEOFF:
        out->type = HUK_EV_NOTE_OFF;
        out->a = ev.data.note.note;
        out->b = 0;
        out->ch = ev.data.note.channel & 0x0f;
        return true;
    case SNDRV_SEQ_EVENT_CONTROLLER:
        /* CC120/123 stay HUK_EV_CONTROL: the DSP applies them to this
         * event's channel only (all-sound-off vs all-notes-off differ). */
        out->type = HUK_EV_CONTROL;
        out->a = ev.data.control.param & 0x7f;
        out->b = (uint32_t)(ev.data.control.value & 0x7f);
        out->ch = ev.data.control.channel & 0x0f;
        return true;
    case SNDRV_SEQ_EVENT_PITCHBEND: {
        long v = (long)ev.data.control.value + 8192;
        if (v < 0) v = 0;
        if (v > 16383) v = 16383;
        out->type = HUK_EV_PITCH_BEND;
        out->a = (uint32_t)v;
        out->b = 0;
        out->ch = ev.data.control.channel & 0x0f;
        return true;
    }
    default:
        return false;
    }
}

bool MidiInput::start()
{
    if (m_fd >= 0) return true;
    if (qEnvironmentVariableIsSet("HURUKEY_NO_MIDI")) {
        setStatus(QStringLiteral("MIDI: disabled"));
        return false;
    }
    int fd = ::open("/dev/snd/seq", O_RDWR | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) {
        setStatus(QStringLiteral("MIDI: unavailable (%1)").arg(QString::fromLocal8Bit(strerror(errno))));
        return false;
    }
    int cid = 0;
    if (::ioctl(fd, SNDRV_SEQ_IOCTL_CLIENT_ID, &cid) < 0) {
        ::close(fd);
        setStatus(QStringLiteral("MIDI: sequencer CLIENT_ID failed"));
        return false;
    }
    snd_seq_client_info ci;
    std::memset(&ci, 0, sizeof(ci));
    ci.client = cid;
    ci.type = USER_CLIENT;
    std::strncpy(ci.name, "hurukey", sizeof(ci.name) - 1);
    ci.midi_version = SNDRV_SEQ_CLIENT_LEGACY_MIDI;
    if (::ioctl(fd, SNDRV_SEQ_IOCTL_SET_CLIENT_INFO, &ci) < 0) {
        ::close(fd);
        setStatus(QStringLiteral("MIDI: sequencer SET_CLIENT_INFO failed"));
        return false;
    }
    snd_seq_port_info pi;
    std::memset(&pi, 0, sizeof(pi));
    pi.addr.client = (unsigned char)cid;
    pi.addr.port = 0;
    pi.capability = SNDRV_SEQ_PORT_CAP_WRITE | SNDRV_SEQ_PORT_CAP_SUBS_WRITE;
    pi.type = SNDRV_SEQ_PORT_TYPE_MIDI_GENERIC | SNDRV_SEQ_PORT_TYPE_APPLICATION |
              SNDRV_SEQ_PORT_TYPE_SOFTWARE;
    pi.midi_channels = 16;
    pi.direction = SNDRV_SEQ_PORT_DIR_INPUT;
    std::strncpy(pi.name, "hurukey in", sizeof(pi.name) - 1);
    if (::ioctl(fd, SNDRV_SEQ_IOCTL_CREATE_PORT, &pi) < 0) {
        ::close(fd);
        setStatus(QStringLiteral("MIDI: sequencer CREATE_PORT failed"));
        return false;
    }
    m_fd = fd;
    m_client = cid;
    m_port = pi.addr.port;
    m_subs.clear();
    m_ports.clear();
    m_notifier = new QSocketNotifier(m_fd, QSocketNotifier::Read, this);
    connect(m_notifier, &QSocketNotifier::activated, this, &MidiInput::onReadable);
    m_rescan.start();
    setStatus(QStringLiteral("MIDI: listening on port %1").arg(m_port));
    rescan();
    return true;
}

void MidiInput::stop()
{
    if (m_fd >= 0 && !m_destroying) {
        /* Don't leave notes hanging in the synth (they would drone at the
         * sustain level with nobody able to release them). */
        if (m_lastOn) {
            m_lastOn = false;
            emit activity(m_lastNote, false, 0);
        }
        HukEvent allOff = { HUK_EV_ALL_OFF, 0, 0, 0 };
        emit eventReady(allOff);
    }
    m_rescan.stop();
    if (m_notifier) {
        m_notifier->setEnabled(false);
        m_notifier->deleteLater();
        m_notifier = nullptr;
    }
    closeSeq();
    if (!m_status.startsWith(QLatin1String("MIDI: disabled")))
        setStatus(QStringLiteral("MIDI: stopped"));
}

void MidiInput::closeSeq()
{
    if (m_fd >= 0) {
        snd_seq_port_info pi;
        std::memset(&pi, 0, sizeof(pi));
        pi.addr.client = (unsigned char)m_client;
        pi.addr.port = (unsigned char)m_port;
        ::ioctl(m_fd, SNDRV_SEQ_IOCTL_DELETE_PORT, &pi);
        ::close(m_fd);
        m_fd = -1;
    }
    m_client = 0;
    m_port = 0;
    m_subs.clear();
    m_ports.clear();
}

bool MidiInput::isSubscribed(int client, int port) const
{
    for (const Sub &s : m_subs)
        if (s.client == client && s.port == port) return true;
    return false;
}

void MidiInput::subscribe(int client, int port)
{
    snd_seq_port_subscribe sub;
    std::memset(&sub, 0, sizeof(sub));
    sub.sender.client = (unsigned char)client;
    sub.sender.port = (unsigned char)port;
    sub.dest.client = (unsigned char)m_client;
    sub.dest.port = (unsigned char)m_port;
    if (::ioctl(m_fd, SNDRV_SEQ_IOCTL_SUBSCRIBE_PORT, &sub) == 0)
        m_subs.append({client, port});
}

void MidiInput::rescan()
{
    if (m_fd < 0) return;
    QVector<Sub> present;    /* source ports we want to be subscribed to */
    QVector<Sub> presentAll; /* every existing port (subscription pruning) */
    QStringList names;

    snd_seq_client_info ci;
    std::memset(&ci, 0, sizeof(ci));
    ci.client = -1;
    while (::ioctl(m_fd, SNDRV_SEQ_IOCTL_QUERY_NEXT_CLIENT, &ci) == 0) {
        const int c = ci.client;
        ci.client = c; /* next call looks for clients after this one */
        if (c == 0 || c == m_client) {
            std::memset(&ci, 0, sizeof(ci));
            ci.client = c;
            continue;
        }
        const QString cname = QString::fromLocal8Bit(ci.name);

        snd_seq_port_info pi;
        std::memset(&pi, 0, sizeof(pi));
        pi.addr.client = (unsigned char)c;
        pi.addr.port = -1;
        while (::ioctl(m_fd, SNDRV_SEQ_IOCTL_QUERY_NEXT_PORT, &pi) == 0) {
            const int p = pi.addr.port;
            presentAll.append({c, p});
            const unsigned int cap = pi.capability;
            const bool isSource = (cap & SNDRV_SEQ_PORT_CAP_READ) &&
                                  (cap & SNDRV_SEQ_PORT_CAP_SUBS_READ) &&
                                  !(cap & SNDRV_SEQ_PORT_CAP_INACTIVE);
            if (isSource) {
                present.append({c, p});
                const QString label = QStringLiteral("%1:%2 %3 / %4")
                    .arg(c).arg(p).arg(cname.isEmpty() ? clientName(c) : cname,
                                     QString::fromLocal8Bit(pi.name));
                if (!isSubscribed(c, p)) subscribe(c, p);
                if (isSubscribed(c, p)) names << label;
            }
            pi.addr.client = (unsigned char)c;
            pi.addr.port = (unsigned char)p;
        }
        std::memset(&ci, 0, sizeof(ci));
        ci.client = c;
    }

    /* Forget subscriptions to ports that vanished. Prune against *all*
     * existing ports, not just active sources: a port that goes inactive
     * keeps its kernel subscription, and dropping it from m_subs here made
     * the next rescan try to re-subscribe (EALREADY) and never list it. */
    QVector<Sub> kept;
    for (const Sub &s : m_subs) {
        bool still = false;
        for (const Sub &p : presentAll)
            if (p.client == s.client && p.port == s.port) { still = true; break; }
        if (still) kept.append(s);
    }
    m_subs = kept;

    if (names != m_ports) {
        m_ports = names;
        emit changed();
    }
    if (m_ports.isEmpty())
        setStatus(QStringLiteral("MIDI: ready (hurukey in) — plug in a keyboard or connect a port"));
    else
        setStatus(QStringLiteral("MIDI: %1 port%2 — %3")
                      .arg(m_ports.size()).arg(m_ports.size() == 1 ? QString() : QStringLiteral("s"))
                      .arg(m_ports.join(QStringLiteral(", "))));
}

void MidiInput::onReadable()
{
    if (m_fd < 0) return;
    for (;;) {
        snd_seq_event ev;
        std::memset(&ev, 0, sizeof(ev));
        const ssize_t n = ::read(m_fd, &ev, sizeof(ev));
        if (n == 0) {
            /* EOF (device went away): a level-triggered notifier would spin
             * on this fd forever, so shut the port down cleanly. */
            if (m_notifier) m_notifier->setEnabled(false);
            if (m_lastOn) {
                m_lastOn = false;
                emit activity(m_lastNote, false, 0);
            }
            HukEvent allOff = { HUK_EV_ALL_OFF, 0, 0, 0 };
            emit eventReady(allOff);
            closeSeq();
            setStatus(QStringLiteral("MIDI: sequencer device went away"));
            break;
        }
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            if (errno == EINTR) continue;
            break;
        }
        if ((size_t)n < sizeof(ev) / 2) break;
        HukEvent out;
        if (!eventFromSeq(ev, &out)) continue;
        if (out.type == HUK_EV_NOTE_ON) {
            m_lastNote = (int)out.a;
            m_lastOn = true;
            emit activity(m_lastNote, true, (int)out.b);
        } else if (out.type == HUK_EV_NOTE_OFF) {
            if (m_lastNote == (int)out.a) m_lastOn = false;
            emit activity((int)out.a, false, 0);
        }
        emit eventReady(out);
    }
}
