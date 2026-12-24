// QML wiring: load the real Main.qml offscreen, click choice buttons, drag a
// knob, play the on-screen keyboard with the mouse and with computer keys.
#include <QtTest>
#include <QDir>
#include <QFile>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlExpression>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QFileInfo>

#include "synthmodel.h"
#include "theme.h"

static QQuickItem *findByName(QQuickItem *root, const QString &name)
{
    if (!root) return nullptr;
    if (root->objectName() == name) return root;
    for (QQuickItem *c : root->childItems()) {
        if (QQuickItem *f = findByName(c, name)) return f;
    }
    return nullptr;
}

// Fake ctl scripts for the device pickers: the offscreen window must not ask
// the host's PipeWire session for anything, and a plain /bin/sh script keeps
// the asynchronous sources/sinks fetch deterministic.
static void writeFakeCtl(const QTemporaryDir &tmp)
{
    QDir().mkpath(tmp.path() + QStringLiteral("/bin"));
    const QString dir = tmp.path() + QStringLiteral("/bin");
    auto write = [](const QString &name, const QString &body) {
        QFile f(name);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return;
        QTextStream ts(&f);
        ts << "#!/bin/sh\n" << body << "\n";
        ts.flush();
        f.close();
        f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    };
    write(dir + QStringLiteral("/hururack"), QStringLiteral("exit 1"));
    write(dir + QStringLiteral("/hurukey-ctl"),
          QStringLiteral("case \"$1\" in\n"
                         "  status) echo 'conf:     (none)' ; echo 'input:    system' ; echo 'target:   dryrun.sink' ; echo 'bypassed: no' ;;\n"
                         "  sources) printf 'alsa_input.pci.hw-mic\\tBuilt-in Microphone\\n' ;;\n"
                         "  sinks) printf 'dryrun.sink\\tDry-run Sink\\n' ;;\n"
                         "esac"));
}

class QmlWiringTests : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void clickChoiceAndDragKnob();
    void keyboardMouseAndKeys();
    void arpPresetStrip();
    void rackedLocksPickers();
};

void QmlWiringTests::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
}

// Environment for one offscreen window, set BEFORE SynthModel is built (its
// constructor already kicks off the async sources/sinks fetch).
static void prepareEnv(const QTemporaryDir &tmp)
{
    qputenv("XDG_CONFIG_HOME", (tmp.path() + "/config").toUtf8());
    qputenv("XDG_RUNTIME_DIR", tmp.path().toUtf8());
    qunsetenv("HURUKEY_SHARED");
    qputenv("HURUKEY_NO_MIDI", "1");
    writeFakeCtl(tmp);
    const QByteArray bindir = (tmp.path() + "/bin").toUtf8();
    QByteArray path = qgetenv("PATH");
    if (!path.startsWith(bindir + ':')) path = bindir + ':' + path;
    qputenv("PATH", path);
}

static QQuickWindow *loadMain(SynthModel &m, QQmlApplicationEngine &engine, QTemporaryDir &tmp)
{
    prepareEnv(tmp);
    static Theme theme(QStringLiteral("/nonexistent"));
    engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
    engine.rootContext()->setContextProperty(QStringLiteral("synth"), &m);
    engine.load(QUrl::fromLocalFile(QStringLiteral(HURUKEY_SOURCE_DIR "/src/gui/Main.qml")));
    if (engine.rootObjects().isEmpty()) return nullptr;
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    if (!window) return nullptr;
    window->resize(1280, 900);
    window->show();
    QTest::qWait(500);
    return window;
}

void QmlWiringTests::clickChoiceAndDragKnob()
{
    QTemporaryDir tmp;
    prepareEnv(tmp);
    SynthModel m;
    QQmlApplicationEngine engine;
    QQuickWindow *window = loadMain(m, engine, tmp);
    QVERIFY2(window, "Main.qml failed to load");

    QVERIFY(findByName(window->contentItem(), QStringLiteral("chainButton")));
    QVERIFY(findByName(window->contentItem(), QStringLiteral("bypassButton")));
    QVERIFY(findByName(window->contentItem(), QStringLiteral("inputPicker")));
    QVERIFY(findByName(window->contentItem(), QStringLiteral("outputPicker")));
    QVERIFY(findByName(window->contentItem(), QStringLiteral("devicesRefresh")));
    QVERIFY(findByName(window->contentItem(), QStringLiteral("keyboard")));
    QVERIFY(findByName(window->contentItem(), QStringLiteral("key_60")));

    // The device pickers track the model through a Binding object on
    // inputIndex/outputIndex: a plain currentIndex binding would be dead
    // after the first ComboBox selection.
    QTRY_VERIFY_WITH_TIMEOUT(m.inputLabels().size() >= 2, 5000);
    QVERIFY(m.outputLabels().size() >= 1);
    QQuickItem *inPicker = findByName(window->contentItem(), QStringLiteral("inputPicker"));
    QQuickItem *outPicker = findByName(window->contentItem(), QStringLiteral("outputPicker"));
    QVERIFY(inPicker && outPicker);
    QCOMPARE(inPicker->property("count").toInt(), m.inputLabels().size());
    QCOMPARE(outPicker->property("count").toInt(), m.outputLabels().size());
    QCOMPARE(inPicker->property("currentIndex").toInt(), m.inputIndex());
    QCOMPARE(outPicker->property("currentIndex").toInt(), m.outputIndex());

    // Falsify the binding claim: ComboBox writes currentIndex itself on
    // activation, and a JS assignment is what kills a plain `currentIndex:`
    // binding. The Binding object survives it, so the next devicesChanged
    // re-syncs the picker to the model.
    QQmlExpression assign(engine.rootContext(), inPicker, QStringLiteral("currentIndex = 1"));
    assign.evaluate();
    QCOMPARE(inPicker->property("currentIndex").toInt(), 1);
    QVERIFY(m.inputIndex() != 1); // the model did not move: a failed switch
    // refreshDevices is asynchronous (a ctl QProcess), so give it a bounded
    // window; a broken binding leaves currentIndex stuck at 1 forever.
    for (int i = 0; i < 30 && inPicker->property("currentIndex").toInt() != m.inputIndex(); ++i) {
        if (i % 5 == 0) m.refreshDevices();
        QTest::qWait(100);
    }
    QCOMPARE(inPicker->property("currentIndex").toInt(), m.inputIndex());

    // choice button: filter -> high-pass (index 1)
    QQuickItem *hp = findByName(window->contentItem(), QStringLiteral("choice_filt_type_1"));
    QVERIFY2(hp, "choice_filt_type_1 not found");
    QPointF c = hp->mapToScene(QPointF(hp->width() / 2, hp->height() / 2));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, c.toPoint());
    QTest::qWait(100);
    QCOMPARE(m.param(QStringLiteral("filt_type")), 1.0);

    // reset brings it back to low-pass
    QQuickItem *reset = findByName(window->contentItem(), QStringLiteral("resetButton"));
    QVERIFY(reset);
    c = reset->mapToScene(QPointF(reset->width() / 2, reset->height() / 2));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, c.toPoint());
    QTest::qWait(100);
    QCOMPARE(m.param(QStringLiteral("filt_type")), 0.0);
    QCOMPARE(m.param(QStringLiteral("cutoff")), 3500.0);

    // drag up on the cutoff knob raises the value
    QQuickItem *knob = findByName(window->contentItem(), QStringLiteral("knob_cutoff"));
    QVERIFY2(knob, "knob_cutoff not found");
    const double before = m.param(QStringLiteral("cutoff"));
    c = knob->mapToScene(QPointF(knob->width() / 2, 40));
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, c.toPoint());
    QTest::qWait(40);
    QTest::mouseMove(window, c.toPoint() - QPoint(0, 60));
    QTest::qWait(60);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, c.toPoint() - QPoint(0, 60));
    QTest::qWait(100);
    QVERIFY2(m.param(QStringLiteral("cutoff")) > before * 1.05,
             qPrintable(QString("cutoff %1 -> %2").arg(before).arg(m.param(QStringLiteral("cutoff")))));

    // double-clicking the knob resets it to the factory default
    c = knob->mapToScene(QPointF(knob->width() / 2, 40));
    QTest::mouseDClick(window, Qt::LeftButton, Qt::NoModifier, c.toPoint());
    QTest::qWait(100);
    QCOMPARE(m.param(QStringLiteral("cutoff")), 3500.0);
}

void QmlWiringTests::keyboardMouseAndKeys()
{
    QTemporaryDir tmp;
    prepareEnv(tmp);
    SynthModel m;
    QQmlApplicationEngine engine;
    QQuickWindow *window = loadMain(m, engine, tmp);
    QVERIFY(window);

    QSignalSpy spy(&m, &SynthModel::noteActivity);

    // mouse on the on-screen key C4
    QQuickItem *key = findByName(window->contentItem(), QStringLiteral("key_60"));
    QVERIFY2(key, "key_60 not found");
    const QPointF kc = key->mapToScene(QPointF(key->width() / 2, key->height() * 0.85));
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, kc.toPoint());
    QTest::qWait(60);
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(0).toInt(), 60);
    QCOMPARE(spy.at(0).at(1).toBool(), true);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, kc.toPoint());
    QTest::qWait(60);
    QCOMPARE(spy.count(), 2);
    QCOMPARE(spy.at(1).at(1).toBool(), false);

    // computer key Z plays C4, releases; octave up -> C5 (72)
    QTest::keyPress(window, Qt::Key_Z);
    QTest::qWait(60);
    QCOMPARE(spy.at(2).at(0).toInt(), 60);
    QCOMPARE(spy.at(2).at(1).toBool(), true);
    QTest::keyRelease(window, Qt::Key_Z);
    QTest::qWait(60);

    QQuickItem *up = findByName(window->contentItem(), QStringLiteral("octaveUp"));
    QVERIFY(up);
    const QPointF uc = up->mapToScene(QPointF(up->width() / 2, up->height() / 2));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, uc.toPoint());
    QTest::qWait(80);
    QCOMPARE(m.octave(), 5);
    spy.clear();
    QTest::keyPress(window, Qt::Key_Z);
    QTest::qWait(60);
    QCOMPARE(spy.at(0).at(0).toInt(), 72);
    QTest::keyRelease(window, Qt::Key_Z);
    QTest::qWait(60);

    // Octave changed while the key is held: the release must still target
    // the note that was pressed (72), not the same key at the new octave.
    spy.clear();
    QTest::keyPress(window, Qt::Key_Z);
    QTest::qWait(60);
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(0).toInt(), 72);
    QCOMPARE(spy.at(0).at(1).toBool(), true);
    QTest::keyPress(window, Qt::Key_Minus);
    QTest::qWait(80);
    QCOMPARE(m.octave(), 4);
    QTest::keyRelease(window, Qt::Key_Z);
    QTest::qWait(60);
    QCOMPARE(spy.count(), 2);
    QCOMPARE(spy.at(1).at(0).toInt(), 72);
    QCOMPARE(spy.at(1).at(1).toBool(), false);
}

void QmlWiringTests::arpPresetStrip()
{
    QTemporaryDir tmp;
    prepareEnv(tmp);
    SynthModel m;
    QQmlApplicationEngine engine;
    QQuickWindow *window = loadMain(m, engine, tmp);
    QVERIFY2(window, "Main.qml failed to load");

    // the preset strip is built from the model's built-in list
    QVERIFY(findByName(window->contentItem(), QStringLiteral("arpStatus")));
    QVERIFY(findByName(window->contentItem(), QStringLiteral("arpPreset_0")));
    QVERIFY(findByName(window->contentItem(), QStringLiteral("arpPreset_7")));
    QVERIFY(!m.arpOn());

    // clicking "Berlin School" (index 2: up-down, 128 bpm, 1/16, gate 60)
    QQuickItem *berlin = findByName(window->contentItem(), QStringLiteral("arpPreset_2"));
    QVERIFY2(berlin, "arpPreset_2 not found");
    const QPointF c = berlin->mapToScene(QPointF(berlin->width() / 2, berlin->height() / 2));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, c.toPoint());
    QTest::qWait(100);
    QVERIFY(m.arpOn());
    QCOMPARE(m.param(QStringLiteral("arp_mode")), 2.0);
    QCOMPARE(m.param(QStringLiteral("arp_bpm")), 128.0);
    QCOMPARE(m.arpPresetName(), QStringLiteral("Berlin School"));

    // changing the patch afterwards does not disturb the preset match
    m.setParam(QStringLiteral("cutoff"), 900.0);
    QCOMPARE(m.arpPresetName(), QStringLiteral("Berlin School"));
}

// While hurukey_synth is a hururack slot (fake hururack answering slot 0),
// the real pickers from Main.qml must be disabled and dimmed, the rack hint
// visible, and the refresh button disabled. A fake hururack exiting 1
// leaves them enabled, exactly as today.
void QmlWiringTests::rackedLocksPickers()
{
    QTemporaryDir tmp;
    prepareEnv(tmp);
    const QString bindir = tmp.path() + "/bin";
    auto rewrite = [&bindir](const QString &name, const QString &body) {
        QFile f(bindir + "/" + name);
        QVERIFY2(f.open(QIODevice::WriteOnly | QIODevice::Truncate), qPrintable(name));
        QTextStream ts(&f);
        ts << "#!/bin/sh\n" << body << "\n";
        ts.flush();
        f.close();
        QVERIFY(QFile::setPermissions(bindir + "/" + name,
                                      QFileInfo(bindir + "/" + name).permissions()
                                          | QFileDevice::ExeOwner));
    };
    rewrite(QStringLiteral("hururack"),
            QStringLiteral("if [ \"$1\" = --slot-of ]; then echo 0; exit 0; fi; exit 1"));
    rewrite(QStringLiteral("hururack-ctl"),
            QStringLiteral("case \"$1\" in\n"
                           "  status) echo 'conf:     /tmp/90-hururack-sink.conf' ; echo 'target:   dryrun.sink' ; echo 'input:    system' ; echo 'bypassed: no' ;;\n"
                           "  sources|sinks) exit 0 ;;\n"
                           "esac"));

    SynthModel m;
    QQmlApplicationEngine engine;
    QQuickWindow *window = loadMain(m, engine, tmp);
    QVERIFY2(window, "Main.qml failed to load");

    QQuickItem *inPicker = findByName(window->contentItem(), QStringLiteral("inputPicker"));
    QQuickItem *outPicker = findByName(window->contentItem(), QStringLiteral("outputPicker"));
    QQuickItem *refresh = findByName(window->contentItem(), QStringLiteral("devicesRefresh"));
    QQuickItem *hint = findByName(window->contentItem(), QStringLiteral("rackHint"));
    QVERIFY2(inPicker && outPicker && refresh && hint, "picker row not found");

    QTRY_VERIFY_WITH_TIMEOUT(m.racked(), 5000);
    QCOMPARE(m.rackSlot(), 0);
    QTRY_VERIFY_WITH_TIMEOUT(!inPicker->property("enabled").toBool(), 3000);
    QVERIFY(!outPicker->property("enabled").toBool());
    QVERIFY(!refresh->property("enabled").toBool());
    QVERIFY(qAbs(inPicker->property("opacity").toDouble() - 0.45) < 0.01);
    QVERIFY(hint->property("visible").toBool());
    QVERIFY2(hint->property("text").toString().contains(QStringLiteral("slot 1")),
             qPrintable(hint->property("text").toString()));
    QVERIFY2(hint->property("text").toString().contains(QStringLiteral("hururack")),
             qPrintable(hint->property("text").toString()));

    rewrite(QStringLiteral("hururack"), QStringLiteral("exit 1"));
    m.refreshChain();
    QTRY_VERIFY_WITH_TIMEOUT(!m.racked(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(inPicker->property("enabled").toBool(), 3000);
    QVERIFY(outPicker->property("enabled").toBool());
    QVERIFY(refresh->property("enabled").toBool());
    QVERIFY(!hint->property("visible").toBool());
}

QTEST_MAIN(QmlWiringTests)
#include "qml_wiring_tests.moc"
