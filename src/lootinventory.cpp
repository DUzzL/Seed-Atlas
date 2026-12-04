#include "lootinventory.h"

#include <QEvent>
#include <QHelpEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QToolTip>

#include <algorithm>

using loot::Item;

namespace {

const int COLUMNS = 9;
const int MAX_SCALE = 2;    // screen pixels per texture pixel: the slot is 18, the icon 16 texture pixels
const int FRAME = 7;        // panel border around the slots

// the colors of the game's inventory screen, and muted ones for dark themes
struct Colors { QColor panel, panelLight, panelDark, cell, cellDark, cellLight; };
const Colors LIGHT = {QColor(198, 198, 198), QColor(255, 255, 255), QColor(85, 85, 85),
                      QColor(139, 139, 139), QColor(55, 55, 55), QColor(255, 255, 255)};
const Colors DARK = {QColor(92, 92, 96), QColor(128, 128, 132), QColor(40, 40, 42),
                     QColor(66, 66, 70), QColor(30, 30, 32), QColor(110, 110, 114)};

QColor tileColor(const QString& id)
{
    const uint h = qHash(id);
    return QColor::fromHsv(int(h % 360), 90, 170);
}

QString initials(const QString& name)
{
    QStringList words = name.split(' ', Qt::SkipEmptyParts);
    QString s;
    for (const QString& w : words)
        if (s.size() < 2 && !w.isEmpty())
            s += w[0].toUpper();
    if (s.size() == 1 && words.first().size() > 1)
        s += words.first()[1].toLower();
    return s;
}

} // namespace

LootInventory::LootInventory(QWidget *parent) : QWidget(parent)
{
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
}

void LootInventory::setItems(std::shared_ptr<const loot::GameData> data,
    const std::vector<Item>& list, int minRows)
{
    gd = std::move(data);
    items = list;
    rows = std::max(minRows, int(items.size() + COLUMNS - 1) / COLUMNS);
    if (rows < 1)
        rows = 1;
    setFixedHeight(heightForWidth(width() > 0 ? width() : sizeHint().width()));
    updateGeometry();
    update();
}

void LootInventory::clear()
{
    items.clear();
    rows = 1;
    setFixedHeight(heightForWidth(width() > 0 ? width() : sizeHint().width()));
    updateGeometry();
    update();
}

int LootInventory::slotSize(int width) const
{
    // whole multiples of the game's 18 pixel slot, so textures stay sharp
    const int k = std::max(1, std::min(MAX_SCALE, (width - 2 * FRAME) / (COLUMNS * 18)));
    return 18 * k;
}

QRect LootInventory::panelRect() const
{
    const int s = slotSize(width());
    const int pw = COLUMNS * s + 2 * FRAME, ph = rows * s + 2 * FRAME;
    return QRect(std::max(0, (width() - pw) / 2), 0, pw, ph);
}

QSize LootInventory::sizeHint() const
{
    return QSize(COLUMNS * 36 + 2 * FRAME, rows * 36 + 2 * FRAME);
}

QSize LootInventory::minimumSizeHint() const
{
    return QSize(COLUMNS * 18 + 2 * FRAME, heightForWidth(width() > 0 ? width() : sizeHint().width()));
}

int LootInventory::heightForWidth(int w) const
{
    return rows * slotSize(w) + 2 * FRAME;
}

void LootInventory::setEstimate(const QString& note)
{
    estimateNote = note;
    update();
}

int LootInventory::slotAt(const QPoint& pos) const
{
    const int s = slotSize(width());
    const int x = pos.x() - panelRect().x() - FRAME, y = pos.y() - FRAME;
    if (x < 0 || y < 0)
        return -1;
    const int c = x / s, r = y / s;
    if (c >= COLUMNS || r >= rows)
        return -1;
    const int i = r * COLUMNS + c;
    return i < int(items.size()) ? i : -1;
}

void LootInventory::paintEvent(QPaintEvent *)
{
    const int s = slotSize(width());
    const int k = s / 18;     // one texture pixel on screen
    const QRect panel = panelRect();
    // a dark theme has light text
    const Colors& col = palette().color(QPalette::WindowText).lightness() > 128 ? DARK : LIGHT;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setRenderHint(QPainter::SmoothPixmapTransform, false);
    p.translate(panel.x(), 0);
    const int pw = panel.width(), ph = panel.height();
    // panel with a raised edge
    p.fillRect(0, 0, pw, ph, col.panel);
    p.fillRect(0, 0, pw - 2, 2, col.panelLight);
    p.fillRect(0, 0, 2, ph - 2, col.panelLight);
    p.fillRect(2, ph - 2, pw - 2, 2, col.panelDark);
    p.fillRect(pw - 2, 2, 2, ph - 2, col.panelDark);
    if (!estimateNote.isEmpty())
    {   // an estimate: an amber frame
        p.setPen(QPen(lootEstimateColor(this), 2));
        p.setBrush(Qt::NoBrush);
        p.drawRect(QRectF(1, 1, pw - 2, ph - 2));
    }
    QFont f = font();
    f.setBold(true);
    f.setPixelSize(std::max(9, 8 * k + 1));
    p.setFont(f);
    const int px = k;
    for (int r = 0; r < rows; r++)
    {
        for (int c = 0; c < COLUMNS; c++)
        {
            const QRect cell(FRAME + c * s, FRAME + r * s, s, s);
            // sunken slot
            p.fillRect(cell, col.cell);
            p.fillRect(cell.x(), cell.y(), s - px, px, col.cellDark);
            p.fillRect(cell.x(), cell.y(), px, s - px, col.cellDark);
            p.fillRect(cell.x() + px, cell.bottom() - px + 1, s - px, px, col.cellLight);
            p.fillRect(cell.right() - px + 1, cell.y() + px, px, s - px, col.cellLight);
            const int i = r * COLUMNS + c;
            if (i >= int(items.size()) || items[size_t(i)].empty() || !gd)
                continue;
            const Item& it = items[size_t(i)];
            // 16 texture pixels at one pixel into the 18 pixel slot
            const QRect icon(cell.x() + k, cell.y() + k, 16 * k, 16 * k);
            const QImage img = gd->itemIcon(it.item);
            if (!img.isNull())
                p.drawImage(icon, img);
            else
            {   // no textures (server jar or data folder): a lettered tile
                p.setRenderHint(QPainter::Antialiasing, true);
                p.setPen(Qt::NoPen);
                p.setBrush(tileColor(gd->itemId(it.item)));
                p.drawRoundedRect(icon.adjusted(px, px, -px, -px), 3, 3);
                p.setPen(Qt::white);
                QFont tf = f;
                tf.setPixelSize(std::max(7, s * 8 / 32));
                p.setFont(tf);
                // top left, so the count at the bottom right stays readable
                p.drawText(icon.adjusted(2 * k, k, 0, 0), Qt::AlignLeft | Qt::AlignTop, initials(gd->itemName(it.item)));
                p.setFont(f);
                p.setRenderHint(QPainter::Antialiasing, false);
            }
            if (!it.enchants.empty() || it.stored)
            {   // enchantment glint
                QLinearGradient g(icon.topLeft(), icon.bottomRight());
                g.setColorAt(0.0, QColor(160, 90, 255, 0));
                g.setColorAt(0.45, QColor(170, 100, 255, 110));
                g.setColorAt(0.55, QColor(190, 130, 255, 130));
                g.setColorAt(1.0, QColor(160, 90, 255, 0));
                p.save();
                p.setCompositionMode(QPainter::CompositionMode_SourceAtop);
                p.fillRect(icon, g);
                p.restore();
            }
            const int maxDamage = gd->maxDamage(it.item);
            if (it.damage > 0 && maxDamage > 0)
            {   // the durability bar: 13 x 2 texture pixels near the bottom
                const double left = double(maxDamage - it.damage) / maxDamage;
                const int bx = icon.x() + px, by = icon.y() + 13 * icon.height() / 16;
                const int bw = 13 * icon.width() / 16, bh = std::max(2, 2 * icon.height() / 16);
                p.fillRect(bx, by, bw, bh, Qt::black);
                p.fillRect(bx, by, int(bw * left + 0.5), bh / 2 + (bh & 1),
                    QColor::fromHsvF(left / 3.0, 1.0, 1.0));
            }
            if (it.count > 1)
            {
                // at the icon's bottom right, with the game's shadow
                const QString t = QString::number(it.count);
                const QRect tr = icon.adjusted(0, 0, k, k);
                p.setPen(QColor(63, 63, 63));
                p.drawText(tr.translated(k, k), Qt::AlignRight | Qt::AlignBottom, t);
                p.setPen(Qt::white);
                p.drawText(tr, Qt::AlignRight | Qt::AlignBottom, t);
            }
        }
    }
}

void LootInventory::resizeEvent(QResizeEvent *e)
{
    QWidget::resizeEvent(e);
    const int h = heightForWidth(width());
    if (minimumHeight() != h || maximumHeight() != h)
        setFixedHeight(h);
}

bool LootInventory::event(QEvent *e)
{
    if (e->type() == QEvent::ToolTip)
    {
        QHelpEvent *he = static_cast<QHelpEvent*>(e);
        const int i = slotAt(he->pos());
        if (i >= 0 && gd && !items[size_t(i)].empty())
            QToolTip::showText(he->globalPos(), itemTooltip(*gd, items[size_t(i)]) +
                (estimateNote.isEmpty() ? QString() : QStringLiteral("<hr>") + estimateNote.toHtmlEscaped()), this);
        else if (!estimateNote.isEmpty() && panelRect().contains(he->pos()))
            QToolTip::showText(he->globalPos(), tr("Estimate: %1").arg(estimateNote), this);
        else
            QToolTip::hideText();
        return true;
    }
    return QWidget::event(e);
}

QString LootInventory::itemText(const loot::GameData& gd, const Item& it, bool withCount)
{
    QString s = gd.itemName(it.item);
    if (withCount && it.count > 1)
        s = QStringLiteral("%1 %2").arg(it.count).arg(s);
    QStringList parts;
    for (const loot::Enchant& e : it.enchants)
    {
        const bool level = gd.enchantmentMaxLevel(e.id) > 1 || e.level > 1;
        parts.append(level ? QStringLiteral("%1 %2").arg(gd.enchantmentName(e.id), loot::levelText(e.level))
                           : gd.enchantmentName(e.id));
    }
    if (!it.detail.isEmpty())
        parts.append(it.detail);
    if (!parts.isEmpty())
        s += QStringLiteral(" (%1)").arg(parts.join(QStringLiteral(", ")));
    return s;
}

QString LootInventory::itemTooltip(const loot::GameData& gd, const Item& it)
{
    const bool enchanted = !it.enchants.empty() || it.stored;
    QString s = QStringLiteral("<b%1>%2</b>")
        .arg(enchanted ? QStringLiteral(" style='color:#55d4ff'") : QString())
        .arg(gd.itemName(it.item).toHtmlEscaped());
    if (it.count > 1)
        s += QStringLiteral(" × %1").arg(it.count);
    for (const loot::Enchant& e : it.enchants)
    {
        const bool level = gd.enchantmentMaxLevel(e.id) > 1 || e.level > 1;
        s += QStringLiteral("<br><span style='color:#a0a0a0'>%1</span>")
            .arg((level ? QStringLiteral("%1 %2").arg(gd.enchantmentName(e.id), loot::levelText(e.level))
                        : gd.enchantmentName(e.id)).toHtmlEscaped());
    }
    if (!it.detail.isEmpty())
        s += QStringLiteral("<br><span style='color:#a0a0a0'>%1</span>").arg(it.detail.toHtmlEscaped());
    if (it.damage > 0)
        s += QStringLiteral("<br><span style='color:#a0a0a0'>") +
            QObject::tr("Damaged: %1 durability used").arg(it.damage) + QStringLiteral("</span>");
    s += QStringLiteral("<br><span style='color:#707070'>%1</span>").arg(gd.itemId(it.item));
    return s;
}

QColor lootEstimateColor(const QWidget *w)
{
    // readable on both themes: dark amber on light, light amber on dark
    const bool dark = w && w->palette().color(QPalette::WindowText).lightness() > 128;
    return dark ? QColor(0xf0, 0xb0, 0x40) : QColor(0x9a, 0x5b, 0x00);
}
