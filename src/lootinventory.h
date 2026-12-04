#ifndef LOOTINVENTORY_H
#define LOOTINVENTORY_H

#include "loot/loot.h"

#include <QWidget>

#include <memory>
#include <vector>

// Items drawn like a Minecraft inventory: slots of nine per row, the item's
// texture from the game files (or a lettered tile without them), the count in
// the corner, a glint on enchanted items and a damage bar.
class LootInventory : public QWidget
{
    Q_OBJECT
public:
    explicit LootInventory(QWidget *parent = nullptr);

    // @items: one per slot, empty ones allowed. At least @minRows rows.
    void setItems(std::shared_ptr<const loot::GameData> gd, const std::vector<loot::Item>& items,
        int minRows = 1);
    void clear();
    // An estimate: an amber frame, and @note in the tooltips. Empty: exact.
    void setEstimate(const QString& note);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int w) const override;

    // tooltip text of an item (rich text)
    static QString itemTooltip(const loot::GameData& gd, const loot::Item& it);
    // one line of plain text: "3 Diamond", "Enchanted Book (Mending)"
    static QString itemText(const loot::GameData& gd, const loot::Item& it, bool withCount);

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    bool event(QEvent *event) override;

private:
    int slotSize(int width) const;
    QRect panelRect() const;    // the panel, centred in the widget
    int slotAt(const QPoint& pos) const;

    std::shared_ptr<const loot::GameData> gd;
    std::vector<loot::Item> items;
    int rows = 1;
    QString estimateNote;
};

// The colour that marks estimates, for the theme of @w
QColor lootEstimateColor(const QWidget *w);

#endif // LOOTINVENTORY_H
