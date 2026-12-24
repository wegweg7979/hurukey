#include "synthmodel.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>

#include <cmath>
#include <cstring>
#include <functional>
#include <memory>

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
    { HUK_P_ARP_ON, "arp_on", "arpeggiator", "ARPEGGIATOR", "choice", 0, 1, 0, "", false, "off|on" },
    { HUK_P_ARP_HOLD, "arp_hold", "hold", "ARPEGGIATOR", "choice", 0, 1, 0, "", false, "off|on" },
    { HUK_P_ARP_MODE, "arp_mode", "mode", "ARPEGGIATOR", "choice", 0, 5, 0, "", false,
      "up|down|up-down|down-up|random|played" },
    { HUK_P_ARP_BPM, "arp_bpm", "tempo", "ARPEGGIATOR", "knob", 40, 280, 0, "bpm", false, "" },
    { HUK_P_ARP_DIV, "arp_div", "division", "ARPEGGIATOR", "choice", 0, 6, 0, "", false,
      "1/4|1/8|1/8.|1/8T|1/16|1/16T|1/32" },
    { HUK_P_ARP_GATE, "arp_gate", "gate", "ARPEGGIATOR", "knob", 10, 100, 0, "%", false, "" },
    { HUK_P_ARP_OCTAVES, "arp_octaves", "octaves", "ARPEGGIATOR", "knob", 1, 4, 0, "", false, "" },
};

constexpr int kSpecCount = (int)(sizeof(kSpecs) / sizeof(kSpecs[0]));
const char *const kGroupOrder[] = { "OSCILLATORS", "FILTER", "AMP ENVELOPE",
                                    "FILTER ENVELOPE", "LFO", "ARPEGGIATOR",
                                    "OUTPUT" };

}  // namespace

ParamControl::ParamControl(int idx, QString key, QString label, QString kind, double min, double max,
                           int decimals, QString unit, bool logScale, QStringList choices,
                           double def, double value, QObject *parent)
    : QObject(parent), m_idx(idx), m_key(std::move(key)), m_label(std::move(label)),
      m_kind(std::move(kind)), m_unit(std::move(unit)), m_min(min), m_max(max), m_def(def),
      m_value(value), m_decimals(decimals), m_log(logScale), m_choices(std::move(choices))
{
}

void ParamControl::setValue(double v)
{
    if (m_value == v) return;
    m_value = v;
    emit valueChanged();
}

SynthModel::SynthModel(QObject *parent) : QObject(parent)
{
    hurukey_params_default(&m_p);

    for (int b = 0; b < HUK_BINS; ++b) {
        m_inSpec.append(-120.0);
        m_outSpec.append(-120.0);
    }

    char path[512];
    bool sharedInitialised = false;
    if (hurukey_shared_default_path(path, sizeof(path)) == 0) {
        m_sharedPath = QString::fromLocal8Bit(path);
        m_sh = hurukey_shared_open(path, 1);
        if (m_sh) {
            if (hurukey_shared_initialised(m_sh)) {
                HukParams loaded;
                if (hurukey_shared_read_params(m_sh, &loaded)) m_p = loaded;
                sharedInitialised = true;
            } else {
                hurukey_shared_write_params(m_sh, &m_p);
            }
        }
    }

    /* Preset persistence: the shared file only lives for this boot session,
     * so when it is fresh (first run after login) restore the last patch
     * from the preset file. When the shared file already has values it is
     * the source of truth (the CLI may have edited it) and the preset file
     * is only written, via the debounced autosave below. */
    {
        char presetPath[512];
        if (hurukey_preset_default_path(presetPath, sizeof(presetPath)) == 0)
            m_presetPath = QString::fromLocal8Bit(presetPath);
    }
    if (!sharedInitialised && !m_presetPath.isEmpty()) {
        HukParams preset = m_p;
        if (hurukey_params_load_file(m_presetPath.toLocal8Bit().constData(), &preset) > 0) {
            m_p = preset;
            writeShared();
        }
    }
    m_presetSave.setSingleShot(true);
    m_presetSave.setInterval(600);
    connect(&m_presetSave, &QTimer::timeout, this, &SynthModel::savePreset);

    for (int i = 0; i < hurukey_arp_preset_count(); ++i)
        m_arpPresetNames.append(QString::fromLatin1(hurukey_arp_preset_at(i)->name));

    /* Build the per-parameter control objects once, with their initial
     * values from m_p (shared file / preset). QML binds to each control's
     * value property, so edits notify just that control and the panel
     * delegates are never recreated. */
    {
        HukParams defs;
        hurukey_params_default(&defs);
        for (int i = 0; i < kSpecCount; ++i) {
            const ParamSpec &s = kSpecs[i];
            QStringList choices;
            if (s.choices && *s.choices)
                choices = QString::fromLatin1(s.choices).split(QLatin1Char('|'));
            auto *ctrl = new ParamControl(
                s.idx, QString::fromLatin1(s.key), QString::fromLatin1(s.label),
                QString::fromLatin1(s.kind), s.min, s.max, s.decimals,
                QString::fromLatin1(s.unit), s.logScale, choices,
                (double)defs.v[s.idx], (double)m_p.v[s.idx], this);
            m_controls.insert(ctrl->key(), ctrl);
        }
        for (const char *gname : kGroupOrder) {
            QVariantList ctrls;
            for (int i = 0; i < kSpecCount; ++i) {
                if (std::strcmp(kSpecs[i].group, gname) != 0) continue;
                ctrls.append(QVariant::fromValue<QObject *>(
                    m_controls.value(QString::fromLatin1(kSpecs[i].key))));
            }
            QVariantMap g;
            g.insert(QStringLiteral("name"), QString::fromLatin1(gname));
            g.insert(QStringLiteral("controls"), ctrls);
            m_groupsCache.append(g);
        }
    }

    refreshArpPresetName();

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
    /* Async (never blocks the GUI thread on a ctl script); --status waits
     * for chainReady() in main. */
    refreshChain();
    refreshDevices();

    if (m_midiEnabled) {
        QTimer::singleShot(0, this, [this]() { if (m_midi && m_midiEnabled) m_midi->start(); });
    }
}

SynthModel::~SynthModel()
{
    if (m_presetSave.isActive()) savePreset(); /* flush a pending autosave */
    /* Kill any in-flight chain processes cleanly: destroying a running
     * QProcess warns and can leave the child behind. Disconnect first so
     * the finished handlers don't run against a half-destroyed model. */
    for (QProcess **slot : { &m_chainProc, &m_ctlProc, &m_devProc }) {
        QProcess *proc = *slot;
        if (!proc) continue;
        *slot = nullptr;
        proc->disconnect(this);
        proc->kill();
        proc->waitForFinished(500);
        delete proc;
    }
    if (m_midi) m_midi->stop();
    if (m_sh) hurukey_shared_close(m_sh);
}

QVariantList SynthModel::groups() const
{
    /* Built once in the constructor from ParamControl objects; their
     * individual valueChanged signals drive QML updates without ever
     * resetting the model (which would recreate every delegate). */
    return m_groupsCache;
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

void SynthModel::savePreset()
{
    if (m_presetPath.isEmpty()) return;
    hurukey_params_save_file(&m_p, m_presetPath.toLocal8Bit().constData());
}

void SynthModel::refreshArpPresetName()
{
    const int idx = hurukey_params_match_arp_preset(&m_p);
    const QString name = idx >= 0 ? m_arpPresetNames.value(idx)
                                  : QStringLiteral("custom");
    if (name == m_arpPresetName) return;
    m_arpPresetName = name;
    emit arpPresetChanged();
}

void SynthModel::applyArpPreset(int idx)
{
    const HukArpPreset *preset = hurukey_arp_preset_at(idx);
    if (!preset) return;
    hurukey_params_apply_arp_preset(&m_p, preset);
    for (ParamControl *ctrl : m_controls)
        ctrl->setValue((double)m_p.v[ctrl->index()]);
    writeShared();
    m_presetSave.start();
    refreshArpPresetName();
    emit arpStateChanged();
    setStatus(QStringLiteral("arp preset: %1").arg(QString::fromLatin1(preset->name)));
}

void SynthModel::setParam(const QString &key, double value)
{
    if (!std::isfinite(value)) return;
    ParamControl *ctrl = m_controls.value(key, nullptr);
    if (!ctrl) return;
    const int idx = ctrl->index();
    if (m_p.v[idx] == (float)value) return;
    m_p.v[idx] = (float)value;
    hurukey_params_clamp(&m_p);
    ctrl->setValue((double)m_p.v[idx]);
    writeShared();
    m_presetSave.start(); /* debounced preset autosave */
    refreshArpPresetName();
    emit arpStateChanged();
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
    for (ParamControl *ctrl : m_controls)
        ctrl->setValue((double)m_p.v[ctrl->index()]);
    writeShared();
    m_presetSave.start();
    refreshArpPresetName();
    emit arpStateChanged();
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
    HukEvent e = { HUK_EV_NOTE_ON, (uint32_t)note, (uint32_t)velocity, 0 };
    pushEvent(e);
    emit noteActivity(note, true);
}

void SynthModel::noteOff(int note)
{
    if (note < 0 || note > 127) return;
    HukEvent e = { HUK_EV_NOTE_OFF, (uint32_t)note, 0, 0 };
    pushEvent(e);
    emit noteActivity(note, false);
}

void SynthModel::allNotesOff()
{
    HukEvent e = { HUK_EV_ALL_OFF, 0, 0, 0 };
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
    const int arpNote = m_sh->arp_note;
    const int arpHeld = m_sh->arp_held;
    float inBins[HUK_BINS], outBins[HUK_BINS];
    std::memcpy(inBins, m_sh->in_bins_db, sizeof(inBins));
    std::memcpy(outBins, m_sh->out_bins_db, sizeof(outBins));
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
    if (arpNote != m_arpNote) { m_arpNote = arpNote; changed = true; }
    if (arpHeld != m_arpHeld) { m_arpHeld = arpHeld; changed = true; }
    bool specChanged = false;
    for (int b = 0; b < HUK_BINS; ++b) {
        if (std::fabs((double)inBins[b] - m_inSpec.at(b).toDouble()) > 0.5 ||
            std::fabs((double)outBins[b] - m_outSpec.at(b).toDouble()) > 0.5)
            specChanged = true;
    }
    if (specChanged) {
        for (int b = 0; b < HUK_BINS; ++b) {
            m_inSpec[b] = (double)inBins[b];
            m_outSpec[b] = (double)outBins[b];
        }
        changed = true;
    }
    if (changed) emit meterChanged();
}

void SynthModel::refreshChain()
{
    if (m_chainBusy || m_ctlProc || m_chainProc) return;
    m_chainStage = 1;
    startChainQuery(QStringLiteral("hururack"),
                    { QStringLiteral("--slot-of"), QStringLiteral("hurukey_synth") });
}

/* One step of the two-process chain query (hururack --slot-of, then the
 * matching ctl's status), run asynchronously so a slow or hung ctl script
 * can never freeze the GUI thread. A 3 s watchdog kills a hung child and
 * counts it as a failed (rc != 0) query. Exactly one of finished /
 * FailedToStart completes the step, guarded by the shared `done` flag. */
void SynthModel::startChainQuery(const QString &prog, const QStringList &args)
{
    QProcess *p = new QProcess(this);
    m_chainProc = p;
    auto done = std::make_shared<bool>(false);
    std::function<void(int)> finish = [this, p, done](int rc) {
        if (*done) return;
        *done = true;
        if (m_chainProc == p) m_chainProc = nullptr;
        const QString out = QString::fromLocal8Bit(p->readAllStandardOutput());
        const int stage = m_chainStage;
        p->deleteLater();
        if (stage == 1) {
            // rc 0 with a slot number = racked; keep the index for the hint.
            bool racked = false;
            int slot = -1;
            if (rc == 0) {
                bool ok = false;
                const int v = out.trimmed().toInt(&ok);
                if (ok && v >= 0) { racked = true; slot = v; }
            }
            if (racked != m_racked || slot != m_rackSlot) {
                m_racked = racked;
                m_rackSlot = slot;
                emit chainChanged();
            }
            m_chainStage = 2;
            startChainQuery(racked ? QStringLiteral("hururack-ctl") : QStringLiteral("hurukey-ctl"),
                            { QStringLiteral("status") });
            return;
        }
        bool on = false;
        bool byp = false;
        QString inp;
        QString tgt;
        if (rc == 0) {
            const QStringList lines = out.split(QLatin1Char('\n'));
            for (const QString &line : lines) {
                if (line.startsWith(QLatin1String("conf:")) &&
                    !line.contains(QLatin1String("(none)")))
                    on = true;
            if (line.startsWith(QLatin1String("bypassed:")))
                byp = line.contains(QLatin1String("yes"));
            if (line.startsWith(QLatin1String("input:")))
                inp = line.mid(6).trimmed();
            if (line.startsWith(QLatin1String("target:")))
                tgt = line.mid(7).trimmed();
            }
        }
        if (on != m_chainOn) { m_chainOn = on; emit chainChanged(); }
        if (m_chainBypassed != byp) { m_chainBypassed = byp; emit chainChanged(); }
        bool devChanged = false;
        if (!inp.isEmpty() && inp != QStringLiteral("(unset)") && m_inputRaw != inp) { m_inputRaw = inp; devChanged = true; }
        if (m_outputRaw != tgt) { m_outputRaw = tgt; devChanged = true; }
        if (devChanged) emit devicesChanged();

        m_chainStage = 0;
        emit chainReady();
    };
    connect(p, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [finish](int rc, QProcess::ExitStatus status) {
                finish(status == QProcess::NormalExit ? rc : -1);
            });
    connect(p, &QProcess::errorOccurred, this,
            [finish](QProcess::ProcessError err) {
                if (err == QProcess::FailedToStart) finish(-1);
            });
    QTimer *watchdog = new QTimer(p);
    watchdog->setSingleShot(true);
    watchdog->setInterval(3000);
    connect(watchdog, &QTimer::timeout, p, [p]() { p->kill(); });
    watchdog->start();
    p->start(prog, args);
}


// Generic ctl action (bypass/use/input/output): same async pattern and
// status reporting as toggleChain, with the action's arguments appended.
void SynthModel::runCtlAction(const QString &action, const QStringList &args, const QString &busyText)
{
    if (m_chainBusy) return;
    const QString prog = (m_racked ? QStringLiteral("hururack-ctl") : QStringLiteral("hurukey-ctl"));
    m_chainBusy = true;
    emit chainChanged();
    setStatus(busyText);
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
        if (m_ctlProc != p) { p->deleteLater(); return; }
        m_ctlProc = nullptr;
        m_chainBusy = false;
        if (rc == 0 && action == QLatin1String("bypass")) m_chainBypassed = true;
        else if (rc == 0 && action == QLatin1String("use")) m_chainBypassed = false;
        emit chainChanged();
        if (rc != 0)
            setStatus(err.isEmpty() ? QStringLiteral("%1 %2 failed (rc %3)").arg(p->program(), action).arg(rc)
                                    : err);
        else
            setStatus(last.isEmpty() ? QStringLiteral("chain %1").arg(action) : last);
        p->deleteLater();
        QTimer::singleShot(1200, this, &SynthModel::refreshChain);
    });
    p->start(prog, QStringList{action} + args);
}

// True chain bypass (routing/mute, never a restart). Distinct from any
// DSP-level bypass the plugin itself may have.
void SynthModel::toggleChainBypass()
{
    if (m_chainBusy || !m_chainOn) return;
    if (m_chainBypassed)
        runCtlAction(QStringLiteral("use"), {},
                     QStringLiteral("routing audio back through the chain…"));
    else
        runCtlAction(QStringLiteral("bypass"), {},
                     QStringLiteral("bypassing the chain — audio goes straight to hardware, no restart…"));
}

// Input/output selection (like huruamp's pickers). Selections are applied
// optimistically; the status poll corrects them if the ctl command failed.
// Applying one restarts PipeWire — the busy text says so.
void SynthModel::setInputIndex(int index)
{
    // Only a running apply blocks a selection: the 3 s status poll also owns
    // m_ctlProc, and gating on it dropped every click that landed on a poll
    // (the ComboBox had already moved, so the choice silently reverted).
    // runCtlAction takes m_ctlProc over; the poll's own handler then bails out.
    if (m_chainBusy) return;
    if (index < 0 || index >= m_inputRaws.size()) return;
    const QString raw = m_inputRaws.value(index);
    if (raw == m_inputRaw) return;
    m_inputRaw = raw;
    emit devicesChanged();
    runCtlAction(QStringLiteral("input"), QStringList{raw},
                 QStringLiteral("switching chain input — PipeWire restarts, audio drops ~2 s…"));
}

void SynthModel::setOutputIndex(int index)
{
    if (m_chainBusy) return;
    if (index < 0 || index >= m_outputRaws.size()) return;
    const QString raw = m_outputRaws.value(index);
    if (raw == m_outputRaw) return;
    m_outputRaw = raw;
    emit devicesChanged();
    runCtlAction(QStringLiteral("output"), QStringList{raw},
                 QStringLiteral("switching chain output — PipeWire restarts, audio drops ~2 s…"));
}

void SynthModel::refreshDevices()
{
    if (m_devProc) return;
    startDeviceFetch(true);
}

void SynthModel::startDeviceFetch(bool sources)
{
    const QString prog = (m_racked ? QStringLiteral("hururack-ctl") : QStringLiteral("hurukey-ctl"));
    QProcess *p = new QProcess(this);
    m_devProc = p;
    connect(p, &QProcess::errorOccurred, this, [this, p, sources](QProcess::ProcessError) {
        if (m_devProc == p) m_devProc = nullptr;
        p->deleteLater();
        if (sources) startDeviceFetch(false);
    });
    connect(p, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
            this, [this, p, sources](int rc, QProcess::ExitStatus) {
        if (m_devProc != p) { p->deleteLater(); return; }
        m_devProc = nullptr;
        const QByteArray out = p->readAllStandardOutput();
        p->deleteLater();
        if (rc == 0) parseDevices(sources, QString::fromLocal8Bit(out));
        if (sources) startDeviceFetch(false);
    });
    p->start(prog, QStringList{sources ? QStringLiteral("sources") : QStringLiteral("sinks")});
}

// The ctl's sources/sinks output is "name<TAB>description" per line.
void SynthModel::parseDevices(bool sources, const QString &out)
{
    QStringList raws;
    QStringList labels;
    if (sources) {
        raws << QStringLiteral("system");
        labels << (m_racked ? QStringLiteral("System audio (rack.sink)")
                            : QStringLiteral("System audio (hurukey.sink)"));
    }
    const QStringList lines = out.split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        const QStringList parts = line.split(QLatin1Char('\t'));
        if (parts.isEmpty()) continue;
        const QString name = parts.value(0).trimmed();
        if (name.isEmpty()) continue;
        const QString desc = parts.value(1).trimmed();
        raws << name;
        labels << (desc.isEmpty() ? name : desc);
    }
    // Keep a selection that is no longer listed (unplugged mic, renamed sink)
    // in the list, marked, instead of silently falling back to entry 0 —
    // otherwise the picker claims "System audio" while the chain is still
    // tapping the missing device.
    if (sources) {
        if (!raws.contains(m_inputRaw)) {
            raws << m_inputRaw;
            labels << m_inputRaw + QStringLiteral(" (not present)");
        }
        m_inputRaws = raws;
        m_inputLabels = labels;
    } else {
        if (!m_outputRaw.isEmpty() && !raws.contains(m_outputRaw)) {
            raws << m_outputRaw;
            labels << m_outputRaw + QStringLiteral(" (not present)");
        }
        m_outputRaws = raws;
        m_outputLabels = labels;
    }
    emit devicesChanged();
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
