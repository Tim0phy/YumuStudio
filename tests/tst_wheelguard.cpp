#include <QtTest>

#include "wheelguard.h"

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QScrollBar>
#include <QScrollArea>
#include <QSlider>
#include <QVBoxLayout>

// The app-wide wheel guard must stop scroll-wheel events from silently
// editing combos/spin boxes (the "accidental value change" bug), while
// keeping wheel scrolling of the surrounding scroll area intact.
class WheelGuardTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() { installWheelGuard(); }

    void comboKeepsValueAndScrollsPage()
    {
        QWidget window;
        auto *outer = new QVBoxLayout(&window);
        auto *scroll = new QScrollArea(&window);
        auto *inner = new QWidget;
        auto *lay = new QVBoxLayout(inner);
        auto *combo = new QComboBox(inner);
        combo->addItems({QStringLiteral("甲"), QStringLiteral("乙"), QStringLiteral("丙"),
                         QStringLiteral("丁"), QStringLiteral("戊"), QStringLiteral("己")});
        combo->setCurrentIndex(0);
        lay->addWidget(combo);
        for (int i = 0; i < 40; ++i)
            lay->addWidget(new QLabel(QStringLiteral("row %1").arg(i), inner));
        scroll->setWidget(inner);
        scroll->setWidgetResizable(true);
        scroll->setFixedSize(320, 200);
        outer->addWidget(scroll);
        window.resize(340, 220);
        window.show();
        QTest::qWait(50);

        const int before = combo->currentIndex();
        const int scrollBefore = scroll->verticalScrollBar()->value();
        const QPoint global = combo->mapToGlobal(combo->rect().center());
        QWheelEvent event(QPointF(combo->rect().center()), QPointF(global),
                          QPoint(0, 0), QPoint(0, -120),
                          Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(combo, &event);

        QCOMPARE(combo->currentIndex(), before);
        QVERIFY(scroll->verticalScrollBar()->value() > scrollBefore);
    }

    void spinBoxKeepsValue()
    {
        QWidget window;
        auto *lay = new QVBoxLayout(&window);
        auto *spin = new QDoubleSpinBox(&window);
        spin->setRange(0.0, 100.0);
        spin->setValue(42.0);
        lay->addWidget(spin);
        window.resize(200, 120);
        window.show();
        QTest::qWait(50);

        const QPoint global = spin->mapToGlobal(spin->rect().center());
        QWheelEvent event(QPointF(spin->rect().center()), QPointF(global),
                          QPoint(0, 0), QPoint(0, -120),
                          Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(spin, &event);
        QCOMPARE(spin->value(), 42.0);
    }

    void comboWithoutScrollAreaIsSwallowed()
    {
        QWidget window; // no scroll area anywhere
        auto *lay = new QVBoxLayout(&window);
        auto *combo = new QComboBox(&window);
        combo->addItems({QStringLiteral("one"), QStringLiteral("two"), QStringLiteral("three")});
        combo->setCurrentIndex(1);
        lay->addWidget(combo);
        window.resize(200, 80);
        window.show();
        QTest::qWait(50);

        const QPoint global = combo->mapToGlobal(combo->rect().center());
        QWheelEvent event(QPointF(combo->rect().center()), QPointF(global),
                          QPoint(0, 0), QPoint(0, 120),
                          Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(combo, &event); // must not crash, must not change value
        QCOMPARE(combo->currentIndex(), 1);
    }

    void sliderStillScrolls()
    {
        // Sliders are deliberately NOT guarded: wheel-scrubbing them is an
        // intentional gesture and must keep working.
        QWidget window;
        auto *lay = new QVBoxLayout(&window);
        auto *slider = new QSlider(Qt::Horizontal, &window);
        slider->setRange(0, 100);
        slider->setValue(50);
        lay->addWidget(slider);
        window.resize(220, 60);
        window.show();
        QTest::qWait(50);

        const QPoint global = slider->mapToGlobal(slider->rect().center());
        QWheelEvent event(QPointF(slider->rect().center()), QPointF(global),
                          QPoint(0, 0), QPoint(0, 120),
                          Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(slider, &event);
        QVERIFY(slider->value() != 50);
    }
};

QTEST_MAIN(WheelGuardTest)
#include "tst_wheelguard.moc"
