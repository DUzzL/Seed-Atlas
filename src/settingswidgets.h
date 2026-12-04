#ifndef SETTINGSWIDGETS_H
#define SETTINGSWIDGETS_H

// Controls of the settings dialog that Qt has no look for: a toggle switch,
// the colour scheme cards and the theme cards of the Appearance page. They
// paint themselves from the application palette (and from the theme palettes
// they preview), so they follow theme changes while the dialog is open.

#include "appearance.h"

#include <QAbstractButton>
#include <QWidget>

class QVariantAnimation;

class ToggleSwitch : public QAbstractButton
{
    Q_OBJECT
public:
    explicit ToggleSwitch(QWidget *parent = nullptr);
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *) override;
    void enterEvent(QEnterEvent *) override;
    void leaveEvent(QEvent *) override;

private:
    void animateTo(bool on);
    qreal pos = 0; // knob position, 0 off to 1 on
    bool hover = false;
    QVariantAnimation *anim = nullptr;
};

// A card that shows a small sketch of the app in a colour scheme
// (System: half light, half dark).
class SchemeCard : public QAbstractButton
{
    Q_OBJECT
public:
    enum Kind { System, Light, Dark };
    SchemeCard(Kind kind, const QString& label, QWidget *parent = nullptr);
    void setPalettes(const ThemePalette& light, const ThemePalette& dark);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent *) override;
    void enterEvent(QEnterEvent *) override;
    void leaveEvent(QEvent *) override;

private:
    Kind kind;
    ThemePalette light, dark;
    bool hover = false;
};

// A theme with an orb for its light and one for its dark palette. A click
// on the card chooses the theme for both modes, a click on an orb only for
// that mode.
class ThemeCard : public QWidget
{
    Q_OBJECT
public:
    enum Mode { Both, LightOnly, DarkOnly };
    ThemeCard(const ThemeInfo& theme, QWidget *parent = nullptr);
    QString themeId() const { return id; }
    void setState(bool lightActive, bool darkActive, int contrast);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    void chosen(const QString& id, int mode);

protected:
    void paintEvent(QPaintEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
    void leaveEvent(QEvent *) override;
    bool event(QEvent *) override;

private:
    QRectF orbRect(int which) const; // 0 light, 1 dark
    int hitOrb(const QPointF& p) const; // -1 none
    int modeAt(const QPointF& p) const;

    QString id, name;
    ThemePalette light, dark;
    bool lightActive = false, darkActive = false;
    bool hover = false;
    int hoverOrb = -1;
    int pressMode = -1;
};

#endif // SETTINGSWIDGETS_H
