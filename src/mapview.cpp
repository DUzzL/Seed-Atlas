#include "mapview.h"
#include "dpmap.h"

#include "datapackworld.h"
#include "gotodialog.h"
#include "lootview.h"
#include "util.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QKeyEvent>
#include <QMenu>
#include <QPainter>
#include <QSettings>
#include <QThread>
#include <QThreadPool>
#include <QTime>
#include <QWheelEvent>

#include <math.h>

bool MapOverlay::event(QEvent *e)
{
    if (e->type() == QEvent::MouseMove)
        update();
    return QWidget::event(e);
}

void MapOverlay::paintEvent(QPaintEvent *)
{
    if (!showText)
        return;
    QPainter painter(this);
    QString s = bname + QString::asprintf(" [%d,%d]", pos.x, pos.z);
    QRect r = painter.fontMetrics()
            .boundingRect(0, 0, width(), height(), Qt::AlignRight | Qt::AlignTop, s);

    painter.fillRect(r, QBrush(QColor(0, 0, 0, 128), Qt::SolidPattern));
    painter.setPen(Qt::white);
    painter.drawText(r, s);
}

MapView::MapView(QWidget *parent)
    : QWidget(parent)
    , world()
    , decay(2.0)
    , blocks2pix(1.0/8)
    , focusx(),focusz()
    , prevx(),prevz()
    , velx(), velz()
    , mtime()
    , holding()
    , mstart(),mprev()
    , bstart()
    , measure()
    , updatecounter()
    , frameTimer(this)
    , biomeHighlights()
    , lopt()
    , config()
{
    memset(sshow, 0, sizeof(sshow));

    QPalette pal = palette();
    pal.setColor(QPalette::Dark, Qt::black);
    setAutoFillBackground(true);
    setPalette(pal);

    elapsed1.start();
    frameelapsed.start();
    actelapsed.start();

    overlay = new MapOverlay(this);
    overlay->setMouseTracking(true);
    overlay->setFont(font());

    setContextMenuPolicy(Qt::CustomContextMenu);
    connect(this, &QWidget::customContextMenuRequested, this, &MapView::showContextMenu);
    frameTimer.setSingleShot(true);
    frameTimer.setInterval(16);
    connect(&frameTimer, &QTimer::timeout, this, [this]() {
        QWidget::update();
    });
}

MapView::~MapView()
{
    delete world;
    delete overlay;
}

void MapView::deleteWorld()
{
    if (world)
    {
        disconnect(world);
        delete world;
        world = nullptr;
    }
}

void MapView::setSeed(WorldInfo wi, int dim, LayerOpt lopt)
{
    prevx = focusx = getX();
    prevz = focusz = getZ();
    velx = velz = 0;
    this->lopt = lopt;

    if (wi.dp && !wi.dp->usable())
    {
        // Data packs are loaded, but there is no world to show (yet). The
        // built-in generator would show another world, so the map stays empty
        // and says why.
        deleteWorld();
        setPlaceholder(wi.dp->stateText());
        update(2);
        return;
    }
    setPlaceholder(QString());

    WorldInfo sameY = wi;
    if (world)
        sameY.y = world->wi.y;
    if (world == NULL || !sameY.equals(world->wi) ||
        world->lopt.mode == LOPT_STRUCTS || lopt.mode == LOPT_STRUCTS)
    {
        deleteWorld();
        world = new QWorld(wi, dim, lopt);
        QObject::connect(world, &QWorld::update, this, &MapView::mapUpdate);
        world->setBiomeHighlights(biomeHighlights);
        applyDatapackHighlights();
    }
    else
    {
        // a new y level only invalidates the tiles that depend on it
        if (world->wi.y != wi.y)
            world->setY(wi.y);
        if (world->dim != dim || world->lopt.activeDifference(lopt))
            world->setDim(dim, lopt);
    }
    settingsToWorld();
    update(2);
}

void MapView::setView(qreal x, qreal z, qreal scale)
{
    if (scale > 0)
    {
        blocks2pix = 1.0 / scale;
    }
    prevx = focusx = x;
    prevz = focusz = z;
    velx = velz = 0;
    update(2);
}

void MapView::animateView(qreal x_dst, qreal z_dst, qreal s_dst)
{
    if (s_dst <= 0)
        s_dst = 1.0 / blocks2pix;
    this->x_src = prevx = focusx = getX();
    this->z_src = prevz = focusz = getZ();
    this->s_src = 1.0 / blocks2pix;
    this->x_dst = x_dst;
    this->z_dst = z_dst;
    this->s_dst = s_dst;
    qreal dx = x_dst - x_src;
    qreal dz = z_dst - z_src;
    qreal ds = s_dst - s_src;
    qreal d = sqrt(dx*dx + dz*dz + ds*ds*1024);
    this->s_mul = d * 1e-3;
    this->atime = sqrt(d) * 5e7;
    anielapsed.start();
    update(2);
}

void MapView::zoom(qreal factor)
{
    qreal zoommin = 1.0 / 2048.0, zoommax = 128.0;
    if (factor < 1 && blocks2pix < zoommin) return;
    if (factor > 1 && blocks2pix > zoommax) return;
    blocks2pix *= factor;
    if (factor < 1 && blocks2pix < zoommin) blocks2pix = zoommin;
    if (factor > 1 && blocks2pix > zoommax) blocks2pix = zoommax;
    update();
}

bool MapView::getShow(int stype)
{
    if (stype < 0 || stype >= D_STRUCT_NUM)
        return false;
    return sshow[stype];
}

void MapView::setShow(int stype, bool v)
{
    sshow[stype] = v;
    settingsToWorld();
    update(2);
}

void MapView::setConfig(const Config& c)
{
    config = c;
    settingsToWorld();
    update(2);
}

void MapView::setShapes(const std::vector<Shape>& s)
{
    shapes = s;
    settingsToWorld();
    update(1);
}

void MapView::refreshBiomeColors()
{
    if (world)
    {
        world->refreshBiomeColors();
        update(1);
    }
}

void MapView::setBiomeHighlight(int biomeId)
{
    QVector<int> biomeIds;
    if (biomeId >= 0)
        biomeIds.append(biomeId);
    setBiomeHighlights(biomeIds);
}

void MapView::setBiomeHighlights(const QVector<int>& biomeIds)
{
    biomeHighlights = biomeIds;
    if (world)
    {
        world->setBiomeHighlights(biomeIds);
        update(1);
    }
}

void MapView::setDatapackHighlights(const QStringList& biomeIds)
{
    dpHighlightIds = biomeIds;
    applyDatapackHighlights();
    if (world)
        update(1);
}

void MapView::applyDatapackHighlights()
{
    if (!world || !world->wi.dp || !world->wi.dp->world)
        return;
    // the biomes are numbered anew by every load: find them by id
    std::vector<int> indices;
    if (!dpHighlightIds.isEmpty())
    {
        const std::vector<dp::BiomeInfo>& biomes = world->wi.dp->world->biomes();
        for (int i = 0; i < (int) biomes.size(); i++)
            if (dpHighlightIds.contains(biomes[i].id))
                indices.push_back(i);
    }
    world->setDatapackHighlights(indices);
}

void MapView::setPlaceholder(const QString& text)
{
    if (placeholder == text)
        return;
    placeholder = text;
    QWidget::update();
}

void MapView::setDatapackStructures(const QStringList& ids)
{
    if (ids == dpStructureIds)
        return;
    dpStructureIds = ids;
    settingsToWorld();
    update(2);
}

std::vector<char> MapView::getDatapackStructureMask() const
{
    std::vector<char> mask;
    if (!world || !world->dpCatalog)
        return mask;
    const QSet<QString> ids(dpStructureIds.begin(), dpStructureIds.end());
    for (const DpStructureEntry& e : world->dpCatalog->entries)
    {
        bool show = e.supported;
        if (e.vanillaOpt != D_NONE)
            show = show && sshow[e.vanillaOpt] && world->mconfig.enabled(e.vanillaOpt);
        else
            show = show && ids.contains(e.id);
        mask.push_back(show ? 1 : 0);
    }
    return mask;
}

void MapView::settingsToWorld()
{
    if (!world)
        return;
    // Structures, spawn and strongholds of the built-in generator would be
    // wrong for a datapack world: only the grid and, in an Overworld-like
    // dimension, the slime chunks (which depend on the seed alone) are shown
    // there; the structures of a datapack world come from its own level (see
    // QWorld::lvdp).
    const bool datapack = world->wi.datapack();
    const bool slime = !datapack || dpEngineDim(*world->wi.dp) == DIM_OVERWORLD;
    for (int s = 0; s < D_STRUCT_NUM; s++)
        world->sshow[s] = sshow[s] && world->mconfig.enabled(s)
            && (!datapack || s == D_GRID || (s == D_SLIME && slime));
    world->setDatapackShow(getDatapackStructureMask());
    world->showBB = config.showBBoxes;
    world->gridspacing = config.gridSpacing;
    world->gridmultiplier = config.gridMultiplier;
    world->memlimit = (uint64_t) config.mapCacheSize * 1024 * 1024;
    world->threadlimit = config.mapThreads;
    world->lopt = lopt;
    world->shapes = shapes;
}

static qreal smoothstep(qreal x)
{
    if (x < 0) return 0;
    if (x > 1) return 1;
    qreal v = x * x * x * (x * (x * 6 - 15) + 10);
    return v < 0 ? 0 : v > 1 ? 1 : v;
}

static qreal smoothstep_integral(qreal x)
{
    if (x < 0) return 0;
    if (x > 1) return 1;
    qreal x2 = x * x;
    qreal v = x2 * x2 * (x * (x - 3) + 2.5);
    return v < 0 ? 0 : v > 1 ? 1 : v;
}

static void smoothmotion(qreal *pos, qreal *vel, qreal x0, qreal x1, qreal t)
{
    // TODO: include the percieved travel distance due to scale changes
    qreal xm = (x0 + x1) / 2;
    qreal p, v;
    if (t < 0.5)
    {
        t = 2 * t;
        v = smoothstep(t);
        qreal u = 2 * smoothstep_integral(t);
        p = x0 + (xm - x0) * u;
    }
    else
    {
        t = 2 * (1 - t);
        v = smoothstep(t);
        qreal u = 1 - 2 * smoothstep_integral(t);
        p = xm + (x1 - xm) * u;
    }
    if (vel) *vel = v;
    if (pos) *pos = p;
}

qreal MapView::getX()
{
    if (anielapsed.isValid())
    {
        qreal t = anielapsed.nsecsElapsed() / atime;
        qreal u, v;
        smoothmotion(&u, 0, x_src, x_dst, t);
        smoothmotion(&v, 0, s_src, s_dst, t);
        blocks2pix = 1.0 / v;
        return focusx = u;
    }

    qreal dt = frameelapsed.nsecsElapsed() * 1e-9;
    qreal fx = focusx;

    if (velx)
    {
        qreal df = 1.0 - exp(-decay*dt);
        fx += velx * df;
        if (df > 0.998)
        {
            focusx = fx;
            velx = 0;
        }
    }
    return fx;
}

qreal MapView::getZ()
{
    qreal dt = frameelapsed.nsecsElapsed() * 1e-9;
    if (anielapsed.isValid())
    {
        qreal t = anielapsed.nsecsElapsed() / atime;
        qreal u, v;
        smoothmotion(&u, 0, z_src, z_dst, t);
        smoothmotion(&v, 0, s_src, s_dst, t);
        blocks2pix = 1.0 / v;
        return focusz = u;
    }

    qreal fz = focusz;
    if (velz)
    {
        qreal df = 1.0 - exp(-decay*dt);
        fz += velz * df;
        if (df > 0.998)
        {
            focusz = fz;
            velz = 0;
        }
    }
    return fz;
}

static qreal clampimax(qreal x, bool *ok = nullptr)
{
    const double imax = INT_MAX - 1024.0;
    if (x < -imax) x = -imax;
    if (x > +imax) x = +imax;
    if (ok) *ok = (x > -imax && x < +imax);
    return x;
}

void MapView::getVisible(int *x0, int *z0, int *x1, int *z1)
{
    qreal x = getX();
    qreal z = getZ();
    qreal uiw = width() / blocks2pix;
    qreal uih = height() / blocks2pix;
    if (x0) *x0 = (int) clampimax( floor(x - uiw/2) );
    if (z0) *z0 = (int) clampimax( floor(z - uih/2) );
    if (x1) *x1 = (int) clampimax( ceil(x + uiw/2) );
    if (z1) *z1 = (int) clampimax( ceil(z + uih/2) );
}

void MapView::update(int cnt)
{
    updatecounter = cnt;
    QWidget::update();
}

VarPos MapView::getActivePos()
{
    if (world && world->selopt != D_NONE)
        return world->selvp;
    if (world && world->dpSelected)
        return VarPos(Pos{world->dpSel.x, world->dpSel.z}, -1);
    return VarPos(overlay->pos, -1);
}

QPixmap MapView::screenshot()
{
    QWidget *coordinateFinder = findChild<QWidget*>("mapCoordinateFinder", Qt::FindDirectChildrenOnly);
    bool coordinateFinderVisible = coordinateFinder && coordinateFinder->isVisible();
    bool overlayVisible = overlay->isVisible();
    overlay->setVisible(false);
    if (coordinateFinder)
        coordinateFinder->setVisible(false);
    QPixmap img = grab();
    overlay->setVisible(overlayVisible);
    if (coordinateFinderVisible)
        coordinateFinder->setVisible(true);
    return img;
}

void MapView::mapUpdate()
{
    updatecounter = std::max(updatecounter, 1);
    scheduleFrame();
}

void MapView::scheduleFrame()
{
    if (!frameTimer.isActive())
        frameTimer.start();
}

void MapView::showContextMenu(const QPoint &pos)
{
    QMenu *menu = new QMenu(this);
    connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
    menu->setFont(font());
    // this is a contextual temporary menu so shortcuts are only indicated here,
    // but will not function - see keyReleaseEvent() for shortcut implementation

    if (world)
    {
        mstart = pos;
        world->setSelectPos(mstart);
        grab(); // invokes an immediate paint call
    }

    struct _cpy_dat { QString txt, cpy; };
    std::vector<_cpy_dat> cpy_dat;

    VarPos vp = getActivePos();
    const QPixmap *icon = 0;

    if (vp.type != -1)
    {   // structure has a known size / location
        int midx, midy, midz;
        if (vp.pieces.size() > 0)
        {
            const Piece& pc = vp.pieces[0];
            midx = (pc.bb0.x + pc.bb1.x) >> 1;
            midy = (pc.bb0.y) + 1;
            midz = (pc.bb0.z + pc.bb1.z) >> 1;
        }
        else
        {
            midx = vp.p.x + vp.v.x + vp.v.sx / 2;
            midy = vp.v.y;
            midz = vp.p.z + vp.v.z + vp.v.sz / 2;
            if (midy >= 320 && world)
            {
                midy = world->estimateSurface(Pos{midx, midz}) + 8;
                if (midy < 63)
                    midy = 63;
            }
        }
        cpy_dat.push_back({ tr("Copy /tp command:"), QString::asprintf("/tp @p %d %d %d", midx, midy, midz) });
        icon = &getMapIcon(world ? world->selopt : -1, &vp);
    }
    cpy_dat.push_back({ tr("Copy /tp command:"),     QString::asprintf("/tp @p %d ~ %d", vp.p.x, vp.p.z) });
    cpy_dat.push_back({ tr("Copy coordinates:"), QString::asprintf("%d %d", vp.p.x, vp.p.z) });
    cpy_dat.push_back({ tr("Copy chunk:"),  QString::asprintf("%d %d", vp.p.x >> 4, vp.p.z >> 4) });
    cpy_dat.push_back({ tr("Copy region:"), QString::asprintf("%d %d", vp.p.x >> 9, vp.p.z >> 9) });

    int wmax = 0;
    for (auto& it : cpy_dat)
    {
        int w = txtWidth(menu->fontMetrics(), it.txt + "  ");
        if (w > wmax)
            wmax = w;
    }

    // the containers of the selected structure
    if (world && world->selopt != D_NONE)
    {
        const int kind = lootKindOfMapOption(world->selopt, vp.type);
        if (kind >= 0)
        {
            QString reason;
            const bool ok = lootWorldSupported(world->wi, &reason);
            QAction *act = menu->addAction(ok ? tr("Show loot...") : tr("Show loot (%1)").arg(reason));
            if (icon)
                act->setIcon(*icon);
            act->setEnabled(ok);
            const WorldInfo wi = world->wi;
            const Pos p = vp.p;
            connect(act, &QAction::triggered, this, [this, wi, kind, p]() {
                emit structureLootRequested(wi, kind, p.x, p.z);
            });
            menu->addSeparator();
        }
    }
    menu->addAction(tr("Go to coordinates..."), QKeySequence(Qt::CTRL | Qt::Key_G), this, &MapView::onGoto);
    if (world)
    {
        QString txt = tr("Copy seed:");
        while (txtWidth(menu->fontMetrics(), txt + " ") < wmax)
            txt += " ";
        txt += QString::asprintf("%" PRId64, (int64_t)world->wi.seed);
        menu->addAction(txt, QKeySequence::Copy, this, &MapView::copySeed);
    }
    for (auto& it : cpy_dat)
    {
        QString txt = it.txt;
        while (txtWidth(menu->fontMetrics(), txt + " ") < wmax)
            txt += " ";
        txt += it.cpy;
        if (icon)
            menu->addAction(*icon, txt, [=](){ this->copyText(it.cpy); });
        else
            menu->addAction(txt, [=](){ this->copyText(it.cpy); });
    }
    //menu->addAction(tr("Animation"), this, &MapView::runAni);

    for (QAction *act : menu->actions())
        act->setFont(font());
    menu->popup(mapToGlobal(pos));
}

void MapView::runAni()
{
}

void MapView::copySeed()
{
    if (world)
    {
        QClipboard *clipboard = QGuiApplication::clipboard();
        clipboard->setText(QString::asprintf("%" PRId64, (int64_t)world->wi.seed));
    }
}

void MapView::copyText(QString txt)
{
    QClipboard *clipboard = QGuiApplication::clipboard();
    clipboard->setText(txt);
}

void MapView::setCursorTextVisible(bool visible)
{
    overlay->showText = visible;
    overlay->update();
}

void MapView::reportCursorInfo(const QString& biome, Pos pos, bool hasWorld)
{
    const qreal scale = getScale();
    if (biome == reportedBiome && pos.x == reportedPos.x && pos.z == reportedPos.z &&
        scale == reportedScale && hasWorld == reportedWorld)
        return;
    reportedBiome = biome;
    reportedPos = pos;
    reportedScale = scale;
    reportedWorld = hasWorld;
    emit cursorInfoChanged(biome, pos.x, pos.z, scale, hasWorld);
}

void MapView::onGoto()
{
    GotoDialog *dialog = new GotoDialog(this, getX(), getZ(), getScale());
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->show();
}

void MapView::paintEvent(QPaintEvent *)
{
    QPainter painter(this);

    painter.setRenderHint(QPainter::Antialiasing);
    //painter.setRenderHint(QPainter::HighQualityAntialiasing);

    qreal fx = getX();
    qreal fz = getZ();
    if (anielapsed.isValid() && anielapsed.nsecsElapsed() > atime)
    {
        anielapsed.invalidate();
        focusx = x_dst;
        focusz = z_dst;
        blocks2pix = 1.0 / s_dst;
    }
    bool ok;
    fx = clampimax(fx, &ok);
    if (!ok) focusx = fx;
    fz = clampimax(fz, &ok);
    if (!ok) focusz = fz;

    if (world)
    {
        qreal motionx = velx;
        qreal motionz = velz;
        if (holding)
        {
            motionx = focusx - prevx;
            motionz = focusz - prevz;
        }
        else if (anielapsed.isValid())
        {
            motionx = x_dst - x_src;
            motionz = z_dst - z_src;
        }
        const qreal motionLength = std::hypot(motionx, motionz);
        if (motionLength > 0)
        {
            motionx /= motionLength;
            motionz /= motionLength;
        }
        world->draw(painter, width(), height(), fx, fz, blocks2pix,
            motionx, motionz);

        QPoint cur = mapFromGlobal(QCursor::pos());
        qreal bx = (cur.x() -  width()/2.0) / blocks2pix + fx;
        qreal bz = (cur.y() - height()/2.0) / blocks2pix + fz;
        Pos p = {(int)clampimax(floor(bx)), (int)clampimax(floor(bz))};
        overlay->pos = p;
        overlay->bname = world->getBiomeName(p);
        reportCursorInfo(overlay->bname, p, true);

        if (measure)
        {
            qreal startx = (bstart.x - fx) * blocks2pix + width() / 2.0;
            qreal startz = (bstart.z - fz) * blocks2pix + height() / 2.0;
            QPointF start = {startx, startz};
            painter.setPen(QPen(QColor(0, 0, 0, 255), 2));
            painter.drawPoint(start);
            painter.setPen(QPen(QColor(255, 255, 128, 255), 1));
            painter.drawLine(start, cur);
            qreal dx = bstart.x - bx;
            qreal dz = bstart.z - bz;
            qreal r = sqrt(dx*dx + dz*dz);
            QString s = QString::asprintf("r=%g", floor(r));
            QRect textrec = painter.fontMetrics()
                    .boundingRect(0, 0, 0, 0, Qt::AlignLeft | Qt::AlignVCenter, s);
            textrec.translate(cur);
            painter.fillRect(textrec, QBrush(QColor(0, 0, 0, 128), Qt::SolidPattern));
            painter.setPen(QPen(QColor(255, 255, 128, 255), 1));
            painter.drawText(textrec, s);
        }

        bool active = world->isBusy();
        if (active || velx || velz || anielapsed.isValid())
            updatecounter = 2;
        if (updatecounter > 0)
        {
            updatecounter--;
            scheduleFrame();

            if (active)
            {   // processing animation, in the top right corner: the
                // window's floating cards cover the other corners
                qreal cyc = actelapsed.nsecsElapsed() * 1e-9;
                qreal ang = 360 * (1.0 - (cyc - (int) cyc));
                int r = 20;
                QRect rec = QRect(width() - 2*r, r, r, r);

                QConicalGradient gradient;
                gradient.setCenter(rec.center());
                gradient.setAngle(ang);
                gradient.setColorAt(0, QColor(0, 0, 0, 192));
                gradient.setColorAt(1, QColor(255, 255, 255, 192));
                QPen pen(QBrush(gradient), 5, Qt::SolidLine, Qt::SquareCap);
                painter.setPen(pen);
                painter.drawRect(rec);
            }
        }
        else
        {
            actelapsed.start();
        }
    }
    else
    {
        reportCursorInfo(QString(), Pos{0, 0}, false);
        if (!placeholder.isEmpty())
        {
            QFont f = font();
            f.setPointSizeF(f.pointSizeF() + 1);
            painter.setFont(f);
            // the empty map has the window colour of the theme
            painter.setPen(palette().color(QPalette::WindowText));
            painter.drawText(rect().adjusted(40, 80, -40, -80),
                Qt::AlignCenter | Qt::TextWordWrap, placeholder);
        }
    }
}

void MapView::resizeEvent(QResizeEvent *e)
{
    QWidget::resizeEvent(e);
    overlay->resize(width(), height());
}

void MapView::wheelEvent(QWheelEvent *e)
{
    const qreal ang = e->angleDelta().y() / 8; // e->delta() / 8;
    zoom(pow(2, ang/100));
}

void MapView::mousePressEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton)
    {
        mprev = mstart = e->pos();
        holding = true;
        prevx = focusx = getX();
        prevz = focusz = getZ();
        velx = 0;
        velz = 0;
        mtime = 0;
        elapsed1.start();
        frameelapsed.start();
        if (e->modifiers() & Qt::ShiftModifier)
        {
            if (!measure)
                bstart = overlay->pos;
            measure = true;
        }

        if (world)
        {
            world->setSelectPos(mstart);
            update();
        }
    }
}

void MapView::mouseMoveEvent(QMouseEvent *e)
{
    if ((e->buttons() & Qt::LeftButton) && holding)
    {
        QPoint d = e->pos() - mprev;
        qreal dt = elapsed1.nsecsElapsed() * 1e-9;
        if (dt > .005)
        {
            mtime = dt;
            prevx = focusx;
            prevz = focusz;
            focusx = focusx - d.x() / blocks2pix;
            focusz = focusz - d.y() / blocks2pix;
            elapsed1.start();
        }
        mprev = e->pos();
        update();//repaint();
    }
}

void MapView::mouseReleaseEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton && holding)
    {
        mtime += elapsed1.nsecsElapsed() * 1e-9;
        if (mtime > .0)
        {
            elapsed1.start();
            QPoint d = e->pos() - mprev;
            focusx = focusx - d.x() / blocks2pix;
            focusz = focusz - d.y() / blocks2pix;
            velx = (focusx - prevx) / mtime;
            velz = (focusz - prevz) / mtime;
            frameelapsed.start();
            update();
        }
        if (!config.smoothMotion)
        {   // i.e. without inertia
            velx = velz = 0;
        }

        if (!(e->modifiers() & Qt::ShiftModifier))
            measure = false;
        holding = false;
        mprev = e->pos();

        if (world && e->pos() == mstart)
        {
            world->setSelectPos(mstart);
        }
    }
}

void MapView::keyPressEvent(QKeyEvent *e)
{
    if (e->matches(QKeySequence::Copy))
        copySeed();
    else if (e->matches(QKeySequence::ZoomIn) || e->key() == Qt::Key_Plus)
        zoom(pow(2, +0.125));
    else if (e->matches(QKeySequence::ZoomOut) || e->key() == Qt::Key_Minus)
        zoom(pow(2, -0.125));

    qreal step = 4 / blocks2pix;
    switch (e->key())
    {
    case Qt::Key_0:
        if (e->modifiers() == 0)
            setView(0, 0);
        break;
    case Qt::Key_Up:
        focusz -= step;
        update();
        break;
    case Qt::Key_Down:
        focusz += step;
        update();
        break;
    case Qt::Key_Left:
        focusx -= step;
        update();
        break;
    case Qt::Key_Right:
        focusx += step;
        update();
        break;
    }
    QWidget::keyPressEvent(e);
}
