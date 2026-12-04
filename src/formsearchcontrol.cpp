#include "formsearchcontrol.h"

#include <QFileInfo>
#include "widgets.h"
#include "ui_formsearchcontrol.h"

#include "mainwindow.h"
#include "message.h"
#include "datapackworld.h"
#include "formdpconditions.h"
#include "rangedialog.h"
#include "resultlist.h"
#include "search.h"
#include "util.h"

#include <QAction>
#include <QCheckBox>
#include <QClipboard>
#include <QFileDialog>
#include <QFontMetrics>
#include <QMenu>
#include <QSettings>
#include <QThread>


static QString valueText(int kind, double v)
{
    if (std::isnan(v))
        return QString();
    if (kind == VALUE_COVERAGE)
        return QString::number(v, 'f', 1);
    return QString::number((qint64) v);
}

QVariant SeedTableModel::data(const QModelIndex& index, int role) const
{
    const int vc = index.column() - COL_MAX;
    if (vc >= 0)
    {   // a value column
        const Seed& s = seeds[index.row()];
        if (role == Qt::DisplayRole)
        {
            if (s.valstate == VAL_PENDING)
                return QString::fromUtf8("…");
            if (s.valstate == VAL_NOMATCH)
                return QString::fromUtf8("—");
            return valueText(cols[vc].kind, value(index.row(), vc));
        }
        if (role == Qt::UserRole)
            return value(index.row(), vc);
        if (role == Qt::ToolTipRole)
        {
            if (s.valstate == VAL_PENDING)
                return tr("Being worked out");
            if (s.valstate == VAL_NOMATCH)
                return tr("This seed does not meet the conditions (it was added without a "
                    "search), so it has no values.");
            if (std::isnan(value(index.row(), vc)))
                return tr("No value: the seed met the conditions without this one (another "
                    "branch of an OR, or a condition under a NOT).");
            return QVariant();
        }
        if (role == Qt::TextAlignmentRole)
            return QVariant::fromValue((int)Qt::AlignRight | Qt::AlignVCenter);
        return QVariant();
    }
    if (role == Qt::DisplayRole)
    {
        if (index.column() == COL_SEED)
            return seeds[index.row()].txtSeed;
        if (index.column() == COL_HEX48)
            return seeds[index.row()].txtHex48;
        if (index.column() == COL_TOP16)
            return seeds[index.row()].txtTop16;
    }
    else if (role == Qt::UserRole)
    {
        if (index.column() == COL_HEX48)
            return seeds[index.row()].varHex48;
        if (index.column() == COL_TOP16)
            return seeds[index.row()].varTop16;
        return seeds[index.row()].varSeed;
    }
    else if (role == Qt::TextAlignmentRole)
    {
        static QVariant align = QVariant::fromValue((int)Qt::AlignRight | Qt::AlignVCenter);
        if (index.column() != COL_HEX48)
            return align;
    }
    return QVariant();
}

QVariant SeedTableModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (section < 0)
        return QVariant();
    if (role == Qt::InitialSortOrderRole)
        return QVariant::fromValue(Qt::DescendingOrder);
    const int vc = section - COL_MAX;
    if (orientation == Qt::Horizontal && vc >= 0 && vc < (int)cols.size())
    {
        if (role == Qt::DisplayRole)
            return valueColumnTitle(cols[vc]);
        if (role == Qt::ToolTipRole)
            return vc < coltips.size() ? coltips[vc] : QString();
        return QVariant();
    }
    if (role == Qt::DisplayRole && orientation == Qt::Horizontal)
    {
        if (section == COL_SEED)
            return QVariant::fromValue(tr("seed"));
        if (section == COL_TOP16)
            return QVariant::fromValue(tr("top 16"));
        if (section == COL_HEX48)
            return QVariant::fromValue(tr("lower 48 bit"));
    }
    if (role == Qt::ToolTipRole && orientation == Qt::Horizontal)
    {   // the header texts are kept short (and stable for exports)
        if (section == COL_SEED)
            return QVariant::fromValue(tr("The world seed"));
        if (section == COL_TOP16)
            return QVariant::fromValue(tr("The upper 16 bits of the seed. Seeds that differ only "
                "here share their structure positions but not their biomes."));
        if (section == COL_HEX48)
            return QVariant::fromValue(tr("The lower 48 bits of the seed (the structure seed) in "
                "hexadecimal. They decide where most structures can generate."));
    }
    if (role == Qt::DisplayRole && orientation == Qt::Vertical)
        return QVariant::fromValue(section + 1);
    return QVariant();
}

int SeedTableModel::insertSeeds(const std::vector<SeedHit>& hits, int state)
{
    int row = seeds.size();
    beginInsertRows(QModelIndex(), row, row + (int)hits.size() - 1);
    for (const SeedHit& hit : hits)
    {
        const uint64_t seed = hit.seed;
        Seed s;
        s.seed = seed;
        s.varSeed = QVariant::fromValue(seed);
        s.varTop16 = QVariant::fromValue((quint64)(seed>>48) & 0xFFFF);
        s.varHex48 = QVariant::fromValue((quint64)(seed & MASK48));
        s.txtSeed = QVariant::fromValue(QString::asprintf("%" PRId64, seed));
        s.txtTop16 = QVariant::fromValue(QString::asprintf("%04llx", (quint64)(seed>>48) & 0xFFFF));
        s.txtHex48 = QVariant::fromValue(QString::asprintf("%012llx", (quint64)(seed & MASK48)));
        s.values = hit.values;
        s.valstate = cols.empty() ? VAL_KNOWN : state;
        if (s.valstate == VAL_KNOWN && s.values.size() != (qsizetype)cols.size())
            s.values = QVector<double>((qsizetype)cols.size(), NAN);
        rowOf.insert(seed, seeds.size());
        seeds.append(s);
    }
    endInsertRows();
    return row;
}

void SeedTableModel::removeRow(int row)
{
    beginRemoveRows(QModelIndex(), row, row);
    seeds.removeAt(row);
    rowOf.clear();
    for (int i = 0; i < seeds.size(); i++)
        rowOf.insert(seeds[i].seed, i);
    endRemoveRows();
}

void SeedTableModel::reset()
{
    rowOf.clear();
    if (seeds.empty())
        return;
    beginRemoveRows(QModelIndex(), 0, seeds.size() - 1);
    seeds.clear();
    endRemoveRows();
}

void SeedTableModel::setColumns(const std::vector<ValueColumn>& newcols, const QStringList& tips)
{
    beginResetModel();
    cols = newcols;
    coltips = tips;
    for (Seed& s : seeds)
    {
        s.values.clear();
        s.valstate = cols.empty() ? VAL_KNOWN : VAL_PENDING;
    }
    endResetModel();
}

void SeedTableModel::setValues(uint64_t seed, const double *values, bool match)
{
    auto it = rowOf.constFind(seed);
    if (it == rowOf.constEnd())
        return;
    const int row = it.value();
    Seed& s = seeds[row];
    s.values = QVector<double>((qsizetype)cols.size(), NAN);
    if (match)
        for (size_t i = 0; i < cols.size(); i++)
            s.values[i] = values[i];
    s.valstate = match ? VAL_KNOWN : VAL_NOMATCH;
    if (!cols.empty())
        emit dataChanged(index(row, COL_MAX), index(row, COL_MAX + (int)cols.size() - 1));
}

// The values of listed seeds that have none yet, worked out by a few
// threads; the results come back to FormSearchControl::onValues().
struct FormSearchControl::ValueWork
{
    uint64_t gen = 0;       // tells the results of this work from older ones
    std::atomic_bool stop{false};
    std::atomic<size_t> next{0};
    std::atomic<size_t> done{0};
    std::vector<uint64_t> seeds;
    ConditionTree tree;
    int mc = 0;
    uint32_t genflags = 0;
    std::vector<ValueColumn> cols;
    std::vector<QThread*> threads;

    ~ValueWork()
    {
        stop = true;
        for (QThread *t : threads)
        {
            t->wait();
            delete t;
        }
    }
};

FormSearchControl::FormSearchControl(MainWindow *parent)
    : QWidget(parent)
    , parent(parent)
    , ui(new Ui::FormSearchControl)
    , model()
    , proxy()
    , sthread(this)
    , elapsed()
    , stimer()
    , resultfile()
    , slist64path()
    , slist64fnam()
    , slist64()
    , smin(0)
    , smax(~(uint64_t)0)
    , qbuf()
    , resultSeeds()
    , nextupdate()
    , updt(20)
{
    ui->setupUi(this);
    ui->labelStatus->setWordWrap(true);
    ui->labelStatus->setMinimumWidth(0);
    ui->labelStatus->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    styleInfoButton(ui->buttonSearchHelp);

    // Plain names; the technical name of each search type is in its tooltip.
    // The item order is not stored (the data is), so it can follow use.
    const struct { int type; QString name, tip; } searchTypes[] = {
        { SEARCH_INC, tr("All seeds in order"),
          tr("Checks every seed, one after another, from the start seed on. "
             "The right choice for most searches, especially for biomes. "
             "(Technical name: incremental)") },
        { SEARCH_BLOCKS, tr("Structure seeds first"),
          tr("First finds structure seeds (the lower 48 bits of a seed, which decide where "
             "most structures can be) that can match, then checks all 65,536 world seeds "
             "that share each of them. Faster when the conditions ask for rare structure "
             "positions. (Technical name: 48-bit family blocks)") },
        { SEARCH_48ONLY, tr("Structure seeds only"),
          tr("Lists structure seeds (lower 48 bits) that may match, without checking full "
             "world seeds, so biomes and other full-seed conditions are not confirmed. Useful "
             "as input for the seed generator later. (Technical name: 48-bit only)") },
        { SEARCH_LIST, tr("Seeds from a file..."),
          tr("Checks only the seeds listed in a text file, one seed per line. "
             "(Technical name: seed list from file)") },
    };
    for (const auto& t : searchTypes)
    {
        ui->comboSearchType->addItem(t.name, t.type);
        ui->comboSearchType->setItemData(ui->comboSearchType->count() - 1, t.tip, Qt::ToolTipRole);
    }
    ui->label->setToolTip(tr("How the search goes through the seeds. Hover over an entry "
        "for when to pick it."));
    ui->buttonMore->setToolTip(tr("All seeds in order: limit the range of seeds. "
        "Seeds from a file: choose the file."));
    ui->label_2->setToolTip(tr("The seed the search continues from"));

    checkAdvanced = new QCheckBox(tr("Advanced options"), this);
    checkAdvanced->setToolTip(tr("Show the expert options: search type, start seed, "
        "structure seed generator and result columns, and the Locations sampling pattern"));
    ui->layoutOptions->insertWidget(0, checkAdvanced);

    checkRandom = new QCheckBox(tr("Random start"), this);
    checkRandom->setObjectName("checkRandomStart");
    checkRandom->setToolTip(tr("A new search starts at a random seed and goes through all seeds "
        "of the search from there (past the last one it continues with the first), so separate "
        "searches find different seeds first and none is left out. A stopped search continues "
        "where it stopped. Off: a new search starts at the first seed, so the same search "
        "always finds the same seeds first. (Not for seeds from a file, and not when a seed "
        "to continue from is set under the advanced options.)"));
    {
        QSettings settings(appSettingsId(), appSettingsId());
        checkRandom->setChecked(settings.value("search/randomStart", true).toBool());
    }
    connect(checkRandom, &QCheckBox::toggled, this, [](bool on) {
        QSettings settings(appSettingsId(), appSettingsId());
        settings.setValue("search/randomStart", on);
    });
    ui->layoutOptions->insertWidget(ui->layoutOptions->indexOf(ui->checkStop), checkRandom);

    QLabel *labelCenter = new QLabel(tr("Center:"), this);
    comboCenter = new StyledComboBox(this);
    comboCenter->setObjectName("comboCenter");
    comboCenter->addItem(tr("0, 0"), false);
    comboCenter->addItem(tr("Spawn"), true);
    const QString centerTip = tr("<html><body><p>Where the conditions measured from the world "
        "origin (0, 0) are measured from. <b>Spawn</b>: from the world spawn of each seed, as "
        "if they referred to a spawn condition. This is much slower: the spawn is worked out "
        "for every seed, and the quick structure seed checks cannot rule out seeds before.</p>"
        "<p>Nether and End conditions use the same coordinates as the spawn (not divided by "
        "8); put a \"Coordinate factor x/8\" condition in between for the Nether. A spawn "
        "condition measured from the origin is always met around the spawn. Only for \"All "
        "seeds in order\" and \"Seeds from a file\", without the seed generator. The spawn "
        "is Seed Atlas' estimate: against real 26.3 and 26.4 servers it matched for 17 of 20 "
        "seeds and was at most 24 blocks off, so confirm a seed in the game.</p></body></html>");
    labelCenter->setToolTip(centerTip);
    comboCenter->setToolTip(centerTip);
    comboCenter->setProperty("tip", centerTip);
    ui->layoutOptions->insertWidget(ui->layoutOptions->indexOf(checkRandom), labelCenter);
    ui->layoutOptions->insertWidget(ui->layoutOptions->indexOf(checkRandom), comboCenter);
    connect(comboCenter, QOverload<int>::of(&QComboBox::activated), this,
        &FormSearchControl::onCenterChanged);
    ui->labelProgress->setMinimumWidth(0);
    setEmptyHint(ui->results, tr("No matching seeds yet. Add conditions, then start the search."));
    connect(checkAdvanced, &QCheckBox::toggled, this, &FormSearchControl::advancedChanged);

    model = new SeedTableModel(ui->results);
    proxy = new SeedSortProxy(ui->results);

    proxy->setSourceModel(model);
    proxy->setDynamicSortFilter(false);
    ui->results->setModel(proxy);

    ui->results->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    ui->results->setShowGrid(false);
    ui->results->horizontalHeader()->setMinimumSectionSize(24);
    ui->results->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    ui->results->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    connect(ui->results->horizontalHeader(), &QHeaderView::sortIndicatorChanged, this, &FormSearchControl::onSort);
    ui->results->sortByColumn(-1, Qt::AscendingOrder);

    connect(&sthread, &SearchMaster::searchResults, this, &FormSearchControl::searchResults);
    connect(&sthread, &SearchMaster::searchFinish, this, &FormSearchControl::searchFinish, Qt::QueuedConnection);

    connect(&stimer, &QTimer::timeout, this, QOverload<>::of(&FormSearchControl::progressTimeout));
    valueTimer.setSingleShot(true);
    connect(&valueTimer, &QTimer::timeout, this, &FormSearchControl::startValueWork);
    sortTimer.setSingleShot(true);
    connect(&sortTimer, &QTimer::timeout, this, &FormSearchControl::sortAgain);

    connect(ui->results->selectionModel(), &QItemSelectionModel::selectionChanged,
        this, &FormSearchControl::onSeedSelectionChanged);

    searchProgressReset();

    searchLockUi(false);
    updateExportButton();
}

FormSearchControl::~FormSearchControl()
{
    stimer.stop();
    stopValueWork();
    sthread.stopSearch();
    delete ui;
}

bool FormSearchControl::event(QEvent *e)
{
    if (e->type() == QEvent::LayoutRequest)
    {
        QFontMetrics fm = QFontMetrics(ui->results->font());
        ui->results->verticalHeader()->setDefaultSectionSize(fm.height());
    }
    return QWidget::event(e);
}

std::vector<uint64_t> FormSearchControl::getResults()
{
    int n = proxy->rowCount();
    std::vector<uint64_t> results (n);
    for (int i = 0; i < n; i++)
    {
        results[i] = proxy->data(proxy->index(i, SeedTableModel::COL_SEED), Qt::UserRole).toULongLong();
    }
    return results;
}

SearchConfig FormSearchControl::getSearchConfig()
{
    SearchConfig s;
    s.searchtype = ui->comboSearchType->currentData().toInt();
    s.threads = configuredThreadCount();
    s.slist64path = slist64path;
    s.startseed = ui->lineStart->text().toLongLong();
    s.stoponres = ui->checkStop->isChecked();
    s.smin = smin;
    s.smax = smax;
    applyRunOrigin(s);
    s.spawnCenter = spawnCenter();
    return s;
}

// What the positions of a run refer to: the search type, the range, the seed
// list and the seed generator (its 48-bit lists).
QString FormSearchControl::searchSpace()
{
    const int type = ui->comboSearchType->currentData().toInt();
    QString space = QString("%1 %2 %3 %4").arg(type).arg(smin).arg(smax).arg(slist64path);
    if (type != SEARCH_LIST)
    {
        Gen48Config gen48 = parent->formGen48->getConfig(false);
        QTextStream stream(&space);
        stream << "\n";
        gen48.write(stream);
    }
    return space;
}

// a position the run itself sets (start, progress, end): its origin stays
void FormSearchControl::setRunPosition(uint64_t seed)
{
    runPos = seed;
    ui->lineStart->setText(QString::asprintf("%" PRId64, (int64_t)seed));
}

// The one place where the origin of a run goes to a search or a session: it
// holds only with the search space and the position of its run. In another
// space (range, seed list, generator) a new run starts from the beginning; at
// another position (a start seed typed in) the search goes on from there
// without an origin, as a run without one does.
void FormSearchControl::applyRunOrigin(SearchConfig& sc)
{
    sc.hasOrigin = false;
    sc.origin = 0;
    if (!runHasOrigin)
        return;
    if (searchSpace() != runSpace)
        sc.startseed = 0;
    else if (sc.startseed == runPos)
    {
        sc.hasOrigin = true;
        sc.origin = runOrigin;
    }
}

bool FormSearchControl::spawnCenter() const
{
    // (kept while a datapack world is shown, whose searches ignore it)
    return comboCenter->currentData().toBool();
}

void FormSearchControl::setDatapackMode(bool on)
{
    if (comboCenter->isEnabled() == !on)
        return;
    comboCenter->setEnabled(!on);
    comboCenter->setToolTip(on ? tr("Datapack worlds have no spawn in Seed Atlas: their "
        "searches are centered on 0, 0.") : comboCenter->property("tip").toString());
}

void FormSearchControl::onCenterChanged()
{
    // the results and the position belong to the other center
    if (hasResultsOrProgress() || searchRunning)
        invalidateResults();
    else
        searchProgressReset();
    emit centerChanged(spawnCenter());
}

void FormSearchControl::setRandomStart(bool on)
{
    // (for tests: not stored in the settings)
    const QSignalBlocker blocker(checkRandom);
    checkRandom->setChecked(on);
}

// Two condition lists that differ in the result column of a condition and
// in nothing else. (A change signal without any difference discards the
// results as before: it can stand for what the conditions do not show, such
// as an edited script.)
static bool onlyValuesDiffer(const std::vector<Condition>& a, const std::vector<Condition>& b)
{
    if (a.size() != b.size())
        return false;
    bool differ = false;
    for (size_t i = 0; i < a.size(); i++)
    {
        Condition x = a[i], y = b[i];
        differ |= x.valueChoice() != y.valueChoice();
        x.setValueChoice(VALUE_AUTO);
        y.setValueChoice(VALUE_AUTO);
        if (x.toHex() != y.toHex())
            return false;
    }
    return differ;
}

void FormSearchControl::conditionsChanged(const std::vector<Condition>& cv)
{
    if (!searchRunning && !knownConds.empty() && onlyValuesDiffer(knownConds, cv))
    {   // only the result columns: keep the results and the progress
        knownConds = cv;
        if (!parent->datapackMode())
            applyValueColumns(cv);
        return;
    }
    knownConds = cv;
    invalidateResults();
}

void FormSearchControl::applyValueColumns(const std::vector<Condition>& cv)
{
    std::vector<ValueColumn> cols = conditionValueColumns(cv);
    bool same = cols.size() == model->cols.size();
    for (size_t i = 0; same && i < cols.size(); i++)
        same = cols[i].id == model->cols[i].id && cols[i].kind == model->cols[i].kind;
    if (same)
        return;
    stopValueWork();
    const bool wasValueSort = proxy->column >= SeedTableModel::COL_MAX;
    QStringList tips;
    for (const ValueColumn& col : cols)
    {
        QString what;
        for (const Condition& c : cv)
            if (c.save == col.id)
                what = c.summary(false).simplified();
        tips.append(tr("%1 of condition %2. Click to sort the seeds by it (best first).")
            .arg(valueKindName(col.kind)).arg(what));
    }
    model->setColumns(cols, tips);
    const bool advancedCols = advanced;
    ui->results->setColumnHidden(1, !advancedCols);
    ui->results->setColumnHidden(2, !advancedCols);
    if (!cols.empty())
    {   // sorted by the first value, best first
        ui->results->horizontalHeader()->setSortIndicatorShown(true);
        ui->results->sortByColumn(SeedTableModel::COL_MAX, Qt::DescendingOrder);
        if (!model->seeds.empty())
            valueTimer.start(0);
    }
    else if (wasValueSort)
    {   // back to the order found
        // (an invalid column sorts the rows by their order in the model:
        // ascending is the order found, descending would reverse it)
        ui->results->horizontalHeader()->setSortIndicatorShown(false);
        ui->results->horizontalHeader()->setSortIndicator(-1, Qt::AscendingOrder);
        proxy->sort(-1, Qt::AscendingOrder);
    }
}

bool FormSearchControl::valuesPending() const
{
    if (valueWork && valueWork->done.load() < valueWork->seeds.size())
        return true;
    if (model->cols.empty())
        return false;
    for (const SeedTableModel::Seed& s : model->seeds)
        if (s.valstate == SeedTableModel::VAL_PENDING)
            return true;
    return valueTimer.isActive();
}

void FormSearchControl::stopValueWork()
{
    valueTimer.stop();
    valueWork.reset(); // (stops and waits for its threads)
}

void FormSearchControl::startValueWork()
{
    if (model->cols.empty() || parent->datapackMode())
        return;
    std::vector<uint64_t> seeds;
    for (const SeedTableModel::Seed& s : std::as_const(model->seeds))
        if (s.valstate == SeedTableModel::VAL_PENDING)
            seeds.push_back(s.seed);
    if (seeds.empty())
        return;
    stopValueWork();
    WorldInfo wi;
    parent->getSeed(&wi, false);
    std::shared_ptr<ValueWork> work = std::make_shared<ValueWork>();
    static uint64_t generation = 0;
    work->gen = ++generation;
    work->seeds = seeds;
    work->mc = wi.mc;
    work->genflags = wi.genFlags();
    work->cols = model->cols;
    const SearchConfig sc = getSearchConfig();
    if (!searchConditionTree(knownConds, wi.mc, sc.spawnCenter, work->tree).isEmpty())
    {   // the conditions cannot be searched: no values
        for (uint64_t s : seeds)
            model->setValues(s, nullptr, false);
        return;
    }
    valueWork = work;
    const int nthreads = std::max(1, std::min<int>(configuredThreadCount(), (int)(seeds.size() + 63) / 64));
    ValueWork *w = work.get();
    for (int t = 0; t < nthreads; t++)
    {
        const uint64_t gen = w->gen;
        // (the threads see the work only through w: it waits for them when it
        // goes, so they must not keep it alive)
        QThread *thread = QThread::create([this, w, gen]() {
            SearchThreadEnv env;
            if (!env.init(w->mc, w->genflags, w->tree).isEmpty())
                return;
            env.stop = &w->stop;
            const size_t ncols = w->cols.size();
            std::vector<SeedHit> hits;
            std::vector<char> match;
            QElapsedTimer clock;
            clock.start();
            while (!w->stop)
            {
                size_t i = w->next.fetch_add(1);
                if (i >= w->seeds.size())
                    break;
                SeedHit hit{ w->seeds[i], QVector<double>((qsizetype)ncols, NAN) };
                env.setSeed(hit.seed);
                bool ok = testTreeValues({0, 0}, &env, w->cols, hit.values.data());
                if (w->stop)
                    break;
                hits.push_back(std::move(hit));
                match.push_back(ok);
                if (hits.size() >= 256 || clock.elapsed() > 100)
                {
                    QMetaObject::invokeMethod(this, [this, gen, hits, match]() {
                        onValues(gen, hits, match);
                    }, Qt::QueuedConnection);
                    hits.clear();
                    match.clear();
                    clock.start();
                }
            }
            if (!hits.empty() && !w->stop)
                QMetaObject::invokeMethod(this, [this, gen, hits, match]() {
                    onValues(gen, hits, match);
                }, Qt::QueuedConnection);
        });
        thread->setObjectName("result values");
        work->threads.push_back(thread);
    }
    for (QThread *t : work->threads)
        t->start(QThread::LowPriority);
    ui->labelStatus->setText(tr("Working out the values of %n seed(s)...", "", (int)seeds.size()));
}

void FormSearchControl::onValues(uint64_t gen, std::vector<SeedHit> hits,
                                 std::vector<char> match)
{
    if (!valueWork || valueWork->gen != gen)
        return; // (stopped)
    ValueWork *work = valueWork.get();
    for (size_t i = 0; i < hits.size(); i++)
        model->setValues(hits[i].seed, hits[i].values.data(), match[i]);
    const size_t done = work->done.fetch_add(hits.size()) + hits.size();
    if (proxy->column >= SeedTableModel::COL_MAX && !sortTimer.isActive())
        sortTimer.start(done >= work->seeds.size() ? 0 : 300);
    if (done >= work->seeds.size())
    {
        if (!searchRunning)
            ui->labelStatus->setText(tr("Values worked out for %n seed(s).", "", (int)work->seeds.size()));
        // (the threads have ended or are about to; their work is released
        // when the next work starts or the results go)
    }
}

void FormSearchControl::sortAgain()
{
    if (proxy->column >= 0)
        proxy->sort(proxy->column, proxy->order);
}

bool FormSearchControl::setSearchConfig(SearchConfig s, bool quiet)
{
    bool ok = true;
    if (s.searchtype >= SEARCH_INC && s.searchtype <= SEARCH_48ONLY)
    {
        ui->comboSearchType->setCurrentIndex(ui->comboSearchType->findData(s.searchtype));
        on_comboSearchType_currentIndexChanged(s.searchtype);
    }
    else
    {
        ok = false;
    }

    ui->checkStop->setChecked(s.stoponres);
    smin = s.smin;
    smax = s.smax;
    runHasOrigin = s.hasOrigin;
    runOrigin = s.origin;
    if (spawnCenter() != s.spawnCenter)
    {
        comboCenter->setCurrentIndex(s.spawnCenter ? 1 : 0);
        emit centerChanged(s.spawnCenter);
    }

#if WASM
    (void) quiet;
#else
    if (ok)
        ok &= setList64(s.slist64path, quiet);
#endif

    ui->lineStart->setText(QString::asprintf("%" PRId64, (int64_t)s.startseed));
    // (the space of the session: its range, list and generator are set now)
    runSpace = searchSpace();
    runPos = s.startseed;

    return ok;
}

void FormSearchControl::stopSearch()
{
    sthread.stopSearch();
    onBufferTimeout();
}

bool FormSearchControl::setList64(QString path, bool quiet)
{
    if (!path.isEmpty())
    {
        QFileInfo finfo(path);
        parent->prevdir = finfo.absolutePath();
        slist64fnam = finfo.fileName();
        slist64path = path;
        uint64_t *l = NULL;
        uint64_t len;
        QByteArray ba = path.toLocal8Bit();
        l = loadSavedSeeds(ba.data(), &len);
        if (l != NULL)
        {
            slist64.assign(l, l+len);
            updateSearchProgress(0, len, l[0]);
            free(l);
            return true;
        }
        else if (!quiet)
        {
            int button = warn(this, tr("Warning"),
                tr("Failed to load the seed list from file:\n\"%1\"").arg(path),
                tr("Reset list path?"), QMessageBox::Reset | QMessageBox::Ignore);
            if (button != QMessageBox::Ignore)
            {
                slist64fnam.clear();
                slist64path.clear();
                slist64.clear();
            }
        }
    }
    return false;
}

bool FormSearchControl::setList64(QTextStream& stream)
{
    slist64fnam.clear();
    slist64path.clear();
    slist64.clear();

    while (!stream.atEnd())
    {
        QByteArray line = stream.readLine().toLocal8Bit();
        uint64_t s = 0;
        if (sscanf(line.data(), "%" PRId64, (int64_t*)&s) == 1)
            slist64.push_back(s);
    }

    if (!slist64.empty())
        updateSearchProgress(0, slist64.size(), slist64[0]);

    return true;
}

void FormSearchControl::setResultsPath(QString path)
{
    resultfile.close();
    resultfile.setFileName(path);
}

void FormSearchControl::searchLockUi(bool lock)
{
    searchRunning = lock;
    if (lock)
    {
        ui->comboSearchType->setEnabled(false);
        ui->buttonMore->setEnabled(false);
    }
    else
    {
        ui->buttonStart->setText(tr("Start search"));
        ui->buttonStart->setChecked(false);
        ui->buttonStart->setEnabled(true);
        ui->comboSearchType->setEnabled(true);
        int type = ui->comboSearchType->currentData().toInt();
        ui->buttonMore->setEnabled(type == SEARCH_INC || type == SEARCH_LIST);
    }
    emit searchStatusChanged(lock);
}

void FormSearchControl::setAdvanced(bool advanced)
{
    {
        const QSignalBlocker blocker(checkAdvanced);
        checkAdvanced->setChecked(advanced);
    }
    // keep an expert choice visible while it is in effect
    bool special = ui->comboSearchType->currentData().toInt() != SEARCH_INC;
    for (QWidget *w : {(QWidget*)ui->label, (QWidget*)ui->buttonSearchHelp,
            (QWidget*)ui->comboSearchType, (QWidget*)ui->buttonMore})
        w->setVisible(advanced || special);
    ui->label_2->setVisible(advanced);
    ui->lineStart->setVisible(advanced);
    ui->results->setColumnHidden(1, !advanced);
    ui->results->setColumnHidden(2, !advanced);
    this->advanced = advanced;
    if (!isSearching())
        searchProgressReset();
}

bool FormSearchControl::isSearching() const
{
    return ui->buttonStart->isChecked();
}

void FormSearchControl::setSearchMode(int mode)
{
    ui->comboSearchType->setCurrentIndex(ui->comboSearchType->findData(mode));
    if (mode == SEARCH_LIST)
    {
        on_buttonMore_clicked();
    }
    else
    {
        slist64.clear();
        slist64path.clear();
        slist64fnam.clear();
    }
}

void FormSearchControl::setSearchRange(uint64_t smin, uint64_t smax)
{
    this->smin = smin;
    this->smax = smax;
    searchProgressReset();
}

bool FormSearchControl::getSeed(int row, uint64_t *seed)
{
    QAbstractItemModel *model = ui->results->model();
    if (row < 0 || row >= model->rowCount())
        return false;
    QModelIndex idx = model->index(row, SeedTableModel::COL_SEED);
    *seed = model->data(idx, Qt::UserRole).toULongLong();
    return true;
}


void FormSearchControl::invalidateResults()
{
    if (searchRunning && !discardSearch)
    {   // the running search still uses the old filters: stop it and ignore
        // what it reports until it has finished (see searchFinish())
        discardSearch = true;
        ui->buttonStart->setText(tr("Start search"));
        ui->buttonStart->setChecked(false);
        ui->buttonStart->setEnabled(false);
        sthread.stopSearch();
    }
    // the progress belongs to the discarded results, so start over as well
    stopValueWork();
    if (!searchRunning)
        ui->labelStatus->clear(); // (it spoke of the results that are gone)
    model->reset();
    resultSeeds.clear();
    qbuf.clear();
    updateExportButton();
    searchProgressReset();
    ui->lineStart->setText("0");
    runHasOrigin = false;
    runOrigin = 0;
}

void FormSearchControl::on_buttonClear_clicked()
{
    invalidateResults();
}

void FormSearchControl::on_buttonStart_clicked()
{
    if (ui->buttonStart->isChecked() && parent->datapackMode())
    {   // a datapack world: its own conditions, tested with the datapack generator
        startDatapackSearch();
        update();
        return;
    }
    if (ui->buttonStart->isChecked())
    {
        Session session;
        parent->getSeed(&session.wi);
        session.wi.dp = nullptr; // a vanilla search
        session.cv = parent->formCond->getConditions();
        session.dpcv = parent->formDpCond->getConditions();
        session.sc = getSearchConfig();
        int ok = true;

        if (session.cv.empty())
        {
            warn(this, tr("Add at least one condition first: pick it in the row above the list "
                "and press \"+ Add\", or use \"More options...\"."));
            ok = false;
        }
        if (session.sc.searchtype == SEARCH_LIST && slist64.empty())
        {
            warn(this, tr("No seed list file selected."));
            ok = false;
        }
        if (ok)
        {   // quad conditions require their structure check, otherwise the
            // search matches the 48-bit constellation pattern alone and returns
            // seeds where the huts/monuments do not actually generate
            bool missing = false;
            for (const Condition& c : session.cv)
            {
                if (c.type < F_QH_IDEAL || c.type > F_QM_90)
                    continue;
                if (c.meta & Condition::DISABLED)
                    continue;
                bool active = false;
                for (const Condition& d : session.cv)
                {
                    if (d.relative == c.save && !(d.meta & Condition::DISABLED)
                            && d.type == quadStructureType(c.type))
                    {
                        active = true;
                        break;
                    }
                }
                if (!active)
                {
                    missing = true;
                    break;
                }
            }
            if (missing)
            {
                int button = warn(this, tr("Quad condition without structure check"),
                    tr("A quad condition has no active structure check. Without it, "
                       "the search matches the constellation of structure positions "
                       "alone and can also return seeds where the huts/monuments do "
                       "not actually generate."),
                    tr("Add the missing structure check for a reliable search?"),
                    QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel);
                if (button == QMessageBox::Yes)
                {
                    parent->formCond->ensureQuadDependencies(true);
                    session.cv = parent->formCond->getConditions();
                }
                else if (button != QMessageBox::No)
                {
                    ok = false;
                }
            }
        }
        if (ok && session.sc.spawnCenter)
        {   // a spawn condition at the origin measures the spawn from itself
            for (const Condition& c : session.cv)
            {
                if (c.type != F_SPAWN || c.relative != 0 || (c.meta & Condition::DISABLED))
                    continue;
                int button = warn(this, tr("Spawn condition around the spawn"),
                    tr("Condition [%1] (Spawn) is measured from the world origin, which is the "
                       "spawn itself with the center set to \"Spawn\": it is always met.")
                        .arg(c.save, 2, 10, QChar('0')),
                    tr("Search anyway?"), QMessageBox::Yes | QMessageBox::Cancel);
                if (button != QMessageBox::Yes)
                    ok = false;
                break;
            }
        }
        if (ok)
        {
            // (around the spawn the generator is not used: "Auto" stays, as in
            // SearchMaster::set(), headless and MCP)
            session.gen48 = parent->formGen48->getConfig(!session.sc.spawnCenter);
            // the search can either use a full list or a 48-bit list
            if (session.sc.searchtype == SEARCH_LIST)
                session.slist = slist64;
            else if (session.gen48.mode == GEN48_LIST)
                session.slist = parent->formGen48->getList48();
            else
                session.slist.clear();

            // results found for another version or world type do not
            // belong to this search, nor does the position to resume from
            // (also without results: the position would skip seeds of the other world)
            session.sc.startseed = prepareResultsFor(session.wi, session.sc.startseed);
            chooseStart(session.sc);

            ok = sthread.set(parent, session);
            if (ok)
            {   // the result columns of these conditions (structure seeds
                // are no whole seeds: no values)
                knownConds = session.cv;
                applyValueColumns(session.sc.searchtype == SEARCH_48ONLY
                    ? std::vector<Condition>() : session.cv);
            }
        }

        if (ok)
            beginSearch(session);
        else
        {
            ui->buttonStart->setChecked(false);
        }
    }
    else
    {
        ui->buttonStart->setText(tr("Start search"));
        ui->buttonStart->setChecked(false);

        // disable until finish
        ui->buttonStart->setEnabled(false);
        stopSearch();
    }

    update();
}

ResultsWorld ResultsWorld::of(const WorldInfo& wi)
{
    ResultsWorld w;
    w.set = true;
    w.mc = wi.mc;
    w.worldType = wi.worldType();
    if (wi.dp)
    {
        w.datapack = true;
        w.preset = wi.dp->preset;
        w.dimension = wi.dp->dimensionId;
        for (const PackEntry& pack : wi.dp->packs)
            if (pack.enabled)
                w.packs.append(QFileInfo(pack.path).fileName());
    }
    return w;
}

bool FormSearchControl::hasResultsOrProgress()
{
    return !model->seeds.empty() || getSearchConfig().startseed != 0 || runHasOrigin;
}

uint64_t FormSearchControl::prepareResultsFor(const WorldInfo& world, uint64_t startseed)
{
    const ResultsWorld next = ResultsWorld::of(world);
    if ((!model->seeds.empty() || resultsOf.set) && next != resultsOf)
    {
        invalidateResults();
        startseed = 0;
    }
    resultsOf = next;
    return startseed;
}

void FormSearchControl::chooseStart(SearchConfig& sc)
{
    // a new run (no position to continue from): random or from the start;
    // the origin of a run that goes on stays (again: prepareResultsFor() may
    // have ended the run)
    applyRunOrigin(sc);
    const bool fresh = sc.startseed == 0 && !sc.hasOrigin;
    sc.randomStart = fresh && checkRandom->isChecked() && sc.searchtype != SEARCH_LIST;
}

void FormSearchControl::startDatapackSearch()
{
    Session session;
    parent->getSeed(&session.wi);
    session.cv = parent->formCond->getConditions();
    session.dpcv = parent->formDpCond->getConditions();
    session.sc = getSearchConfig();
    session.sc.spawnCenter = false; // (datapack worlds have no spawn here)
    session.gen48 = parent->formGen48->getConfig(false);
    session.datapack = true;
    if (session.wi.dp)
    {
        const ResultsWorld world = ResultsWorld::of(session.wi);
        session.dppacks = world.packs;
        session.dpdimension = world.dimension;
    }
    bool ok = true;
    if (!session.wi.dp || !session.wi.dp->usable())
    {
        warn(this, tr("The datapack world is not ready: %1")
            .arg(session.wi.dp ? session.wi.dp->stateText().replace('\n', ' ')
                : tr("no datapack world")));
        ok = false;
    }
    else if (session.dpcv.empty())
    {
        warn(this, tr("Add at least one datapack condition first: pick a biome in the row "
            "above the list and press \"+ Add\", or use \"More options...\"."));
        ok = false;
    }
    else if (session.sc.searchtype == SEARCH_LIST && slist64.empty())
    {
        warn(this, tr("No seed list file selected."));
        ok = false;
    }
    if (ok)
    {   // whole seeds only: the seed generator (48-bit lists) does not apply
        session.slist = session.sc.searchtype == SEARCH_LIST ? slist64 : std::vector<uint64_t>();
        session.sc.startseed = prepareResultsFor(session.wi, session.sc.startseed);
        chooseStart(session.sc);
        ok = sthread.set(parent, session);
        if (ok)
            applyValueColumns(std::vector<Condition>()); // (no values for datapack conditions)
    }
    if (ok)
        beginSearch(session);
    else
        ui->buttonStart->setChecked(false);
}

void FormSearchControl::beginSearch(Session& session)
{
    ui->buttonStart->setText(tr("Abort search"));
    searchLockUi(true);
    nextupdate = 0;
    updt = 20;
    // a stop on results waits for a seed that is not in the list yet
    sthread.knownResults = sthread.stoponres ? resultSeeds : QSet<uint64_t>();
    // (the end of the run counts what it found, not what the list held)
    resultsAtStart = model->seeds.size();
    // (the workers report through queued signals, so nothing arrives before
    // the result file below has its header)
    sthread.startSearch();
    elapsed.start();
    stimer.start(250);
    // the origin of the run: a new random one, or the one it continues
    runHasOrigin = sthread.hasOrigin;
    runOrigin = sthread.origin;
    runSpace = searchSpace();
    runPos = sthread.startSeed;
    session.sc.hasOrigin = runHasOrigin;
    session.sc.origin = runOrigin;
    session.sc.startseed = sthread.startSeed;
    if (session.sc.randomStart)
        ui->labelStatus->setText(tr("New search from a random seed (%1).")
            .arg(QString::asprintf("%" PRId64, (int64_t)sthread.startSeed)));

    // keep the results: a changed filter has already discarded them,
    // so the list only holds seeds found up to the resume position
    if (!resultfile.fileName().isEmpty())
    {   // the file holds the search and its results so far: the ones
        // kept for a resumed search are written again after the header
        resultfile.close();
        if (resultfile.open(QIODevice::ReadWrite | QIODevice::Truncate | QIODevice::Text))
        {
            QTextStream stream(&resultfile);
            session.writeHeader(stream);
            for (const SeedTableModel::Seed& s : std::as_const(model->seeds))
                stream << QString::asprintf("%" PRId64 "\n", (int64_t)s.seed);
            stream.flush();
        }
    }
    setRunPosition(session.sc.startseed);
}

void FormSearchControl::on_buttonMore_clicked()
{
    int type = ui->comboSearchType->currentData().toInt();
    if (type == SEARCH_LIST)
    {
        QString filter = tr("Text files (*.txt);;Any files (*)");
#if WASM
        auto fileOpenCompleted = [=](const QString &fnam, const QByteArray &content) {
            if (!fnam.isEmpty()) {
                QTextStream stream(content);
                setList64(stream);
            }
        };
        QFileDialog::getOpenFileContent(filter, fileOpenCompleted);
#else
        QString fnam = QFileDialog::getOpenFileName(this, tr("Load seed list"), parent->prevdir, filter);
        setList64(fnam, false);
#endif
    }
    else if (type == SEARCH_INC)
    {
        RangeDialog *dialog = new RangeDialog(this, smin, smax);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(dialog, &RangeDialog::applyBounds, this, &FormSearchControl::setSearchRange);
        dialog->show();
    }
}

void FormSearchControl::onSeedSelectionChanged()
{
    uint64_t s;
    if (getSeed(ui->results->currentIndex().row(), &s))
        emit selectedSeedChanged(s);
}

void FormSearchControl::on_results_clicked(const QModelIndex &)
{
    onSeedSelectionChanged();
}

void FormSearchControl::on_results_customContextMenuRequested(const QPoint &pos)
{
    QMenu *menu = new QMenu(this);
    connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);

    // this is a contextual temporary menu so shortcuts are only indicated here,
    // but will not function - see keyReleaseEvent() for shortcut implementation

    QAction *actremove = menu->addAction(QIcon::fromTheme("list-remove"),
        tr("Remove selected seed"), QKeySequence::Delete, this,
        &FormSearchControl::removeCurrent);
    actremove->setEnabled(ui->results->selectionModel()->hasSelection());

    QAction *actcopyseed = menu->addAction(QIcon::fromTheme("edit-copy"),
        tr("Copy selected seed"), QKeySequence::Copy, this,
        &FormSearchControl::copySeed);
    actcopyseed->setEnabled(ui->results->selectionModel()->hasSelection());

    QAction *actcopylist = menu->addAction(QIcon::fromTheme("edit-copy"),
        tr("Copy seed list"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_C), this,
        &FormSearchControl::copyResults);
    actcopylist->setEnabled(ui->results->model()->rowCount() > 0);

    int n = pasteList(true);
    QAction *actpaste = menu->addAction(QIcon::fromTheme("edit-paste"),
        tr("Paste %n seed(s) from clipboard", "", n), QKeySequence::Paste, this,
        &FormSearchControl::pasteResults);
    actpaste->setEnabled(n > 0);
    menu->addSeparator();
    QAction *actexport = menu->addAction(QIcon::fromTheme("document-save"), tr("Export..."),
        this, &FormSearchControl::on_buttonExport_clicked);
    actexport->setEnabled(ui->results->model()->rowCount() > 0);
    menu->popup(ui->results->mapToGlobal(pos));
}

void FormSearchControl::on_buttonSearchHelp_clicked()
{
    InfoPopup::toggle(ui->buttonSearchHelp, tr("Help: search types"),
        tr(
        "<html><head/><body><p>"
        "A world seed has 64 bits. The lower 48 bits, the <i>structure seed</i>, "
        "decide where most structures can generate; the upper 16 bits change "
        "the biomes and terrain."
        "</p><p>"
        "<b>All seeds in order</b> (incremental) checks seeds in numerical "
        "order. This is the recommended option for most searches. You can "
        "limit it to a range of seeds with the &quot;...&quot; button."
        "</p><p>"
        "<b>Structure seeds first</b> (48-bit family blocks) looks for "
        "structure seeds that can match first, and then checks all 65,536 world "
        "seeds that share each of them. It suits searches with rare structure "
        "requirements and searches through all seeds."
        "</p><p>"
        "<b>Structure seeds only</b> (48-bit only) checks only structure seeds "
        "and does not test the full conditions. It lists structure seeds that "
        "may match, whatever the upper 16 bits are. A session saved from this "
        "search can later be used with the seed generator to look for "
        "matching world seeds."
        "</p><p>"
        "<b>Seeds from a file</b> searches through an existing list of seeds: "
        "a text file with one decimal seed per line. Choose the file with the "
        "&quot;...&quot; button. (The seed generator is ignored with this "
        "option.)"
        "</p></body></html>"
        ));
}

void FormSearchControl::on_comboSearchType_currentIndexChanged(int)
{
    int type = ui->comboSearchType->currentData().toInt();
    if (runHasOrigin && !searchRunning)
    {   // the origin belongs to the space of the other type: a new run (the
        // results stay; a session sets its own position after this)
        runHasOrigin = false;
        runOrigin = 0;
        ui->lineStart->setText("0");
    }
    ui->buttonMore->setEnabled(type == SEARCH_INC || type == SEARCH_LIST);
    if (checkAdvanced)
        setAdvanced(advanced); // shows the type while it differs from the default
    else
        searchProgressReset();
}

void FormSearchControl::pasteResults()
{
    pasteList(false);
}

int FormSearchControl::pasteList(bool dummy)
{
    QClipboard *clipboard = QGuiApplication::clipboard();
    QStringList slist = clipboard->text().split('\n');
    std::vector<uint64_t> seeds;

    int skipped = 0;
    for (QString s : std::as_const(slist))
    {
        s = s.trimmed();
        if (s.isEmpty())
            continue;
        bool ok = true;
        uint64_t seed = (uint64_t) s.toLongLong(&ok);
        if (!ok) // unsigned notation of a negative seed
            seed = s.toULongLong(&ok);
        if (!ok)
        {   // lines that are no seeds are left out, and reported below
            skipped++;
            continue;
        }
        seeds.push_back(seed);
    }

    int added = 0;
    if (!seeds.empty())
        added = searchResultsAdd(seeds, dummy);
    if (!dummy && skipped)
    {
        ui->labelStatus->setText(tr("Pasted %n seed(s); ", "", added) +
            tr("%n line(s) of the clipboard are no seeds and were skipped.", "", skipped));
    }
    return added;
}

void FormSearchControl::onSort(int column, Qt::SortOrder order)
{
    // We want to achieve: none -> descending -> ascending -> none
    // The headerview flips the indicator with the logic:
    //  if (same_section)
    //      new_order = old_order == descending ? ascending : descending
    //  else
    //      new_order = InitialSortOrder (else ascending)
    // so the third click on a section (ascending -> descending) goes back to
    // no sorting. (The view has sorted the proxy before this slot runs.)
    QHeaderView *header = ui->results->horizontalHeader();
    const bool third = column >= 0 && column == sortPrevColumn
        && sortPrevOrder == Qt::AscendingOrder && order == Qt::DescendingOrder;
    sortPrevColumn = column;
    sortPrevOrder = order;
    if (third)
    {
        sortPrevColumn = -1;
        header->setSortIndicatorShown(false);
        // the view sorts by the indicator: an invalid column in ascending
        // order is the order found (descending would reverse it)
        header->setSortIndicator(-1, Qt::AscendingOrder);
        proxy->sort(-1, Qt::AscendingOrder);
    }
    else
    {
        header->setSortIndicatorShown(column >= 0);
    }
}

void FormSearchControl::searchResults(QVector<uint64_t> seeds, QVector<double> values)
{
    if (discardSearch || seeds.empty())
        return;
    // the values of the columns of the search (as the list has them)
    const size_t ncols = sthread.valuecols.size();
    const bool withValues = ncols && (size_t)values.size() == ncols * (size_t)seeds.size();
    if (resultfile.isOpen())
    {
        QByteArray buf;
        for (uint64_t seed : seeds)
        {
            char s[32];
            snprintf(s, sizeof(s), "%" PRId64 "\n", (int64_t)seed);
            buf += s;
        }
        resultfile.write(buf);
        resultfile.flush(); // once per batch
    }

    for (qsizetype i = 0; i < seeds.size(); i++)
    {
        SeedHit hit{ seeds[i], {} };
        if (withValues)
            hit.values = values.mid(i * (qsizetype)ncols, (qsizetype)ncols);
        qbuf.push_back(std::move(hit));
    }
    if (ui->checkStop->isChecked())
    {
        searchHitsAdd(std::move(qbuf), false, SeedTableModel::VAL_KNOWN);
        qbuf.clear();
        return;
    }

    quint64 ns = elapsed.nsecsElapsed();
    if (ns > nextupdate)
    {
        nextupdate = ns + updt * 1e6;
        QTimer::singleShot(updt, this, &FormSearchControl::onBufferTimeout);
    }
}

void FormSearchControl::onBufferTimeout()
{
    uint64_t t = -elapsed.elapsed();

    searchHitsAdd(std::move(qbuf), false, SeedTableModel::VAL_KNOWN);
    qbuf.clear();

    QApplication::processEvents(); // force processing of events so we can time correctly

    t += elapsed.elapsed();
    if (8*t > updt)
        updt = 4*t;
    nextupdate = elapsed.nsecsElapsed() + 1e6 * updt;
}

int FormSearchControl::searchResultsAdd(std::vector<uint64_t> seeds, bool countonly)
{
    std::vector<SeedHit> hits;
    hits.reserve(seeds.size());
    for (uint64_t s : seeds)
        hits.push_back(SeedHit{ s, {} });
    return searchHitsAdd(std::move(hits), countonly, SeedTableModel::VAL_PENDING);
}

int FormSearchControl::searchHitsAdd(std::vector<SeedHit> seeds, bool countonly, int state)
{
    if (seeds.empty())
        return 0;
    const Config& config = parent->config;
    int n = model->seeds.size();
    int nold = n;
    bool discarded = false;

    // a count-only query (e.g. for the context menu) must not affect the search
    if (n >= config.maxMatching)
    {
        if (!countonly)
            sthread.stopSearch();
        discarded = true;
    }
    if (n + (ssize_t)seeds.size() > config.maxMatching)
    {
        if (!countonly)
            sthread.stopSearch();
        discarded = true;
        // the limit can be lowered below the current result count in the settings
        seeds.resize(std::max(0, config.maxMatching - n));
    }

    resultSeeds.reserve(n + seeds.size());

    std::vector<SeedHit> newseeds;
    for (SeedHit& hit : seeds)
    {
        if (resultSeeds.contains(hit.seed))
            continue;
        if (!countonly)
        {
            resultSeeds.insert(hit.seed);
            newseeds.push_back(std::move(hit));
        }
        n++;
    }
    if (!newseeds.empty())
    {
        if (nold == 0 && state == SeedTableModel::VAL_PENDING && !searchRunning)
        {   // pasted or loaded into an empty list: the columns of the
            // conditions that are shown (see conditionsChanged())
            knownConds = parent->formCond->getConditions();
            applyValueColumns(parent->datapackMode() ? std::vector<Condition>() : knownConds);
        }
        model->insertSeeds(newseeds, state);
        if (state == SeedTableModel::VAL_PENDING && !model->cols.empty())
            valueTimer.start(0);
        if (proxy->column >= 0)
            proxy->sort(proxy->column, proxy->order);
    }
    updateExportButton();

    int addcnt = n - nold;
    if (countonly)
        return addcnt;

    if (nold == 0 && addcnt > 0 && !(searchRunning && !discardSearch))
    {   // pasted or loaded seeds belong to the world that is shown
        WorldInfo wi;
        parent->getSeed(&wi, false);
        resultsOf = ResultsWorld::of(wi);
    }

    if (ui->checkStop->isChecked() && addcnt)
        sthread.stopSearch();

    if (discarded)
    {
        // guard against recursive calls, which can occur when the
        // eventloop is continued in the warning message dialog
        thread_local bool warn_active = false;
        if (!warn_active)
        {
            warn_active = true;
            warn(this, tr("Maximum number of results reached (%1).").arg(config.maxMatching));
            warn_active = false;
        }
    }

    if (addcnt)
        emit resultsAdded(addcnt);

    return addcnt;
}

void FormSearchControl::searchProgressReset()
{
    uint64_t cnt = parent->formGen48->estimateSeedCnt();
    if (cnt > MASK48)
        cnt = ~(uint64_t)0;
    else
        cnt <<= 16;

    QString fmt;
    int searchtype = ui->comboSearchType->currentData().toInt();
    if (searchtype == SEARCH_LIST)
    {
        if (!slist64fnam.isEmpty())
        {
            fmt = slist64fnam + ": ";
            cnt = slist64.size();
        }
    }
    if (searchtype == SEARCH_INC)
    {
        if (smin != 0 || smax != ~(uint64_t)0)
        {
            fmt = QString::asprintf(" [%" PRIu64 " - %" PRIu64 "]: ", smin, smax);
            // every seed of the range (both ends included), unless a 48-bit
            // list of the seed generator picks among them
            cnt = cnt == ~(uint64_t)0 && smax >= smin ? smax - smin + 1 : 0;
        }
    }

    if (!advanced && searchtype == SEARCH_INC && fmt.isEmpty())
        fmt = QString(); // the full 64-bit count means nothing to most users
    else if (cnt)
        fmt += QString::asprintf("0 / %" PRIu64 " (0.00%%)", cnt);
    else
        fmt += QStringLiteral("0 / ? (0.00%)");

    ui->progressBar->setValue(0);
    setProgressText(fmt);

    if (parent)
        parent->setProgressIndication();
}

void FormSearchControl::updateSearchProgress(uint64_t prog, uint64_t end, int64_t seed)
{
    ui->lineStart->setText(QString::asprintf("%" PRId64, seed));

    if (!end)
        return;

    double value = (double)prog / end;
    int v = (int) floor(10000 * value);
    ui->progressBar->setValue(v);
    QString fmt = QString::asprintf(
                "%" PRIu64 " / %" PRIu64 " (%d.%02d%%)",
                prog, end, v / 100, v % 100
                );
    int searchtype = ui->comboSearchType->currentData().toInt();
    if (searchtype == SEARCH_LIST)
    {
        if (!slist64fnam.isEmpty())
        {
            fmt = slist64fnam + ": " + fmt;
        }
    }
    if (searchtype == SEARCH_INC)
    {
        if (smin != 0 || smax != ~(uint64_t)0)
        {
            fmt = QString::asprintf("[%" PRIu64 " - %" PRIu64 "]: ", smin, smax) + fmt;
        }
        else if (!advanced)
        {
            // all workers together, the position alone lags behind
            fmt = tr("%L1 seeds checked", "Progressbar").arg(
                std::max(prog, sthread.seedsChecked()));
        }
    }
    setProgressText(fmt);

    if (parent)
        parent->setProgressIndication(value);
}

void FormSearchControl::setProgressText(const QString& format)
{
    ui->progressBar->setFormat(format);
    ui->labelProgress->setText(format.isEmpty() ? QString() : ui->progressBar->text());
    ui->labelProgress->setToolTip(ui->labelProgress->text());
}

void FormSearchControl::searchFinish(bool done)
{
    if (discardSearch)
    {   // stopped because the filters changed: keep the reset list and progress
        discardSearch = false;
        stimer.stop();
        qbuf.clear();
        ui->labelStatus->setText(tr("Search stopped because the conditions changed."));
        searchLockUi(false);
        if (parent)
            parent->setProgressIndication();
        return;
    }
    stimer.stop();
    onBufferTimeout();
    if (proxy->column >= 0)
        proxy->sort(proxy->column, proxy->order);
    progressTimeout();
    if (done)
    {
        // the last seed of the run: a resumed session tests it again and is done
        setRunPosition(sthread.seed);
        ui->progressBar->setValue(10000);
        setProgressText(tr("Done", "Progressbar"));
    }
    // Results of earlier runs (another range, a session) stay in the list:
    // the status counts the new ones of this run and names the rest.
    const int total = int(model->seeds.size());
    const int found = std::max(0, total - resultsAtStart);
    QString status;
    if (found == total)
        status = done ? tr("Search complete. %n result(s).", "", found)
                      : tr("Search stopped. %n result(s).", "", found);
    else
        status = (done ? tr("Search complete. %n new result(s)", "", found)
                       : tr("Search stopped. %n new result(s)", "", found))
            + tr(", %n in the list.", "", total);
    ui->labelStatus->setText(status);
    searchLockUi(false);

    if (parent)
        parent->setProgressIndication();
}

void FormSearchControl::progressTimeout()
{
    uint64_t prog, end, seed;
    qreal min, avg, max;
    QString status = tr("Running...", "Progressbar");
    if (discardSearch)
        return; // the progress was reset with the results
    if (!sthread.getProgress(&status, &prog, &end, &seed, &min, &avg, &max))
        return;

    // (a position of the run: its origin stays, see applyRunOrigin())
    runPos = seed;
    updateSearchProgress(prog, end, seed);

    if (!advanced && isSearching())
    {   // instead of seeds/sec, isize and an eta for the whole seed space
        int found = ui->results->model()->rowCount();
        // (two searches find different seeds first when they start at random)
        status = runHasOrigin
            ? tr("Searching from a random seed... %1 found so far").arg(found)
            : tr("Searching... %1 found so far").arg(found);
        // datapack searches are slow: their speed tells what to expect
        if (sthread.dpsearch && std::isfinite(avg))
            status += QString::fromUtf8(" \u00b7 ") + tr("%L1 seeds per second")
                .arg(avg, 0, 'f', avg < 10 ? 1 : 0);
    }
    ui->labelStatus->setText(status);

    update();
}

void FormSearchControl::removeCurrent()
{
    QModelIndex index = ui->results->currentIndex();
    int row = proxy->mapToSource(index).row();
    if (row >= 0)
    {
        resultSeeds.remove(model->seeds.at(row).seed);
        model->removeRow(row);
        updateExportButton();
    }
}

void FormSearchControl::copySeed()
{
    uint64_t seed;
    if (getSeed(ui->results->currentIndex().row(), &seed))
    {
        QClipboard *clipboard = QGuiApplication::clipboard();
        clipboard->setText(QString::asprintf("%" PRId64, seed));
    }
}

void FormSearchControl::copyResults()
{
    QString text;
    int n = ui->results->model()->rowCount();
    for (int i = 0; i < n; i++)
    {
        uint64_t seed;
        if (getSeed(i, &seed))
            text += QString::asprintf("%" PRId64 "\n", seed);
    }
    QClipboard *clipboard = QGuiApplication::clipboard();
    clipboard->setText(text);
}

void FormSearchControl::updateExportButton()
{
    ui->buttonExport->setEnabled(ui->results->model()->rowCount() > 0);
}

void FormSearchControl::on_buttonExport_clicked()
{
    const std::vector<uint64_t> results = getResults();
    if (results.empty())
        return;
    // one signed seed per line, as the paste and the seed list search read it
    saveTextFile(this, parent->prevdir, tr("Export matching seeds"), "seeds.txt",
        tr("Text files (*.txt);;Any files (*)"), [&](QTextStream& stream) {
        for (uint64_t seed : results)
            stream << QString::number(qint64(seed)) << '\n';
    });
}

void FormSearchControl::keyReleaseEvent(QKeyEvent *event)
{
    if (ui->results->hasFocus())
    {
        if (event->matches(QKeySequence::Delete))
            removeCurrent();
        else if (event->matches(QKeySequence::Copy))
            copySeed();
        else if ((event->modifiers() & Qt::CTRL) && (event->modifiers() & Qt::SHIFT) && event->key() == Qt::Key_C)
            copyResults();
        else if (event->matches(QKeySequence::Paste))
            pasteResults();
    }
    QWidget::keyReleaseEvent(event);
}
