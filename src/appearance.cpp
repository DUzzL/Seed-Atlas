#include "appearance.h"

#include <QCoreApplication>

#include <algorithm>
#include <cmath>

namespace {

// The designed "Atlas" palettes, in ThemePalette::Role order.
// AccentStrong is the accent for text on AccentSoft (contrast >= 4.5:1).
const char *const ATLAS_DARK[ThemePalette::RoleCount] = {
    "#101311", "#161a17", "#0c0f0d", "#0d100e", "#1b201c", "#1d231f",
    "#e9eee9", "#8f9b92", "#5c665e", "#131714",
    "#2a322c", "#3c473f", "#4d5850", "#121613",
    "#1c221e", "#252c27",
    "#6cc070", "#80cf84", "#1c3323", "#07140a", "#8fd893",
    "#323b34", "#4a564d",
    "#0f1210", "#161a17", "#ff8a7a",
};
const char *const ATLAS_LIGHT[ThemePalette::RoleCount] = {
    "#f4f6f3", "#ffffff", "#e8ece7", "#ffffff", "#ffffff", "#eff2ee",
    "#1b221d", "#5f6b62", "#9aa49c", "#f0f2ef",
    "#d9dfd8", "#b4beb5", "#97a299", "#f7f9f6",
    "#ffffff", "#eef2ed",
    "#2b8139", "#236d2f", "#dff1e1", "#ffffff", "#1d6529",
    "#c3cbc3", "#9ea99f",
    "#eef1ed", "#ffffff", "#c62f1f",
};

const char *const TOKENS[ThemePalette::RoleCount] = {
    "@WINDOW@", "@SURFACE@", "@MAP_SURFACE@", "@INPUT@", "@POPUP@", "@SUBTLE@",
    "@TEXT@", "@MUTED@", "@DISABLED_TEXT@", "@DISABLED@",
    "@BORDER@", "@BORDER_HOVER@", "@CONTROL_BORDER@", "@ALTERNATE@",
    "@BUTTON@", "@BUTTON_HOVER@",
    "@ACCENT@", "@ACCENT_HOVER@", "@ACCENT_SOFT@", "@ACCENT_TEXT@", "@ACCENT_STRONG@",
    "@SCROLL@", "@SCROLL_HOVER@",
    "@RAIL@", "@CARD@", "@DANGER@",
};

struct ThemeDef
{
    const char *id;
    const char *name;
    double hue;     // OKLCH hue of accent and tint, degrees; < 0: Atlas as is
    double chroma;  // factor on the accent chroma of Atlas
    double tint;    // factor on the chroma of the Atlas neutrals
};

// Named after Minecraft places. Hues chosen so that the accents stay apart
// from each other and from the red of Danger.
const ThemeDef THEMES[] = {
    { "atlas",    QT_TRANSLATE_NOOP("Appearance", "Atlas"),    -1,    1.0,  1.0 },
    { "ocean",    QT_TRANSLATE_NOOP("Appearance", "Ocean"),    250.0, 1.0,  1.6 },
    { "warped",   QT_TRANSLATE_NOOP("Appearance", "Warped"),   190.0, 0.95, 1.5 },
    { "amethyst", QT_TRANSLATE_NOOP("Appearance", "Amethyst"), 300.0, 1.05, 1.7 },
    { "cherry",   QT_TRANSLATE_NOOP("Appearance", "Cherry"),   350.0, 1.0,  1.6 },
    { "badlands", QT_TRANSLATE_NOOP("Appearance", "Badlands"), 55.0,  1.05, 1.5 },
};

const ThemeDef& themeDef(const QString& id)
{
    for (const ThemeDef& t : THEMES)
        if (id == QLatin1String(t.id))
            return t;
    return THEMES[0];
}

// ---------------------------------------------------------------- OKLab

struct Lab { double L, a, b; };

double toLinear(double c)
{
    return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

double fromLinear(double c)
{
    return c <= 0.0031308 ? 12.92 * c : 1.055 * std::pow(c, 1 / 2.4) - 0.055;
}

Lab toOklab(const QColor& col)
{
    const double r = toLinear(col.redF()), g = toLinear(col.greenF()), b = toLinear(col.blueF());
    const double l = std::cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b);
    const double m = std::cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b);
    const double s = std::cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);
    return {
        0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s,
        1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s,
        0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s,
    };
}

// linear sRGB of an OKLab colour, possibly out of gamut
void oklabToLinear(const Lab& c, double rgb[3])
{
    const double l = std::pow(c.L + 0.3963377774 * c.a + 0.2158037573 * c.b, 3);
    const double m = std::pow(c.L - 0.1055613458 * c.a - 0.0638541728 * c.b, 3);
    const double s = std::pow(c.L - 0.0894841775 * c.a - 1.2914855480 * c.b, 3);
    rgb[0] = +4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s;
    rgb[1] = -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s;
    rgb[2] = -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s;
}

bool inGamut(const Lab& c)
{
    double rgb[3];
    oklabToLinear(c, rgb);
    const double eps = 1e-6;
    return rgb[0] >= -eps && rgb[0] <= 1 + eps && rgb[1] >= -eps && rgb[1] <= 1 + eps
        && rgb[2] >= -eps && rgb[2] <= 1 + eps;
}

// lightness, chroma and hue (radians) to a colour; the chroma shrinks until
// the colour fits into sRGB
QColor fromOklch(double L, double C, double h)
{
    L = std::clamp(L, 0.0, 1.0);
    Lab c{L, C * std::cos(h), C * std::sin(h)};
    if (!inGamut(c))
    {
        double lo = 0, hi = C;
        for (int i = 0; i < 24; i++)
        {
            const double mid = (lo + hi) / 2;
            if (inGamut(Lab{L, mid * std::cos(h), mid * std::sin(h)}))
                lo = mid;
            else
                hi = mid;
        }
        c = Lab{L, lo * std::cos(h), lo * std::sin(h)};
    }
    double rgb[3];
    oklabToLinear(c, rgb);
    const auto channel = [](double v) {
        return std::clamp(int(std::lround(fromLinear(std::clamp(v, 0.0, 1.0)) * 255)), 0, 255);
    };
    return QColor(channel(rgb[0]), channel(rgb[1]), channel(rgb[2]));
}

struct Lch { double L, C, h; };

Lch toOklch(const QColor& col)
{
    const Lab c = toOklab(col);
    return { c.L, std::hypot(c.a, c.b), std::atan2(c.b, c.a) };
}

double luminance(const QColor& c)
{
    return 0.2126 * toLinear(c.redF()) + 0.7152 * toLinear(c.greenF())
        + 0.0722 * toLinear(c.blueF());
}

// Moves the lightness of fg away from bg until their contrast reaches target.
QColor ensureContrast(const QColor& fg, const QColor& bg, double target)
{
    if (contrastRatio(fg, bg) >= target)
        return fg;
    Lch c = toOklch(fg);
    const bool up = toOklch(bg).L < 0.5;
    QColor out = fg;
    for (int i = 0; i < 100 && contrastRatio(out, bg) < target; i++)
    {
        c.L = std::clamp(c.L + (up ? 0.01 : -0.01), 0.0, 1.0);
        out = fromOklch(c.L, c.C, c.h);
        if (c.L <= 0 || c.L >= 1)
            break;
    }
    return out;
}

bool isAccentRole(int r)
{
    return r == ThemePalette::Accent || r == ThemePalette::AccentHover
        || r == ThemePalette::AccentSoft || r == ThemePalette::AccentText
        || r == ThemePalette::AccentStrong;
}

// borders and secondary text, which the contrast setting moves
bool isContrastRole(int r)
{
    switch (r)
    {
    case ThemePalette::Muted: case ThemePalette::DisabledText:
    case ThemePalette::Border: case ThemePalette::BorderHover:
    case ThemePalette::ControlBorder: case ThemePalette::Subtle:
    case ThemePalette::Button: case ThemePalette::ButtonHover:
    case ThemePalette::Scroll: case ThemePalette::ScrollHover:
        return true;
    default:
        return false;
    }
}

} // namespace

const char *ThemePalette::token(Role r)
{
    return TOKENS[r];
}

QList<ThemeInfo> appThemes()
{
    QList<ThemeInfo> list;
    for (const ThemeDef& t : THEMES)
        list.append({ QString::fromLatin1(t.id),
                      QCoreApplication::translate("Appearance", t.name) });
    return list;
}

QString defaultThemeId()
{
    return QString::fromLatin1(THEMES[0].id);
}

QString normalizeThemeId(const QString& id)
{
    return QString::fromLatin1(themeDef(id).id);
}

QString themeName(const QString& id)
{
    return QCoreApplication::translate("Appearance", themeDef(id).name);
}

static ThemePalette g_activePalette = themePalette(QStringLiteral("atlas"), true);

const ThemePalette& activePalette()
{
    return g_activePalette;
}

void setActivePalette(const ThemePalette& palette)
{
    g_activePalette = palette;
}

double contrastRatio(const QColor& a, const QColor& b)
{
    double la = luminance(a), lb = luminance(b);
    if (la < lb)
        std::swap(la, lb);
    return (la + 0.05) / (lb + 0.05);
}

ThemePalette themePalette(const QString& id, bool dark, int contrast)
{
    const ThemeDef& def = themeDef(id);
    const char *const *base = dark ? ATLAS_DARK : ATLAS_LIGHT;
    ThemePalette p;
    for (int r = 0; r < ThemePalette::RoleCount; r++)
        p.c[r] = QColor(base[r]);

    if (def.hue >= 0)
    {
        const double h = def.hue * M_PI / 180;
        for (int r = 0; r < ThemePalette::RoleCount; r++)
        {
            if (r == ThemePalette::Danger)
                continue;
            const Lch c = toOklch(p.c[r]);
            if (isAccentRole(r))
                p.c[r] = fromOklch(c.L, c.C * def.chroma, h);
            else
                p.c[r] = fromOklch(c.L, std::min(c.C * def.tint, 0.04), h);
        }
        // the turned hues change the luminance a little: keep the text pairs
        p[ThemePalette::AccentText] = ensureContrast(p[ThemePalette::AccentText],
            p[ThemePalette::Accent], 4.5);
        p[ThemePalette::AccentStrong] = ensureContrast(p[ThemePalette::AccentStrong],
            p[ThemePalette::AccentSoft], 4.5);
    }

    contrast = std::clamp(contrast, int(MIN_CONTRAST), int(MAX_CONTRAST));
    if (contrast != 100)
    {
        const double f = contrast / 100.0;
        const double Lw = toOklch(p[ThemePalette::Window]).L;
        for (int r = 0; r < ThemePalette::RoleCount; r++)
        {
            if (!isContrastRole(r))
                continue;
            // secondary text follows half as far, so it stays readable
            const bool text = r == ThemePalette::Muted || r == ThemePalette::DisabledText;
            const double k = text ? 1 + (f - 1) / 2 : f;
            const Lch c = toOklch(p.c[r]);
            p.c[r] = fromOklch(Lw + (c.L - Lw) * k, c.C, c.h);
        }
    }
    return p;
}

QStringList appearanceSelfTest()
{
    QStringList fails;
    for (int dark = 0; dark < 2; dark++)
    {
        const ThemePalette atlas = themePalette("atlas", dark, 100);
        const char *const *base = dark ? ATLAS_DARK : ATLAS_LIGHT;
        for (int r = 0; r < ThemePalette::RoleCount; r++)
            if (atlas.c[r] != QColor(base[r]))
                fails << QString("atlas %1: %2 changed").arg(dark ? "dark" : "light", TOKENS[r]);
    }
    for (const ThemeDef& t : THEMES)
    {
        for (int dark = 0; dark < 2; dark++)
        {
            for (int contrast : { int(MIN_CONTRAST), 100, int(MAX_CONTRAST) })
            {
                const ThemePalette p = themePalette(t.id, dark, contrast);
                const QString where = QString("%1 %2 %3%").arg(t.id, dark ? "dark" : "light")
                    .arg(contrast);
                const auto check = [&](ThemePalette::Role fg, ThemePalette::Role bg, double min) {
                    const double ratio = contrastRatio(p[fg], p[bg]);
                    if (ratio < min)
                        fails << QString("%1: %2 on %3 is %4:1 (want %5)").arg(where,
                            TOKENS[fg], TOKENS[bg]).arg(ratio, 0, 'f', 2).arg(min);
                };
                check(ThemePalette::Text, ThemePalette::Window, 7.0);
                check(ThemePalette::Text, ThemePalette::Card, 7.0);
                check(ThemePalette::AccentText, ThemePalette::Accent, 4.5);
                check(ThemePalette::AccentStrong, ThemePalette::AccentSoft, 4.5);
                check(ThemePalette::Muted, ThemePalette::Window, contrast >= 100 ? 4.5 : 3.0);
            }
        }
    }
    return fails;
}
