/*****************************************************************************
** QblueMSX - the mixers' controls
**
** Level meter, fader, pan knob and mute / solo toggles shared by the
** detailed mixer and the Live MIDI Mixer; the engine's volume curve and
** the figures their tooltips show in the mono font.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#ifndef QT_MIXER_WIDGETS_H
#define QT_MIXER_WIDGETS_H

#include "QtApp.h"

#include <QDial>
#include <QElapsedTimer>
#include <QFrame>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QToolButton>
#include <QToolTip>
#include <QWheelEvent>

#include <cmath>
#include <functional>
#include <utility>
#include <vector>

namespace qbm {

/* The engine's curve: 100 is unity, each step a third of a dB, the bottom
** pulled to silence. */
inline double volumeGain(int v)
{
    double bottom = pow(10.0, -100 / 60.0);
    return v >= 100 ? 1.0 : (pow(10.0, (v - 100) / 60.0) - bottom) / (1.0 - bottom);
}

inline QString volumeText(int v)
{
    double g = volumeGain(v);
    return g <= 0.0 ? QStringLiteral("-∞ dB") : QString::asprintf("%.1f dB", 20.0 * log10(g));
}

/* A figure for a tooltip in the mono font, right-aligned in `width`
** characters so its digits stay put while a control moves. */
inline QString figureTip(const QString& text, int width)
{
    QString t = text.rightJustified(width).toHtmlEscaped();
    return QString("<span style=\"font-family:'%1'; white-space:pre\">%2</span>")
           .arg(monoFont().family(), t);
}

inline QString volumeTip(int v) { return figureTip(volumeText(v), 8); }

inline int volumeForDb(double db)
{
    double bottom = pow(10.0, -100 / 60.0);
    return (int)floor(100 + 60 * log10(pow(10.0, db / 20.0) * (1.0 - bottom) + bottom) + 0.5);
}

inline QString panText(int pan)
{
    if (pan == 50) return QStringLiteral("C");
    return QString::asprintf("%c%d", pan < 50 ? 'L' : 'R', (pan < 50 ? 50 - pan : pan - 50) * 2);
}

inline QColor hex(unsigned int c) { return QColor((c >> 16) & 0xff, (c >> 8) & 0xff, c & 0xff); }

/* A colour readable as ink on this palette: the chip colours are light, made
** for a dark window. */
inline QColor ink(const QColor& c, const QPalette& pal)
{
    return isDarkPalette(pal) ? c : c.darker(165);
}

/* ---- widgets -------------------------------------------------------------------- */

/* A vertical level meter of one or two channels: green, amber from -6 dB-ish
** (75 %), red at the top; a peak line that holds a second, then falls. */
class Meter : public QWidget {
public:
    Meter(int channels, QWidget* parent = nullptr) : QWidget(parent), channels(channels)
    {
        setAttribute(Qt::WA_OpaquePaintEvent, false);
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    }

    void setLevels(int a, int b = 0)
    {
        int v[2] = { qBound(0, a, 100), qBound(0, b, 100) };
        qint64 now = clock();
        bool changed = false;
        for (int i = 0; i < channels; i++) {
            if (v[i] != level[i]) { level[i] = v[i]; changed = true; }
            if (v[i] >= peak[i]) { peak[i] = v[i]; peakAt[i] = now; changed = true; }
            else if (now - peakAt[i] > 1000 && peak[i] > 0) { peak[i] = qMax(v[i], peak[i] - 2); changed = true; }
        }
        if (changed) update();
    }

    void setDimmed(bool d) { if (d != dimmed) { dimmed = d; update(); } }

    QSize sizeHint() const override { return QSize(channels * barW() + (channels - 1) * 2, 90); }
    QSize minimumSizeHint() const override { return QSize(sizeHint().width(), 40); }

protected:
    int barW() const { return qMax(4, fontMetrics().height() / 4); }

    static qint64 clock()
    {
        static QElapsedTimer t;
        if (!t.isValid()) t.start();
        return t.elapsed();
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        int w = barW(), h = height();
        QLinearGradient g(0, h, 0, 0);
        g.setColorAt(0.0, QColor(0x2e, 0xa0, 0x43));
        g.setColorAt(0.70, QColor(0x3f, 0xb9, 0x50));
        g.setColorAt(0.76, QColor(0xd2, 0x99, 0x22));
        g.setColorAt(0.90, QColor(0xe3, 0xb3, 0x41));
        g.setColorAt(0.93, QColor(0xf8, 0x51, 0x49));
        g.setColorAt(1.0, QColor(0xff, 0x6b, 0x60));
        for (int i = 0; i < channels; i++) {
            QRectF r(i * (w + 2), 0, w, h);
            p.setPen(Qt::NoPen);
            p.setBrush(isDarkPalette(palette()) ? QColor(0x14, 0x16, 0x19) : palette().color(QPalette::Window).darker(122));
            p.drawRoundedRect(r, 2, 2);
            int lit = h * level[i] / 100;
            if (lit > 0) {
                p.setOpacity(dimmed ? 0.35 : 1.0);
                p.setBrush(g);
                p.drawRoundedRect(QRectF(r.x(), h - lit, w, lit), 2, 2);
                p.setOpacity(1.0);
            }
            if (peak[i] > 0) {
                int y = h - h * peak[i] / 100;
                p.fillRect(QRectF(r.x(), qBound(0, y, h - 2), w, 2),
                           peak[i] >= 93 ? QColor(0xff, 0x6b, 0x60) : QColor(0xe6, 0xed, 0xf3));
            }
        }
    }

private:
    int channels;
    int level[2] = { 0, 0 }, peak[2] = { 0, 0 };
    qint64 peakAt[2] = { 0, 0 };
    bool dimmed = false;
};

/* A vertical fader, by default 0..100 on the engine's curve with dB marks
** and a unity tick; setRange, setMarks and setTipText make it another
** scale. Double click (or right click) goes back to `reset`; the wheel and
** arrow keys step it. */
class Fader : public QWidget {
public:
    Fader(int reset, bool marks, QWidget* parent = nullptr) : QWidget(parent), reset(reset), marks(marks)
    {
        setFocusPolicy(Qt::WheelFocus);
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    }

    std::function<void(int)> changed;

    /* 0..top, no unity tick. */
    void setRange(int t) { top = qMax(1, t); unity = -1; update(); }
    /* Labels beside the track at those values (an empty list: none). */
    void setMarks(const std::vector<std::pair<QString, int>>& m)
    {
        marks = !m.empty();
        markList = m;
        updateGeometry();
        update();
    }
    /* The tooltip for a value, rich text (see figureTip). */
    void setTipText(std::function<QString(int)> f) { tipText = std::move(f); setToolTip(tip()); }

    void setValue(int v)
    {
        v = qBound(0, v, top);
        if (v == value || dragging) return;
        value = v;
        setToolTip(tip());
        update();
    }

    QSize sizeHint() const override
    {
        int mark = 0;
        if (marks) {
            QFont f = font();
            f.setPointSizeF(f.pointSizeF() * 0.75);
            QFontMetrics fm(f);
            for (const auto& m : markList) mark = qMax(mark, fm.horizontalAdvance(m.first));
            mark += 4;
        }
        return QSize(mark + capW(), 90);
    }
    QSize minimumSizeHint() const override { return QSize(sizeHint().width(), 50); }

protected:
    int capW() const { return qMax(12, fontMetrics().height() * 3 / 4); }
    int capH() const { return qMax(8, fontMetrics().height() / 2); }
    int trackX() const { return width() - capW() / 2; }
    int yFor(int v) const { return capH() / 2 + (top - v) * (height() - capH()) / top; }
    int valueAt(int y) const
    {
        int span = qMax(1, height() - capH());
        return qBound(0, (int)lround(top - (y - capH() / 2) * (double)top / span), top);
    }
    QString tip() const { return tipText ? tipText(value) : volumeTip(value); }
    int step(int percent) const { return qMax(1, top * percent / 100); }

    void set(int v)
    {
        v = qBound(0, v, top);
        if (v == value) return;
        value = v;
        setToolTip(tip());
        update();
        if (changed) changed(value);
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QPalette& pal = palette();
        bool on = isEnabled();
        int x = trackX();
        /* marks */
        if (marks) {
            QFont f = font();
            f.setPointSizeF(f.pointSizeF() * 0.75);
            p.setFont(f);
            p.setPen(pal.color(QPalette::PlaceholderText));
            int right = x - capW() / 2 - 3;
            for (const auto& k : markList) {
                int y = yFor(k.second);
                p.drawText(QRect(0, y - 8, right, 16), Qt::AlignRight | Qt::AlignVCenter, k.first);
            }
        }
        /* track, lit below the cap */
        QColor groove = pal.color(QPalette::Mid);
        p.setPen(Qt::NoPen);
        p.setBrush(isDarkPalette(pal) ? QColor(0x14, 0x16, 0x19) : groove);
        p.drawRoundedRect(QRectF(x - 2, capH() / 2, 4, height() - capH()), 2, 2);
        QColor fill = accentColor();
        if (!on) fill.setAlphaF(0.35);
        p.setBrush(fill);
        int cy = yFor(value);
        p.drawRoundedRect(QRectF(x - 2, cy, 4, height() - capH() / 2 - cy), 2, 2);
        /* unity tick */
        if (unity >= 0) {
            p.setPen(QPen(pal.color(QPalette::PlaceholderText), 1));
            int uy = yFor(unity);
            p.drawLine(x - capW() / 2, uy, x - capW() / 2 + 3, uy);
        }
        /* cap */
        QRectF cap(x - capW() / 2.0 + 0.5, cy - capH() / 2.0 + 0.5, capW() - 1, capH() - 1);
        QLinearGradient g(cap.topLeft(), cap.bottomLeft());
        QColor top = pal.color(QPalette::Button).lighter(isDarkPalette(pal) ? 160 : 105);
        g.setColorAt(0, top);
        g.setColorAt(1, pal.color(QPalette::Button));
        p.setBrush(g);
        p.setPen(QPen(hasFocus() ? accentColor() : pal.color(QPalette::Shadow), 1));
        p.setOpacity(on ? 1.0 : 0.5);
        p.drawRoundedRect(cap, 3, 3);
        p.setPen(QPen(pal.color(QPalette::ButtonText), 1.5));
        p.drawLine(QPointF(cap.left() + 3, cy), QPointF(cap.right() - 3, cy));
    }

    void mousePressEvent(QMouseEvent* e) override
    {
        if (e->button() == Qt::RightButton) { set(reset); return; }
        if (e->button() != Qt::LeftButton) return;
        int y = e->position().toPoint().y();
        int cy = yFor(value);
        grabOffset = qAbs(y - cy) <= capH() ? y - cy : 0;
        if (grabOffset == 0 && !(e->modifiers() & Qt::ShiftModifier)) set(valueAt(y));
        dragging = true;
        fine = -1;
        QToolTip::showText(e->globalPosition().toPoint(), tip(), this);
    }

    /* Shift: a tenth of the speed, from where the drag is now. */
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (!dragging) return;
        qreal y = e->position().y();
        int shift = (e->modifiers() & Qt::ShiftModifier) ? 1 : 0;
        if (shift != fine) {
            /* from here on, the cap keeps its place under the pointer */
            if (fine == 1) grabOffset = (int)y - yFor(value);
            fine = shift;
            anchorPos = y;
            anchorValue = value;
        }
        int v;
        if (fine) {
            qreal perPx = (qreal)top / qMax(1, height() - capH());
            v = (int)lround(anchorValue - (y - anchorPos) * perPx / 10);
        }
        else {
            v = valueAt((int)y - grabOffset);
        }
        dragging = false;
        set(v);
        dragging = true;
        QToolTip::showText(e->globalPosition().toPoint(), tip(), this);
    }

    void mouseReleaseEvent(QMouseEvent*) override { dragging = false; }
    void mouseDoubleClickEvent(QMouseEvent*) override { set(reset); }

    void wheelEvent(QWheelEvent* e) override
    {
        /* Shift may turn the wheel sideways */
        int d = e->angleDelta().y() != 0 ? e->angleDelta().y() : e->angleDelta().x();
        int steps = d / 120;
        if (steps == 0) steps = d > 0 ? 1 : d < 0 ? -1 : 0;
        set(value + steps * ((e->modifiers() & Qt::ShiftModifier) ? 1 : step(3)));
        e->accept();
    }

    void keyPressEvent(QKeyEvent* e) override
    {
        switch (e->key()) {
        case Qt::Key_Up:       set(value + 1); break;
        case Qt::Key_Down:     set(value - 1); break;
        case Qt::Key_PageUp:   set(value + step(10)); break;
        case Qt::Key_PageDown: set(value - step(10)); break;
        case Qt::Key_Home:     set(reset); break;
        default: QWidget::keyPressEvent(e);
        }
    }

    void focusInEvent(QFocusEvent*) override { update(); }
    void focusOutEvent(QFocusEvent*) override { update(); }

private:
    int value = -1, reset;
    bool marks, dragging = false;
    int grabOffset = 0;
    int top = 100, unity = 100;
    int fine = -1;                  /* the drag's mode: -1 not yet, 0 normal, 1 Shift */
    qreal anchorPos = 0, anchorValue = 0;
    std::vector<std::pair<QString, int>> markList {
        { "0", volumeForDb(0) }, { "-6", volumeForDb(-6) }, { "-12", volumeForDb(-12) }, { "-24", volumeForDb(-24) }
    };
    std::function<QString(int)> tipText;
};

/* A horizontal pan 0..100, lit from the centre towards the side it leans
** to; drag, wheel or arrow keys move it, a double (or right) click centres
** it; its figure shows in the tooltip in the mono font. */
class PanBar : public QWidget {
public:
    PanBar(QWidget* parent = nullptr) : QWidget(parent)
    {
        setFocusPolicy(Qt::WheelFocus);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    std::function<void(int)> changed;

    void setValue(int v)
    {
        v = qBound(0, v, 100);
        if (v == value || dragging) return;
        value = v;
        setToolTip(figureTip(panText(value), 3));
        update();
    }
    int current() const { return value; }

    QSize sizeHint() const override { return QSize(fontMetrics().height() * 4, capH() + 4); }
    QSize minimumSizeHint() const override { return QSize(fontMetrics().height() * 2, capH() + 4); }

protected:
    int capW() const { return qMax(8, fontMetrics().height() / 2); }
    int capH() const { return qMax(12, fontMetrics().height() * 3 / 4); }
    /* room for L and R at the ends */
    QFont sideFont() const { QFont f = font(); f.setPointSizeF(f.pointSizeF() * 0.75); return f; }
    int side() const { return QFontMetrics(sideFont()).horizontalAdvance("R") + 4; }
    int left() const { return side() + capW() / 2; }
    int span() const { return qMax(1, width() - 2 * left()); }
    int xFor(int v) const { return left() + v * span() / 100; }
    int valueAt(int x) const { return qBound(0, (int)lround((x - left()) * 100.0 / span()), 100); }

    void set(int v)
    {
        v = qBound(0, v, 100);
        if (v == value) return;
        value = v;
        setToolTip(figureTip(panText(value), 3));
        update();
        if (changed) changed(value);
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QPalette& pal = palette();
        bool on = isEnabled();
        int cy = height() / 2, x0 = left() - capW() / 2, x1 = width() - left() + capW() / 2;
        p.setFont(sideFont());
        p.setPen(pal.color(QPalette::PlaceholderText));
        p.drawText(QRect(0, 0, side(), height()), Qt::AlignLeft | Qt::AlignVCenter, "L");
        p.drawText(QRect(width() - side(), 0, side(), height()), Qt::AlignRight | Qt::AlignVCenter, "R");
        int mid = xFor(50), at = xFor(value);
        p.setPen(Qt::NoPen);
        p.setBrush(isDarkPalette(pal) ? QColor(0x14, 0x16, 0x19) : pal.color(QPalette::Window).darker(122));
        p.drawRoundedRect(QRectF(x0, cy - 2, x1 - x0, 4), 2, 2);
        QColor fill = accentColor();
        if (!on) fill.setAlphaF(0.35);
        p.setBrush(fill);
        p.drawRoundedRect(QRectF(qMin(mid, at), cy - 2, qAbs(at - mid), 4), 2, 2);
        /* the centre */
        p.setPen(QPen(pal.color(QPalette::PlaceholderText), 1));
        p.drawLine(mid, cy - capH() / 2, mid, cy - 4);
        p.drawLine(mid, cy + 4, mid, cy + capH() / 2);
        /* cap */
        QRectF cap(at - capW() / 2.0 + 0.5, cy - capH() / 2.0 + 0.5, capW() - 1, capH() - 1);
        QLinearGradient g(cap.topLeft(), cap.bottomLeft());
        g.setColorAt(0, pal.color(QPalette::Button).lighter(isDarkPalette(pal) ? 160 : 105));
        g.setColorAt(1, pal.color(QPalette::Button));
        p.setBrush(g);
        p.setPen(QPen(hasFocus() ? accentColor() : pal.color(QPalette::Shadow), 1));
        p.setOpacity(on ? 1.0 : 0.5);
        p.drawRoundedRect(cap, 3, 3);
        p.setPen(QPen(pal.color(QPalette::ButtonText), 1.5));
        p.drawLine(QPointF(at, cap.top() + 3), QPointF(at, cap.bottom() - 3));
    }

    void mousePressEvent(QMouseEvent* e) override
    {
        if (e->button() == Qt::RightButton) { set(50); return; }
        if (e->button() != Qt::LeftButton) return;
        int x = e->position().toPoint().x(), cx = xFor(value);
        grabOffset = qAbs(x - cx) <= capW() ? x - cx : 0;
        if (grabOffset == 0 && !(e->modifiers() & Qt::ShiftModifier)) set(valueAt(x));
        dragging = true;
        fine = -1;
        QToolTip::showText(e->globalPosition().toPoint(), figureTip(panText(value), 3), this);
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (!dragging) return;
        /* Shift: a tenth of the speed, from where the drag is now */
        qreal x = e->position().x();
        int shift = (e->modifiers() & Qt::ShiftModifier) ? 1 : 0;
        if (shift != fine) {
            if (fine == 1) grabOffset = (int)x - xFor(value);
            fine = shift;
            anchorPos = x;
            anchorValue = value;
        }
        int v = fine ? (int)lround(anchorValue + (x - anchorPos) * 100.0 / span() / 10)
                     : valueAt((int)x - grabOffset);
        dragging = false;
        set(v);
        dragging = true;
        QToolTip::showText(e->globalPosition().toPoint(), figureTip(panText(value), 3), this);
    }
    void mouseReleaseEvent(QMouseEvent*) override { dragging = false; }
    void mouseDoubleClickEvent(QMouseEvent*) override { set(50); }
    void wheelEvent(QWheelEvent* e) override
    {
        int d = e->angleDelta().y() != 0 ? e->angleDelta().y() : e->angleDelta().x();
        int n = (e->modifiers() & Qt::ShiftModifier) ? 1 : 2;
        set(value + (d > 0 ? n : d < 0 ? -n : 0));
        e->accept();
    }
    void keyPressEvent(QKeyEvent* e) override
    {
        switch (e->key()) {
        case Qt::Key_Left:  set(value - 1); break;
        case Qt::Key_Right: set(value + 1); break;
        case Qt::Key_Home:  set(50); break;
        default: QWidget::keyPressEvent(e);
        }
    }
    void focusInEvent(QFocusEvent*) override { update(); }
    void focusOutEvent(QFocusEvent*) override { update(); }

private:
    int value = -1, grabOffset = 0;
    bool dragging = false;
    int fine = -1;
    qreal anchorPos = 0, anchorValue = 0;
};

/* A small pan knob 0..100; double click centres it. */
class PanKnob : public QDial {
public:
    explicit PanKnob(QWidget* parent = nullptr) : QDial(parent)
    {
        setRange(0, 100);
        setNotchesVisible(false);
        setWrapping(false);
        int s = fontMetrics().height() * 3 / 2;
        setFixedSize(s, s);
    }
protected:
    void mouseDoubleClickEvent(QMouseEvent*) override { setValue(50); }
};

/* Mute and solo: small toggles, red and amber when on. */
inline QToolButton* toggle(const QString& text, const QColor& on, const QString& tip)
{
    auto* b = new QToolButton;
    b->setText(text);
    b->setCheckable(true);
    b->setToolTip(tip);
    b->setFocusPolicy(Qt::NoFocus);
    b->setAutoRaise(false);
    QFont f = b->font();
    f.setPointSizeF(f.pointSizeF() * 0.85);
    b->setFont(f);
    int h = b->fontMetrics().height() + 4;
    b->setFixedSize(h + 2, h);
    QColor text2 = on.lightness() > 150 ? QColor(0x2a, 0x21, 0x00) : Qt::white;
    b->setStyleSheet(QString("QToolButton:checked { background: %1; color: %2; border: 1px solid %3;"
                             " border-radius: 3px; font-weight: bold; }")
                     .arg(on.name(), text2.name(), on.darker(130).name()));
    return b;
}

inline QLabel* caption(const QString& text, const QColor& color, qreal scale = 0.8, bool bold = true)
{
    auto* l = new QLabel(text);
    QFont f = l->font();
    f.setPointSizeF(f.pointSizeF() * scale);
    f.setBold(bold);
    l->setFont(f);
    l->setAlignment(Qt::AlignHCenter | Qt::AlignVCenter);
    if (color.isValid()) {
        QPalette pal = l->palette();
        pal.setColor(QPalette::WindowText, color);
        l->setPalette(pal);
    }
    return l;
}

/* Secondary text that follows the palette when it changes. */
inline QLabel* dim(QLabel* l)
{
    l->setForegroundRole(QPalette::PlaceholderText);
    return l;
}

inline QFrame* rule(const QColor& c, int width)
{
    auto* f = new QFrame;
    f->setFixedHeight(2);
    if (width > 0) f->setFixedWidth(width);
    f->setAutoFillBackground(true);
    if (c.isValid()) {
        QPalette pal = f->palette();
        pal.setColor(QPalette::Window, c);
        f->setPalette(pal);
    }
    else {
        f->setBackgroundRole(QPalette::Highlight);
    }
    return f;
}

} // namespace qbm

#endif
