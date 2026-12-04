#ifndef CONFIGDIALOG_H
#define CONFIGDIALOG_H

// The settings window: a sidebar of pages with a search field, and on each
// page sections of cards whose rows name a setting, explain it and hold its
// control on the right. Every change applies at once (no OK or Apply).

#include <QDialog>
#include <QList>
#include <QString>
#include <QStringList>

#include "config.h"
#include "mcpsettings.h"

class QCheckBox;
class QComboBox;
class QFontComboBox;
class QLabel;
class QLineEdit;
class QScrollArea;
class QSlider;
class QSpinBox;
class QStackedWidget;
class QTimer;
class QToolButton;
class QVBoxLayout;
class QAbstractButton;
class SchemeCard;
class ThemeCard;
class ToggleSwitch;

class ConfigDialog : public QDialog
{
    Q_OBJECT

public:
    explicit ConfigDialog(QWidget *parent, Config *config);
    ~ConfigDialog();

    void initConfig(Config *config);
    Config getConfig();
    // shows the page with that key ("general", "appearance", "search", "map",
    // "performance", "export", "mcp"); false if there is none
    bool showPage(const QString& key);

signals:
    void updateConfig();
    void updateMapConfig();
    void openMapTools();

private:
    struct Row
    {
        int page;
        QWidget *widget;
        QWidget *line;     // separator above the row (hidden for the first)
        QWidget *card;
        QWidget *section;  // title and card
        QString text;      // what the search looks at, lower case
    };
    struct Page
    {
        QString key, title;
        QToolButton *nav;
        QWidget *body;
        QVBoxLayout *layout;
    };

    void buildChrome();
    void buildPages();
    int addPage(const QString& key, const QString& title, const QString& glyph,
                const QString& group = QString());
    QWidget *addSection(int page, const QString& title, QWidget **cardOut,
                        QWidget *aside = nullptr);
    QWidget *addRow(int page, QWidget *card, QWidget *section, const QString& title,
                    const QString& text, QWidget *control, QWidget *titleExtra = nullptr,
                    const QString& keywords = QString());
    void addFreeRow(int page, QWidget *section, QWidget *widget, const QString& keywords);
    void setPage(int page, bool focusNav = true);
    void applyFilter(const QString& text);
    void updateLines();

    void commit();
    void commitSoon();
    void restoreDefaults();
    void refreshAppearance();
    void setScheme(int style);
    void chooseTheme(const QString& id, int mode);

    QList<Page> pages;
    QList<Row> rows;
    int current = -1;
    bool loading = false;
    bool fontPending = false;   // a font in a field that was not chosen yet
    QString shownNorm, shownMono;   // the families the font lists showed for the settings

    QLineEdit *search = nullptr;
    QLabel *crumb = nullptr;
    QStackedWidget *stack = nullptr;
    QLabel *noMatch = nullptr;
    QTimer *commitTimer = nullptr;

    // General
    ToggleSwitch *restoreSession = nullptr;
    ToggleSwitch *restoreWindow = nullptr;
    ToggleSwitch *autosave = nullptr;
    QSpinBox *autosaveMinutes = nullptr;
    ToggleSwitch *checkUpdates = nullptr;
    // Appearance
    QList<SchemeCard*> schemeCards;
    QList<ThemeCard*> themeCards;
    QSlider *contrast = nullptr;
    QLabel *contrastValue = nullptr;
    QToolButton *contrastReset = nullptr;
    QFontComboBox *fontNorm = nullptr;
    QSpinBox *fontNormSize = nullptr;
    QFontComboBox *fontMono = nullptr;
    QSpinBox *fontMonoSize = nullptr;
    QLineEdit *iconScale = nullptr;
    ToggleSwitch *showBBoxes = nullptr;
    ToggleSwitch *smoothMotion = nullptr;
    // Seed Finder
    QLineEdit *maxMatching = nullptr;
    // Map
    QLineEdit *gridSpacing = nullptr;
    QComboBox *gridMultiplier = nullptr;
    // Performance
    QSpinBox *cacheSize = nullptr;
    QSpinBox *cpuUsage = nullptr;
    ToggleSwitch *useGpu = nullptr;
    // Export
    QLineEdit *separator = nullptr;
    QComboBox *quote = nullptr;

    McpSettingsPage mcpPage;
    Config conf;
    int scheme = STYLE_SYSTEM;
    QString themeLight, themeDark;
};

#endif // CONFIGDIALOG_H
