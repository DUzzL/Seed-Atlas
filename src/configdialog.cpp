#include "configdialog.h"

#include "appearance.h"
#include "glyphs.h"
#include "settingswidgets.h"

#include <QAction>
#include <QSet>
#include <QApplication>
#include <QComboBox>
#include <QDoubleValidator>
#include <QFontComboBox>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QIntValidator>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QShortcut>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStyle>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <limits>

namespace {

// width of the column that holds the cards
const int CONTENT_WIDTH = 760;

QLabel *label(const QString& text, const char *name, QWidget *parent)
{
    QLabel *l = new QLabel(text, parent);
    l->setObjectName(name);
    return l;
}

QWidget *hbox(QWidget *parent, std::initializer_list<QWidget*> widgets, int spacing = 8)
{
    QWidget *w = new QWidget(parent);
    QHBoxLayout *l = new QHBoxLayout(w);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(spacing);
    for (QWidget *x : widgets)
        l->addWidget(x);
    return w;
}

} // namespace


ConfigDialog::ConfigDialog(QWidget *parent, Config *config)
    : QDialog(parent)
{
    setObjectName("settingsDialog");
    setWindowTitle(tr("Settings"));
    commitTimer = new QTimer(this);
    commitTimer->setSingleShot(true);
    commitTimer->setInterval(350);
    connect(commitTimer, &QTimer::timeout, this, &ConfigDialog::commit);

    buildChrome();
    buildPages();
    initConfig(config);
    setPage(0);

    const QSize avail = parent ? parent->size() : QSize(1280, 900);
    resize(qBound(760, avail.width() - 80, 1080), qBound(560, avail.height() - 80, 820));
}

ConfigDialog::~ConfigDialog()
{
    // a change still waiting for its timer is saved, and a font shown but
    // not chosen yet (typed into the field)
    if (commitTimer->isActive() || fontPending)
        commit();
}

// ------------------------------------------------------------- the frame

void ConfigDialog::buildChrome()
{
    QHBoxLayout *root = new QHBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // sidebar: search and pages
    QWidget *nav = new QWidget(this);
    nav->setObjectName("settingsNav");
    nav->setAttribute(Qt::WA_StyledBackground);
    nav->setFixedWidth(232);
    QVBoxLayout *navLayout = new QVBoxLayout(nav);
    navLayout->setContentsMargins(12, 14, 12, 14);
    navLayout->setSpacing(2);
    search = new QLineEdit(nav);
    search->setObjectName("settingsSearch");
    search->setPlaceholderText(tr("Search"));
    search->setClearButtonEnabled(true);
    search->addAction(glyphIcon("set_search"), QLineEdit::LeadingPosition);
    connect(search, &QLineEdit::textChanged, this, &ConfigDialog::applyFilter);
    navLayout->addWidget(search);
    navLayout->addSpacing(10);
    QShortcut *find = new QShortcut(QKeySequence::Find, this);
    connect(find, &QShortcut::activated, this, [this]() {
        search->setFocus();
        search->selectAll();
    });
    nav->setProperty("navLayout", QVariant::fromValue<void*>(navLayout));
    root->addWidget(nav);

    // header and pages
    QWidget *main = new QWidget(this);
    QVBoxLayout *mainLayout = new QVBoxLayout(main);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);

    QWidget *header = new QWidget(main);
    header->setObjectName("settingsHeader");
    header->setAttribute(Qt::WA_StyledBackground);
    QHBoxLayout *headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(24, 10, 12, 10);
    crumb = new QLabel(header);
    crumb->setObjectName("settingsCrumb");
    crumb->setTextFormat(Qt::RichText);
    headerLayout->addWidget(crumb, 1);
    QToolButton *restore = new QToolButton(header);
    restore->setObjectName("settingsHeaderButton");
    restore->setIcon(glyphIcon("set_restore"));
    restore->setText(tr("Restore defaults"));
    restore->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    restore->setToolTip(tr("Set every setting back to its default"));
    restore->setCursor(Qt::PointingHandCursor);
    connect(restore, &QToolButton::clicked, this, &ConfigDialog::restoreDefaults);
    headerLayout->addWidget(restore);
    QToolButton *close = new QToolButton(header);
    close->setObjectName("settingsHeaderButton");
    close->setIcon(glyphIcon("set_close"));
    close->setToolTip(tr("Close"));
    close->setCursor(Qt::PointingHandCursor);
    connect(close, &QToolButton::clicked, this, &QDialog::close);
    headerLayout->addWidget(close);
    mainLayout->addWidget(header);

    stack = new QStackedWidget(main);
    mainLayout->addWidget(stack, 1);
    // in place of the pages when the search matches nothing (the header
    // keeps its height)
    noMatch = new QLabel(tr("No setting matches the search."), main);
    noMatch->setObjectName("settingsHint");
    noMatch->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
    noMatch->setContentsMargins(24, 48, 24, 24);
    noMatch->hide();
    mainLayout->addWidget(noMatch, 1);
    root->addWidget(main, 1);
}

int ConfigDialog::addPage(const QString& key, const QString& title, const QString& glyph,
                          const QString& group)
{
    QWidget *nav = findChild<QWidget*>("settingsNav");
    QVBoxLayout *navLayout = static_cast<QVBoxLayout*>(nav->property("navLayout").value<void*>());
    if (!group.isEmpty())
    {
        navLayout->addSpacing(8);
        navLayout->addWidget(label(group, "settingsNavGroup", nav));
    }
    QToolButton *item = new QToolButton(nav);
    item->setObjectName("settingsNavItem");
    item->setText(title);
    item->setIcon(glyphIcon(glyph, true));
    item->setIconSize(QSize(18, 18));
    item->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    item->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    item->setCheckable(true);
    item->setAutoExclusive(true);
    item->setCursor(Qt::PointingHandCursor);
    navLayout->addWidget(item);

    QScrollArea *scroll = new QScrollArea(stack);
    scroll->setObjectName("settingsScroll");
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    QWidget *body = new QWidget(scroll);
    body->setObjectName("settingsPageBody");
    QHBoxLayout *center = new QHBoxLayout(body);
    center->setContentsMargins(32, 28, 32, 40);
    QWidget *column = new QWidget(body);
    column->setObjectName("settingsColumn");
    column->setMaximumWidth(CONTENT_WIDTH);
    QVBoxLayout *layout = new QVBoxLayout(column);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(28);
    layout->addStretch();
    center->addStretch();
    center->addWidget(column, 100);
    center->addStretch();
    scroll->setWidget(body);
    stack->addWidget(scroll);

    const int index = int(pages.size());
    pages.append(Page{ key, title, item, scroll, layout });
    connect(item, &QToolButton::clicked, this, [this, index]() { setPage(index); });
    return index;
}

QWidget *ConfigDialog::addSection(int page, const QString& title, QWidget **cardOut,
                                  QWidget *aside)
{
    QVBoxLayout *pageLayout = pages[page].layout;
    QWidget *section = new QWidget(pages[page].body);
    QVBoxLayout *layout = new QVBoxLayout(section);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(12);
    QLabel *heading = label(title, "settingsSection", section);
    if (aside)
    {
        QHBoxLayout *top = new QHBoxLayout;
        top->addWidget(heading);
        top->addStretch();
        top->addWidget(aside);
        layout->addLayout(top);
    }
    else
    {
        layout->addWidget(heading);
    }
    if (cardOut)
    {
        QFrame *card = new QFrame(section);
        card->setObjectName("settingsCard");
        QVBoxLayout *cardLayout = new QVBoxLayout(card);
        cardLayout->setContentsMargins(0, 0, 0, 0);
        cardLayout->setSpacing(0);
        layout->addWidget(card);
        *cardOut = card;
    }
    section->setProperty("title", title.toLower());
    pageLayout->insertWidget(pageLayout->count() - 1, section);
    return section;
}

QWidget *ConfigDialog::addRow(int page, QWidget *card, QWidget *section, const QString& title,
                              const QString& text, QWidget *control, QWidget *titleExtra,
                              const QString& keywords)
{
    QWidget *row = new QWidget(card);
    row->setObjectName("settingsRow");
    QVBoxLayout *outer = new QVBoxLayout(row);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    QFrame *line = new QFrame(row);
    line->setObjectName("settingsRowLine");
    line->setFixedHeight(1);
    outer->addWidget(line);

    QHBoxLayout *layout = new QHBoxLayout;
    layout->setContentsMargins(20, 14, 20, 14);
    layout->setSpacing(24);
    QVBoxLayout *texts = new QVBoxLayout;
    texts->setSpacing(4);
    QLabel *name = label(title, "settingsRowTitle", row);
    if (titleExtra)
    {
        QHBoxLayout *t = new QHBoxLayout;
        t->setSpacing(6);
        t->addWidget(name);
        t->addWidget(titleExtra);
        t->addStretch();
        texts->addLayout(t);
    }
    else
    {
        texts->addWidget(name);
    }
    if (!text.isEmpty())
    {
        QLabel *desc = label(text, "settingsRowText", row);
        desc->setWordWrap(true);
        texts->addWidget(desc);
    }
    layout->addLayout(texts, 1);
    if (control)
    {
        control->setParent(row);
        layout->addWidget(control, 0, Qt::AlignVCenter | Qt::AlignRight);
    }
    outer->addLayout(layout);
    card->layout()->addWidget(row);

    rows.append(Row{ page, row, line, card, section,
                     (title + ' ' + text + ' ' + keywords).toLower() });
    return row;
}

void ConfigDialog::addFreeRow(int page, QWidget *section, QWidget *widget,
                              const QString& keywords)
{
    section->layout()->addWidget(widget);
    rows.append(Row{ page, widget, nullptr, nullptr, section, keywords.toLower() });
}

// ------------------------------------------------------------- the pages

void ConfigDialog::buildPages()
{
    QWidget *card = nullptr;
    QWidget *sec = nullptr;
    const auto changedNow = [this]() { commit(); };
    const auto changedSoon = [this]() { commitSoon(); };
    const auto toggle = [&](const QString& tip = QString()) {
        ToggleSwitch *t = new ToggleSwitch(this);
        t->setToolTip(tip);
        connect(t, &QAbstractButton::toggled, this, changedNow);
        return t;
    };
    const auto spin = [&](int lo, int hi, const QString& suffix, int step = 1) {
        QSpinBox *s = new QSpinBox(this);
        s->setRange(lo, hi);
        s->setSingleStep(step);
        s->setSuffix(suffix);
        s->setFixedWidth(110);
        connect(s, &QSpinBox::valueChanged, this, changedSoon);
        return s;
    };
    const auto edit = [&](int width) {
        QLineEdit *e = new QLineEdit(this);
        e->setFixedWidth(width);
        connect(e, &QLineEdit::editingFinished, this, changedNow);
        return e;
    };

    // ---- General
    int p = addPage("general", tr("General"), "set_general");
    sec = addSection(p, tr("Session"), &card);
    restoreSession = toggle();
    addRow(p, card, sec, tr("Restore the last session"),
        tr("Open the conditions and matching seeds of the last session when Seed Atlas starts."),
        restoreSession);
    restoreWindow = toggle();
    addRow(p, card, sec, tr("Restore window position"),
        tr("Reopen the window where it was, at the same size."), restoreWindow);
    autosave = toggle();
    autosaveMinutes = spin(1, 120, tr(" min"));
    connect(autosave, &QAbstractButton::toggled, autosaveMinutes, &QWidget::setEnabled);
    addRow(p, card, sec, tr("Autosave"),
        tr("Save the session in the background, so a crash loses at most this much work."),
        hbox(this, { autosaveMinutes, autosave }, 12), nullptr, "save interval minutes");
#if WITH_UPDATER
    sec = addSection(p, tr("Updates"), &card);
    checkUpdates = toggle();
    addRow(p, card, sec, tr("Check for updates at startup"),
        tr("Look for a new release of Seed Atlas once when the app starts."), checkUpdates);
#endif

    // ---- Appearance
    p = addPage("appearance", tr("Appearance"), "set_appearance");
    sec = addSection(p, tr("Color scheme"), nullptr);
    {
        QWidget *cards = new QWidget(this);
        QHBoxLayout *l = new QHBoxLayout(cards);
        l->setContentsMargins(0, 0, 0, 0);
        l->setSpacing(14);
        const struct { int style; SchemeCard::Kind kind; QString name; } schemes[] = {
            { STYLE_SYSTEM, SchemeCard::System, tr("System") },
            { STYLE_LIGHT, SchemeCard::Light, tr("Light") },
            { STYLE_DARK, SchemeCard::Dark, tr("Dark") },
        };
        for (const auto& s : schemes)
        {
            SchemeCard *c = new SchemeCard(s.kind, s.name, cards);
            c->setProperty("style", s.style);
            c->setToolTip(s.style == STYLE_SYSTEM
                ? tr("Follow the light or dark mode of the operating system") : QString());
            connect(c, &QAbstractButton::clicked, this, [this, c]() {
                setScheme(c->property("style").toInt());
            });
            l->addWidget(c);
            schemeCards.append(c);
        }
        addFreeRow(p, sec, cards, tr("color scheme system light dark mode"));
    }
    {
        QLabel *hint = label(tr("A card sets both modes, a circle only its own."),
                             "settingsHint", this);
        sec = addSection(p, tr("Themes"), nullptr, hint);
        QWidget *grid = new QWidget(this);
        QGridLayout *g = new QGridLayout(grid);
        g->setContentsMargins(0, 0, 0, 0);
        g->setHorizontalSpacing(14);
        g->setVerticalSpacing(14);
        const QList<ThemeInfo> themes = appThemes();
        QStringList names;
        for (int i = 0; i < themes.size(); i++)
        {
            ThemeCard *c = new ThemeCard(themes[i], grid);
            connect(c, &ThemeCard::chosen, this, &ConfigDialog::chooseTheme);
            g->addWidget(c, i / 3, i % 3);
            themeCards.append(c);
            names << themes[i].name;
        }
        addFreeRow(p, sec, grid, tr("themes theme colors accent") + ' ' + names.join(' '));
    }
    sec = addSection(p, tr("Interface"), &card);
    contrast = new QSlider(Qt::Horizontal, this);
    contrast->setObjectName("settingsSlider");
    contrast->setRange(MIN_CONTRAST, MAX_CONTRAST);
    contrast->setSingleStep(5);
    contrast->setPageStep(25);
    contrast->setFixedWidth(220);
    // room for the whole handle, which is taller than the groove
    contrast->setMinimumHeight(24);
    contrastValue = label("100%", "settingsValue", this);
    contrastValue->setAlignment(Qt::AlignCenter);
    contrastValue->setMinimumWidth(58);
    contrastReset = new QToolButton(this);
    contrastReset->setObjectName("settingsInlineButton");
    contrastReset->setIcon(glyphIcon("set_restore"));
    contrastReset->setIconSize(QSize(14, 14));
    contrastReset->setToolTip(tr("Back to 100%"));
    contrastReset->setCursor(Qt::PointingHandCursor);
    connect(contrastReset, &QToolButton::clicked, this, [this]() { contrast->setValue(100); });
    connect(contrast, &QSlider::valueChanged, this, [this](int v) {
        contrastValue->setText(QString("%1%").arg(v));
        contrastReset->setVisible(v != 100);
        // dragging restyles once on release; keys and clicks right away
        if (!contrast->isSliderDown())
            commitSoon();
    });
    connect(contrast, &QSlider::sliderReleased, this, changedNow);
    addRow(p, card, sec, tr("Contrast"),
        tr("Adjust the contrast of borders and secondary text across the interface."),
        hbox(this, { contrastValue, contrast }, 14), contrastReset);
    fontNorm = new QFontComboBox(this);
    fontNorm->setFontFilters(QFontComboBox::ScalableFonts);
    fontNorm->setFixedWidth(210);
    fontNormSize = spin(2, 72, QString());
    fontNormSize->setFixedWidth(76);
    // (a chosen font, not every one the list passes: a new font restyles the
    // whole app, which takes a moment)
    connect(fontNorm, &QComboBox::activated, this, [this]() { shownNorm.clear(); commit(); });
    connect(fontNorm, &QFontComboBox::currentFontChanged, this, [this]() {
        if (!loading)
        {
            fontPending = true;
            shownNorm.clear();
        }
    });
    addRow(p, card, sec, tr("Application font"), tr("The font of menus, panels and dialogs."),
        hbox(this, { fontNorm, fontNormSize }), nullptr, "font size text");
    fontMono = new QFontComboBox(this);
    fontMono->setFontFilters(QFontComboBox::MonospacedFonts);
    fontMono->setFixedWidth(210);
    fontMonoSize = spin(1, 72, QString());
    fontMonoSize->setFixedWidth(76);
    connect(fontMono, &QComboBox::activated, this, [this]() { shownMono.clear(); commit(); });
    connect(fontMono, &QFontComboBox::currentFontChanged, this, [this]() {
        if (!loading)
        {
            fontPending = true;
            shownMono.clear();
        }
    });
    addRow(p, card, sec, tr("Monospace font"),
        tr("The fixed-width font of seeds, coordinates and other numbers."),
        hbox(this, { fontMono, fontMonoSize }), nullptr, "font size code fixed");

    sec = addSection(p, tr("Map"), &card);
    iconScale = edit(80);
    iconScale->setValidator(new QDoubleValidator(1.0/8, 16.0, 3, iconScale));
    iconScale->setAlignment(Qt::AlignRight);
    addRow(p, card, sec, tr("Icon scale"),
        tr("Size of the structure icons on the map and in the layer sidebar (1 = normal)."),
        iconScale, nullptr, "size zoom");
    showBBoxes = toggle();
    addRow(p, card, sec, tr("Outline structures"),
        tr("When zoomed in, draw a box around structures whose size is known, plus markers "
           "such as the 128-block circle of quad structures and the links of End gateways."),
        showBBoxes, nullptr, "bounding boxes");
    smoothMotion = toggle();
    addRow(p, card, sec, tr("Smooth map motion"),
        tr("Let the map keep gliding for a moment after you drag it."), smoothMotion);
    QPushButton *tools = new QPushButton(tr("Customize..."), this);
    connect(tools, &QPushButton::clicked, this, &ConfigDialog::openMapTools);
    addRow(p, card, sec, tr("Map buttons"),
        tr("Choose which layers get a button in the layer sidebar, and up to which zoom level "
           "their icons are shown."), tools, nullptr, "layers toolbar sidebar");

    // ---- Seed Finder
    p = addPage("search", tr("Seed Finder"), "set_search", tr("Tools"));
    sec = addSection(p, tr("Results"), &card);
    maxMatching = edit(120);
    maxMatching->setValidator(new QIntValidator(1, 99999999, maxMatching));
    maxMatching->setAlignment(Qt::AlignRight);
    addRow(p, card, sec, tr("Maximum number of matching seeds"),
        tr("The Seed Finder stops adding seeds once the list of matching seeds holds this many."),
        maxMatching, nullptr, "limit results search");

    // ---- Map
    p = addPage("map", tr("Map"), "set_map");
    sec = addSection(p, tr("Grid"), &card);
    gridSpacing = edit(120);
    gridSpacing->setValidator(new QIntValidator(1, std::numeric_limits<int>::max(), gridSpacing));
    gridSpacing->setAlignment(Qt::AlignRight);
    gridSpacing->setPlaceholderText(tr("Tiles"));
    addRow(p, card, sec, tr("Custom grid spacing"),
        tr("Draw the grid every this many blocks instead of along the map tiles. Leave it "
           "empty for the default grid."), gridSpacing, nullptr, "blocks lines");
    gridMultiplier = new QComboBox(this);
    gridMultiplier->addItems({ tr("None"), "2", "4", "5", "10" });
    gridMultiplier->setFixedWidth(120);
    connect(gridMultiplier, &QComboBox::currentIndexChanged, this, changedNow);
    connect(gridSpacing, &QLineEdit::textChanged, this, [this](const QString& t) {
        gridMultiplier->setEnabled(!t.isEmpty());
    });
    addRow(p, card, sec, tr("Grid multiplier"),
        tr("When you zoom out so far that the custom grid gets too dense, multiply its spacing "
           "by this factor instead of hiding it."), gridMultiplier, nullptr, "zoom");

    // ---- Performance
    p = addPage("performance", tr("Performance"), "set_performance");
    sec = addSection(p, tr("Resources"), &card);
    cpuUsage = spin(1, 100, tr(" %"), 5);
    addRow(p, card, sec, tr("CPU usage limit"),
        tr("Limits CPU-heavy work by restricting the number of parallel workers. The actual "
           "CPU load can vary by task."), cpuUsage, nullptr, "threads processor cores");
    cacheSize = spin(16, 8192, tr(" MB"), 16);
    addRow(p, card, sec, tr("Map cache size"),
        tr("Memory used to keep map tiles that were already generated, so panning back is fast."),
        cacheSize, nullptr, "memory ram tiles");
    useGpu = toggle();
    addRow(p, card, sec, tr("Use the GPU for seed searches"),
        tr("Long searches with climate or biome sample conditions let the graphics card rule "
           "out seeds first, where that is faster than the CPU. The End portal search uses the "
           "graphics card for its eye tests in the same way. The results are the same either "
           "way."), useGpu, nullptr, "graphics card gpu");

    // ---- Export
    p = addPage("export", tr("Export"), "set_export");
    sec = addSection(p, tr("CSV files"), &card);
    separator = edit(80);
    separator->setAlignment(Qt::AlignCenter);
    addRow(p, card, sec, tr("Column separator"),
        tr("The character between the cells of exported tables."), separator, nullptr,
        "csv delimiter");
    quote = new QComboBox(this);
    quote->addItems({ tr("Where necessary"), tr("Single quotes (')"), tr("Double quotes (\")") });
    connect(quote, &QComboBox::currentIndexChanged, this, changedNow);
    addRow(p, card, sec, tr("Cell quotation"),
        tr("How the cells of exported tables are quoted."), quote, nullptr, "csv quotes");

    // ---- MCP server
    p = addPage("mcp", tr("MCP server"), "set_mcp", tr("Connections"));
    sec = addSection(p, tr("Access"), &card);
    mcpPage.createControls(this);
    connect(mcpPage.rights, &QComboBox::currentIndexChanged, this, changedNow);
    connect(mcpPage.threads, &QSpinBox::valueChanged, this, changedSoon);
    connect(mcpPage.minutes, &QSpinBox::valueChanged, this, changedSoon);
    mcpPage.threads->setFixedWidth(110);
    mcpPage.minutes->setFixedWidth(110);
    addRow(p, card, sec, tr("Clients may"),
        tr("Read and compute: query worlds, run analyses and searches, never write files. "
           "Also write files: export search results to files the client names."),
        mcpPage.rights, nullptr, "mcp rights permissions");
    addRow(p, card, sec, tr("Search threads"),
        tr("The threads that all searches of a client may use together."), mcpPage.threads,
        nullptr, "mcp");
    addRow(p, card, sec, tr("Longest search"),
        tr("A search that a client started stops after this time."), mcpPage.minutes,
        nullptr, "mcp minutes");
    sec = addSection(p, tr("Connect a client"), &card);
    {
        QWidget *box = new QWidget(card);
        QVBoxLayout *l = new QVBoxLayout(box);
        l->setContentsMargins(20, 16, 20, 16);
        l->setSpacing(12);
        QLabel *how = label(mcpConnectText(), "settingsRowText", box);
        how->setWordWrap(true);
        how->setTextInteractionFlags(Qt::TextSelectableByMouse);
        l->addWidget(how);
        QPushButton *copy = mcpCopyButton(box);
        l->addWidget(copy, 0, Qt::AlignLeft);
        card->layout()->addWidget(box);
        rows.append(Row{ p, box, nullptr, card, sec,
                         ("connect client claude command " + mcpConnectText()).toLower() });
    }

    QWidget *nav = findChild<QWidget*>("settingsNav");
    static_cast<QVBoxLayout*>(nav->property("navLayout").value<void*>())->addStretch();
    updateLines();
}

// ---------------------------------------------------------- navigation

void ConfigDialog::setPage(int page, bool focusNav)
{
    if (page < 0 || page >= pages.size())
        return;
    current = page;
    pages[page].nav->setChecked(true);
    // the search field keeps the focus only while it is used
    if (focusNav && (!search->hasFocus() || search->text().isEmpty()))
        pages[page].nav->setFocus();
    stack->setCurrentIndex(page);
    crumb->setText(QString("<span style=\"color:%1\">%2</span>&nbsp;&nbsp;/&nbsp;&nbsp;%3")
        .arg(activePalette()[ThemePalette::Muted].name(), tr("Settings").toHtmlEscaped(),
             pages[page].title.toHtmlEscaped()));
}

bool ConfigDialog::showPage(const QString& key)
{
    for (int i = 0; i < pages.size(); i++)
    {
        if (pages[i].key == key)
        {
            setPage(i);
            return true;
        }
    }
    return false;
}

void ConfigDialog::applyFilter(const QString& text)
{
    const QStringList words = text.toLower().split(' ', Qt::SkipEmptyParts);
    QVector<int> hits(pages.size(), 0);
    QSet<QWidget*> sectionsShown;
    for (const Row& r : rows)
    {
        bool match = true;
        for (const QString& w : words)
            match &= r.text.contains(w) || r.section->property("title").toString().contains(w)
                     || pages[r.page].title.toLower().contains(w);
        r.widget->setVisible(match);
        if (match)
        {
            hits[r.page]++;
            sectionsShown.insert(r.section);
        }
    }
    for (const Row& r : rows)
        r.section->setVisible(sectionsShown.contains(r.section));

    int first = -1;
    for (int i = 0; i < pages.size(); i++)
    {
        pages[i].nav->setVisible(hits[i] > 0);
        if (hits[i] > 0 && first < 0)
            first = i;
    }
    // group labels follow their pages
    for (QLabel *g : findChildren<QLabel*>("settingsNavGroup"))
        g->setVisible(words.isEmpty());
    noMatch->setVisible(first < 0);
    stack->setVisible(first >= 0);
    if (first >= 0 && hits[current] == 0)
        setPage(first, false); // (the focus stays in the search field)
    updateLines();
}

// the line above a row is drawn only between visible rows of a card
void ConfigDialog::updateLines()
{
    QSet<QWidget*> started;
    for (const Row& r : rows)
    {
        if (!r.line)
            continue;
        if (r.widget->isHidden())
            continue;
        r.line->setVisible(started.contains(r.card));
        started.insert(r.card);
    }
}

// ------------------------------------------------------------- values

void ConfigDialog::initConfig(Config *config)
{
    loading = true;
    if (config != &conf)
        conf = *config;
    restoreSession->setChecked(conf.restoreSession);
    restoreWindow->setChecked(conf.restoreWindow);
    autosave->setChecked(conf.autosaveCycle != 0);
    autosaveMinutes->setEnabled(conf.autosaveCycle != 0);
    if (conf.autosaveCycle)
        autosaveMinutes->setValue(conf.autosaveCycle);
    if (checkUpdates)
        checkUpdates->setChecked(conf.checkForUpdates);
    scheme = conf.uistyle;
    themeLight = conf.themeLight;
    themeDark = conf.themeDark;
    contrast->setValue(conf.uiContrast);
    contrastValue->setText(QString("%1%").arg(conf.uiContrast));
    contrastReset->setVisible(conf.uiContrast != 100);
    // A font the list cannot show (the hidden system font of macOS, a font
    // that was removed) leaves the list on its first entry: the field then
    // names the font. The family the list holds now is only taken when the
    // user picks a font (see getConfig()).
    const auto showFont = [](QFontComboBox *combo, const QFont& font, QString *shown) {
        combo->setCurrentFont(font);
        if (combo->currentText() != combo->currentFont().family() && combo->isEditable())
            combo->setEditText(font.family().startsWith(QLatin1Char('.'))
                ? tr("System font") : font.family());
        // (after the text: an editable list takes its text as its font)
        *shown = combo->currentFont().family();
    };
    showFont(fontNorm, conf.fontNorm, &shownNorm);
    fontNormSize->setValue(conf.fontNorm.pointSize());
    showFont(fontMono, conf.fontMono, &shownMono);
    fontMonoSize->setValue(conf.fontMono.pointSize());
    iconScale->setText(QString::number(conf.iconScale));
    showBBoxes->setChecked(conf.showBBoxes);
    smoothMotion->setChecked(conf.smoothMotion);
    maxMatching->setText(QString::number(conf.maxMatching));
    gridSpacing->setText(conf.gridSpacing ? QString::number(conf.gridSpacing) : "");
    gridMultiplier->setCurrentText(conf.gridMultiplier ? QString::number(conf.gridMultiplier)
                                                       : tr("None"));
    gridMultiplier->setEnabled(conf.gridSpacing != 0);
    cacheSize->setValue(conf.mapCacheSize);
    cpuUsage->setValue(conf.cpuUsagePercent);
    useGpu->setChecked(conf.useGpu);
    separator->setText(conf.separator);
    quote->setCurrentIndex(conf.quote == "\'" ? 1 : conf.quote == "\"" ? 2 : 0);

    McpSettings mcp;
    QSettings settings(appSettingsId(), appSettingsId());
    mcp.load(settings);
    mcpPage.show(mcp);
    loading = false;
    refreshAppearance();
}

Config ConfigDialog::getConfig()
{
    // values without a widget here come from what is saved right now, so a
    // change made outside the dialog meanwhile is kept
    Config saved;
    saved.load();
    conf.biomeColorPath = saved.biomeColorPath;
    conf.advancedSearch = saved.advancedSearch;

    conf.restoreSession = restoreSession->isChecked();
    conf.restoreWindow = restoreWindow->isChecked();
    conf.autosaveCycle = autosave->isChecked() ? autosaveMinutes->value() : 0;
    if (checkUpdates)
        conf.checkForUpdates = checkUpdates->isChecked();
    conf.uistyle = scheme;
    conf.themeLight = themeLight;
    conf.themeDark = themeDark;
    conf.uiContrast = contrast->value();
    if (fontNorm->currentFont().family() != shownNorm)
        conf.fontNorm = fontNorm->currentFont();
    if (fontMono->currentFont().family() != shownMono)
        conf.fontMono = fontMono->currentFont();
    conf.fontNorm.setPointSize(fontNormSize->value());
    conf.fontMono.setPointSize(fontMonoSize->value());
    conf.fontNorm.setStyleHint(QFont::AnyStyle);
    conf.fontMono.setStyleHint(QFont::Monospace);
    bool ok = false;
    conf.iconScale = iconScale->text().toDouble(&ok);
    if (!ok || conf.iconScale <= 0)
        conf.iconScale = 1.0;
    conf.showBBoxes = showBBoxes->isChecked();
    conf.smoothMotion = smoothMotion->isChecked();
    conf.maxMatching = maxMatching->text().toInt();
    if (!conf.maxMatching)
        conf.maxMatching = 65536;
    conf.gridSpacing = gridSpacing->text().toInt();
    conf.gridMultiplier = gridMultiplier->currentText().toInt();
    conf.mapCacheSize = cacheSize->value();
    conf.cpuUsagePercent = cpuUsage->value();
    conf.mapThreads = threadCountForCpuUsage(conf.cpuUsagePercent);
    conf.useGpu = useGpu->isChecked();
    conf.separator = separator->text();
    const int q = quote->currentIndex();
    conf.quote = q == 1 ? "\'" : q == 2 ? "\"" : "";
    return conf;
}

void ConfigDialog::commitSoon()
{
    if (!loading)
        commitTimer->start();
}

void ConfigDialog::commit()
{
    if (loading)
        return;
    commitTimer->stop();
    fontPending = false;
    getConfig().save();
    QSettings settings(appSettingsId(), appSettingsId());
    mcpPage.value().save(settings);
    emit updateConfig();
    refreshAppearance();
}

void ConfigDialog::restoreDefaults()
{
    QMessageBox box(QMessageBox::Question, tr("Restore defaults"),
        tr("Set every setting back to its default?"), QMessageBox::Cancel, this);
    QPushButton *yes = box.addButton(tr("Restore defaults"), QMessageBox::AcceptRole);
    box.setDefaultButton(QMessageBox::Cancel);
    box.exec();
    if (box.clickedButton() != yes)
        return;
    const QString biomeColorPath = conf.biomeColorPath;
    conf.reset();
    conf.biomeColorPath = biomeColorPath; // edited in its own dialog
    initConfig(&conf);
    loading = true;
    mcpPage.show(McpSettings());
    loading = false;
    commit();
}

// --------------------------------------------------------- appearance

void ConfigDialog::setScheme(int style)
{
    scheme = style;
    commit();
}

void ConfigDialog::chooseTheme(const QString& id, int mode)
{
    if (mode != ThemeCard::DarkOnly)
        themeLight = id;
    if (mode != ThemeCard::LightOnly)
        themeDark = id;
    commit();
}

void ConfigDialog::refreshAppearance()
{
    const int c = contrast->value();
    const ThemePalette light = themePalette(themeLight, false, c);
    const ThemePalette dark = themePalette(themeDark, true, c);
    for (SchemeCard *card : schemeCards)
    {
        card->setPalettes(light, dark);
        card->setChecked(card->property("style").toInt() == scheme);
    }
    for (ThemeCard *card : themeCards)
        card->setState(card->themeId() == themeLight, card->themeId() == themeDark, c);
    if (current >= 0)
        setPage(current, false); // the breadcrumb is coloured (the focus stays)
}
