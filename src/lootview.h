#ifndef LOOTVIEW_H
#define LOOTVIEW_H

// The containers of one structure drawn as Minecraft inventories (all of them
// together, then each one), and a window that shows them for a structure
// picked on the map or in a structure list (right click, "Show loot").

#include "config.h"
#include "loot/loot.h"

#include <QPointer>
#include <QWidget>

#include <memory>

class MainWindow;
class QLabel;
class QPushButton;
class QScrollArea;
class QVBoxLayout;

// translated names
QString lootKindText(int kind);
QString lootTableText(const QString& table);
// the dimension a structure kind generates in (DIM_OVERWORLD, DIM_NETHER, DIM_END)
int lootKindDim(int kind);
// The loot kind of a map option (D_*) and engine structure type, -1 if the
// structure has no containers.
int lootKindOfMapOption(int sopt, int stype);
// Whether "Show loot" can work for this world; @reason says why not.
bool lootWorldSupported(const WorldInfo& wi, QString *reason);
// Kinds whose containers are mostly guesses (mineshafts).
bool lootKindRough(int kind);
// Before showing such a kind: a dialog that says how rough it is, with
// "Continue anyway", "Cancel" and "Do not show again". True: go on.
bool lootConfirmRough(QWidget *parent, int kind);

// A structure's containers: a fixed head (what, where, how sure, actions)
// over a scrolling list of blocks, the totals first, then one block per
// container (collapsible, estimates framed in amber).
class LootStructureView : public QWidget
{
    Q_OBJECT
public:
    explicit LootStructureView(QWidget *parent = nullptr);

    // Shows @s (null: the empty state). The view keeps a copy of what it shows.
    void setStructure(std::shared_ptr<const loot::GameData> gd, const loot::StructureLoot *s);
    void setMessage(const QString& text);
    // the "Open in window" button (not in the window itself)
    void setWindowButtonVisible(bool on);
    // what the empty state says
    void setEmptyText(const QString& text);
    // a busy bar in the head while something computes
    void setBusy(bool on);
    // the seed "Copy seed" copies (empty: no such action)
    void setSeedText(const QString& seed);

signals:
    void showOnMapRequested(int kind, int x, int z);
    void openWindowRequested(int kind, int x, int z);

private:
    void clearBlocks();

    QWidget *head;
    QLabel *headTitle, *headDetail;
    class QToolButton *pushMap, *pushWindow, *pushMore;
    QString seedText;
    std::vector<std::pair<class QWidget*, class QWidget*>> blocks;  // (inventory, summary) of the folding blocks
    class QProgressBar *busy;
    QScrollArea *scroll;
    QWidget *inner;
    QVBoxLayout *layout;
    QString emptyText;
    bool windowButton = true;
    loot::StructureLoot shown;
};

// A window with the loot of one structure. The world (seed, version, world
// type) is the one of the moment it was opened; it computes in the
// background and does not follow later changes of the map.
class LootStructureWindow : public QWidget
{
    Q_OBJECT
public:
    LootStructureWindow(MainWindow *main, const WorldInfo& wi, int kind, int x, int z);

    const WorldInfo& world() const { return wi; }
    int kind() const { return structKind; }
    // computed and shown (for tests)
    bool done() const { return finished; }
    int chestCount() const { return chests; }

    // Opens a window for the structure, or raises the one already open.
    static LootStructureWindow *open(MainWindow *main, const WorldInfo& wi, int kind, int x, int z);

protected:
    void closeEvent(QCloseEvent *e) override;

private:
    void start();
    void showResult(std::shared_ptr<const loot::GameData> gd, std::shared_ptr<loot::StructureLoot> s,
        const QString& error);

    QPointer<MainWindow> main;
    WorldInfo wi;
    int structKind, x, z;
    bool finished = false;
    int chests = 0;
    QLabel *labelWorld;
    LootStructureView *view;
    QPushButton *pushOpenTab;
};

#endif // LOOTVIEW_H
