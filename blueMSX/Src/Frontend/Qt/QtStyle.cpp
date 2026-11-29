/*****************************************************************************
** QblueMSX - look shared by every window
**
** The desktop's own style and light or dark palette, with one accent of
** QblueMSX's own; JetBrains Mono (bundled) for numbers, registers and
** addresses; and line icons (Lucide, bundled as SVG) drawn in the palette's
** text colour at whatever size and pixel density they are shown.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "QtApp.h"

#include <QApplication>
#include <QFile>
#include <QFontDatabase>
#include <QIconEngine>
#include <QPainter>
#include <QPixmapCache>
#include <QProxyStyle>
#include <QStyleFactory>
#include <QStyleHints>
#include <QSvgRenderer>

#include "ToolHost.h"

/* Win32/ImGui/ImGuiTheme.h: the tool windows' look (Dear ImGui). */
void imguiThemeSetHostLook(int dark, unsigned int accentLight, unsigned int accentDark);

namespace qbm {

/* The accent: selection and focus behind white text (4.9:1), and a lighter
** tint where it is drawn as ink on a dark window (5.3:1 on #2B2B2B). */
static const QColor accentFill(0x2F, 0x6F, 0xD0);
static const QColor accentInkLight(0x2F, 0x6F, 0xD0);
static const QColor accentInkDark(0x6E, 0xA0, 0xEE);

static QString monoFamily;
static bool    applying = false;

bool isDarkPalette(const QPalette& pal)
{
    return pal.color(QPalette::Window).lightness() < 128;
}

QColor accentColor()
{
    return isDarkPalette(QApplication::palette()) ? accentInkDark : accentInkLight;
}

QFont monoFont(qreal pointSize)
{
    QFont f = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (!monoFamily.isEmpty()) f.setFamilies({ monoFamily, f.family() });
    f.setStyleHint(QFont::Monospace);
    f.setFixedPitch(true);
    if (pointSize > 0) f.setPointSizeF(pointSize);
    return f;
}

/* The desktop's palette with the accent laid over it. Only these roles are
** set: Qt resolves every other one against the desktop's palette, again
** whenever the desktop changes it. */
static void applyAccent()
{
    if (applying) return;
    applying = true;
    QPalette pal = QApplication::palette();
    bool dark = isDarkPalette(pal);
    QColor ink = dark ? accentInkDark : accentInkLight;
    for (QPalette::ColorGroup g : { QPalette::Active, QPalette::Inactive }) {
        pal.setColor(g, QPalette::Highlight, accentFill);
        pal.setColor(g, QPalette::HighlightedText, Qt::white);
        pal.setColor(g, QPalette::Accent, accentFill);
        pal.setColor(g, QPalette::Link, ink);
        pal.setColor(g, QPalette::LinkVisited, ink);
    }
    QColor muted = accentFill;
    muted.setAlphaF(0.45);
    pal.setColor(QPalette::Disabled, QPalette::Highlight, muted);
    pal.setColor(QPalette::Disabled, QPalette::Accent, muted);
    QApplication::setPalette(pal);
    QPixmapCache::clear();                  /* icons take the new ink */
    /* The tool windows (Dear ImGui) take the same light or dark and accent;
    ** on dark, filled controls use the lighter tint as Windows does. */
    imguiThemeSetHostLook(dark ? 1 : 0, accentInkLight.rgb() & 0xffffff, accentInkDark.rgb() & 0xffffff);
    applying = false;
}

/* The desktop's style, without icons on dialog buttons (a red cross on
** "Close" reads as an error). */
class AppStyle : public QProxyStyle {
public:
    using QProxyStyle::QProxyStyle;
    int styleHint(StyleHint hint, const QStyleOption* opt, const QWidget* w,
                  QStyleHintReturn* ret) const override
    {
        if (hint == SH_DialogButtonBox_ButtonsHaveIcons) return 0;
        return QProxyStyle::styleHint(hint, opt, w, ret);
    }
};

/* Watches the desktop switch between light and dark (or change palette). */
class PaletteWatcher : public QObject {
public:
    using QObject::QObject;
protected:
    bool eventFilter(QObject* o, QEvent* e) override
    {
        if (o == qApp && e->type() == QEvent::ApplicationPaletteChange && !applying) {
            QMetaObject::invokeMethod(qApp, []() { applyAccent(); }, Qt::QueuedConnection);
        }
        return false;
    }
};

void styleInit()
{
    /* The tools load it from memory; the data must outlive them. */
    static QByteArray monoData;
    QFile mono(":/fonts/JetBrainsMono.ttf");
    if (mono.open(QIODevice::ReadOnly)) {
        monoData = mono.readAll();
        toolHostSetMonoFont(monoData.constData(), (int)monoData.size());
    }

    int id = QFontDatabase::addApplicationFont(":/fonts/JetBrainsMono.ttf");
    if (id >= 0) {
        QStringList fam = QFontDatabase::applicationFontFamilies(id);
        if (!fam.isEmpty()) monoFamily = fam.first();
    }

    QString base = QApplication::style()->name();
    QApplication::setStyle(new AppStyle(QStyleFactory::create(base)));
    applyAccent();

    QObject::connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged,
                     qApp, [](Qt::ColorScheme) { applyAccent(); });
    qApp->installEventFilter(new PaletteWatcher(qApp));
}

QString cleanTitle(const char* text)
{
    QString s = QString::fromUtf8(text ? text : "").trimmed();
    while (s.endsWith(':')) s.chop(1);
    return s.trimmed();
}

/* ---- Icons --------------------------------------------------------------------- */

class LineIconEngine : public QIconEngine {
public:
    explicit LineIconEngine(const QString& name) : name(name)
    {
        QFile f(":/icons/" + name + ".svg");
        if (f.open(QIODevice::ReadOnly)) svg = f.readAll();
    }

    QIconEngine* clone() const override { return new LineIconEngine(*this); }
    QString key() const override { return QStringLiteral("qbm-line"); }
    QString iconName() override { return name; }
    bool isNull() override { return svg.isEmpty(); }

    void paint(QPainter* p, const QRect& rect, QIcon::Mode mode, QIcon::State state) override
    {
        qreal dpr = p->device() ? p->device()->devicePixelRatioF() : 1.0;
        p->drawPixmap(rect, scaledPixmap(rect.size(), mode, state, dpr));
    }

    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override
    {
        return scaledPixmap(size, mode, state, 1.0);
    }

    QPixmap scaledPixmap(const QSize& size, QIcon::Mode mode, QIcon::State, qreal scale) override
    {
        QColor ink = inkFor(mode);
        QSize px = (QSizeF(size) * scale).toSize();
        QString key = QString("qbm-icon:%1:%2x%3:%4").arg(name).arg(px.width()).arg(px.height()).arg(ink.rgba());
        QPixmap pm;
        if (QPixmapCache::find(key, &pm)) return pm;

        pm = QPixmap(px);
        pm.fill(Qt::transparent);
        QByteArray data = svg;
        data.replace("currentColor", ink.name(QColor::HexRgb).toLatin1());
        QSvgRenderer r(data);
        QPainter p(&pm);
        p.setOpacity(ink.alphaF());
        r.render(&p, QRectF(QPointF(0, 0), QSizeF(px)));
        p.end();
        pm.setDevicePixelRatio(scale);
        QPixmapCache::insert(key, pm);
        return pm;
    }

    QSize actualSize(const QSize& size, QIcon::Mode, QIcon::State) override
    {
        int s = qMin(size.width(), size.height());
        return QSize(s, s);
    }

private:
    static QColor inkFor(QIcon::Mode mode)
    {
        QPalette pal = QApplication::palette();
        switch (mode) {
        case QIcon::Disabled: return pal.color(QPalette::Disabled, QPalette::WindowText);
        case QIcon::Selected: return pal.color(QPalette::HighlightedText);
        default:              return pal.color(QPalette::WindowText);
        }
    }

    QString    name;
    QByteArray svg;
};

QIcon lineIcon(const char* name)
{
    return QIcon(new LineIconEngine(QString::fromLatin1(name)));
}

} // namespace qbm
