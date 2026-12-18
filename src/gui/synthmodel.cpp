#include "synthmodel.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>

#include <cmath>
#include <cstring>

#include "midiinput.h"

namespace {

struct ParamSpec {
    int idx;
    const char *key;
    const char *label;
    const char *group;
    const char *kind;   // "knob" or "choice"
    double min, max;
    int decimals;
    const char *unit;
    bool logScale;
    const char *choices; // '|' separated for choice params
};

const ParamSpec kSpecs[] = {
    { HUK_P_OSC1_WAVE, "osc1_wave", "osc 1 wave", "OSCILLATORS", "choice", 0, 3, 0, "", false,
      "sine|square|saw|triangle" },
    { HUK_P_OSC1_LEVEL, "osc1_level", "osc 1 level", "OSCILLATORS", "knob", 0, 1, 2, "", false, "" },
    { HUK_P_OSC2_WAVE, "osc2_wave", "osc 2 wave", "OSCILLATORS", "choice", 0, 3, 0, "", false,
      "sine|square|saw|triangle" },
    { HUK_P_OSC2_LEVEL, "osc2_level", "osc 2 level", "OSCILLATORS", "knob", 0, 1, 2, "", false, "" },
    { HUK_P_OSC2_DETUNE, "osc2_detune", "osc 2 detune", "OSCILLATORS", "knob", -24, 24, 2, "st", false, "" },
    { HUK_P_FILT_TYPE, "filt_type", "filter", "FILTER", "choice", 0, 3, 0, "", false,
      "low-pass|high-pass|band-pass|off" },
    { HUK_P_CUTOFF, "cutoff", "cutoff", "FILTER", "knob", 20, 20000, 0, "Hz", true, "" },
    { HUK_P_RESONANCE, "resonance", "resonance", "FILTER", "knob", 0.5, 12, 2, "Q", false, "" },
    { HUK_P_FILT_ENV_AMT, "filt_env_amt", "env amount", "FILTER", "knob", -4, 4, 2, "oct", false, "" },
    { HUK_P_AMP_ATT, "amp_att", "attack", "AMP ENVELOPE", "knob", 0.5, 8000, 1, "ms", true, "" },
    { HUK_P_AMP_DEC, "amp_dec", "decay", "AMP ENVELOPE", "knob", 0.5, 8000, 1, "ms", true, "" },
    { HUK_P_AMP_SUS, "amp_sus", "sustain", "AMP ENVELOPE", "knob", 0, 1, 2, "", false, "" },
    { HUK_P_AMP_REL, "amp_rel", "release", "AMP ENVELOPE", "knob", 0.5, 8000, 1, "ms", true, "" },
    { HUK_P_FILT_ATT, "filt_att", "attack", "FILTER ENVELOPE", "knob", 0.5, 8000, 1, "ms", true, "" },
    { HUK_P_FILT_DEC, "filt_dec", "decay", "FILTER ENVELOPE", "knob", 0.5, 8000, 1, "ms", true, "" },
    { HUK_P_FILT_SUS, "filt_sus", "sustain", "FILTER ENVELOPE", "knob", 0, 1, 2, "", false, "" },
    { HUK_P_FILT_REL, "filt_rel", "release", "FILTER ENVELOPE", "knob", 0.5, 8000, 1, "ms", true, "" },
    { HUK_P_LFO_WAVE, "lfo_wave", "wave", "LFO", "choice", 0, 2, 0, "", false, "sine|triangle|square" },
    { HUK_P_LFO_RATE, "lfo_rate", "rate", "LFO", "knob", 0.05, 20, 2, "Hz", true, "" },
    { HUK_P_LFO_PITCH, "lfo_pitch", "pitch depth", "LFO", "knob", 0, 1200, 0, "ct", false, "" },
    { HUK_P_LFO_CUTOFF, "lfo_cutoff", "cutoff depth", "LFO", "knob", 0, 4, 2, "oct", false, "" },
    { HUK_P_MASTER, "master", "master", "OUTPUT", "knob", 0, 1, 2, "", false, "" },
    { HUK_P_CEILING, "ceiling", "limiter", "OUTPUT", "knob", -12, 0, 1, "dB", false, "" },
};

constexpr int kSpecCount = (int)(sizeof(kSpecs) / sizeof(kSpecs[0]));
const char *const kGroupOrder[] = { "OSCILLATORS", "FILTER", "AMP ENVELOPE",
                                    "FILTER ENVELOPE", "LFO", "OUTPUT" };

bool runCtl(const QString &prog, const QStringList &args, QString *out, int *rc)
{
    QProcess p;
    p.start(prog, args);
    if (!p.waitForStarted(500)) return false;
    if (!p.waitForFinished(2500)) { p.kill(); p.waitForFinished(300); return false; }
    if (out) *out = QString::fromLocal8Bit(p.readAllStandardOutput());
    if (rc) *rc = p.exitCode();
    return true;
}

}  // namespace

SynthModel::SynthModel(QObject *parent) : QObject(parent)
{
    hurukey_params_default(&m_p);

    char path[512];
    if (hurukey_shared_default_path(path, sizeof(path)) == 0) {
        m_sharedPath = QString::fromLocal8Bit(path);
        m_sh = hurukey_shared_open(path, 1);
        if (m_sh) {
            if (hurukey_shared_initialised(m_sh)) {
                HukParams loaded;
                if (hurukey_shared_read_params(m_sh, &loaded)) m_p = loaded;
            } else {
                hurukey_shared_write_params(m_sh, &m_p);
            }
        }
    }

    m_midi = new MidiInput(this);
    connect(m_midi, &MidiInput::eventReady, this, [this](const HukEvent &ev) { pushEvent(ev); });
    connect(m_midi, &MidiInput::changed, this, &SynthModel::midiChanged);
    connect(m_midi, &MidiInput::activity, this, [this](int note, bool on, int) {
        emit noteActivity(note, on);
    });

    m_poll.setInterval(33);
    connect(&m_poll, &QTimer::timeout, this, &SynthModel::poll);
    m_poll.start();

    m_chainPoll.setInterval(3000);
    connect(&m_chainPoll, &QTimer::timeout, this, &SynthModel::refreshChain);
    m_chainPoll.start();
    /* Synchronous so `hurukey-gui --status` (printed before the event loop) and
     * the first painted frame already show the real chain state. */
    refreshChain();

    if (m_midiEnabled) {
        QTimer::singleShot(0, this, [this]() { if (m_midi && m_midiEnabled) m_midi->start(); });
    }
}

SynthModel::~SynthModel()
{
    if (m_midi) m_midi->stop();
    if (m_sh) hurukey_shared_close(m_sh);
}

QVariantList SynthModel::groups() const
{
    QVariantList out;
    for (const char *gname : kGroupOrder) {
        QVariantList ctrls;
        for (int i = 0; i < kSpecCount; ++i) {
            const ParamSpec &s = kSpecs[i];
            if (std::strcmp(s.group, gname) != 0) continue;
            QVariantMap m;
            m.insert(QStringLiteral("key"), QString::fromLatin1(s.key));
            m.insert(QStringLiteral("label"), QString::fromLatin1(s.label));
            m.insert(QStringLiteral("kind"), QString::fromLatin1(s.kind));
            m.insert(QStringLiteral("min"), s.min);
            m.insert(QStringLiteral("max"), s.max);
            m.insert(QStringLiteral("decimals"), s.decimals);
            m.insert(QStringLiteral("unit"), QString::fromLatin1(s.unit));
            m.insert(QStringLiteral("log"), s.logScale);
            m.insert(QStringLiteral("value"), (double)m_p.v[s.idx]);
            QStringList choices;
            if (s.choices && *s.choices) choices = QString::fromLatin1(s.choices).split(QLatin1Char('|'));
            m.insert(QStringLiteral("choices"), choices);
            ctrls.append(m);
        }
        QVariantMap g;
        g.insert(QStringLiteral("name"), QString::fromLatin1(gname));
        g.insert(QStringLiteral("controls"), ctrls);
        out.append(g);
    }
    return out;
}

void SynthModel::setStatus(const QString &s)
{
    if (m_status == s) return;
    m_status = s;
    emit statusChanged();
}

QString SynthModel::midiStatus() const
{
    return m_midi ? m_midi->status() : QStringLiteral("MIDI: off");
}

QStringList SynthModel::midiPorts() const
{
    return m_midi ? m_midi->ports() : QStringList();
}

void SynthModel::writeShared()
{
    if (m_sh) hurukey_shared_write_params(m_sh, &m_p);
}

void SynthModel::setParam(const QString &key, double value)
{
    for (int i = 0; i < kSpecCount; ++i) {
        if (key == QLatin1String(kSpecs[i].key)) {
            const int idx = kSpecs[i].idx;
            if (m_p.v[idx] == (float)value) return;
            m_p.v[idx] = (float)value;
            hurukey_params_clamp(&m_p);
            writeShared();
            emit paramsChanged();
            return;
        }
    }
}

double SynthModel::param(const QString &key) const
{
    for (int i = 0; i < kSpecCount; ++i)
        if (key == QLatin1String(kSpecs[i].key)) return (double)m_p.v[kSpecs[i].idx];
    return 0.0;
}

void SynthModel::resetParams()
{
    hurukey_params_default(&m_p);
    writeShared();
    emit paramsChanged();
}

bool SynthModel::pushEvent(const HukEvent &e)
{
    if (!m_sh) return false;
    return hurukey_shared_push_event(m_sh, &e) != 0;
}

void SynthModel::noteOn(int note, int velocity)
{
    if (note < 0 || note > 127) return;
    if (velocity < 1) velocity = 1;
    if (velocity > 127) velocity = 127;
    HukEvent e = { HUK_EV_NOTE_ON, (uint32_t)note, (uint32_t)velocity };
    pushEvent(e);
    emit noteActivity(note, true);
}

void SynthModel::noteOff(int note)
{
    if (note < 0 || note > 127) return;
    HukEvent e = { HUK_EV_NOTE_OFF, (uint32_t)note, 0 };
    pushEvent(e);
    emit noteActivity(note, false);
}

void SynthModel::allNotesOff()
{
    HukEvent e = { HUK_EV_ALL_OFF, 0, 0 };
    pushEvent(e);
}

void SynthModel::setOctave(int o)
{
    if (o < 0) o = 0;
    if (o > 8) o = 8;
    if (o == m_octave) return;
    m_octave = o;
    emit octaveChanged();
}

QString SynthModel::noteName(int note) const
{
    static const char *names[12] = { "C", "C#", "D", "D#", "E", "F",
                                     "F#", "G", "G#", "A", "A#", "B" };
    if (note < 0 || note > 127) return QStringLiteral("-");
    return QStringLiteral("%1%2").arg(QString::fromLatin1(names[note % 12]))
                                 .arg(note / 12 - 1);
}

void SynthModel::setMidiEnabled(bool on)
{
    m_midiEnabled = on;
    if (!m_midi) return;
    if (on) m_midi->start();
    else m_midi->stop();
    emit midiChanged();
}

void SynthModel::poll()
{
    if (!m_sh) return;
    unsigned s1 = __atomic_load_n(&m_sh->pseq, __ATOMIC_ACQUIRE);
    if (s1 & 1u) return;
    const bool running = m_sh->running != 0;
    const unsigned long long frames = m_sh->frames;
    const double inDb = m_sh->in_level_db;
    const double outDb = m_sh->out_level_db;
    const double limDb = m_sh->lim_gain_db;
    const int voices = m_sh->voices;
    const double lfo = m_sh->lfo_value;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    const unsigned s2 = __atomic_load_n(&m_sh->pseq, __ATOMIC_RELAXED);
    if (s1 != s2) return;

    bool changed = false;
    if (running != m_engineRunning) { m_engineRunning = running; changed = true; }
    if (frames != m_frames) { m_frames = frames; changed = true; }
    if (std::fabs(inDb - m_levelIn) > 0.05) { m_levelIn = inDb; changed = true; }
    if (std::fabs(outDb - m_levelOut) > 0.05) { m_levelOut = outDb; changed = true; }
    if (std::fabs(limDb - m_limiterDb) > 0.02) { m_limiterDb = limDb; changed = true; }
    if (voices != m_voices) { m_voices = voices; changed = true; }
    if (std::fabs(lfo - m_lfo) > 0.005) { m_lfo = lfo; changed = true; }
    if (changed) emit meterChanged();
}

void SynthModel::refreshChain()
{
    if (m_chainBusy || m_ctlProc) return;
    QString out;
    int rc = 1;
    const bool ok = runCtl(QStringLiteral("hururack"), { QStringLiteral("--slot-of"),
                                                        QStringLiteral("hurukey_synth") }, &out, &rc);
    const bool racked = ok && rc == 0;
    if (racked != m_racked) { m_racked = racked; emit chainChanged(); }

    bool on = false;
    const QString prog = racked ? QStringLiteral("hururack-ctl") : QStringLiteral("hurukey-ctl");
    if (runCtl(prog, { QStringLiteral("status") }, &out, &rc) && rc == 0) {
        const QStringList lines = out.split(QLatin1Char('\n'));
        for (const QString &line : lines) {
            if (line.startsWith(QLatin1String("conf:")) && !line.contains(QLatin1String("(none)")))
                on = true;
        }
    }
    if (on != m_chainOn) { m_chainOn = on; emit chainChanged(); }
}

void SynthModel::toggleChain()
{
    if (m_chainBusy) return;
    m_chainBusy = true;
    emit chainChanged();

    const QString prog = m_racked ? QStringLiteral("hururack-ctl") : QStringLiteral("hurukey-ctl");
    const QString action = m_chainOn ? QStringLiteral("off") : QStringLiteral("on");
    setStatus(action == QLatin1String("on")
                  ? QStringLiteral("enabling the hurukey chain — PipeWire restarts, audio drops ~2 s…")
                  : QStringLiteral("disabling the hurukey chain — PipeWire restarts, audio drops ~2 s…"));

    QProcess *p = new QProcess(this);
    m_ctlProc = p;
    connect(p, &QProcess::errorOccurred, this, [this, p](QProcess::ProcessError) {
        if (m_ctlProc == p) m_ctlProc = nullptr;
        m_chainBusy = false;
        emit chainChanged();
        setStatus(QStringLiteral("%1 is not available (install it with 'make install')").arg(p->program()));
        p->deleteLater();
    });
    connect(p, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
            this, [this, p, action](int rc, QProcess::ExitStatus) {
        const QString out = QString::fromLocal8Bit(p->readAllStandardOutput());
        const QString err = QString::fromLocal8Bit(p->readAllStandardError()).trimmed();
        const QStringList lines = out.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        const QString last = lines.isEmpty() ? QString() : lines.last().trimmed();
        if (m_ctlProc == p) m_ctlProc = nullptr;
        m_chainBusy = false;
        m_chainOn = (rc == 0) && (action == QLatin1String("on"));
        emit chainChanged();
        if (rc != 0)
            setStatus(err.isEmpty() ? QStringLiteral("%1 %2 failed (rc %3)").arg(p->program(), action).arg(rc)
                                    : err);
        else
            setStatus(last.isEmpty() ? QStringLiteral("chain %1").arg(action) : last);
        p->deleteLater();
        QTimer::singleShot(1200, this, &SynthModel::refreshChain);
    });
    p->start(prog, { action });
}
