#include "lootview.h"

#include "lootinventory.h"
#include "mainwindow.h"
#include "tabloot.h"
#include "vanilladata.h"
#include "seedatlas-engine/finders.h"

#include <QApplication>
#include <QMenu>
#include <QMouseEvent>
#include <QClipboard>
#include <QCloseEvent>
#include <QFrame>
#include <QGuiApplication>
#include <QProgressBar>
#include <QToolButton>
#include <QCheckBox>
#include <QMessageBox>
#include <QSettings>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

using loot::Chest;
using loot::GameData;
using loot::Item;
using loot::StructureLoot;

QString lootKindText(int kind)
{
    switch (kind)
    {
    case loot::STRUCT_END_CITY: return LootStructureView::tr("End city");
    case loot::STRUCT_STRONGHOLD: return LootStructureView::tr("Stronghold");
    case loot::STRUCT_DESERT_PYRAMID: return LootStructureView::tr("Desert pyramid");
    case loot::STRUCT_JUNGLE_TEMPLE: return LootStructureView::tr("Jungle temple");
    case loot::STRUCT_IGLOO: return LootStructureView::tr("Igloo");
    case loot::STRUCT_SHIPWRECK: return LootStructureView::tr("Shipwreck");
    case loot::STRUCT_OCEAN_RUIN: return LootStructureView::tr("Ocean ruin");
    case loot::STRUCT_BURIED_TREASURE: return LootStructureView::tr("Buried treasure");
    case loot::STRUCT_RUINED_PORTAL: return LootStructureView::tr("Ruined portal");
    case loot::STRUCT_RUINED_PORTAL_NETHER: return LootStructureView::tr("Ruined portal (Nether)");
    case loot::STRUCT_OUTPOST: return LootStructureView::tr("Pillager outpost");
    case loot::STRUCT_FORTRESS: return LootStructureView::tr("Nether fortress");
    case loot::STRUCT_BASTION: return LootStructureView::tr("Bastion remnant");
    case loot::STRUCT_VILLAGE: return LootStructureView::tr("Village");
    case loot::STRUCT_MINESHAFT: return LootStructureView::tr("Mineshaft");
    case loot::STRUCT_MANSION: return LootStructureView::tr("Woodland mansion");
    case loot::STRUCT_TRIAL_CHAMBERS: return LootStructureView::tr("Trial chambers");
    case loot::STRUCT_ANCIENT_CITY: return LootStructureView::tr("Ancient city");
    case loot::STRUCT_ABANDONED_CAMP: return LootStructureView::tr("Abandoned camp");
    }
    return QString();
}

QString lootTableText(const QString& table)
{
    if (table.endsWith("stronghold_library"))
        return LootStructureView::tr("Library");
    if (table.endsWith("stronghold_corridor"))
        return LootStructureView::tr("Storeroom");
    if (table.endsWith("stronghold_crossing"))
        return LootStructureView::tr("Room crossing");
    if (table.endsWith("end_city_treasure"))
        return LootStructureView::tr("Treasure");
    // "minecraft:chests/village/village_weaponsmith" -> "Village weaponsmith"
    QString name = table.section('/', -1);
    name.replace('_', ' ');
    if (!name.isEmpty())
        name[0] = name[0].toUpper();
    return name;
}

int lootKindDim(int kind)
{
    switch (kind)
    {
    case loot::STRUCT_END_CITY:
        return DIM_END;
    case loot::STRUCT_FORTRESS:
    case loot::STRUCT_BASTION:
    case loot::STRUCT_RUINED_PORTAL_NETHER:
        return DIM_NETHER;
    }
    return DIM_OVERWORLD;
}

int lootKindOfMapOption(int sopt, int stype)
{
    if (sopt == D_STRONGHOLD)
        return loot::STRUCT_STRONGHOLD;
    if (stype < 0)
        stype = mapopt2stype(sopt);
    return stype < 0 ? -1 : loot::kindOfStructureType(stype);
}

bool lootWorldSupported(const WorldInfo& wi, QString *reason)
{
    if (wi.datapack())
    {
        if (reason)
            *reason = LootStructureView::tr("Not for datapack worlds.");
        return false;
    }
    if (!GameData::versionSupported(wi.mc))
    {
        if (reason)
            *reason = LootStructureView::tr("Known for Minecraft %1.").arg(GameData::versionRange());
        return false;
    }
    return true;
}

bool lootKindRough(int kind)
{
    return kind == loot::STRUCT_MINESHAFT;
}

bool lootConfirmRough(QWidget *parent, int kind)
{
    if (!lootKindRough(kind))
        return true;
    QSettings settings(appSettingsId(), appSettingsId());
    const QString key = QStringLiteral("loot/roughConfirmed%1").arg(kind);
    if (settings.value(key, false).toBool())
        return true;
    QMessageBox box(parent);
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle(LootStructureView::tr("Loot of %1").arg(lootKindText(kind)));
    box.setText(LootStructureView::tr("The chest minecarts of mineshafts are only a rough estimate."));
    box.setInformativeText(LootStructureView::tr("Where a mineshaft puts its chest minecarts and what they "
        "contain depends on the caves, water and air around its corridors, which Seed Atlas does not know. "
        "Against real worlds about 4 in 5 of the chest minecarts shown for ordinary mineshafts were right, "
        "but about as many again were shown that the game does not place; for the mineshafts of badlands "
        "only about 1 in 3 was right. Confirm what you find in the game."));
    QCheckBox *dontShow = new QCheckBox(LootStructureView::tr("Do not show again"), &box);
    box.setCheckBox(dontShow);
    QPushButton *go = box.addButton(LootStructureView::tr("Continue anyway"), QMessageBox::AcceptRole);
    box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(go);
    box.exec();
    const bool ok = box.clickedButton() == go;
    if (ok && dontShow->isChecked())
        settings.setValue(key, true);
    return ok;
}

namespace
{
// Calls a function when its widget is clicked (for labels).
class ClickFilter : public QObject
{
public:
    ClickFilter(QWidget *w, std::function<void()> f) : QObject(w), fn(std::move(f))
    {
        w->installEventFilter(this);
        w->setCursor(Qt::PointingHandCursor);
    }
    bool eventFilter(QObject *, QEvent *e) override
    {
        if (e->type() == QEvent::MouseButtonRelease && static_cast<QMouseEvent*>(e)->button() == Qt::LeftButton)
            fn();
        return false;
    }
private:
    std::function<void()> fn;
};
} // namespace

//==============================================================================

LootStructureView::LootStructureView(QWidget *parent)
    : QWidget(parent)
{
    emptyText = tr("Select a structure to see its chests. You can also right click any structure on the map "
        "and choose Show loot.");
    QVBoxLayout *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(4);

    // the head: stays while the containers scroll
    head = new QWidget(this);
    head->setObjectName("lootHead");
    QVBoxLayout *hl = new QVBoxLayout(head);
    hl->setContentsMargins(0, 4, 0, 4);
    hl->setSpacing(2);
    headTitle = new QLabel(head);
    headTitle->setObjectName("labelLootHeader");
    headTitle->setTextInteractionFlags(Qt::TextSelectableByMouse);
    headTitle->setWordWrap(true);
    // the title with the actions, the details below
    QHBoxLayout *second = new QHBoxLayout;
    second->setSpacing(4);
    second->addWidget(headTitle, 1);
    headDetail = new QLabel(head);
    headDetail->setObjectName("labelDescription");
    headDetail->setWordWrap(true);
    auto button = [&](const QString& text, const QString& tip, const char *name) {
        QToolButton *b = new QToolButton(head);
        b->setText(text);
        b->setObjectName(name);
        b->setToolTip(tip);
        second->addWidget(b);
        return b;
    };
    pushMap = button(tr("Show on map"), tr("Shows the structure on the map, in its dimension."), "pushLootShowMap");
    pushWindow = button(tr("Open in window"), tr("Opens the loot of this structure in a window of its own."),
        "pushLootWindow");
    pushMore = button(tr("More"), tr("Copy, expand or collapse"), "pushLootMore");
    pushMore->setPopupMode(QToolButton::InstantPopup);
    QMenu *more = new QMenu(pushMore);
    more->addAction(tr("Copy /tp command"), this, [this]() {
        const QString y = shown.y ? QString::number(shown.y) : QStringLiteral("~");
        QGuiApplication::clipboard()->setText(QStringLiteral("/tp @p %1 %2 %3").arg(shown.x).arg(y).arg(shown.z));
    });
    more->addAction(tr("Copy position"), this, [this]() {
        QGuiApplication::clipboard()->setText(QStringLiteral("%1 %2").arg(shown.x).arg(shown.z));
    });
    QAction *copySeed = more->addAction(tr("Copy seed"), this, [this]() {
        QGuiApplication::clipboard()->setText(seedText);
    });
    more->addSeparator();
    more->addAction(tr("Expand all"), this, [this]() {
        for (auto& b : blocks) { b.first->setVisible(true); b.second->setVisible(false); }
        for (QToolButton *t : inner->findChildren<QToolButton*>("lootFold")) t->setArrowType(Qt::DownArrow);
    });
    more->addAction(tr("Collapse all"), this, [this]() {
        for (auto& b : blocks) { b.first->setVisible(false); b.second->setVisible(true); }
        for (QToolButton *t : inner->findChildren<QToolButton*>("lootFold")) t->setArrowType(Qt::RightArrow);
    });
    connect(more, &QMenu::aboutToShow, this, [this, copySeed]() { copySeed->setVisible(!seedText.isEmpty()); });
    pushMore->setMenu(more);
    hl->addLayout(second);
    hl->addWidget(headDetail);
    busy = new QProgressBar(head);
    busy->setRange(0, 0);
    busy->setMaximumHeight(6);
    busy->setTextVisible(false);
    busy->hide();
    hl->addWidget(busy);
    outer->addWidget(head);

    scroll = new QScrollArea(this);
    scroll->setObjectName("scrollLoot");
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    inner = new QWidget(scroll);
    layout = new QVBoxLayout(inner);
    layout->setContentsMargins(0, 0, 4, 0);
    layout->setSpacing(6);
    layout->addStretch(1);
    scroll->setWidget(inner);
    outer->addWidget(scroll, 1);

    connect(pushMap, &QToolButton::clicked, this, [this]() { emit showOnMapRequested(shown.kind, shown.x, shown.z); });
    connect(pushWindow, &QToolButton::clicked, this, [this]() { emit openWindowRequested(shown.kind, shown.x, shown.z); });
    setStructure(nullptr, nullptr);
}

void LootStructureView::setWindowButtonVisible(bool on)
{
    windowButton = on;
    pushWindow->setVisible(on && !headTitle->text().isEmpty());
}

void LootStructureView::setEmptyText(const QString& text)
{
    emptyText = text;
}

void LootStructureView::setSeedText(const QString& seed)
{
    seedText = seed;
}

void LootStructureView::setBusy(bool on)
{
    busy->setVisible(on);
}

void LootStructureView::clearBlocks()
{
    blocks.clear();
    // remove what was shown (the stretch at the end stays)
    while (layout->count() > 1)
    {
        QLayoutItem *it = layout->takeAt(0);
        delete it->widget();
        delete it;
    }
}

void LootStructureView::setMessage(const QString& text)
{
    setStructure(nullptr, nullptr);
    QLabel *l = qobject_cast<QLabel*>(layout->itemAt(0)->widget());
    if (l)
        l->setText(text);
}

void LootStructureView::setStructure(std::shared_ptr<const GameData> gd, const StructureLoot *s)
{
    clearBlocks();
    const bool have = s && gd;
    headTitle->setText(have ? QStringLiteral("<b>%1</b>").arg(lootKindText(s->kind).toHtmlEscaped()) +
        QStringLiteral(" · %1, %2%3").arg(s->x).arg(s->y ? QStringLiteral("%1, ").arg(s->y) : QString()).arg(s->z)
        : QString());
    for (QToolButton *b : {pushMap, pushMore})
        b->setVisible(have);
    pushWindow->setVisible(have && windowButton);
    headDetail->setVisible(have);
    if (!have)
    {
        shown = StructureLoot();
        QLabel *l = new QLabel(emptyText, inner);
        l->setObjectName("labelStatus");
        l->setWordWrap(true);
        layout->insertWidget(0, l);
        return;
    }
    shown = *s;
    int estimates = 0;
    for (const Chest& c : s->chests)
        estimates += !c.exact;
    static const char *const dims[] = {QT_TR_NOOP("Nether"), QT_TR_NOOP("Overworld"), QT_TR_NOOP("End")};
    const int dim = lootKindDim(s->kind);
    const QString dimName = dim >= -1 && dim <= 1 ? tr(dims[dim + 1]) : QString();
    QString detail = s->chests.size() == 1 ? tr("%1 · 1 container").arg(dimName)
                                           : tr("%1 · %2 containers").arg(dimName).arg(s->chests.size());
    if (estimates == int(s->chests.size()) && estimates > 0)
        detail += QStringLiteral(" · ") + QStringLiteral("<span style='color:%1'>≈ %2</span>").arg(lootEstimateColor(this).name()).arg(tr("all estimates"));
    else if (estimates)
        detail += QStringLiteral(" · ") + QStringLiteral("<span style='color:%1'>≈ %2</span>").arg(lootEstimateColor(this).name()).arg(estimates == 1 ? tr("1 estimate")
            : tr("%1 estimates").arg(estimates));
    headDetail->setText(detail);

    const bool allEstimates = estimates == int(s->chests.size()) && estimates > 0;
    int at = 0;
    // one block: a title row (collapsible) over an inventory
    auto block = [&](const QString& title, const QString& where, const QString& note, const QString& tip,
                     const std::vector<Item>& items, int minRows, bool collapsed, const QString& summary) {
        QFrame *f = new QFrame(inner);
        f->setObjectName("lootBlock");
        QVBoxLayout *fl = new QVBoxLayout(f);
        fl->setContentsMargins(0, 0, 0, 0);
        fl->setSpacing(4);
        QHBoxLayout *row = new QHBoxLayout;
        row->setSpacing(6);
        QToolButton *arrow = new QToolButton(f);
        arrow->setObjectName("lootFold");
        arrow->setAutoRaise(true);
        arrow->setArrowType(collapsed ? Qt::RightArrow : Qt::DownArrow);
        arrow->setToolTip(tr("Show or hide the contents"));
        row->addWidget(arrow);
        QString text = QStringLiteral("<b>%1</b>").arg(title.toHtmlEscaped());
        // the badge only where not every container is one (the head says so then)
        if (!note.isEmpty() && !allEstimates)
            text += QStringLiteral(" &nbsp;") + QStringLiteral("<span style='color:%1'>≈ %2</span>").arg(lootEstimateColor(this).name()).arg(tr("estimate"));
        QLabel *t = new QLabel(text, f);
        t->setObjectName("labelLootChest");
        t->setToolTip(note.isEmpty() ? tip : (tip.isEmpty() ? note : note + QStringLiteral("\n\n") + tip));
        row->addWidget(t);
        QLabel *sum = new QLabel(summary, f);
        sum->setObjectName("labelDescription");
        sum->setVisible(collapsed);
        row->addWidget(sum);
        row->addStretch(1);
        if (!where.isEmpty())
        {
            QLabel *w = new QLabel(where, f);
            w->setObjectName("labelDescription");
            w->setTextInteractionFlags(Qt::TextSelectableByMouse);
            w->setToolTip(tip);
            row->addWidget(w);
        }
        fl->addLayout(row);
        LootInventory *inv = new LootInventory(f);
        inv->setItems(gd, items, minRows);
        inv->setEstimate(note);
        inv->setVisible(!collapsed);
        fl->addWidget(inv);
        auto toggle = [arrow, inv, sum]() {
            const bool open = !inv->isVisible();
            inv->setVisible(open);
            sum->setVisible(!open);
            arrow->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
        };
        connect(arrow, &QToolButton::clicked, f, toggle);
        // a click anywhere on the title row folds too
        new ClickFilter(t, toggle);
        new ClickFilter(sum, toggle);
        blocks.push_back(std::make_pair(inv, sum));
        layout->insertWidget(at++, f);
        return inv;
    };
    std::vector<Item> totals = s->totals();
    LootInventory *total = block(tr("All containers together"), QString(),
        estimates ? tr("Includes estimated containers.") : QString(), QString(), totals, 1, false,
        totals.size() == 1 ? tr("1 stack") : tr("%1 stacks").arg(totals.size()));
    total->setObjectName("inventoryLootTotal");
    if (!s->error.isEmpty())
    {
        QLabel *l = new QLabel(s->error, inner);
        l->setObjectName("labelStatus");
        l->setWordWrap(true);
        layout->insertWidget(at++, l);
    }
    // many containers: folded, each with a summary
    const bool fold = s->chests.size() > 4;
    for (size_t i = 0; i < s->chests.size(); i++)
    {
        const Chest& c = s->chests[i];
        QString tip = tr("Loot table %1, LootTableSeed %2").arg(c.table).arg(c.lootSeed);
        for (const QString& issue : c.issues)
            tip += QStringLiteral("\n") + tr("Not evaluated exactly: %1").arg(issue);
        int stacks = 0;
        for (const Item& it : c.contents)
            stacks += !it.empty();
        const QString where = c.yExact ? QStringLiteral("%1 %2 %3").arg(c.x).arg(c.y).arg(c.z)
                                       : QStringLiteral("%1 ~%2 %3").arg(c.x).arg(c.y).arg(c.z);
        block(tr("%1. %2").arg(i + 1).arg(lootTableText(c.table)), where, c.exact ? QString() : c.note, tip,
            c.contents, std::max(1, int((c.contents.size() + 8) / 9)), fold,
            stacks == 1 ? tr("1 stack") : tr("%1 stacks").arg(stacks));
    }
}

//==============================================================================

LootStructureWindow::LootStructureWindow(MainWindow *main, const WorldInfo& wi, int kind, int x, int z)
    : QWidget(main, Qt::Window)
    , main(main), wi(wi), structKind(kind), x(x), z(z)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setObjectName("lootStructureWindow");
    setWindowTitle(tr("Loot: %1 at %2, %3").arg(lootKindText(kind)).arg(x).arg(z));
    QVBoxLayout *l = new QVBoxLayout(this);
    labelWorld = new QLabel(tr("Seed %1 · %2").arg(qint64(wi.seed)).arg(worldText(wi.mc, wi.worldType())), this);
    labelWorld->setObjectName("labelDescription");
    labelWorld->setTextInteractionFlags(Qt::TextSelectableByMouse);
    l->addWidget(labelWorld);
    view = new LootStructureView(this);
    view->setWindowButtonVisible(false);
    view->setSeedText(QString::number(qint64(wi.seed)));
    l->addWidget(view, 1);
    connect(view, &LootStructureView::showOnMapRequested, this, [this](int k, int sx, int sz) {
        if (this->main)
            this->main->showStructureOnMap(this->wi, k, sx, sz);
    });
    QHBoxLayout *buttons = new QHBoxLayout;
    buttons->addStretch(1);
    pushOpenTab = new QPushButton(tr("Open in Loot tab"), this);
    pushOpenTab->setObjectName("pushLootOpenTab");
    pushOpenTab->setToolTip(tr("Lists this structure first in the Loot tool. The map switches to this seed, "
        "version and world type if it shows another one."));
    buttons->addWidget(pushOpenTab);
    QPushButton *close = new QPushButton(tr("Close"), this);
    buttons->addWidget(close);
    l->addLayout(buttons);
    connect(close, &QPushButton::clicked, this, &QWidget::close);
    connect(pushOpenTab, &QPushButton::clicked, this, [this]() {
        if (this->main)
            this->main->openStructureLootTab(this->wi, structKind, this->x, this->z);
    });
    QSettings settings(appSettingsId(), appSettingsId());
    resize(settings.value(QStringLiteral("loot/windowSize"), QSize(560, 680)).toSize());
    start();
}

void LootStructureWindow::closeEvent(QCloseEvent *e)
{
    QSettings settings(appSettingsId(), appSettingsId());
    settings.setValue(QStringLiteral("loot/windowSize"), size());
    QWidget::closeEvent(e);
}

LootStructureWindow *LootStructureWindow::open(MainWindow *main, const WorldInfo& wi, int kind, int x, int z)
{
    if (!lootConfirmRough(main, kind))
        return nullptr;
    for (LootStructureWindow *w : main->findChildren<LootStructureWindow*>(QString(), Qt::FindDirectChildrenOnly))
    {
        const WorldInfo& o = w->world();
        if (w->kind() == kind && w->x == x && w->z == z && o.seed == wi.seed && o.mc == wi.mc &&
            o.worldType() == wi.worldType())
        {
            w->show();
            w->raise();
            w->activateWindow();
            return w;
        }
    }
    LootStructureWindow *w = new LootStructureWindow(main, wi, kind, x, z);
    w->show();
    return w;
}

namespace {

// The structure jobs of the loot windows. They use the caches of game data and
// terrain (function statics), so the app waits for them before it quits
// instead of letting one outlive the caches; a closed window does not stop
// its job, the job only drops its result.
struct StructureJob
{
    std::thread thread;
    std::shared_ptr<std::atomic<bool>> done;
};
std::mutex structureJobsMutex;
std::vector<StructureJob> structureJobs;

void joinStructureJobs(bool all)
{
    std::vector<StructureJob> finished;
    {
        std::lock_guard<std::mutex> lock(structureJobsMutex);
        for (auto it = structureJobs.begin(); it != structureJobs.end();)
        {
            if (all || it->done->load())
            {
                finished.push_back(std::move(*it));
                it = structureJobs.erase(it);
            }
            else
                ++it;
        }
    }
    for (StructureJob& j : finished)
        j.thread.join();
}

void startStructureJob(std::function<void()> work)
{
    static std::once_flag hook;
    std::call_once(hook, []() {
        QObject::connect(qApp, &QCoreApplication::aboutToQuit, qApp, []() { joinStructureJobs(true); });
    });
    joinStructureJobs(false);
    auto done = std::make_shared<std::atomic<bool>>(false);
    std::thread t([work = std::move(work), done]() {
        work();
        done->store(true);
    });
    std::lock_guard<std::mutex> lock(structureJobsMutex);
    structureJobs.push_back({ std::move(t), done });
}

} // namespace

void LootStructureWindow::start()
{
    QString reason;
    if (!lootWorldSupported(wi, &reason))
    {
        view->setMessage(reason);
        finished = true;
        return;
    }
    if (!loot::kindSupported(structKind))
    {
        view->setMessage(tr("The loot of this structure is not known yet."));
        finished = true;
        return;
    }
    const QString path = main && main->vanillaData ? main->vanillaData->find(wi.mc).path : QString();
    if (path.isEmpty())
    {
        view->setMessage(tr("The loot tables are part of the game, not of Seed Atlas. No game file of "
            "Minecraft %1 was chosen or downloaded yet. Open the Loot tool to choose the game's jar "
            "file or to download it from Mojang.").arg(VanillaData::gameVersion(wi.mc)));
        finished = true;
        return;
    }
    view->setMessage(tr("Computing..."));
    view->setBusy(true);
    QPointer<LootStructureWindow> self(this);
    const WorldInfo w = wi;
    const int kind = structKind, bx = x, bz = z;
    startStructureJob([self, w, kind, bx, bz, path]() {
        QString error;
        std::shared_ptr<const GameData> gd = lootGameData(w.mc, path, &error);
        auto s = std::make_shared<StructureLoot>();
        if (gd)
        {
            bool exact = false;
            loot::TerrainFn terrain;
            loot::SolidFn solid;
            if (kind == loot::STRUCT_VILLAGE || kind == loot::STRUCT_OUTPOST || kind == loot::STRUCT_ABANDONED_CAMP ||
                kind == loot::STRUCT_MINESHAFT)
                terrain = lootTerrain(w, path, &exact, kind == loot::STRUCT_MINESHAFT ? &solid : nullptr);
            loot::structureLoot(*gd, w.seed, w.genFlags(), kind, bx, bz, s.get(), terrain, exact, nullptr, true, solid);
        }
        QMetaObject::invokeMethod(qApp, [self, gd, s, error]() {
            if (self)
                self->showResult(gd, s, error);
        }, Qt::QueuedConnection);
    });
}

void LootStructureWindow::showResult(std::shared_ptr<const GameData> gd, std::shared_ptr<StructureLoot> s,
    const QString& error)
{
    finished = true;
    view->setBusy(false);
    if (!gd)
    {
        view->setMessage(error);
        return;
    }
    if (s->chests.empty() && !s->error.isEmpty())
    {
        view->setMessage(s->error);
        return;
    }
    chests = int(s->chests.size());
    if (s->chests.empty())
    {
        view->setMessage(tr("This structure has no containers."));
        return;
    }
    view->setStructure(gd, s.get());
}
