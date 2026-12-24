// Model tests: parameter round trip, clamping, event ring, octave, MIDI event
// conversion and the rack-aware chain button against fake ctl scripts.
#include <QtTest>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include "hurukey_shared.h"
#include "midiinput.h"
#include "synthmodel.h"

class GuiTests : public QObject
{
    Q_OBJECT
private slots:
    void init();
    void cleanup();

    void paramRoundTrip();
    void paramClampAndUnknown();
    void resetRestoresDefaults();
    void noteEventsThroughShared();
    void octaveAndNoteNames();
    void seqEventConversion();
    void metersPollAndPresetAutosave();
    void arpPresetApplyAndPoll();
    void chainToggleStandalone();
    void chainToggleRacked();
    void rackedLocksRouting();

private:
    QString writeScript(const QString &dir, const QString &name, const QString &body);
    QTemporaryDir *m_tmp = nullptr;
    QByteArray m_oldPath;
    QByteArray m_oldRuntime;
};

void GuiTests::init()
{
    m_oldPath = qgetenv("PATH");
    m_oldRuntime = qgetenv("XDG_RUNTIME_DIR");
    m_tmp = new QTemporaryDir;
    qputenv("XDG_CONFIG_HOME", (m_tmp->path() + "/config").toUtf8());
    qputenv("XDG_RUNTIME_DIR", m_tmp->path().toUtf8());
    qunsetenv("HURUKEY_SHARED");
    qunsetenv("HURUKEY_PRESET");
    qputenv("HURUKEY_NO_MIDI", "1");
    qputenv("PATH", (m_tmp->path() + "/bin:" + QString::fromLocal8Bit(m_oldPath)).toUtf8());
    QDir().mkpath(m_tmp->path() + "/bin");
}

void GuiTests::cleanup()
{
    qputenv("PATH", m_oldPath);
    qputenv("XDG_RUNTIME_DIR", m_oldRuntime);
    qunsetenv("HURUKEY_NO_MIDI");
    delete m_tmp;
    m_tmp = nullptr;
}

QString GuiTests::writeScript(const QString &dir, const QString &name, const QString &body)
{
    const QString path = dir + QLatin1Char('/') + name;
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return {};
    QTextStream ts(&f);
    ts << "#!/bin/sh\n" << body << "\n";
    ts.flush();
    f.close();
    f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    return path;
}

void GuiTests::paramRoundTrip()
{
    SynthModel m;
    QVERIFY(m.sharedOpen());
    m.setParam(QStringLiteral("cutoff"), 1000.0);
    m.setParam(QStringLiteral("master"), 0.42);
    QCOMPARE(m.param(QStringLiteral("cutoff")), 1000.0);
    QCOMPARE(m.rawParams().v[HUK_P_MASTER], 0.42f);

    HurukeyShared *sh = hurukey_shared_open(m.sharedPath().toLocal8Bit().constData(), 0);
    QVERIFY(sh);
    HukParams p;
    QVERIFY(hurukey_shared_read_params(sh, &p));
    QCOMPARE(p.v[HUK_P_CUTOFF], 1000.0f);
    QCOMPARE(p.v[HUK_P_MASTER], 0.42f);
    hurukey_shared_close(sh);

    // the controls metadata exposes all params in 7 groups
    int n = 0;
    for (const QVariant &g : m.groups()) n += g.toMap().value(QStringLiteral("controls")).toList().size();
    QCOMPARE(n, (int)HUK_PARAM_COUNT);
    QCOMPARE(m.groups().size(), 7);
}

void GuiTests::paramClampAndUnknown()
{
    SynthModel m;
    m.setParam(QStringLiteral("cutoff"), 5.0);
    QCOMPARE(m.param(QStringLiteral("cutoff")), 20.0);
    m.setParam(QStringLiteral("cutoff"), 999999.0);
    QCOMPARE(m.param(QStringLiteral("cutoff")), 20000.0);
    m.setParam(QStringLiteral("ceiling"), -99.0);
    QCOMPARE(m.param(QStringLiteral("ceiling")), -12.0);
    m.setParam(QStringLiteral("osc1_wave"), 9.0);
    QCOMPARE(m.param(QStringLiteral("osc1_wave")), 3.0);
    m.setParam(QStringLiteral("nonsense"), 1.0); // ignored
    QCOMPARE(m.param(QStringLiteral("master")), (double)0.7f);
}

void GuiTests::resetRestoresDefaults()
{
    SynthModel m;
    m.setParam(QStringLiteral("cutoff"), 500.0);
    m.setParam(QStringLiteral("osc1_wave"), 0.0);
    m.setParam(QStringLiteral("master"), 0.1);
    m.resetParams();
    HukParams d;
    hurukey_params_default(&d);
    for (int i = 0; i < HUK_PARAM_COUNT; ++i)
        QCOMPARE(m.rawParams().v[i], d.v[i]);
}

void GuiTests::noteEventsThroughShared()
{
    SynthModel m;
    HurukeyShared *sh = hurukey_shared_open(m.sharedPath().toLocal8Bit().constData(), 0);
    QVERIFY(sh);
    m.noteOn(60, 100);
    m.noteOn(64, 0);   // clamped to 1
    m.noteOff(60);
    m.allNotesOff();
    HukEvent ev;
    QVERIFY(hurukey_shared_pop_event(sh, &ev));
    QCOMPARE(ev.type, (uint32_t)HUK_EV_NOTE_ON);
    QCOMPARE(ev.a, 60u);
    QCOMPARE(ev.b, 100u);
    QVERIFY(hurukey_shared_pop_event(sh, &ev));
    QCOMPARE(ev.a, 64u);
    QCOMPARE(ev.b, 1u);
    QVERIFY(hurukey_shared_pop_event(sh, &ev));
    QCOMPARE(ev.type, (uint32_t)HUK_EV_NOTE_OFF);
    QCOMPARE(ev.a, 60u);
    QVERIFY(hurukey_shared_pop_event(sh, &ev));
    QCOMPARE(ev.type, (uint32_t)HUK_EV_ALL_OFF);
    QVERIFY(!hurukey_shared_pop_event(sh, &ev));
    hurukey_shared_close(sh);
}

void GuiTests::octaveAndNoteNames()
{
    SynthModel m;
    QCOMPARE(m.octave(), 4);
    m.setOctave(99);
    QCOMPARE(m.octave(), 8);
    m.setOctave(-3);
    QCOMPARE(m.octave(), 0);
    QCOMPARE(m.noteName(60), QStringLiteral("C4"));
    QCOMPARE(m.noteName(69), QStringLiteral("A4"));
    QCOMPARE(m.noteName(61), QStringLiteral("C#4"));
}

void GuiTests::seqEventConversion()
{
    snd_seq_event ev;
    HukEvent out;
    std::memset(&ev, 0, sizeof(ev));
    ev.type = SNDRV_SEQ_EVENT_NOTEON;
    ev.data.note.note = 60;
    ev.data.note.velocity = 100;
    ev.data.note.channel = 3;
    QVERIFY(MidiInput::eventFromSeq(ev, &out));
    QCOMPARE(out.type, (uint32_t)HUK_EV_NOTE_ON);
    QCOMPARE(out.a, 60u);
    QCOMPARE(out.b, 100u);
    QCOMPARE(out.ch, 3u);

    ev.data.note.velocity = 0; // running-status note off
    QVERIFY(MidiInput::eventFromSeq(ev, &out));
    QCOMPARE(out.type, (uint32_t)HUK_EV_NOTE_OFF);

    ev.type = SNDRV_SEQ_EVENT_CONTROLLER;
    ev.data.control.param = 64;
    ev.data.control.value = 127;
    QVERIFY(MidiInput::eventFromSeq(ev, &out));
    QCOMPARE(out.type, (uint32_t)HUK_EV_CONTROL);
    QCOMPARE(out.a, 64u);
    QCOMPARE(out.b, 127u);

    ev.data.control.param = 123;
    ev.data.control.value = 0;
    ev.data.control.channel = 2;
    QVERIFY(MidiInput::eventFromSeq(ev, &out));
    /* CC123 stays a CONTROL event carrying its channel; the DSP applies
     * all-notes-off per channel (and CC120 separately as sound-off). */
    QCOMPARE(out.type, (uint32_t)HUK_EV_CONTROL);
    QCOMPARE(out.a, 123u);
    QCOMPARE(out.ch, 2u);

    ev.type = SNDRV_SEQ_EVENT_PITCHBEND;
    ev.data.control.value = 0;
    QVERIFY(MidiInput::eventFromSeq(ev, &out));
    QCOMPARE(out.type, (uint32_t)HUK_EV_PITCH_BEND);
    QCOMPARE(out.a, 8192u);
    ev.data.control.value = -8192;
    QVERIFY(MidiInput::eventFromSeq(ev, &out));
    QCOMPARE(out.a, 0u);
    ev.data.control.value = 8191;
    QVERIFY(MidiInput::eventFromSeq(ev, &out));
    QCOMPARE(out.a, 16383u);

    ev.type = SNDRV_SEQ_EVENT_CLOCK; // ignored
    QVERIFY(!MidiInput::eventFromSeq(ev, &out));
}

void GuiTests::arpPresetApplyAndPoll()
{
    SynthModel m;
    QVERIFY(m.sharedOpen());
    QVERIFY(m.arpPresets().size() >= 8);
    QVERIFY(m.arpPresets().contains(QStringLiteral("Berlin School")));
    QVERIFY(!m.arpOn());

    const int berlin = m.arpPresets().indexOf(QStringLiteral("Berlin School"));
    m.applyArpPreset(berlin);
    QVERIFY(m.arpOn());
    QCOMPARE(m.param(QStringLiteral("arp_on")), 1.0);
    QCOMPARE(m.param(QStringLiteral("arp_mode")), 2.0); // up-down
    QCOMPARE(m.param(QStringLiteral("arp_bpm")), 128.0);
    QCOMPARE(m.param(QStringLiteral("arp_gate")), 60.0);
    QCOMPARE(m.param(QStringLiteral("arp_octaves")), 2.0);
    QCOMPARE(m.arpPresetName(), QStringLiteral("Berlin School"));
    // applying an arp preset leaves the patch alone
    QCOMPARE(m.param(QStringLiteral("cutoff")), 3500.0);
    QCOMPARE(m.rawParams().v[HUK_P_ARP_BPM], 128.0f);

    // a tweak makes it custom; clamps apply to the new params too
    m.setParam(QStringLiteral("arp_gate"), 61.0);
    QCOMPARE(m.arpPresetName(), QStringLiteral("custom"));
    m.setParam(QStringLiteral("arp_bpm"), 9999.0);
    QCOMPARE(m.param(QStringLiteral("arp_bpm")), 280.0);
    m.setParam(QStringLiteral("arp_octaves"), 99.0);
    QCOMPARE(m.param(QStringLiteral("arp_octaves")), 4.0);
    m.setParam(QStringLiteral("arp_on"), 0.0);
    QVERIFY(!m.arpOn());

    // poll() picks up the published arp meters
    HurukeyShared *sh = hurukey_shared_open(m.sharedPath().toLocal8Bit().constData(), 0);
    QVERIFY(sh);
    unsigned s = __atomic_load_n(&sh->pseq, __ATOMIC_ACQUIRE);
    __atomic_store_n(&sh->pseq, s + 1, __ATOMIC_RELEASE);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    sh->arp_note = 64;
    sh->arp_held = 3;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    __atomic_store_n(&sh->pseq, s + 2, __ATOMIC_RELEASE);
    m.pollNow();
    QCOMPARE(m.arpNote(), 64);
    QCOMPARE(m.arpHeld(), 3);
    hurukey_shared_close(sh);
}

void GuiTests::chainToggleStandalone()
{
    const QString bin = m_tmp->path() + "/bin";
    writeScript(bin, "hururack", "exit 1"); // not a rack slot
    writeScript(bin, "hurukey-ctl",
                "conf=\"$XDG_CONFIG_HOME/pipewire/pipewire.conf.d/90-hurukey-sink.conf\"\n"
                "case \"$1\" in\n"
                "  status) byp=no; [ -f \"$(dirname \"$conf\")/bypassed.marker\" ] && byp=yes; inp=system; [ -f \"$(dirname \"$conf\")/input.marker\" ] && inp=$(cat \"$(dirname \"$conf\")/input.marker\"); echo 'plugin: /x'; if [ -f \"$conf\" ]; then echo \"conf:     $conf\"; else echo 'conf:     (none)'; fi; echo 'target:   dryrun.sink'; echo \"input:    $inp\"; echo \"bypassed: $byp\" ;;\n"
                "  on) mkdir -p \"$(dirname \"$conf\")\"; rm -f \"$(dirname \"$conf\")/bypassed.marker\"; echo x > \"$conf\"; echo 'hurukey chain enabled' ;;\n"
                "  off) rm -f \"$conf\" \"$(dirname \"$conf\")/bypassed.marker\"; echo 'hurukey chain disabled' ;;\n"
                "  bypass) mkdir -p \"$(dirname \"$conf\")\"; touch \"$(dirname \"$conf\")/bypassed.marker\"; echo 'bypassed: all streams go straight to hardware' ;;\n"
                "  use) rm -f \"$(dirname \"$conf\")/bypassed.marker\"; echo 'default sink -> hurukey' ;;\n"
                "  sources) printf 'alsa_input.pci.hw-mic\\tBuilt-in Microphone\\n' ;;\n"
                "  sinks) printf 'dryrun.sink\\tDry-run Sink\\n' ;;\n"
                "  input) mkdir -p \"$(dirname \"$conf\")\"; printf '%s' \"$2\" > \"$(dirname \"$conf\")/input.marker\"; echo \"input -> $2 (chain restarting)\" ;;\n"
                "  output) echo \"output -> $2 (chain restarting)\" ;;\n"
                "esac");
    SynthModel m;
    QSignalSpy readySpy(&m, &SynthModel::chainReady);
    m.refreshChain();
    QTRY_COMPARE(readySpy.count(), 1); /* async chain query completed */
    QVERIFY(!m.racked());
    QVERIFY(!m.chainOn());
    m.setStatus(QString()); // unused
    m.toggleChain();
    QTRY_VERIFY(!m.chainBusy());
    QVERIFY(m.chainOn());
    QVERIFY(m.status().contains(QStringLiteral("enabled")));
    // true chain bypass toggle + device pickers (standalone ctl fake)
    QTRY_VERIFY_WITH_TIMEOUT(m.inputLabels().size() >= 2, 3000);
    m.toggleChainBypass();
    QTRY_VERIFY_WITH_TIMEOUT(m.chainBypassed() && !m.chainBusy(), 3000);
    m.setInputIndex(1);
    QCOMPARE(m.input(), QStringLiteral("Built-in Microphone"));
    QCOMPARE(m.inputIndex(), 1); // the picker binds on this, not on the label
    QCOMPARE(m.inputRaw(), QStringLiteral("alsa_input.pci.hw-mic"));
    QTRY_VERIFY_WITH_TIMEOUT(!m.chainBusy(), 3000);
    QVERIFY(m.status().contains(QStringLiteral("input -> alsa_input.pci.hw-mic")));
    QCOMPARE(m.outputLabels().value(0), QStringLiteral("Dry-run Sink"));
    QCOMPARE(m.outputIndex(), 0);
    m.setInputIndex(0);
    QTRY_VERIFY_WITH_TIMEOUT(!m.chainBusy(), 3000);
    QCOMPARE(m.inputIndex(), 0);

    // A selection that is no longer listed stays in the picker as
    // "<name> (not present)" instead of silently reading entry 0 — the chain
    // may still be tapping that very device.
    {
        QFile f(m_tmp->path() + "/config/pipewire/pipewire.conf.d/input.marker");
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("alsa_input.pci.hw-gone");
    }
    // The 3 s status poll picks up the changed input= line; the picker's list
    // only changes on refreshDevices, so poll it here.
    QTRY_VERIFY_WITH_TIMEOUT(m.inputRaw() == QStringLiteral("alsa_input.pci.hw-gone"), 6000);
    for (int i = 0; i < 20 && !m.input().endsWith(QStringLiteral("(not present)")); ++i) {
        m.refreshDevices();
        QTest::qWait(150);
    }
    QVERIFY2(m.input().endsWith(QStringLiteral("(not present)")),
             qPrintable(QStringLiteral("input() = %1").arg(m.input())));
    QCOMPARE(m.inputIndex(), m.inputLabels().size() - 1);
    m.toggleChain();
    QTRY_VERIFY(!m.chainBusy());
    QVERIFY(!m.chainOn());
}

void GuiTests::chainToggleRacked()
{
    const QString bin = m_tmp->path() + "/bin";
    writeScript(bin, "hururack", "if [ \"$1\" = --slot-of ]; then echo 1; exit 0; fi; exit 1");
    writeScript(bin, "hurukey-ctl", "echo 'hurukey-ctl should not be called' >&2; exit 7");
    writeScript(bin, "hururack-ctl",
                "case \"$1\" in\n"
                "  status) echo 'conf:     /tmp/90-hururack-sink.conf' ;;\n"
                "  off) echo 'hururack chain disabled' ;;\n"
                "  on) echo 'hururack chain enabled' ;;\n"
                "esac");
    SynthModel m;
    QSignalSpy readySpy(&m, &SynthModel::chainReady);
    m.refreshChain();
    QTRY_COMPARE(readySpy.count(), 1); /* async chain query completed */
    QVERIFY(m.racked());
    QCOMPARE(m.rackSlot(), 1); /* the stub hururack answers slot 1 */
    QVERIFY(m.chainOn());
    m.toggleChain();
    QTRY_VERIFY(!m.chainBusy());
    QVERIFY(!m.chainOn());
    QVERIFY(m.status().contains(QStringLiteral("disabled")));
}

void GuiTests::metersPollAndPresetAutosave()
{
    SynthModel m;
    QVERIFY(m.sharedOpen());

    /* pollNow() picks up a published meter snapshot without the poll timer
     * (this is what --status relies on). */
    HurukeyShared *sh = hurukey_shared_open(m.sharedPath().toLocal8Bit().constData(), 0);
    QVERIFY(sh);
    unsigned s = __atomic_load_n(&sh->pseq, __ATOMIC_ACQUIRE);
    __atomic_store_n(&sh->pseq, s + 1, __ATOMIC_RELEASE);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    sh->running = 1;
    sh->voices = 3;
    sh->lim_gain_db = -2.5f;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    __atomic_store_n(&sh->pseq, s + 2, __ATOMIC_RELEASE);
    m.pollNow();
    QCOMPARE(m.voices(), 3);
    QVERIFY(m.engineRunning());
    QCOMPARE(m.limiterDb(), -2.5);
    hurukey_shared_close(sh);

    /* Edits autosave (debounced) to the preset file, creating its directory. */
    QVERIFY(!m.presetPath().isEmpty());
    m.setParam(QStringLiteral("cutoff"), 4321.0);
    auto fileHasCutoff = [&m]() {
        QFile f(m.presetPath());
        if (!f.open(QIODevice::ReadOnly)) return false;
        return QString::fromUtf8(f.readAll()).contains(QStringLiteral("cutoff = 4321"));
    };
    QTRY_VERIFY_WITH_TIMEOUT(fileHasCutoff(), 4000);
}

// The lock lifts on its own: once the stub hururack stops claiming the
// synth is a slot, the next poll clears racked (and rackSlot), so the
// pickers enable again. (The disabled-widget half is in qml_wiring_tests.)
void GuiTests::rackedLocksRouting()
{
    const QString bin = m_tmp->path() + "/bin";
    writeScript(bin, "hururack", "if [ \"$1\" = --slot-of ]; then echo 0; exit 0; fi; exit 1");
    writeScript(bin, "hururack-ctl",
                "case \"$1\" in\n"
                "  status) echo 'conf:     /tmp/90-hururack-sink.conf' ;;\n"
                "esac");
    writeScript(bin, "hurukey-ctl",
                "case \"$1\" in\n"
                "  status) echo 'conf:     (none)' ;;\n"
                "  sources) printf 'alsa_input.pci.hw-mic\\tBuilt-in Microphone\\n' ;;\n"
                "  sinks) printf 'dryrun.sink\\tDry-run Sink\\n' ;;\n"
                "esac");
    SynthModel m;
    QTRY_VERIFY_WITH_TIMEOUT(m.racked(), 5000);
    QCOMPARE(m.rackSlot(), 0);

    writeScript(bin, "hururack", "exit 1");
    m.refreshChain();
    QTRY_VERIFY_WITH_TIMEOUT(!m.racked(), 5000);
    QCOMPARE(m.rackSlot(), -1);
}

QTEST_MAIN(GuiTests)
#include "gui_tests.moc"
