#include "util.h"
#include "glyphs.h"

#include "config.h"

#include <QIcon>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QHeaderView>
#include <QSignalBlocker>
#include <QTreeWidget>

#include <algorithm>

QString getStartPieceName(int stype, const StructureVariant *sv)
{
    QString name;
    for (size_t i = 0; ; i++)
    {
        const StartPiece *sp = g_start_pieces + i;
        if (sp->stype < 0) break;
        if (sp->stype != stype) continue;
        if (sp->biome >= 0 && sp->biome != sv->biome) continue;
        if (sp->giant >= 0 && sp->giant != sv->giant) continue;
        if (sp->start != sv->start) continue;
        name += sp->name;
        break;
    }
    return name;
}

QString getBiomeDisplay(int mc, int id)
{
    if (mc >= MC_1_18)
    {
        // a bunch of 'new' biomes in 1.18 actually just got renamed
        // (based on their features and biome id conversion when upgrading)
        switch (id)
        {
        case old_growth_birch_forest:   return QApplication::translate("Biome", "Old Growth Birch Forest");
        case old_growth_pine_taiga:     return QApplication::translate("Biome", "Old Growth Pine Taiga");
        case old_growth_spruce_taiga:   return QApplication::translate("Biome", "Old Growth Spruce Taiga");
        case snowy_plains:              return QApplication::translate("Biome", "Snowy Plains");
        case sparse_jungle:             return QApplication::translate("Biome", "Sparse Jungle");
        case stony_shore:               return QApplication::translate("Biome", "Stony Shore");
        case windswept_hills:           return QApplication::translate("Biome", "Windswept Hills");
        case windswept_forest:          return QApplication::translate("Biome", "Windswept Forest");
        case windswept_gravelly_hills:  return QApplication::translate("Biome", "Windswept Gravelly Hills");
        case windswept_savanna:         return QApplication::translate("Biome", "Windswept Savanna");
        case wooded_badlands:           return QApplication::translate("Biome", "Wooded Badlands");
        }
    }

    switch (id)
    {
    case ocean:                         return QApplication::translate("Biome", "Ocean");
    case plains:                        return QApplication::translate("Biome", "Plains");
    case desert:                        return QApplication::translate("Biome", "Desert");
    case mountains:                     return QApplication::translate("Biome", "Mountains");
    case forest:                        return QApplication::translate("Biome", "Forest");
    case taiga:                         return QApplication::translate("Biome", "Taiga");
    case swamp:                         return QApplication::translate("Biome", "Swamp");
    case river:                         return QApplication::translate("Biome", "River");
    case nether_wastes:                 return QApplication::translate("Biome", "Nether Wastes");
    case the_end:                       return QApplication::translate("Biome", "The End");
    // 10
    case frozen_ocean:                  return QApplication::translate("Biome", "Frozen Ocean");
    case frozen_river:                  return QApplication::translate("Biome", "Frozen River");
    case snowy_tundra:                  return QApplication::translate("Biome", "Snowy Plains");
    case snowy_mountains:               return QApplication::translate("Biome", "Snowy Mountains");
    case mushroom_fields:               return QApplication::translate("Biome", "Mushroom Fields");
    case mushroom_field_shore:          return QApplication::translate("Biome", "Mushroom Field Shore");
    case beach:                         return QApplication::translate("Biome", "Beach");
    case desert_hills:                  return QApplication::translate("Biome", "Desert Hills");
    case wooded_hills:                  return QApplication::translate("Biome", "Wooded Hills");
    case taiga_hills:                   return QApplication::translate("Biome", "Taiga Hills");
    // 20
    case mountain_edge:                 return QApplication::translate("Biome", "Mountain Edge");
    case jungle:                        return QApplication::translate("Biome", "Jungle");
    case jungle_hills:                  return QApplication::translate("Biome", "Jungle Hills");
    case jungle_edge:                   return QApplication::translate("Biome", "Jungle Edge");
    case deep_ocean:                    return QApplication::translate("Biome", "Deep Ocean");
    case stone_shore:                   return QApplication::translate("Biome", "Stone Shore");
    case snowy_beach:                   return QApplication::translate("Biome", "Snowy Beach");
    case birch_forest:                  return QApplication::translate("Biome", "Birch Forest");
    case birch_forest_hills:            return QApplication::translate("Biome", "Birch Forest Hills");
    case dark_forest:                   return QApplication::translate("Biome", "Dark Forest");
    // 30
    case snowy_taiga:                   return QApplication::translate("Biome", "Snowy Taiga");
    case snowy_taiga_hills:             return QApplication::translate("Biome", "Snowy Taiga Hills");
    case giant_tree_taiga:              return QApplication::translate("Biome", "Giant Tree Taiga");
    case giant_tree_taiga_hills:        return QApplication::translate("Biome", "Giant Tree Taiga Hills");
    case wooded_mountains:              return QApplication::translate("Biome", "Wooded Mountains");
    case savanna:                       return QApplication::translate("Biome", "Savanna");
    case savanna_plateau:               return QApplication::translate("Biome", "Savanna Plateau");
    case badlands:                      return QApplication::translate("Biome", "Badlands");
    case wooded_badlands_plateau:       return QApplication::translate("Biome", "Wooded Badlands Plateau");
    case badlands_plateau:              return QApplication::translate("Biome", "Badlands Plateau");
    // 40  --  1.13
    case small_end_islands:             return QApplication::translate("Biome", "Small End Islands");
    case end_midlands:                  return QApplication::translate("Biome", "End Midlands");
    case end_highlands:                 return QApplication::translate("Biome", "End Highlands");
    case end_barrens:                   return QApplication::translate("Biome", "End Barrens");
    case warm_ocean:                    return QApplication::translate("Biome", "Warm Ocean");
    case lukewarm_ocean:                return QApplication::translate("Biome", "Lukewarm Ocean");
    case cold_ocean:                    return QApplication::translate("Biome", "Cold Ocean");
    case deep_warm_ocean:               return QApplication::translate("Biome", "Deep Warm Ocean");
    case deep_lukewarm_ocean:           return QApplication::translate("Biome", "Deep Lukewarm Ocean");
    case deep_cold_ocean:               return QApplication::translate("Biome", "Deep Cold Ocean");
    // 50
    case deep_frozen_ocean:             return QApplication::translate("Biome", "Deep Frozen Ocean");
    // Alpha 1.2 - Beta 1.7
    case seasonal_forest:               return QApplication::translate("Biome", "Seasonal Forest");
    case shrubland:                     return QApplication::translate("Biome", "Shrubland");
    case rainforest:                    return QApplication::translate("Biome", "Rain Forest");

    case the_void:                      return QApplication::translate("Biome", "The Void");

    // mutated variants
    case sunflower_plains:              return QApplication::translate("Biome", "Sunflower Plains");
    case desert_lakes:                  return QApplication::translate("Biome", "Desert Lakes");
    case gravelly_mountains:            return QApplication::translate("Biome", "Gravelly Mountains");
    case flower_forest:                 return QApplication::translate("Biome", "Flower Forest");
    case taiga_mountains:               return QApplication::translate("Biome", "Taiga Mountains");
    case swamp_hills:                   return QApplication::translate("Biome", "Swamp Hills");
    case ice_spikes:                    return QApplication::translate("Biome", "Ice Spikes");
    case modified_jungle:               return QApplication::translate("Biome", "Modified Jungle");
    case modified_jungle_edge:          return QApplication::translate("Biome", "Modified Jungle Edge");
    case tall_birch_forest:             return QApplication::translate("Biome", "Tall Birch Forest");
    case tall_birch_hills:              return QApplication::translate("Biome", "Tall Birch Hills");
    case dark_forest_hills:             return QApplication::translate("Biome", "Dark Forest Hills");
    case snowy_taiga_mountains:         return QApplication::translate("Biome", "Snowy Taiga Mountains");
    case giant_spruce_taiga:            return QApplication::translate("Biome", "Giant Spruce Taiga");
    case giant_spruce_taiga_hills:      return QApplication::translate("Biome", "Giant Spruce Taiga Hills");
    case modified_gravelly_mountains:   return QApplication::translate("Biome", "Gravelly Mountains+");
    case shattered_savanna:             return QApplication::translate("Biome", "Shattered Savanna");
    case shattered_savanna_plateau:     return QApplication::translate("Biome", "Shattered Savanna Plateau");
    case eroded_badlands:               return QApplication::translate("Biome", "Eroded Badlands");
    case modified_wooded_badlands_plateau: return QApplication::translate("Biome", "Modified Wooded Badlands Plateau");
    case modified_badlands_plateau:     return QApplication::translate("Biome", "Modified Badlands Plateau");
    // 1.14
    case bamboo_jungle:                 return QApplication::translate("Biome", "Bamboo Jungle");
    case bamboo_jungle_hills:           return QApplication::translate("Biome", "Bamboo Jungle Hills");
    // 1.16
    case soul_sand_valley:              return QApplication::translate("Biome", "Soul Sand Valley");
    case crimson_forest:                return QApplication::translate("Biome", "Crimson Forest");
    case warped_forest:                 return QApplication::translate("Biome", "Warped Forest");
    case basalt_deltas:                 return QApplication::translate("Biome", "Basalt Deltas");
    // 1.17
    case dripstone_caves:               return QApplication::translate("Biome", "Dripstone Caves");
    case lush_caves:                    return QApplication::translate("Biome", "Lush Caves");
    // 1.18
    case meadow:                        return QApplication::translate("Biome", "Meadow");
    case grove:                         return QApplication::translate("Biome", "Grove");
    case snowy_slopes:                  return QApplication::translate("Biome", "Snowy Slopes");
    case stony_peaks:                   return QApplication::translate("Biome", "Stony Peaks");
    case jagged_peaks:                  return QApplication::translate("Biome", "Jagged Peaks");
    case frozen_peaks:                  return QApplication::translate("Biome", "Frozen Peaks");
    // 1.19
    case deep_dark:                     return QApplication::translate("Biome", "Deep Dark");
    case mangrove_swamp:                return QApplication::translate("Biome", "Mangrove Swamp");
    // 1.20
    case cherry_grove:                  return QApplication::translate("Biome", "Cherry Grove");
    // 1.21.4 (The Garden Awakens)
    case pale_garden:                   return QApplication::translate("Biome", "Pale Garden");
    // 26.2
    case sulfur_caves:                  return QApplication::translate("Biome", "Sulfur Caves");
    // 26.3
    case dappled_forest:                return QApplication::translate("Biome", "Dappled Forest");
    // 26.4
    case ice_caves:                     return QApplication::translate("Biome", "Ice Caves");
    }
    const char *name = biome2str(mc, id);
    return name ? name : "";
}


int txtWidth(const QFontMetrics& fm, const QString& s)
{
    return fm.horizontalAdvance(s);
}

RandGen::RandGen()
{
    std::random_device rd;
    if (rd.entropy())
        mt = std::mt19937_64(rd());
    else
        mt = std::mt19937_64(time(0));
}

// get a random 64-bit integer
uint64_t getRnd64()
{
    static QMutex mutex;
    static RandGen rng;
    uint64_t ret = 0;
    mutex.lock();
    std::uniform_int_distribution<uint64_t> d;
    ret = d(rng.mt);
    mutex.unlock();
    return ret;
}

int str2seed(const QString &str, uint64_t *out)
{
    if (str.isEmpty())
    {
        *out = getRnd64();
        return S_RANDOM;
    }

    bool ok = false;
    *out = (uint64_t) str.toLongLong(&ok);
    if (ok)
    {
        return S_NUMERIC;
    }

    // String.hashCode();
    int32_t hash = 0;
    const ushort *chars = str.utf16();
    for (int i = 0; chars[i] != 0; i++)
    {
        hash = 31 * hash + chars[i];
    }
    *out = hash;
    return S_TEXT;
}

bool IdCmp::operator() (int id1, int id2)
{
   if (id1 == id2) return false;
   // treat 256 as a special case with high priority
   if (id1 == 256) return true;
   if (id2 == 256) return false;
   if (mode == SORT_ID)
       return id1 < id2;
   int v1 = 1, v2 = 1;
   if (mc >= 0)
   {   // biomes not in this version go to the back
       v1 &= biomeExists(mc, id1);
       v2 &= biomeExists(mc, id2);
   }
   if (dim != DIM_UNDEF)
   {   // biomes in other dimensions go to the back
       v1 &= getDimension(id1) == dim;
       v2 &= getDimension(id2) == dim;
   }
   if (v1 ^ v2)
       return v1;
   if (mode == SORT_DIM)
   {
       int d1 = getDimension(id1);
       int d2 = getDimension(id2);
       if (d1 != d2)
           return (d1==0 ? 0 : d1==-1 ? 1 : 2) < (d2==0 ? 0 : d2==-1 ? 1 : 2);
   }
   const char *s1 = biome2str(mc, id1);
   const char *s2 = biome2str(mc, id2);
   if (!s1 && !s2) return id1 < id2;
   if (!s1) return false; // move non-biomes to back
   if (!s2) return true;
   return strcmp(s1, s2) < 0;
}

bool IdCmp::isPrimary(int id)
{
   if (mode == SORT_ID)
       return true;
   if (mc >= 0 && !biomeExists(mc, id))
       return false;
   if (dim != DIM_UNDEF && getDimension(id) != dim)
       return false;
   return true;
}

namespace {

const char *RESULT_SORT_COLUMN = "seedAtlasResultSortColumn";
const char *RESULT_SORT_ORDER = "seedAtlasResultSortOrder";

struct ResultSortKey
{
    enum Kind { Empty, Signed, Unsigned, Real, Text } kind = Empty;
    qint64 signedValue = 0;
    quint64 unsignedValue = 0;
    double realValue = 0;
    QString text;
};

static bool isSignedMetaType(int type)
{
    return type == QMetaType::Char || type == QMetaType::Short ||
        type == QMetaType::Int || type == QMetaType::Long ||
        type == QMetaType::LongLong;
}

static bool isUnsignedMetaType(int type)
{
    return type == QMetaType::UChar || type == QMetaType::UShort ||
        type == QMetaType::UInt || type == QMetaType::ULong ||
        type == QMetaType::ULongLong;
}

static ResultSortKey resultSortKey(QTreeWidgetItem *item, int column)
{
    const QVariant display = item->data(column, Qt::DisplayRole);
    const QVariant user = item->data(column, Qt::UserRole);
    const QVariant value = user.isValid() ? user : display;
    ResultSortKey key;
    if (!value.isValid() || value.isNull())
        return key;

    const int type = value.userType();
    if (isSignedMetaType(type))
    {
        key.kind = ResultSortKey::Signed;
        key.signedValue = value.toLongLong();
    }
    else if (isUnsignedMetaType(type))
    {
        // Seeds are stored as uint64_t but displayed as signed Minecraft seeds.
        // Use the displayed sign when present to retain the historical order.
        if (display.userType() == QMetaType::QString &&
                display.toString().trimmed().startsWith(QLatin1Char('-')))
        {
            key.kind = ResultSortKey::Signed;
            key.signedValue = static_cast<qint64>(value.toULongLong());
        }
        else
        {
            key.kind = ResultSortKey::Unsigned;
            key.unsignedValue = value.toULongLong();
        }
    }
    else if (type == QMetaType::Float || type == QMetaType::Double)
    {
        key.kind = ResultSortKey::Real;
        key.realValue = value.toDouble();
    }
    else
    {
        key.kind = ResultSortKey::Text;
        key.text = display.isValid() ? display.toString() : value.toString();
    }
    return key;
}

static long double numericValue(const ResultSortKey& key)
{
    if (key.kind == ResultSortKey::Signed) return key.signedValue;
    if (key.kind == ResultSortKey::Unsigned) return key.unsignedValue;
    return key.realValue;
}

static int compareResultKeys(const ResultSortKey& a, const ResultSortKey& b)
{
    const bool numericA = a.kind >= ResultSortKey::Signed && a.kind <= ResultSortKey::Real;
    const bool numericB = b.kind >= ResultSortKey::Signed && b.kind <= ResultSortKey::Real;
    if (numericA && numericB)
    {
        const long double av = numericValue(a), bv = numericValue(b);
        return av < bv ? -1 : av > bv ? 1 : 0;
    }
    if (a.kind != b.kind)
        return a.kind < b.kind ? -1 : 1;
    if (a.kind == ResultSortKey::Text)
        return QString::localeAwareCompare(a.text, b.text);
    return 0;
}

static void sortResultSiblings(QTreeWidget *tree, QTreeWidgetItem *parent,
        int column, Qt::SortOrder order)
{
    const int count = parent ? parent->childCount() : tree->topLevelItemCount();
    if (!count)
        return;

    // Sort descendants as independent sibling tables, preserving the complete
    // hierarchy and the same column semantics as QTreeWidget sorting.
    for (int i = 0; i < count; i++)
    {
        QTreeWidgetItem *item = parent ? parent->child(i) : tree->topLevelItem(i);
        sortResultSiblings(tree, item, column, order);
    }
    if (count < 2)
        return;

    struct Entry
    {
        QTreeWidgetItem *item;
        ResultSortKey key;
    };
    QList<Entry> entries;
    entries.reserve(count);
    for (int i = 0; i < count; i++)
    {
        QTreeWidgetItem *item = parent ? parent->child(i) : tree->topLevelItem(i);
        entries.push_back({item, resultSortKey(item, column)});
    }
    std::stable_sort(entries.begin(), entries.end(), [order](const Entry& a, const Entry& b) {
        const int comparison = compareResultKeys(a.key, b.key);
        return order == Qt::AscendingOrder ? comparison < 0 : comparison > 0;
    });

    QTreeWidgetItem *container = parent ? parent : tree->invisibleRootItem();
    QList<QTreeWidgetItem*> items = container->takeChildren();
    items.clear();
    for (const Entry& entry : entries)
        items.push_back(entry.item);
    container->addChildren(items);
}

} // namespace

void configureResultTree(QTreeWidget *tree)
{
    tree->setSortingEnabled(false);
    tree->setUniformRowHeights(true);
    tree->setAnimated(false);
    tree->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    tree->setProperty(RESULT_SORT_COLUMN, -1);
    tree->setProperty(RESULT_SORT_ORDER, int(Qt::DescendingOrder));
    tree->header()->setSortIndicatorShown(false);
}

void setResultTreeSort(QTreeWidget *tree, int column, Qt::SortOrder order,
        bool sortNow)
{
    tree->setProperty(RESULT_SORT_COLUMN, column);
    tree->setProperty(RESULT_SORT_ORDER, int(order));
    tree->header()->setSortIndicatorShown(column >= 0);
    if (column >= 0)
        tree->header()->setSortIndicator(column, order);
    if (sortNow && column >= 0)
        resortResultTree(tree);
}

void cycleResultTreeSort(QTreeWidget *tree, int column)
{
    const int previous = tree->property(RESULT_SORT_COLUMN).toInt();
    const Qt::SortOrder oldOrder = Qt::SortOrder(
        tree->property(RESULT_SORT_ORDER).toInt());
    if (previous != column)
        setResultTreeSort(tree, column, Qt::DescendingOrder);
    else if (oldOrder == Qt::DescendingOrder)
        setResultTreeSort(tree, column, Qt::AscendingOrder);
    else
        setResultTreeSort(tree, -1, Qt::DescendingOrder, false);
}

void resortResultTree(QTreeWidget *tree)
{
    const int column = tree->property(RESULT_SORT_COLUMN).toInt();
    if (column < 0 || tree->topLevelItemCount() < 1)
        return;
    const Qt::SortOrder order = Qt::SortOrder(
        tree->property(RESULT_SORT_ORDER).toInt());
    const QSignalBlocker blocker(tree);
    tree->setUpdatesEnabled(false);
    sortResultSiblings(tree, nullptr, column, order);
    tree->setUpdatesEnabled(true);
    tree->viewport()->update();
}


QPixmap getPix(QString rc, int width)
{
    if (rc.isEmpty() && width)
    {
        QPixmap p(width, width);
        p.fill(Qt::transparent);
        return p;
    }
    QPixmap pix(":/icons/" + rc + ".png");
    if (pix.isNull())
        return pix;
    if (width > 0)
    {
        pix = pix.scaled(width, width, Qt::KeepAspectRatio, Qt::FastTransformation);
        QPixmap canvas(width, width);
        canvas.fill(Qt::transparent);
        QPainter painter(&canvas);
        painter.drawPixmap((width - pix.width()) / 2, (width - pix.height()) / 2, pix);
        pix = canvas;
    }
    else
    {   // Without a target size, QIcon scales the pixmap to the toolbar and
        // menu sizes: a large nearest-neighbour copy keeps the pixel art crisp,
        // and a square canvas keeps narrow icons (the 8x11 village) centered
        // in their slot like the square ones.
        pix = pix.scaled(pix.size() * 8, Qt::KeepAspectRatio, Qt::FastTransformation);
        const int side = qMax(pix.width(), pix.height());
        if (pix.width() != pix.height())
        {
            QPixmap canvas(side, side);
            canvas.fill(Qt::transparent);
            QPainter painter(&canvas);
            painter.drawPixmap((side - pix.width()) / 2, (side - pix.height()) / 2, pix);
            painter.end();
            pix = canvas;
        }
    }

    return pix;
}

QIcon getIcon(const QString& name, int width)
{
    if (hasGlyph(name))
        return glyphIcon(name);
    return QIcon(getPix(name, width));
}

QIcon getColorIcon(const QColor& col, const QPen& pen)
{
    int s = (int) round(g_fontscale * 14);
    QPixmap pixmap(s, s);
    pixmap.fill(QColor(0,0,0,0));
    QPainter p(&pixmap);
    p.setRenderHint(QPainter::Antialiasing);
    QPainterPath path;
    int b = pen.width();
    path.addRoundedRect(pixmap.rect().adjusted(b, b, -b, -b), 3, 3);
    p.setPen(pen);
    p.fillPath(path, col);
    p.drawPath(path);
    return QIcon(pixmap);
}

QIcon getBiomeIcon(int id, bool warn)
{
    QColor col(g_biomeColors[id][0], g_biomeColors[id][1], g_biomeColors[id][2]);
    return getColorIcon(col, warn ? QPen(Qt::red, 2) : QPen(Qt::black, 1));
}
