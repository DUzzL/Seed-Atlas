#include "settingswidgets.h"

#include "glyphs.h"

#include <QApplication>
#include <QEnterEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>
#include <QVariantAnimation>

#include <cmath>

namespace {

QColor mix(const QColor& a, const QColor& b, qreal t)
{
    return QColor::fromRgbF(a.redF() + (b.redF() - a.redF()) * t,
                            a.greenF() + (b.greenF() - a.greenF()) * t,
                            a.blueF() + (b.blueF() - a.blueF()) * t,
                            a.alphaF() + (b.alphaF() - a.alphaF()) * t);
}

QColor withAlpha(QColor c, qreal a)
{
    c.setAlphaF(a);
    return c;
}

// the colours of the running theme, as the stylesheet uses them
struct Chrome
{
    QColor text, muted, accent, border, borderHover, card, window;
    explicit Chrome(const QWidget *)
    {
        using R = ThemePalette;
        const ThemePalette& c = activePalette();
        text = c[R::Text];
        muted = c[R::Muted];
        accent = c[R::Accent];
        border = c[R::Border];
        borderHover = c[R::BorderHover];
        card = c[R::Card];
        window = c[R::Window];
    }
};

// A sketch of the app (sidebar, text lines, a floating card, the input bar)
// in the colours of a palette.
void drawMockup(QPainter& p, const QRectF& r, const ThemePalette& c)
{
    using R = ThemePalette;
    const qreal u = r.width() / 100.0;
    p.setPen(Qt::NoPen);
    p.setBrush(c[R::Window]);
    p.drawRect(r);

    // sidebar
    const QRectF side(r.left(), r.top(), 22 * u, r.height());
    p.setBrush(c[R::Rail]);
    p.drawRect(side);
    p.setBrush(c[R::Border]);
    p.drawRect(QRectF(side.right(), r.top(), std::max<qreal>(1, 0.3 * u), r.height()));
    const qreal pill = 3.4 * u;
    p.setBrush(c[R::Input]);
    p.setPen(QPen(c[R::Border], 1));
    p.drawRoundedRect(QRectF(side.left() + 3 * u, r.top() + 4 * u, 16 * u, pill), pill / 2, pill / 2);
    p.setPen(Qt::NoPen);
    for (int i = 0; i < 3; i++)
    {
        p.setBrush(i == 0 ? c[R::ButtonHover] : c[R::Subtle]);
        p.drawRoundedRect(QRectF(side.left() + 3 * u, r.top() + (13 + 6.5 * i) * u, 16 * u, pill),
                          pill / 2, pill / 2);
    }

    // header button and text lines
    p.setBrush(c[R::Button]);
    p.drawRoundedRect(QRectF(r.left() + 48 * u, r.top() + 5 * u, 22 * u, 4.6 * u), 2.3 * u, 2.3 * u);
    p.setBrush(c[R::Border]);
    p.drawRoundedRect(QRectF(r.left() + 28 * u, r.top() + 16 * u, 34 * u, 2.6 * u), 1.3 * u, 1.3 * u);
    p.drawRoundedRect(QRectF(r.left() + 28 * u, r.top() + 22 * u, 26 * u, 2.6 * u), 1.3 * u, 1.3 * u);

    // floating card with three coloured dots
    const QRectF card(r.left() + 76 * u, r.top() + 4 * u, 20 * u, 24 * u);
    p.setBrush(c[R::Popup]);
    p.setPen(QPen(c[R::Border], 1));
    p.drawRoundedRect(card, 2.4 * u, 2.4 * u);
    p.setPen(Qt::NoPen);
    const QColor dots[3] = { c[R::Accent], mix(c[R::Accent], c[R::Text], 0.45), c[R::Danger] };
    for (int i = 0; i < 3; i++)
    {
        const qreal y = card.top() + (5.5 + 6.5 * i) * u;
        p.setBrush(dots[i]);
        p.drawEllipse(QPointF(card.left() + 4 * u, y), 0.9 * u, 0.9 * u);
        p.setBrush(c[R::Border]);
        p.drawRoundedRect(QRectF(card.left() + 7 * u, y - 0.9 * u, 9 * u, 1.8 * u), 0.9 * u, 0.9 * u);
    }

    // input bar with the accent button
    const QRectF bar(r.left() + 27 * u, r.bottom() - 13 * u, 68 * u, 8 * u);
    p.setBrush(c[R::Input]);
    p.setPen(QPen(c[R::Border], 1));
    p.drawRoundedRect(bar, 2.4 * u, 2.4 * u);
    p.setPen(Qt::NoPen);
    p.setBrush(c[R::Subtle]);
    p.drawRoundedRect(QRectF(bar.left() + 2 * u, bar.center().y() - 1 * u, 22 * u, 2 * u), 1 * u, 1 * u);
    p.setBrush(c[R::Accent]);
    p.drawEllipse(QPointF(bar.right() - 4.4 * u, bar.center().y()), 2.4 * u, 2.4 * u);
}

void drawOrb(QPainter& p, const QPointF& c, qreal r, const ThemePalette& t, bool dark)
{
    using R = ThemePalette;
    p.setPen(Qt::NoPen);
    if (!dark)
    {
        QRadialGradient g(c + QPointF(-0.35 * r, -0.4 * r), 1.45 * r);
        g.setColorAt(0.0, QColor(Qt::white));
        g.setColorAt(0.35, mix(t[R::Surface], t[R::AccentSoft], 0.6));
        g.setColorAt(0.75, mix(t[R::AccentSoft], t[R::Accent], 0.75));
        g.setColorAt(1.0, t[R::Accent]);
        p.setBrush(g);
        p.drawEllipse(c, r, r);
    }
    else
    {
        QRadialGradient g(c + QPointF(0.3 * r, 0.35 * r), 1.35 * r);
        g.setColorAt(0.0, t[R::Accent]);
        g.setColorAt(0.45, mix(t[R::Accent], t[R::Window], 0.55));
        g.setColorAt(1.0, t[R::Window]);
        p.setBrush(g);
        p.drawEllipse(c, r, r);
        QRadialGradient shine(c + QPointF(-0.4 * r, -0.45 * r), 0.8 * r);
        shine.setColorAt(0.0, QColor(255, 255, 255, 40));
        shine.setColorAt(1.0, QColor(255, 255, 255, 0));
        p.setBrush(shine);
        p.drawEllipse(c, r, r);
    }
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(withAlpha(dark ? QColor(Qt::white) : QColor(Qt::black), 0.08), 1));
    p.drawEllipse(c, r - 0.5, r - 0.5);
}

} // namespace

// ---------------------------------------------------------------- toggle

ToggleSwitch::ToggleSwitch(QWidget *parent) : QAbstractButton(parent)
{
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    anim = new QVariantAnimation(this);
    anim->setDuration(140);
    anim->setEasingCurve(QEasingCurve::OutCubic);
    connect(anim, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
        pos = v.toReal();
        update();
    });
    connect(this, &QAbstractButton::toggled, this, &ToggleSwitch::animateTo);
}

QSize ToggleSwitch::sizeHint() const
{
    return QSize(40, 24);
}

void ToggleSwitch::animateTo(bool on)
{
    anim->stop();
    if (!isVisible())
    {
        pos = on ? 1 : 0;
        update();
        return;
    }
    anim->setStartValue(pos);
    anim->setEndValue(on ? 1.0 : 0.0);
    anim->start();
}

void ToggleSwitch::enterEvent(QEnterEvent *e)
{
    hover = true;
    update();
    QAbstractButton::enterEvent(e);
}

void ToggleSwitch::leaveEvent(QEvent *e)
{
    hover = false;
    update();
    QAbstractButton::leaveEvent(e);
}

void ToggleSwitch::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QPalette pal = palette();
    const QColor accent = pal.color(QPalette::Highlight);
    const QColor knobOn = pal.color(QPalette::HighlightedText);
    const QColor off = pal.color(QPalette::Mid);
    const QColor text = pal.color(QPalette::Text);
    if (!isEnabled())
        p.setOpacity(0.4);

    const QRectF track = QRectF(rect()).adjusted(2, 3, -2, -3);
    const qreal rad = track.height() / 2;
    QColor fill = mix(hover ? off.lighter(115) : off, accent, pos);
    p.setPen(Qt::NoPen);
    p.setBrush(fill);
    p.drawRoundedRect(track, rad, rad);
    if (hasFocus())
    {
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(withAlpha(accent, 0.6), 2));
        p.drawRoundedRect(track.adjusted(-1.5, -1.5, 1.5, 1.5), rad + 1.5, rad + 1.5);
        p.setPen(Qt::NoPen);
    }
    const qreal kr = rad - 3;
    const qreal x = track.left() + rad + (track.width() - 2 * rad) * pos;
    p.setBrush(mix(mix(text, off, 0.15), knobOn, pos));
    p.drawEllipse(QPointF(x, track.center().y()), kr, kr);
}

// ---------------------------------------------------------- scheme cards

SchemeCard::SchemeCard(Kind kind, const QString& label, QWidget *parent)
    : QAbstractButton(parent), kind(kind)
{
    setText(label);
    setCheckable(true);
    setAutoExclusive(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    light = themePalette(defaultThemeId(), false);
    dark = themePalette(defaultThemeId(), true);
}

void SchemeCard::setPalettes(const ThemePalette& l, const ThemePalette& d)
{
    light = l;
    dark = d;
    update();
}

QSize SchemeCard::sizeHint() const
{
    return QSize(220, 168);
}

QSize SchemeCard::minimumSizeHint() const
{
    return QSize(150, 168);
}

void SchemeCard::enterEvent(QEnterEvent *e)
{
    hover = true;
    update();
    QAbstractButton::enterEvent(e);
}

void SchemeCard::leaveEvent(QEvent *e)
{
    hover = false;
    update();
    QAbstractButton::leaveEvent(e);
}

void SchemeCard::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const Chrome ch(this);
    const QRectF outer = QRectF(rect()).adjusted(1.5, 1.5, -1.5, -1.5);
    p.setBrush(ch.card);
    p.setPen(QPen(isChecked() ? ch.accent : hover ? ch.borderHover : ch.border,
                  isChecked() ? 2.5 : 1));
    p.drawRoundedRect(outer, 12, 12);

    const qreal labelH = 34;
    QRectF shot = outer.adjusted(12, 12, -12, -labelH);
    // the sketch keeps the proportions of a window
    const qreal h = std::min(shot.height(), shot.width() * 0.56);
    shot.setTop(shot.top() + (shot.height() - h) / 2);
    shot.setHeight(h);

    QPainterPath clip;
    clip.addRoundedRect(shot, 7, 7);
    p.save();
    p.setClipPath(clip);
    if (kind == System)
    {
        drawMockup(p, shot, dark);
        p.save();
        p.setClipRect(QRectF(shot.left(), shot.top(), shot.width() / 2, shot.height()),
                      Qt::IntersectClip);
        drawMockup(p, shot, light);
        p.restore();
    }
    else
    {
        drawMockup(p, shot, kind == Light ? light : dark);
    }
    p.restore();
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(ch.border, 1));
    p.drawRoundedRect(shot, 7, 7);

    QFont f = font();
    if (isChecked())
        f.setWeight(QFont::DemiBold);
    p.setFont(f);
    p.setPen(isChecked() ? ch.text : ch.muted);
    p.drawText(QRectF(outer.left(), outer.bottom() - labelH, outer.width(), labelH - 6),
               Qt::AlignCenter, text());

    if (hasFocus())
    {
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(withAlpha(ch.accent, 0.5), 2, Qt::DotLine));
        p.drawRoundedRect(outer.adjusted(3, 3, -3, -3), 10, 10);
    }
}

// ----------------------------------------------------------- theme cards

ThemeCard::ThemeCard(const ThemeInfo& theme, QWidget *parent)
    : QWidget(parent), id(theme.id), name(theme.name)
{
    setMouseTracking(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setAccessibleName(name);
    setState(false, false, 100);
}

void ThemeCard::setState(bool l, bool d, int contrast)
{
    lightActive = l;
    darkActive = d;
    light = themePalette(id, false, contrast);
    dark = themePalette(id, true, contrast);
    update();
}

QSize ThemeCard::sizeHint() const
{
    return QSize(240, 150);
}

QSize ThemeCard::minimumSizeHint() const
{
    return QSize(180, 150);
}

QRectF ThemeCard::orbRect(int which) const
{
    const qreal r = 30, gap = 22;
    const qreal cx = width() / 2.0 + (which == 0 ? -(r + gap / 2) : (r + gap / 2));
    const qreal cy = 22 + r;
    return QRectF(cx - r, cy - r, 2 * r, 2 * r);
}

int ThemeCard::hitOrb(const QPointF& pt) const
{
    for (int i = 0; i < 2; i++)
    {
        const QRectF o = orbRect(i);
        const QPointF d = pt - o.center();
        if (std::hypot(d.x(), d.y()) <= o.width() / 2 + 5)
            return i;
    }
    return -1;
}

int ThemeCard::modeAt(const QPointF& pt) const
{
    const int orb = hitOrb(pt);
    return orb == 0 ? LightOnly : orb == 1 ? DarkOnly : Both;
}

void ThemeCard::mouseMoveEvent(QMouseEvent *e)
{
    const int orb = hitOrb(e->position());
    if (orb != hoverOrb || !hover)
    {
        hoverOrb = orb;
        hover = true;
        update();
    }
}

void ThemeCard::leaveEvent(QEvent *)
{
    hover = false;
    hoverOrb = -1;
    update();
}

void ThemeCard::mousePressEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton)
    {
        pressMode = modeAt(e->position());
        setFocus(Qt::MouseFocusReason);
    }
}

void ThemeCard::mouseReleaseEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton && pressMode >= 0 && rect().contains(e->position().toPoint())
        && modeAt(e->position()) == pressMode)
        emit chosen(id, pressMode);
    pressMode = -1;
}

void ThemeCard::keyPressEvent(QKeyEvent *e)
{
    if (e->key() == Qt::Key_Space || e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter)
        emit chosen(id, Both);
    else
        QWidget::keyPressEvent(e);
}

bool ThemeCard::event(QEvent *e)
{
    if (e->type() == QEvent::ToolTip)
    {
        QHelpEvent *he = static_cast<QHelpEvent*>(e);
        const int mode = modeAt(he->pos());
        const QString tip = mode == LightOnly ? tr("Use for light mode")
            : mode == DarkOnly ? tr("Use for dark mode") : tr("Use for both light and dark");
        QToolTip::showText(he->globalPos(), tip, this);
        return true;
    }
    if (e->type() == QEvent::FocusIn || e->type() == QEvent::FocusOut)
        update();
    return QWidget::event(e);
}

void ThemeCard::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const Chrome ch(this);
    const QRectF outer = QRectF(rect()).adjusted(1, 1, -1, -1);
    const bool active = lightActive || darkActive;
    p.setBrush(ch.card);
    p.setPen(QPen(hover && hoverOrb < 0 ? ch.borderHover : ch.border, 1));
    p.drawRoundedRect(outer, 12, 12);

    for (int i = 0; i < 2; i++)
    {
        const QRectF o = orbRect(i);
        const bool on = i == 0 ? lightActive : darkActive;
        const qreal r = o.width() / 2;
        if (on || hoverOrb == i)
        {
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(on ? ch.accent : ch.muted, on ? 2.5 : 1.5));
            p.drawEllipse(o.center(), r + 5, r + 5);
        }
        drawOrb(p, o.center(), r, i == 0 ? light : dark, i == 1);
        if (on)
        {
            // a badge with a sun or a moon
            const QPointF b = o.center() + QPointF(0.72 * r, 0.72 * r);
            p.setBrush(ch.card);
            p.setPen(QPen(ch.border, 1));
            p.drawEllipse(b, 10, 10);
            const int side = 14;
            const QPixmap glyph = glyphPixmap(i == 0 ? "set_sun" : "set_moon", ch.text, side,
                                              devicePixelRatioF());
            p.drawPixmap(QPointF(b.x() - side / 2.0, b.y() - side / 2.0), glyph);
        }
    }

    QFont f = font();
    f.setPointSizeF(f.pointSizeF() * 1.08);
    f.setWeight(active ? QFont::DemiBold : QFont::Medium);
    p.setFont(f);
    p.setPen(ch.text);
    p.drawText(QRectF(outer.left() + 16, outer.bottom() - 40, outer.width() - 32, 30),
               Qt::AlignLeft | Qt::AlignVCenter, name);
    if (active && !(lightActive && darkActive))
    {
        QFont small = font();
        small.setPointSizeF(small.pointSizeF() * 0.9);
        p.setFont(small);
        p.setPen(ch.muted);
        p.drawText(QRectF(outer.left() + 16, outer.bottom() - 40, outer.width() - 32, 30),
                   Qt::AlignRight | Qt::AlignVCenter,
                   lightActive ? tr("Light mode") : tr("Dark mode"));
    }
    if (hasFocus())
    {
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(withAlpha(ch.accent, 0.5), 2, Qt::DotLine));
        p.drawRoundedRect(outer.adjusted(3, 3, -3, -3), 10, 10);
    }
}
