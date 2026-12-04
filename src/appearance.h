#ifndef APPEARANCE_H
#define APPEARANCE_H

// The colour themes of the interface (Settings > Appearance).
//
// "Atlas" is the designed palette: calm neutral chrome with grass green as the
// accent. The other themes are derived from it in OKLCH: the neutrals take a
// faint tint of the theme's hue at Atlas' lightness, the accent colours are
// turned to the theme's hue at the same lightness, so every theme keeps the
// contrasts of Atlas. The contrast setting moves borders and secondary text
// towards or away from the window colour.

#include <QColor>
#include <QList>
#include <QString>
#include <QStringList>

enum { MIN_CONTRAST = 50, MAX_CONTRAST = 200 };

struct ThemePalette
{
    enum Role
    {
        Window, Surface, MapSurface, Input, Popup, Subtle,
        Text, Muted, DisabledText, Disabled,
        Border, BorderHover, ControlBorder, Alternate,
        Button, ButtonHover,
        Accent, AccentHover, AccentSoft, AccentText, AccentStrong,
        Scroll, ScrollHover,
        Rail, Card, Danger,
        RoleCount
    };
    QColor c[RoleCount];

    const QColor& operator[](Role r) const { return c[r]; }
    QColor& operator[](Role r) { return c[r]; }
    // the token of the role in rc/modern.qss, e.g. "@WINDOW@"
    static const char *token(Role r);
};

struct ThemeInfo
{
    QString id;
    QString name;
};

// The built-in themes, Atlas first.
QList<ThemeInfo> appThemes();
QString defaultThemeId();
// a known theme id, otherwise the default
QString normalizeThemeId(const QString& id);
QString themeName(const QString& id);

// The colours of a theme in light or dark mode at a contrast in percent.
ThemePalette themePalette(const QString& id, bool dark, int contrast = 100);

// The palette the interface uses right now (set when the theme is applied),
// for widgets that paint themselves.
const ThemePalette& activePalette();
void setActivePalette(const ThemePalette& palette);

// WCAG 2 contrast ratio of two opaque colours (1 to 21).
double contrastRatio(const QColor& a, const QColor& b);

// Checks the palettes of all themes in both modes at the contrast extremes
// (text pairs at least 4.5:1, Atlas at 100 % unchanged). Returns the failures.
QStringList appearanceSelfTest();

#endif // APPEARANCE_H
