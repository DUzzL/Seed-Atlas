#include "conditiondialog.h"
#include "ui_conditiondialog.h"

#include "config.h"
#include "conditiontext.h"
#include "glyphs.h"
#include "layerdialog.h"
#include "mapview.h"
#include "message.h"
#include "scripts.h"
#include "util.h"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QCursor>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QInputDialog>
#include <QIntValidator>
#include <QScreen>
#include <QScrollBar>
#include <QSettings>
#include <QSignalBlocker>
#include <QTabBar>
#include <QTreeWidget>
#include <QHeaderView>
#include <QKeyEvent>
#include <QSpacerItem>
#include <QStandardPaths>
#include <QTextStream>

#include <functional>


#define WARNING_CHAR QChar(0x26A0)

static uint16_t tristateFlags(QCheckBox *cb, uint16_t flg);

ConditionDialog::ConditionDialog(FormConditions *parent, MapView *mapview, Config *config, WorldInfo wi, QListWidgetItem *item, Condition *initcond)
    : QDialog(parent, Qt::WindowMinMaxButtonsHint | Qt::WindowCloseButtonHint)
    , ui(new Ui::ConditionDialog)
    , luahash()
    , mapview(mapview)
    , config(config)
    , item(item)
    , wi(wi)
{
    memset(&cond, 0, sizeof(cond));
    ui->setupUi(this);
    styleInfoButton(ui->buttonAreaInfo);
    styleInfoButton(ui->pushInfoLua);
    if (config)
    {   // Lua scripts keep a monospace font for their indentation
        for (QWidget *w : std::initializer_list<QWidget *>{ui->textEditLua, ui->textEditLuaOut, ui->labelLuaCall})
            w->setFont(config->fontMono);
    }

    connect(ui->buttonBox, &QDialogButtonBox::accepted, this, &ConditionDialog::onAccept);
    connect(ui->buttonBox, &QDialogButtonBox::rejected, this, &ConditionDialog::onReject);

    editing = initcond != nullptr;
    setWindowTitle(editing ? tr("Edit condition") : tr("Add condition"));
    if (QPushButton *ok = ui->buttonBox->button(QDialogButtonBox::Ok))
    {
        ok->setText(editing ? tr("Save changes") : tr("Add condition"));
        ok->setProperty("primary", true);
        ok->setDefault(true);
        // the bold primary text is wider than the size the style computes
        QFont bold = ok->font();
        bold.setBold(true);
        ok->setMinimumWidth(QFontMetrics(bold).horizontalAdvance(ok->text()) + 48);
        ok->style()->unpolish(ok);
        ok->style()->polish(ok);
    }
    if (QPushButton *cancel = ui->buttonBox->button(QDialogButtonBox::Cancel))
    {   // a focused Cancel must not take over as the default button
        cancel->setAutoDefault(false);
    }

    ui->labelQuestion->setObjectName("conditionQuestion");
    ui->labelMC->setText(tr("Minecraft %1").arg(mc2str(wi.mc)));
    ui->labelMC->setObjectName("conditionVersion");
    ui->labelSummary->setObjectName("conditionSummary");

    // One searchable list of all condition types. Expert types are listed
    // when the remembered "Show expert types" is on; it starts as the
    // "Advanced options" of the Seed Finder were set.
    bool showExpert = config && config->advancedSearch;
    {
        QSettings settings(appSettingsId(), appSettingsId());
        showExpert = settings.value("conditions/showExpertTypes", showExpert).toBool();
    }
    picker = new ConditionTypePicker(wi.mc, showExpert, this);
    connect(picker, &ConditionTypePicker::typeChosen, this, &ConditionDialog::setType);
    connect(picker, &ConditionTypePicker::cancelled, this, [this]() { setPickerOpen(false); });
    connect(picker, &ConditionTypePicker::expertToggled, this, [](bool on) {
        QSettings settings(appSettingsId(), appSettingsId());
        settings.setValue("conditions/showExpertTypes", on);
    });
    labelHint = new QLabel(tr("Choose a structure, biome or other feature that the seed must have. "
        "You can add more conditions afterwards; a seed has to meet all of them."), this);
    labelHint->setObjectName("conditionHint");
    labelHint->setWordWrap(true);

    // the chosen type: icon, name, a plain sentence, help and "Change"
    frameChosen = new QFrame(this);
    frameChosen->setObjectName("conditionChosen");
    QHBoxLayout *chosenLayout = new QHBoxLayout(frameChosen);
    chosenLayout->setContentsMargins(10, 8, 10, 8);
    chosenIcon = new QLabel(frameChosen);
    chosenIcon->setFixedSize(32, 32);
    chosenIcon->setAlignment(Qt::AlignCenter);
    QVBoxLayout *chosenText = new QVBoxLayout;
    chosenText->setSpacing(2);
    chosenName = new QLabel(frameChosen);
    chosenName->setObjectName("conditionChosenName");
    chosenBrief = new QLabel(frameChosen);
    chosenBrief->setObjectName("conditionChosenBrief");
    chosenBrief->setWordWrap(true);
    chosenWarning = new QLabel(frameChosen);
    chosenWarning->setObjectName("conditionChosenWarning");
    chosenWarning->setWordWrap(true);
    chosenText->addWidget(chosenName);
    chosenText->addWidget(chosenBrief);
    chosenText->addWidget(chosenWarning);
    // The "i" shows the full help of the chosen type.
    typeInfoButton = new QPushButton(frameChosen);
    styleInfoButton(typeInfoButton);
    typeInfoButton->setToolTip(tr("Full help for this type"));
    connect(typeInfoButton, &QPushButton::clicked, this, [this]() {
        if (filterType > 0)
            InfoPopup::toggle(typeInfoButton, tr("Help: %1").arg(filterDisplayName(filterType)),
                typeInfoText(filterType));
    });
    buttonChange = new QPushButton(tr("Change..."), frameChosen);
    buttonChange->setToolTip(tr("Look for something else; the area settings are kept"));
    connect(buttonChange, &QPushButton::clicked, this, [this]() { setPickerOpen(true); });
    chosenLayout->addWidget(chosenIcon, 0, Qt::AlignTop);
    chosenLayout->addLayout(chosenText, 1);
    chosenLayout->addWidget(typeInfoButton, 0, Qt::AlignTop);
    chosenLayout->addWidget(buttonChange, 0, Qt::AlignTop);

    ui->layoutTop->addWidget(labelHint);
    ui->layoutTop->addWidget(picker, 1);
    ui->layoutTop->addWidget(frameChosen);
    ui->gridLayout_3->setRowStretch(0, 1);
    ui->gridLayout_3->setRowStretch(1, 1);

    // the area shape as a segmented choice; the (hidden) radio buttons keep
    // holding the shape, as the condition is read from them
    shapeBar = new QTabBar(this);
    shapeBar->setObjectName("shapeBar");
    shapeBar->setDrawBase(false);
    shapeBar->setExpanding(false);
    shapeBar->addTab(tr("Circle"));
    shapeBar->addTab(tr("Square"));
    shapeBar->addTab(tr("Custom area"));
    shapeBar->setTabToolTip(0, tr("Everything within a radius"));
    shapeBar->setTabToolTip(1, tr("A square centered on the position it is measured from"));
    shapeBar->setTabToolTip(2, tr("A rectangle given by two corners"));
    ui->layoutShape->insertWidget(0, shapeBar);
    for (QWidget *w : std::initializer_list<QWidget *>{ui->radioRadius, ui->radioSquare, ui->radioCustom})
        w->hide();
    connect(shapeBar, &QTabBar::currentChanged, this, [this](int index) {
        QRadioButton *radios[] = { ui->radioRadius, ui->radioSquare, ui->radioCustom };
        if (index >= 0 && index < 3 && !radios[index]->isChecked())
            radios[index]->setChecked(true);
    });
    ui->groupBoxPosition->setObjectName("groupBoxPosition");
    for (QLabel *l : std::initializer_list<QLabel *>{ui->labelRadiusUnit, ui->labelSquareUnit})
        l->setObjectName("conditionUnit");
    // numbers need little room; the rows keep their space for the units
    const int numw = fontMetrics().horizontalAdvance("-30000000") + 32;
    for (QWidget *w : std::initializer_list<QWidget *>{ui->lineRadius, ui->lineSquare,
            ui->lineEditX1, ui->lineEditZ1, ui->lineEditX2, ui->lineEditZ2})
        w->setMaximumWidth(numw);
    ui->spinBox->setMaximumWidth(fontMetrics().horizontalAdvance("99 (none allowed)") + 60);
    ui->spinBox->setMinimumWidth(fontMetrics().horizontalAdvance("99 (none allowed)") + 60);

    // the value this condition adds as a column to the search results
    labelValue = new QLabel(tr("Result column:"), ui->groupBoxPosition);
    comboValue = new StyledComboBox(ui->groupBoxPosition);
    comboValue->setObjectName("comboValue");
    const QString valueTip = tr("A column of the search results with a value of this condition "
        "for each seed, to sort them by (click the column header). Count: how many are in the "
        "area. Nearest: the distance in blocks from the position the area is measured from to "
        "the nearest one. Coverage: the share of the area in the included biomes (larger areas "
        "are estimated from a grid of 1024 points). Automatic: "
        "the count when the condition asks for two or more, else no column. The values are "
        "worked out for the matching seeds only and do not slow down the search for the "
        "others.");
    labelValue->setToolTip(valueTip);
    comboValue->setToolTip(valueTip);
    ui->gridLayout->addWidget(labelValue, 8, 0);
    ui->gridLayout->addWidget(comboValue, 8, 1, Qt::AlignLeft);
    connect(comboValue, QOverload<int>::of(&QComboBox::activated), this, [this](int) {
        valueChoice = comboValue->currentData().toInt();
    });

    // details below the area; without details the area takes the space
    detailsSpacer = new QSpacerItem(0, 0, QSizePolicy::Minimum, QSizePolicy::Expanding);
    ui->gridLayout_7->addItem(detailsSpacer, 5, 0, 1, 2);

    // how the biome check boxes work
    QLabel *biomeHint = new QLabel(tr("Click a biome once to require it "
        "(<img src=\":/icons/check_include.png\"/>), twice to exclude it "
        "(<img src=\":/icons/check_exclude.png\"/>)."), this);
    biomeHint->setObjectName("conditionHint");
    biomeHint->setWordWrap(true);
    ui->horizontalLayout_4->insertWidget(0, biomeHint, 1);
    ui->textEditLua->setTabStopDistance(QFontMetricsF(ui->textEditLua->font()).horizontalAdvance("    "));

    // prevent bold font of group box title getting inherited
    //QFont dfont = font();
    //dfont.setBold(false);
    //const QList<QWidget*> children = ui->groupBoxPosition->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly);
    //for (QWidget *w : children)
    //    w->setFont(dfont);

    int initindex = -1;
    others = parent->getConditions();
    for (const Condition& c : others)
    {
        if (initcond)
        {
            if (c.save == initcond->save)
                continue;
            if (c.save == initcond->relative)
                initindex = ui->comboRelative->count();
        }
        QString condstr = conditionTag(c) + "  " + conditionSentence(c, wi.mc, &others);
        ui->comboRelative->addItem(condstr, c.save);
        ui->comboRelative->setItemData(ui->comboRelative->count() - 1, condstr, Qt::ToolTipRole);
    }
    ui->comboRelative->setItemText(0, tr("World origin (0, 0)"));
    ui->comboRelative->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    ui->comboRelative->setMinimumContentsLength(24);
    if (initindex < 0)
    {
        if (initcond && initcond->relative > 0)
        {
            initindex = ui->comboRelative->count();
            QString condstr = tr("#%1 %2 missing: this condition no longer exists")
                .arg(initcond->relative)
                .arg(WARNING_CHAR);
            ui->comboRelative->addItem(condstr, initcond->relative);
        }
        else
        {
            initindex = 0;
        }
    }

    QIntValidator *intval = new QIntValidator(this);
    ui->lineEditX1->setValidator(intval);
    ui->lineEditZ1->setValidator(intval);
    ui->lineEditX2->setValidator(intval);
    ui->lineEditZ2->setValidator(intval);

    QIntValidator *uintval = new QIntValidator(0, 30e6, this);
    ui->lineSquare->setValidator(uintval);
    ui->lineRadius->setValidator(uintval);

    ui->lineSpiralStep->setValidator(new QIntValidator(1, 0xffff, this));

    ui->lineBiomeSize->setValidator(new QIntValidator(1, INT_MAX, this));
    ui->lineTolerance->setValidator(new QIntValidator(0, 255, this));

    // a new condition samples above the terrain of the world type
    initComboY(ui->comboY1, initcond ? initcond->y : surfaceLevel(wi.amplified));
    initComboY(ui->comboY2, initcond ? initcond->y : surfaceLevel(wi.amplified));

    QDoubleValidator *paraval = new QDoubleValidator(-1e6, 1e6, 4, this);
    ui->lineMin->setValidator(paraval);
    ui->lineMax->setValidator(paraval);

    ui->lineCoverage2->setValidator(new QDoubleValidator(0.0001, 100.0000, 4, this));
    ui->lineCoverage1->setValidator(new QDoubleValidator(0.0001, 100.0000, 4, this));
    ui->lineConfidence1->setValidator(new QDoubleValidator(0.0001, 99.9999, 4, this));
    ui->lineConfidence2->setValidator(new QDoubleValidator(0.0001, 99.9999, 4, this));

    ui->comboScale->addItem("1:1", QVariant::fromValue(1));
    ui->comboScale->addItem("1:4", QVariant::fromValue(4));
    ui->comboScale->addItem("1:16", QVariant::fromValue(16));
    ui->comboScale->addItem("1:64", QVariant::fromValue(64));
    ui->comboScale->addItem("1:256", QVariant::fromValue(256));

    for (int i = 0; i < 256; i++)
    {
        QString bname = getBiomeDisplay(wi.mc, i);
        if (bname.isEmpty())
            continue;
        QCheckBox *cb = new QCheckBox(bname);
        ui->gridLayoutBiomes->addWidget(cb, i % 128, i / 128);
        cb->setTristate(true);
        biomecboxes[i] = cb;
    }
    separator = new QFrame(this);
    separator->setFrameShape(QFrame::HLine);
    ui->gridLayoutBiomes->addWidget(separator, 128, 0, 1, 2);

    memset(tempsboxes, 0, sizeof(tempsboxes));

    addTempCat(Oceanic, tr("Oceanic"));
    addTempCat(Warm, tr("Warm"));
    addTempCat(Lush, tr("Lush"));
    addTempCat(Cold, tr("Cold"));
    addTempCat(Freezing, tr("Freezing"));
    addTempCat(Special+Warm, tr("Special Warm"));
    addTempCat(Special+Lush, tr("Special Lush"));
    addTempCat(Special+Cold, tr("Special Cold"));

    for (const StartPiece *sp = g_start_pieces; sp->stype >= 0; sp++)
    {
        VariantCheckBox *cb = new VariantCheckBox(sp);
        variantboxes.push_back(cb);
        if (sp->stype == Village)
            ui->gridVillagePieces->addWidget(cb, sp->row, sp->col);
        else if (sp->stype == Bastion)
            ui->gridBastionPieces->addWidget(cb, sp->row, sp->col);
        else if (sp->stype == Ruined_Portal)
            ui->gridPortalPieces->addWidget(cb, sp->row, sp->col);
    }
    connect(ui->checkStartPieces, SIGNAL(stateChanged(int)), this, SLOT(onCheckStartChanged(int)));
    connect(ui->checkStartBastion, SIGNAL(stateChanged(int)), this, SLOT(onCheckStartChanged(int)));
    connect(ui->checkStartPortal, SIGNAL(stateChanged(int)), this, SLOT(onCheckStartChanged(int)));

    QGridLayout *grids[] = { ui->gridVillagePieces, ui->gridBastionPieces, ui->gridPortalPieces };
    for (int i = 0; i < 3; i++)
    {
        QSpacerItem *spacer = new QSpacerItem(0, 0, QSizePolicy::Maximum, QSizePolicy::Expanding);
        grids[i]->addItem(spacer, grids[i]->rowCount(), 0);
    }

    QString tristyle =
        "QCheckBox::indicator:indeterminate          { image: url(:/icons/check_include.png); }\n"
        "QCheckBox::indicator:checked                { image: url(:/icons/check_exclude.png); }\n"
        "QCheckBox::indicator:indeterminate:disabled { image: url(:/icons/check_include_d.png); }\n"
        "QCheckBox::indicator:checked:disabled       { image: url(:/icons/check_exclude_d.png); }\n";
    ui->scrollBiomes->setStyleSheet(tristyle);
    ui->scrollNoise->setStyleSheet(tristyle);
    ui->checkAbandoned->setStyleSheet(tristyle);
    ui->checkEndShip->setStyleSheet(tristyle);
    ui->checkBasement->setStyleSheet(tristyle);

    memset(climaterange, 0, sizeof(climaterange));
    memset(climatecomplete, 0, sizeof(climatecomplete));
    const int *extremes = getBiomeParaExtremes(MC_NEWEST);
    const QString climate[] = {
        tr("Temperature"), tr("Humidity"), tr("Continentalness"),
        tr("Erosion"), tr("Depth"), tr("Weirdness"),
    };
    for (int i = 0; i < NP_MAX; i++)
    {
        if (i == NP_DEPTH)
        {
            LabeledRange *lr;
            if (wi.mc <= MC_1_17)
                lr = new LabeledRange(this, 0, 256);
            else
                lr = new LabeledRange(this, -64, 320);
            climaterange[0][i] = lr;
            ui->gridHeightRange->addWidget(lr);
            on_comboHeightRange_currentIndexChanged(0);
            continue;
        }
        ui->comboClimatePara->addItem(climate[i], QVariant::fromValue(i));
        QLabel *label = new QLabel(climate[i] + ":", this);
        int cmin = extremes[2*i + 0];
        int cmax = extremes[2*i + 1];
        LabeledRange *ok = new LabeledRange(this, cmin-1, cmax+1);
        LabeledRange *ex = new LabeledRange(this, cmin-1, cmax+1);
        ok->setLimitText(tr("-Inf"), tr("+Inf"));
        ex->setLimitText(tr("-Inf"), tr("+Inf"));
        ex->setHighlight(QColor::Invalid, QColor(Qt::red));
        connect(ok, &LabeledRange::onRangeChange, this, &ConditionDialog::onClimateLimitChanged);
        connect(ex, &LabeledRange::onRangeChange, this, &ConditionDialog::onClimateLimitChanged);
        climaterange[0][i] = ok;
        climaterange[1][i] = ex;

        QCheckBox *all = new QCheckBox(this);
        all->setFixedWidth(20);
        all->setToolTip(tr("Require full range instead of intersection"));
        connect(all, SIGNAL(stateChanged(int)), this, SLOT(onClimateLimitChanged()));
        climatecomplete[i] = all;

        int row = ui->gridNoiseAllowed->rowCount();
        ui->gridNoiseName->addWidget(label, row, 0, 1, 2);
        ui->gridNoiseRequired->addWidget(all, row, 0, 1, 1);
        ui->gridNoiseRequired->addWidget(ok, row, 1, 1, 2);
        ui->gridNoiseAllowed->addWidget(ex, row, 0, 1, 2);
    }

    std::vector<int> ids;
    for (int id = 0; id < 256; id++)
        ids.push_back(id);
    IdCmp cmp(IdCmp::SORT_LEX, wi.mc, DIM_UNDEF);
    std::sort(ids.begin(), ids.end(), cmp);

    for (int id : ids)
    {
        const int *lim = getBiomeParaLimits(wi.mc, id);
        if (!lim)
            continue;
        NoiseBiomeIndicator *cb = new NoiseBiomeIndicator(getBiomeDisplay(wi.mc, id), this);
        QString tip = "<table>";
        for (int j = 0; j < NP_MAX; j++)
        {
            if (j == NP_DEPTH)
                continue;
            const int *l = lim + 2 * j;
            tip += "<tr><td style='padding-right:12px'>" + climate[j] + "</td><td align=right>";
            tip += (l[0] == INT_MIN) ? tr("-Inf") : QString::number(l[0]);
            tip += "</td><td>&nbsp;-&nbsp;</td><td align=right>";
            tip += (l[1] == INT_MAX) ? tr("+Inf") : QString::number(l[1]);
            tip += "</td></tr>";
        }
        tip += "</table>";
        cb->setFocusPolicy(Qt::NoFocus);
        cb->setCheckState(Qt::Unchecked);
        cb->setToolTip(tip);
        cb->setTristate(true);
        int cols = 3;
        int n = noisebiomes.size();
        ui->gridNoiseBiomes->addWidget(cb, n/cols, n%cols);
        noisebiomes[id] = cb;
    }

    for (const auto& it : biomecboxes)
    {
        int id = it.first;
        QCheckBox *cb = it.second;
        QIcon icon = getBiomeIcon(id);
        cb->setIcon(icon);
        if (noisebiomes.count(id))
            noisebiomes[id]->setIcon(icon);
    }

    QMap<uint64_t, QString> scripts;
    getScripts(scripts);
    for (auto it = scripts.begin(); it != scripts.end(); ++it)
    {
        QFileInfo finfo(it.value());
        ui->comboLua->addItem(finfo.baseName(), QVariant::fromValue(it.key()));
    }
    ui->comboLua->model()->sort(0, Qt::AscendingOrder);

    // defaults
    ui->spinBox->setValue(1);
    ui->checkSkipRef->setChecked(false);
    // a usable area instead of a single block; types without a radius
    // fall back to the square (see updateMode)
    ui->radioRadius->setChecked(true);
    ui->lineRadius->setText("500");
    ui->lineSquare->setText("1000");
    ui->lineCoverage1->setText("50");
    ui->lineCoverage2->setText("50");
    ui->lineConfidence1->setText("95");
    ui->lineConfidence2->setText("95");
    ui->comboScale->setCurrentIndex(1);
    onCheckStartChanged(false);
    on_comboClimatePara_currentIndexChanged(0);

    if (initcond)
    {
        cond = *initcond;
        const FilterInfo &ft = g_filterinfo.list[cond.type];

        if (cond.hash && !scripts.contains(cond.hash))
            ui->comboLua->addItem(tr("[script not found]"), QVariant::fromValue(cond.hash));
        else
            ui->comboLua->setCurrentIndex(-1); // force index change
        ui->comboLua->setCurrentIndex(ui->comboLua->findData(QVariant::fromValue(cond.hash)));

        (void) ft;
        filterType = cond.type;
        updateChosen();
        ui->comboRelative->setCurrentIndex(initindex);
        on_comboRelative_activated(initindex);
        ui->textEditLua->document()->setModified(false);

        if (cond.step)
        {
            ui->lineSpiralStep->setText(QString::number(cond.step));
            ui->comboScale->setCurrentIndex(ui->comboScale->findData(QVariant::fromValue(cond.step)));
        }

        ui->comboMatchBiome->insertItem(0, getBiomeDisplay(wi.mc, cond.biomeId), QVariant::fromValue(cond.biomeId));
        ui->comboMatchBiome->setCurrentIndex(0);

        ui->comboClimatePara->setCurrentIndex(ui->comboClimatePara->findData(QVariant::fromValue(cond.para)));
        on_comboClimatePara_currentIndexChanged(cond.para);
        ui->comboOctaves->setCurrentIndex(cond.octave);
        ui->comboMinMax->setCurrentIndex((cond.minmax & Condition::E_LOCATE_MAX) ? 1 : 0);
        QString vmin, vmax;
        if (cond.minmax & Condition::E_TEST_LOWER) vmin = QString::number(cond.vmin);
        if (cond.minmax & Condition::E_TEST_UPPER) vmax = QString::number(cond.vmax);
        ui->lineMin->setText(vmin);
        ui->lineMax->setText(vmax);
        ui->checkInvertRange->setChecked(cond.flags & Condition::FLG_INVERT);

        valueChoice = cond.valueChoice();
        updateMode();

        ui->spinBox->setValue(cond.count);
        ui->checkSkipRef->setChecked(cond.skipref);
        ui->lineEditX1->setText(QString::number(cond.x1));
        ui->lineEditZ1->setText(QString::number(cond.z1));
        ui->lineEditX2->setText(QString::number(cond.x2));
        ui->lineEditZ2->setText(QString::number(cond.z2));

        ui->checkApprox->setChecked(cond.flags & Condition::FLG_APPROX);
        ui->checkMatchAny->setChecked(cond.flags & Condition::FLG_MATCH_ANY);
        ui->checkSamplePos->setChecked(cond.count == 1);
        ui->lineCoverage1->setText(QString::number(cond.converage ? cond.converage * 100 : 50));
        ui->lineCoverage2->setText(QString::number(cond.converage ? cond.converage * 100 : 50));
        ui->lineConfidence1->setText(QString::number(cond.confidence ? cond.confidence * 100 : 95));
        ui->lineConfidence2->setText(QString::number(cond.confidence ? cond.confidence * 100 : 95));

        if (cond.x1 == cond.z1 && cond.x1 == -cond.x2 && cond.x1 == -cond.z2)
        {
            ui->lineSquare->setText(QString::number(cond.x2 * 2));
            ui->radioSquare->setChecked(true);
        }
        else if (cond.x1 == cond.z1 && cond.x1+1 == -cond.x2 && cond.x1+1 == -cond.z2)
        {
            ui->lineSquare->setText(QString::number(cond.x2 * 2 + 1));
            ui->radioSquare->setChecked(true);
        }
        else
        {
            ui->radioCustom->setChecked(true);
        }

        if (cond.rmax > 0)
        {
            ui->lineRadius->setText(QString::number(cond.rmax - 1));
            ui->radioRadius->setChecked(true);
        }

        for (const auto& it : biomecboxes)
        {
            int id = it.first;
            if (id < 128)
            {
                bool c1 = cond.biomeToFind & (1ULL << id);
                bool c2 = cond.biomeToExcl & (1ULL << id);
                it.second->setCheckState(c2 ? Qt::Checked : c1 ? Qt::PartiallyChecked : Qt::Unchecked);
            }
            else
            {
                bool c1 = cond.biomeToFindM & (1ULL << (id-128));
                bool c2 = cond.biomeToExclM & (1ULL << (id-128));
                it.second->setCheckState(c2 ? Qt::Checked : c1 ? Qt::PartiallyChecked : Qt::Unchecked);
            }
        }
        for (int i = 0; i < 9; i++)
        {
            if (tempsboxes[i])
            {
                tempsboxes[i]->setValue(cond.temps[i]);
            }
        }

        ui->lineBiomeSize->setText(QString::number(cond.biomeSize ? cond.biomeSize : 1));
        ui->lineTolerance->setText(QString::number(cond.tol));

        auto totristate = [](uint16_t st, uint16_t msk) {
            return (st & msk) ? (st & Condition::VAR_NOT) ? Qt::Checked : Qt::PartiallyChecked : Qt::Unchecked;
        };
        ui->checkStartPieces->setChecked(cond.varflags & Condition::VAR_WITH_START);
        ui->checkDenseBB->setChecked(cond.varflags & Condition::VAR_DENSE_BB);
        ui->checkFortress3x1->setChecked(cond.varflags & Condition::VAR_FORTRESS_3X1);
        ui->checkAbandoned->setCheckState(totristate(cond.varflags, Condition::VAR_ABANODONED));
        ui->checkEndShip->setCheckState(totristate(cond.varflags, Condition::VAR_ENDSHIP));
        ui->checkBasement->setCheckState(totristate(cond.varflags, Condition::VAR_BASEMENT));
        for (VariantCheckBox *cb : std::as_const(variantboxes))
        {
            int idx = cb->sp - g_start_pieces;
            cb->setChecked(cond.varstart & (1ULL << idx));
        }

        int *lim = (int*) &cond.limok[0][0];
        if (lim[0] == 0 && !memcmp(lim, lim + 1, (6 * 4 - 1) * sizeof(int)))
        {   // limits are all zero -> assume uninitialzed
            for (int i = 0; i < 6; i++)
            {
                cond.limok[i][0] = cond.limex[i][0] = INT_MIN;
                cond.limok[i][1] = cond.limex[i][1] = INT_MAX;
            }
        }
        setClimateLimits(climaterange[0], cond.limok, true);
        setClimateLimits(climaterange[1], cond.limex, false);

        ui->comboHeightRange->setCurrentIndex(cond.flags & Condition::FLG_IN_RANGE ? 0 : 1);
    }

    on_lineSquare_editingFinished();

    onClimateLimitChanged();
    updateMode();

    // The summary follows every edit; the changes of one step are collected.
    summaryTimer = new QTimer(this);
    summaryTimer->setSingleShot(true);
    summaryTimer->setInterval(0);
    connect(summaryTimer, &QTimer::timeout, this, &ConditionDialog::updateSummary);
    const QList<QWidget *> inputs = ui->scrollMainContents->findChildren<QWidget *>();
    for (QWidget *w : inputs)
    {
        QTimer *t = summaryTimer;
        if (QLineEdit *e = qobject_cast<QLineEdit *>(w))
            connect(e, &QLineEdit::textChanged, t, qOverload<>(&QTimer::start));
        else if (qobject_cast<QCheckBox *>(w))
            connect(w, SIGNAL(stateChanged(int)), t, SLOT(start()));
        else if (QAbstractButton *b = qobject_cast<QAbstractButton *>(w))
            connect(b, &QAbstractButton::toggled, t, qOverload<>(&QTimer::start));
        else if (QComboBox *c = qobject_cast<QComboBox *>(w))
            connect(c, &QComboBox::currentIndexChanged, t, qOverload<>(&QTimer::start));
        else if (QSpinBox *sb = qobject_cast<QSpinBox *>(w))
            connect(sb, &QSpinBox::valueChanged, t, qOverload<>(&QTimer::start));
        else if (QTabBar *tb = qobject_cast<QTabBar *>(w))
            connect(tb, &QTabBar::currentChanged, t, qOverload<>(&QTimer::start));
        else if (LabeledRange *lr = qobject_cast<LabeledRange *>(w))
            connect(lr, &LabeledRange::onRangeChange, t, qOverload<>(&QTimer::start));
    }
    updateSummary();
    if (initcond)
    {
        hasBaseline = true;
        original = *initcond;
        baseline = currentCondition();
    }

    // a new condition starts with the type list, an edited one with its settings
    setPickerOpen(filterType == F_SELECT);

    // Cap the initial size to the available screen space. The scroll area
    // keeps the whole content reachable when it does not fit on screen.
    QSize target = sizeHint();
    if (ui->scrollMainContents && ui->scrollMainContents->layout())
    {   // a scroll area caps its own size hint - use the content width instead
        target.setWidth(qMax(target.width(),
                ui->scrollMainContents->layout()->minimumSize().width() + 64));
    }
    target = target.expandedTo(QSize(820, 720));
    QScreen *scr = QGuiApplication::screenAt(QCursor::pos());
    if (!scr)
        scr = QGuiApplication::primaryScreen();
    if (scr)
    {
        const QRect avail = scr->availableGeometry().adjusted(40, 40, -40, -40);
        target.setWidth(qMin(target.width(), avail.width()));
        target.setHeight(qMin(target.height(), avail.height()));
    }
    resize(target);
    sized = true;
    fitHeight();
}

bool ConditionDialog::detailsGrow() const
{
    QWidget *cur = ui->stackedWidget->currentWidget();
    const bool pieces = ui->checkStartPieces->isChecked();
    return cur == ui->pageBiomes || cur == ui->pageClimates || cur == ui->pageLua
        || (pieces && (cur == ui->pageVillage || cur == ui->pageBastion || cur == ui->pagePortal));
}

void ConditionDialog::fitHeight()
{
    if (!sized || !layout())
        return;
    // the type list and the long details lists keep the roomy height
    const int roomy = 720;
    int target = roomy;
    QLayout *content = ui->scrollMainContents ? ui->scrollMainContents->layout() : nullptr;
    if (!picker->isVisibleTo(this) && !detailsGrow() && content)
    {   // the dialog without its scroll area, plus what the scroll area holds
        layout()->invalidate();
        const int inner = content->sizeHint().height() + 2 * ui->scrollMain->frameWidth();
        target = layout()->sizeHint().height() - ui->scrollMain->sizeHint().height() + inner;
        target = qMin(target, roomy);
    }
    if (QScreen *scr = screen())
        target = qMin(target, scr->availableGeometry().height() - 80);
    if (target != height())
        resize(width(), target);
}

ConditionDialog::~ConditionDialog()
{
    if (item)
        delete item;
    delete ui;
}

void ConditionDialog::addTempCat(int temp, QString name)
{
    tempsboxes[temp] = new SpinExclude();
    QLabel *l = new QLabel(name);
    int c = temp / Special;
    int r = temp % Special;
    ui->gridLayoutTemps->addWidget(tempsboxes[temp], r, c * 2 + 0);
    ui->gridLayoutTemps->addWidget(l, r, c * 2 + 1);
    if (wi.mc > MC_1_6 && wi.mc <= MC_1_17)
    {
        uint64_t mL = 0, mM = 0;
        genPotential(&mL, &mM, L_SPECIAL_1024, wi.mc, 0, r + (temp >= Special ? 256 : 0));
        QString tip = ConditionDialog::tr("Generates any of:");
        for (int j = 0; j < 64; j++)
            if (mL & (1ULL << j))
                tip += QString("\n") + getBiomeDisplay(wi.mc, j);
        for (int j = 0; j < 64; j++)
            if (mM & (1ULL << j))
                tip += QString("\n") + getBiomeDisplay(wi.mc, 128+j);
        l->setToolTip(tip);
    }
}

void ConditionDialog::initComboY(QComboBox *cb, int y)
{
    if (!cb->lineEdit()->validator())
        cb->lineEdit()->setValidator(new QIntValidator(-64, 320, this));
    int i, n = cb->count();
    for (i = 0; i < n; i++)
        if (cb->itemText(i).section(' ', 0, 0).toInt() == y)
            break;
    if (i >= n)
        cb->addItem(QString::number(y));
    cb->setCurrentIndex(i);
}

void ConditionDialog::updateMode()
{
    int filterindex = filterType;
    const FilterInfo &ft = g_filterinfo.list[filterindex];

    ui->groupBoxPosition->setEnabled(filterindex != F_SELECT);

    // The three area shapes are alternatives: circle (radial distance),
    // centred square, or custom rectangle. Make sure a shape that the current
    // filter type supports is selected and gray out what is not in use.
    const bool hasRadius = ft.loc & FilterInfo::LOC_R;
    const bool hasPos = ft.loc & FilterInfo::LOC_1;
    const bool hasRect = ft.loc & FilterInfo::LOC_2;

    if ((ui->radioRadius->isChecked() && !hasRadius)
        || (ui->radioSquare->isChecked() && !hasRect)
        || (ui->radioCustom->isChecked() && !hasPos))
    {
        QSignalBlocker b1(ui->radioRadius);
        QSignalBlocker b2(ui->radioSquare);
        QSignalBlocker b3(ui->radioCustom);
        if (hasRect)
            ui->radioSquare->setChecked(true);
        else if (hasRadius)
            ui->radioRadius->setChecked(true);
        else if (hasPos)
            ui->radioCustom->setChecked(true);
        // for types without any area support, keep the selection as a default
    }

    ui->radioRadius->setEnabled(hasRadius);
    ui->radioSquare->setEnabled(hasRect);
    ui->radioCustom->setEnabled(hasPos);

    const bool useRadius = hasRadius && ui->radioRadius->isChecked();
    const bool useSquare = hasRect && ui->radioSquare->isChecked();
    const bool useCustom = hasPos && ui->radioCustom->isChecked();

    ui->lineRadius->setEnabled(useRadius);
    ui->lineSquare->setEnabled(useSquare);

    ui->labelX1->setEnabled(useCustom);
    ui->lineEditX1->setEnabled(useCustom);
    ui->labelZ1->setEnabled(useCustom);
    ui->lineEditZ1->setEnabled(useCustom);
    ui->labelX2->setEnabled(useCustom && hasRect);
    ui->lineEditX2->setEnabled(useCustom && hasRect);
    ui->labelZ2->setEnabled(useCustom && hasRect);
    ui->lineEditZ2->setEnabled(useCustom && hasRect);

    ui->buttonFromVisible->setEnabled(mapview && hasRect && ui->comboRelative->currentIndex() == 0);
    ui->buttonFromVisible->setToolTip(ui->comboRelative->currentIndex() == 0
        ? tr("Fill in the area that the map currently shows")
        : tr("Only for areas measured from the world origin"));

    bool cnt = ft.branch == FilterInfo::BR_CLUST;

    ui->labelSpinBox->setEnabled(cnt);
    ui->spinBox->setEnabled(cnt);
    ui->checkSkipRef->setEnabled(cnt);

    ui->labelY->setEnabled(ft.hasy);
    ui->comboY1->setEnabled(ft.hasy);
    ui->comboY2->setEnabled(ft.hasy);

    // Only the fields that apply are shown: the shapes the type supports,
    // the fields of the chosen shape, and a count where the type has one.
    const int nshapes = hasRadius + hasRect + hasPos;
    {
        const QSignalBlocker blocker(shapeBar);
        shapeBar->setTabVisible(0, hasRadius);
        shapeBar->setTabVisible(1, hasRect);
        shapeBar->setTabVisible(2, hasPos);
        shapeBar->setTabText(2, hasRect ? tr("Custom area") : tr("Position"));
        shapeBar->setCurrentIndex(useRadius ? 0 : useSquare ? 1 : 2);
    }
    const bool shapeRow = nshapes > 1;
    ui->labelShape->setVisible(shapeRow || ft.loc != FilterInfo::LOC_NIL);
    ui->rowShape->setVisible(ft.loc != FilterInfo::LOC_NIL);
    shapeBar->setVisible(shapeRow);
    ui->labelRadius->setVisible(useRadius);
    ui->rowRadius->setVisible(useRadius);
    ui->labelSquare->setVisible(useSquare);
    ui->rowSquare->setVisible(useSquare);
    ui->labelCorner1->setVisible(useCustom);
    ui->rowCorner1->setVisible(useCustom);
    ui->labelCorner1->setText(hasRect ? tr("From corner:") : tr("Position:"));
    ui->labelCorner2->setVisible(useCustom && hasRect);
    ui->rowCorner2->setVisible(useCustom && hasRect);
    ui->labelSpinBox->setVisible(cnt);
    ui->rowCount->setVisible(cnt);
    // ignoring the reference only matters for another condition's position
    ui->checkSkipRef->setVisible(cnt && (ui->comboRelative->currentIndex() > 0
        || ui->checkSkipRef->isChecked()));
    ui->labelY->setVisible(ft.hasy);
    ui->comboY1->setVisible(ft.hasy);
    updateValueChoices();

    if (filterindex == F_TEMPS)
    {
        ui->stackedWidget->setCurrentWidget(ui->pageTemps);
    }
    else if (filterindex == F_CLIMATE_NOISE)
    {
        ui->stackedWidget->setCurrentWidget(ui->pageClimates);
    }
    else if (filterindex == F_CLIMATE_MINMAX)
    {
        ui->stackedWidget->setCurrentWidget(ui->pageNoise);
        ui->stackedNoise->setCurrentWidget(ui->pageNoiseMinMax);
        ui->groupBoxNoise->setTitle(QApplication::translate("Filter", "Locate climate minimum/maximum"));
    }
    else if (filterindex == F_NOISE_SAMPLE)
    {
        ui->stackedWidget->setCurrentWidget(ui->pageNoise);
        ui->stackedNoise->setCurrentWidget(ui->pageNoiseSample);
        ui->groupBoxNoise->setTitle(QApplication::translate("Filter", "Climate noise samples"));
    }
    else if (filterindex == F_BIOME_CENTER || filterindex == F_BIOME_CENTER_256)
    {
        ui->stackedWidget->setCurrentWidget(ui->pageBiomeCenter);
    }
    else if (ft.cat == CAT_BIOMES)
    {
        ui->stackedWidget->setCurrentWidget(ui->pageBiomes);
        ui->checkApprox->setEnabled(wi.mc <= MC_1_17 || ft.grid == 4);
        ui->checkMatchAny->setEnabled(true);
        if (filterindex == F_BIOME_SAMPLE)
            ui->stackedBiome->setCurrentWidget(ui->pageBiomeOptSample);
        else
            ui->stackedBiome->setCurrentWidget(ui->pageBiomeOpt);
    }
    else if (filterindex == F_VILLAGE)
    {
        ui->stackedWidget->setCurrentWidget(ui->pageVillage);
        ui->checkStartPieces->setEnabled(wi.mc >= MC_1_14);
        ui->checkAbandoned->setEnabled(filterindex == F_VILLAGE && wi.mc >= MC_1_10);
    }
    else if (filterindex == F_FORTRESS)
    {
        ui->stackedWidget->setCurrentWidget(ui->pageFortress);
        ui->checkDenseBB->setEnabled(true);
        ui->checkFortress3x1->setEnabled(true);
    }
    else if (filterindex == F_BASTION)
    {
        ui->stackedWidget->setCurrentWidget(ui->pageBastion);
        ui->checkStartBastion->setEnabled(wi.mc >= MC_1_16_1);
    }
    else if (filterindex == F_PORTAL || filterindex == F_PORTALN)
    {
        ui->stackedWidget->setCurrentWidget(ui->pagePortal);
        ui->checkStartPortal->setEnabled(wi.mc >= MC_1_16_1);
    }
    else if (filterindex == F_ENDCITY || filterindex == F_ENDCITYSHIP)
    {
        // The two filter entries already define the variant, so there is no
        // additional include/exclude choice that could mix their results.
        ui->stackedWidget->setCurrentWidget(ui->pageNone);
    }
    else if (filterindex == F_IGLOO)
    {
        ui->stackedWidget->setCurrentWidget(ui->pageIgloo);
        ui->checkEndShip->setEnabled(wi.mc >= MC_1_9);
    }
    else if (filterindex == F_HEIGHT)
    {
        ui->stackedWidget->setCurrentWidget(ui->pageHeight);
    }
    else if (filterindex == F_LUA)
    {
        ui->stackedWidget->setCurrentWidget(ui->pageLua);
    }
    else if (filterindex == F_SPIRAL)
    {
        ui->stackedWidget->setCurrentWidget(ui->pageSpiral);
    }
    else
    {
        ui->stackedWidget->setCurrentWidget(ui->pageNone);
    }
    updateDetailsSpace();

    updateBiomeSelection();

    ui->groupBoxPosition->setTitle(tr("Where"));
    ui->buttonBox->button(QDialogButtonBox::Ok)->setEnabled(filterindex != F_SELECT);
    typeInfoButton->setEnabled(filterindex != F_SELECT);
    if (summaryTimer)
        summaryTimer->start();
}

// Only the current details page counts for the size, and only long lists
// (biomes, climates, scripts, start pieces) take up the free height; short
// details stay compact below the area.
void ConditionDialog::updateDetailsSpace()
{
    QWidget *cur = ui->stackedWidget->currentWidget();
    for (int i = 0; i < ui->stackedWidget->count(); i++)
    {
        QWidget *page = ui->stackedWidget->widget(i);
        if (page == cur)
            page->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
        else
            page->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    }
    const bool grow = detailsGrow();
    ui->stackedWidget->setVisible(cur != ui->pageNone);
    detailsSpacer->changeSize(0, 0, QSizePolicy::Minimum,
        grow ? QSizePolicy::Fixed : QSizePolicy::Expanding);
    ui->gridLayout_7->setRowStretch(4, grow ? 1 : 0);
    ui->gridLayout_7->setRowStretch(5, grow ? 0 : 1);
    ui->stackedWidget->updateGeometry();
    ui->gridLayout_7->invalidate();
    fitHeight();
}

void ConditionDialog::updateChosen()
{
    const int type = filterType;
    if (type <= 0 || type >= FILTER_MAX)
        return;
    const QString icon = filterIconName(type);
    if (icon.isEmpty())
        chosenIcon->setPixmap(QPixmap());
    else if (hasGlyph(icon))
        chosenIcon->setPixmap(glyphPixmap(icon, palette().color(QPalette::Text), 32,
                                          devicePixelRatioF()));
    else
        chosenIcon->setPixmap(getPix(icon, 32));
    chosenName->setText(filterDisplayName(type));
    QString brief = filterBrief(type);
    chosenBrief->setText(brief);
    chosenBrief->setVisible(!brief.isEmpty());
    // a type of another Minecraft version still opens, with a note
    const bool available = filterAvailable(type, wi.mc);
    chosenWarning->setText(QString(WARNING_CHAR) + " " +
        tr("Not available in Minecraft %1 (only %2). This condition will not match.")
            .arg(mc2str(wi.mc), filterVersionNote(type)));
    chosenWarning->setVisible(!available);
}

void ConditionDialog::setType(int type)
{
    if (type <= 0 || type >= FILTER_MAX)
        return;
    if (type != filterType)
    {
        filterType = type;
        updateChosen();
        updateMode();
    }
    setPickerOpen(false);
}

void ConditionDialog::setPickerOpen(bool open)
{
    const bool chosen = filterType > 0;
    if (!chosen)
        open = true;
    picker->setVisible(open);
    labelHint->setVisible(open && !chosen);
    frameChosen->setVisible(!open);
    ui->scrollMain->setVisible(!open);
    ui->labelSummary->setVisible(!open);
    ui->gridLayout_3->setRowStretch(0, open ? 1 : 0);
    ui->gridLayout_3->setRowStretch(1, open ? 0 : 1);
    if (open)
    {
        picker->setCurrentType(filterType);
        picker->setSearchText(QString());
        picker->focusSearch();
    }
    fitHeight();
}

void ConditionDialog::updateValueChoices()
{
    if (!comboValue)
        return;
    // what the type can give at all (a count of one or more, included biomes)
    Condition probe;
    memset(&probe, 0, sizeof(probe));
    probe.type = filterType;
    probe.count = 2;
    probe.biomeToFind = 1;
    const int kinds = conditionValueKinds(probe);
    const QSignalBlocker blocker(comboValue);
    comboValue->clear();
    comboValue->addItem(tr("Automatic"), VALUE_AUTO);
    comboValue->addItem(tr("None"), VALUE_NONE);
    if (kinds & (1 << VALUE_COUNT))
        comboValue->addItem(tr("Count"), VALUE_COUNT);
    if (kinds & (1 << VALUE_DISTANCE))
        comboValue->addItem(tr("Nearest (distance)"), VALUE_DISTANCE);
    if (kinds & (1 << VALUE_COVERAGE))
        comboValue->addItem(tr("Coverage (%)"), VALUE_COVERAGE);
    int i = comboValue->findData(valueChoice);
    comboValue->setCurrentIndex(i >= 0 ? i : 0);
    labelValue->setVisible(kinds != 0);
    comboValue->setVisible(kinds != 0);
}

Condition ConditionDialog::currentCondition()
{
    Condition c = cond;
    c.version = Condition::VER_CURRENT;
    c.type = filterType;
    c.relative = ui->comboRelative->currentData().toInt();
    c.count = ui->spinBox->value();
    c.skipref = ui->checkSkipRef->isChecked();

    const FilterInfo &ft = g_filterinfo.list[c.type];

    // The enabled/disabled state is managed by the conditions list.
    c.hash = ui->comboLua->currentData().toULongLong();

    if (ui->radioSquare->isEnabled() && ui->radioSquare->isChecked())
    {
        int d = ui->lineSquare->text().toInt();
        c.x1 = (-d) >> 1;
        c.z1 = (-d) >> 1;
        c.x2 = (d) >> 1;
        c.z2 = (d) >> 1;
    }
    else
    {
        c.x1 = ui->lineEditX1->text().toInt();
        c.z1 = ui->lineEditZ1->text().toInt();
        c.x2 = ui->lineEditX2->text().toInt();
        c.z2 = ui->lineEditZ2->text().toInt();
    }

    if (ft.loc & FilterInfo::LOC_2)
    {
        if (c.x1 > c.x2) std::swap(c.x1, c.x2);
        if (c.z1 > c.z2) std::swap(c.z1, c.z2);
    }

    if (ui->radioRadius->isEnabled() && ui->radioRadius->isChecked())
        c.rmax = ui->lineRadius->text().toInt() + 1;
    else
        c.rmax = 0;

    c.y = ui->comboY1->currentText().section(' ', 0, 0).toInt();

    c.flags = 0;
    if (ui->checkApprox->isChecked())
        c.flags |= Condition::FLG_APPROX;
    if (ui->checkMatchAny->isChecked())
        c.flags |= Condition::FLG_MATCH_ANY;
    if (ui->comboHeightRange->currentIndex() == 0)
        c.flags |= Condition::FLG_IN_RANGE;
    if (ui->checkInvertRange->isChecked())
        c.flags |= Condition::FLG_INVERT;

    if (ui->stackedWidget->currentWidget() == ui->pageBiomes)
    {
        c.biomeToFind = c.biomeToFindM = 0;
        c.biomeToExcl = c.biomeToExclM = 0;

        for (const auto& it : biomecboxes)
        {
            int id = it.first;
            QCheckBox *cb = it.second;
            if (cb && cb->isEnabled())
            {
                if (cb->checkState() == Qt::PartiallyChecked)
                {
                    if (id < 128) c.biomeToFind |= (1ULL << id);
                    else c.biomeToFindM |= (1ULL << (id-128));
                }
                if (cb->checkState() == Qt::Checked)
                {
                    if (id < 128) c.biomeToExcl |= (1ULL << id);
                    else c.biomeToExclM |= (1ULL << (id-128));
                }
            }
        }
        c.count = ui->checkSamplePos->isChecked() ? 1 : 0;
        c.converage = ui->lineCoverage1->text().toFloat() / 100.0;
        c.confidence = ui->lineConfidence1->text().toFloat() / 100.0;
        c.step = 0;
        if (c.type == F_BIOME || c.type == F_BIOME_NETHER || c.type == F_BIOME_END)
            c.step = ui->comboScale->currentData().toInt();
        if (c.type == F_BIOME_END && c.step > 64)
            c.step = 64;
    }
    if (ui->stackedWidget->currentWidget() == ui->pageBiomeCenter)
    {
        c.biomeId = ui->comboMatchBiome->currentData().toInt();
        c.y = ui->comboY2->currentText().section(' ', 0, 0).toInt();
        c.biomeSize = ui->lineBiomeSize->text().toInt();
        c.tol = ui->lineTolerance->text().toInt();
    }
    if (ui->stackedWidget->currentWidget() == ui->pageNoise)
    {
        c.para = ui->comboClimatePara->currentData().toInt();
        c.octave = ui->comboOctaves->currentIndex();
        c.minmax = ui->comboMinMax->currentIndex() == 0 ? Condition::E_LOCATE_MIN : Condition::E_LOCATE_MAX;
        bool ok1, ok2;
        c.vmin = ui->lineMin->text().toFloat(&ok1);
        if (ok1) c.minmax |= Condition::E_TEST_LOWER;
        c.vmax = ui->lineMax->text().toFloat(&ok2);
        if (ok2) c.minmax |= Condition::E_TEST_UPPER;
        if (ok1 && ok2 && c.vmin > c.vmax)
            std::swap(c.vmin, c.vmax);
        c.count = ui->checkSamplePos2->isChecked() ? 1 : 0;
        c.converage = ui->lineCoverage2->text().toFloat() / 100.0;
        c.confidence = ui->lineConfidence2->text().toFloat() / 100.0;
    }
    if (ui->stackedWidget->currentWidget() == ui->pageTemps)
    {
        c.count = 0;
        for (int i = 0; i < 9; i++)
        {
            if (!tempsboxes[i])
                continue;
            int cnt = tempsboxes[i]->value();
            c.temps[i] = cnt;
            if (cnt > 0)
                c.count += cnt;
        }
    }
    if (ui->stackedWidget->currentWidget() == ui->pageSpiral)
    {
        c.step = ui->lineSpiralStep->text().toUShort();
    }

    c.varflags = c.varstart = 0;
    if (ui->checkStartPieces->isChecked())
        c.varflags |= Condition::VAR_WITH_START;
    if (ui->checkDenseBB->isChecked())
        c.varflags |= Condition::VAR_DENSE_BB;
    if (ui->checkFortress3x1->isChecked())
        c.varflags |= Condition::VAR_FORTRESS_3X1;
    c.varflags |= tristateFlags(ui->checkAbandoned, Condition::VAR_ABANODONED);
    c.varflags |= tristateFlags(ui->checkEndShip, Condition::VAR_ENDSHIP);
    c.varflags |= tristateFlags(ui->checkBasement, Condition::VAR_BASEMENT);

    for (VariantCheckBox *cb : std::as_const(variantboxes))
    {
        if (!cb->isChecked())
            continue;
        c.varstart |= 1ULL << (cb->sp - g_start_pieces);
    }

    getClimateLimits(c.limok, c.limex);
    c.setValueChoice(comboValue && !comboValue->isHidden() ? comboValue->currentData().toInt()
        : valueChoice);

    // a label from the quick filter row names the original choice
    if (c.type != cond.type || c.biomeToFind != cond.biomeToFind ||
            c.biomeToFindM != cond.biomeToFindM)
        memset(c.text, 0, sizeof(c.text));
    return c;
}

void ConditionDialog::updateSummary()
{
    if (filterType <= 0)
    {
        ui->labelSummary->clear();
        return;
    }
    const Condition c = currentCondition();
    ui->labelSummary->setText(conditionSentence(c, wi.mc, &others));
}

QString ConditionDialog::typeInfoText(int filterIndex) const
{
    if (filterIndex <= 0 || filterIndex >= FILTER_MAX)
        return QString();
    const FilterInfo &ft = g_filterinfo.list[filterIndex];

    QString text = QApplication::translate("Filter", ft.description);
    if (text.isEmpty())
        text = filterBrief(filterIndex);
    if (text.isEmpty() && ft.cat == CAT_STRUCT)
        text = tr("Passes when at least the given number of these structures generate "
                  "inside the area. With 0 instances, it excludes them instead.");
    else if (text.isEmpty())
        text = tr("No description available.");
    if (!text.startsWith('<'))
        text = "<p>" + text + "</p>";

    if (ft.mcmin > MC_B1_7 || ft.mcmax < MC_NEWEST)
    {
        QString versions;
        if (ft.mcmax >= MC_NEWEST)
            versions = tr("Available in Minecraft %1 and later.").arg(mc2str(ft.mcmin));
        else if (ft.mcmin <= MC_B1_7)
            versions = tr("Available in Minecraft up to %1.").arg(mc2str(ft.mcmax));
        else
            versions = tr("Available in Minecraft %1 to %2.").arg(mc2str(ft.mcmin), mc2str(ft.mcmax));
        text += "<p><b>" + versions + "</b></p>";
    }
    // the former name, so that older guides can still be followed
    const QString technical = QApplication::translate("Filter", ft.name);
    if (technical != filterDisplayName(filterIndex))
        text += "<p style='color:" + palette().color(QPalette::PlaceholderText).name() + "'>"
            + tr("Technical name: %1").arg(technical) + "</p>";

    if (wi.mc < ft.mcmin || wi.mc > ft.mcmax)
    {
        text += "<p><font color=\"#e06000\"><b>" + QString(WARNING_CHAR) + " "
                + tr("Not available in the current version (Minecraft %1).").arg(mc2str(wi.mc))
                + "</b></font></p>";
    }
    return text;
}

static QString layerText(int layerId)
{
    switch (layerId)
    {
    case L_VORONOI_1:       return QApplication::translate("Layer", "1:1 Voronoi");
    case L_RIVER_MIX_4:     return QApplication::translate("Layer", "1:4 River Mix");
    case L_OCEAN_MIX_4:     return QApplication::translate("Layer", "1:4 Ocean Mix");
    case L_ZOOM_4:          return QApplication::translate("Layer", "1:4 Zoom");
    case L_SWAMP_RIVER_16:  return QApplication::translate("Layer", "1:16 Swamp River");
    case L_SHORE_16:        return QApplication::translate("Layer", "1:16 Shore");
    case L_HILLS_64:        return QApplication::translate("Layer", "1:64 Hills");
    case L_SUNFLOWER_64:    return QApplication::translate("Layer", "1:64 Sunflower");
    case L_BIOME_256:       return QApplication::translate("Layer", "1:256 Biome");
    case L_BAMBOO_256:      return QApplication::translate("Layer", "1:256 Bamboo");
    }
    return "";
}

void ConditionDialog::updateBiomeSelection()
{
    int filter = filterType;
    int scale = ui->comboScale->currentData().toInt();
    const FilterInfo &ft = g_filterinfo.list[filter];

    // clear tool tips
    for (const auto& it : biomecboxes)
        it.second->setToolTip("");

    ui->labelBiomeScale->setText(tr("Check biomes:"));
    ui->labelBiomeScale->setToolTip(tr("How densely the area is checked. Coarser checks are faster "
        "but can miss small biomes."));
    ui->comboScale->setEnabled(false);
    for (int i = 0, n = ui->comboScale->count(); i < n; i++)
    {
        const int step = 1 << (i*2);
        ui->comboScale->setItemText(i, step == 1 ? tr("every block (1:1)")
            : tr("every %1 blocks (1:%1)").arg(step));
        ui->comboScale->setItemData(i, QVariant(), Qt::UserRole-1);
    }
    // ui->comboScale->setItemData(0, false, Qt::UserRole-1); // disable voronoi

    std::vector<int> available;

    if (filter == F_BIOME_NETHER || filter == F_BIOME_END)
    {
        ui->comboScale->setEnabled(true);
        if (filter == F_BIOME_END)
        {   // disable 1:256 end biomes
            int idx256 = ui->comboScale->findData(QVariant::fromValue(256));
            ui->comboScale->setItemText(idx256, ui->comboScale->itemText(idx256) + " " + WARNING_CHAR);
            ui->comboScale->setItemData(idx256, false, Qt::UserRole-1);
        }
        for (int i = 0; i < 256; i++)
            if (getDimension(i) == ft.dim)
                available.push_back(i);
    }
    else if (filter == F_BIOME_256_OTEMP)
    {
        available.push_back(warm_ocean);
        available.push_back(lukewarm_ocean);
        available.push_back(ocean);
        available.push_back(cold_ocean);
        available.push_back(frozen_ocean);
    }
    else if (ft.cat == CAT_BIOMES && wi.mc > MC_B1_7 && wi.mc <= MC_1_17)
    {
        int layerId = L_RIVER_MIX_4;
        if (filter != F_BIOME_4_RIVER)
        {
            ui->labelBiomeScale->setText(tr("Generation layer:"));
            ui->comboScale->setEnabled(true);
            Generator tmp;
            setupGenerator(&tmp, wi.mc, 0);
            for (int i = 0, n = ui->comboScale->count(); i < n; i++)
            {
                int s = 1 << 2*i;
                if (const Layer *l = getLayerForScale(&tmp, s))
                {
                    QString txt = layerText(l - tmp.ls.layers);
                    if (!txt.isEmpty())
                        ui->comboScale->setItemText(i, txt);
                    if (scale == s)
                        layerId = l - tmp.ls.layers;
                }
            }
        }

        for (const auto& it : biomecboxes)
        {
            QCheckBox *cb = it.second;
            uint64_t mL = 0, mM = 0;
            uint32_t flags = 0;
            genPotential(&mL, &mM, layerId, wi.mc, flags, it.first);

            if (mL || mM)
            {
                available.push_back(it.first);
                if (layerId != L_VORONOI_1)
                {
                    QString tip = tr("Generates any of:");
                    for (int j = 0; j < 64; j++)
                    {
                        if (mL & (1ULL << j))
                            tip += QString("\n") + getBiomeDisplay(wi.mc, j);
                    }
                    for (int j = 0; j < 64; j++)
                    {
                        if (mM & (1ULL << j))
                            tip += QString("\n") + getBiomeDisplay(wi.mc, j+128);
                    }
                    cb->setToolTip(tip);
                }
                else
                {
                    cb->setToolTip(cb->text());
                }
            }
        }
    }
    else if (ft.cat == CAT_BIOMES && ft.dim == DIM_OVERWORLD)
    {
        ui->comboScale->setEnabled(true);
        for (const auto& it : biomecboxes)
        {
            if (isOverworld(wi.mc, it.first))
                available.push_back(it.first);
        }
    }

    IdCmp cmp = {IdCmp::SORT_LEX, wi.mc, DIM_UNDEF};
    std::sort(available.begin(), available.end(), cmp);

    if (ui->stackedWidget->currentWidget() == ui->pageBiomes)
    {
        // separate available biomes
        QLayoutItem *sep = ui->gridLayoutBiomes->takeAt(ui->gridLayoutBiomes->indexOf(separator));
        std::vector<int> unavailable;
        std::map<int, QLayoutItem*> items;
        for (const auto& it : biomecboxes)
        {
            int id = it.first;
            QCheckBox *cb = it.second;
            int idx = ui->gridLayoutBiomes->indexOf(cb);
            items[id] = ui->gridLayoutBiomes->takeAt(idx);
            if (std::find(available.begin(), available.end(), id) == available.end())
                unavailable.push_back(id);
        }
        std::sort(unavailable.begin(), unavailable.end(), cmp);

        int row = 0;
        for (int i = 0, len = available.size(), mod = (len+1)/2; i < len; i++)
        {
            int id = available[i];
            biomecboxes[id]->setEnabled(true);
            QLayoutItem *item = items[id];
            ui->gridLayoutBiomes->addItem(item, row+i%mod, i/mod);
        }
        row = (available.size() + 1) / 2;
        ui->gridLayoutBiomes->addItem(sep, row, 0, 1, 2);
        row++;
        for (int i = 0, len = unavailable.size(), mod = (len+1)/2; i < len; i++)
        {
            int id = unavailable[i];
            biomecboxes[id]->setEnabled(false);
            QLayoutItem *item = items[id];
            ui->gridLayoutBiomes->addItem(item, row+i%mod, i/mod);
        }
    }

    if (ui->stackedWidget->currentWidget() == ui->pageBiomeCenter)
    {
        QStringList allowed_matches;
        QVariant curid = ui->comboMatchBiome->currentData();
        ui->comboMatchBiome->clear();

        for (int id: available)
        {
            QString s = getBiomeDisplay(wi.mc, id);
            ui->comboMatchBiome->addItem(getBiomeIcon(id), s, QVariant::fromValue(id));
            allowed_matches.append(s);
        }
        if (curid.isValid())
        {
            int idx = ui->comboMatchBiome->findData(curid);
            if (idx >= 0)
            {
                ui->comboMatchBiome->setCurrentIndex(idx);
            }
            else
            {
                QString s = QString("%1 %2").arg(WARNING_CHAR).arg(getBiomeDisplay(wi.mc, curid.toInt()));
                ui->comboMatchBiome->insertItem(0, getBiomeIcon(curid.toInt(), true), s, curid);
                ui->comboMatchBiome->setCurrentIndex(0);
                allowed_matches.append(s);
            }
        }

        QRegularExpressionValidator *reval = new QRegularExpressionValidator(
            QRegularExpression("(" + allowed_matches.join("|") + ")"), this
        );
        ui->comboMatchBiome->lineEdit()->setValidator(reval);

        on_lineBiomeSize_textChanged("");
    }
}

bool ConditionDialog::warnIfBad(Condition cond)
{
    const FilterInfo &ft = g_filterinfo.list[cond.type];
    // bounds are inclusive; a single point is a deliberate sample, not an area
    const bool point = cond.x1 == cond.x2 && cond.z1 == cond.z2;
    if ((ft.loc & FilterInfo::LOC_2) && cond.rmax <= 0 && !point &&
        ((int64_t)cond.x2 - cond.x1 + 1 < 16 || (int64_t)cond.z2 - cond.z1 + 1 < 16))
    {
        int button = warn(this, tr("Very Small Area"),
            tr("The area is less than 16 blocks wide, so this condition will "
               "almost never be met."),
            tr("Continue anyway?"), QMessageBox::Ok | QMessageBox::Cancel);
        if (button == QMessageBox::Cancel)
            return false;
    }
    if ((cond.varflags & Condition::VAR_WITH_START) && (cond.varstart == 0))
    {
        if (ui->checkStartPieces->isEnabled())
        {
            QString text = tr("No allowed start pieces specified. Condition can never be true.");
            warn(this, tr("Missing Start Piece"), text);
            return false;
        }
    }
    if (cond.type == F_CLIMATE_NOISE)
    {
        for (int i = 0; i < 6; i++)
        {
            if (cond.limok[i][0] == INT_MAX || cond.limok[i][1] == INT_MIN)
            {
                QString text = tr(
                    "The condition contains a climate range which is unbounded "
                    "with the full range required, which can never be satisfied."
                    );
                warn(this, tr("Bad Climate Range"), text);
                return false;
            }
        }
    }
    else if (cond.type == F_BIOME_CENTER || cond.type == F_BIOME_CENTER_256)
    {
        int s = cond.type == F_BIOME_CENTER ? 2 : 8;
        int w = (cond.x2 >> s) - (cond.x1 >> s) + 1;
        int h = (cond.z2 >> s) - (cond.z1 >> s) + 1;
        if ((unsigned int)(w * h) < cond.count * cond.biomeSize)
        {
            QString text = tr(
                "The biome locator checks for %n instance(s), each of size %1, "
                "which cannot be satisfied by an area of size\n"
                "%2%3%4 = %5 < %6 @ scale 1:%7.", "", cond.count)
                    .arg(cond.biomeSize)
                    .arg(w).arg(QChar(0xD7)).arg(h).arg(w*h)
                    .arg(cond.count * cond.biomeSize).arg(1<<s);
            warn(this, tr("Area Insufficient"), text);
            return false;
        }
    }
    else if (ft.cat == CAT_BIOMES)
    {
        if (wi.mc >= MC_1_18)
        {
            uint64_t m = cond.biomeToFindM;
            uint64_t underground =
                    (1ULL << (dripstone_caves-128)) |
                    (1ULL << (lush_caves-128)) |
                    (1ULL << (deep_dark-128)) |
                    (1ULL << (sulfur_caves-128)) |
                    (1ULL << (ice_caves-128));
            if ((m & underground) && cond.y > 246)
            {
                int button = warn(this, tr("Bad Surface Height"),
                    tr("Cave biomes do not generate above Y = 246.\nThe sampling height should be lowered."),
                    tr("Continue anyway?"), QMessageBox::Ok | QMessageBox::Cancel);
                return button != QMessageBox::Cancel;
            }
        }
        if (cond.type == F_BIOME_SAMPLE)
        {
            if (cond.biomeToFind == 0 && cond.biomeToFindM == 0)
            {
                QString text = tr(
                    "The set of allowed biomes is empty, which can never be satisfied. "
                    "Please include some biomes for the required proportion.");
                warn(this, tr("No Allowed Biomes"), text);
                return false;
            }
        }
    }
    else if (ft.cat == CAT_QUAD)
    {
        if (!cond.relative)
        {
            enum { AFTRAD = 50, AFKMIN = 420, AFKMAX = 488 }; // all quad-structures have a region offset between these values
            bool ok = true;
            if (cond.rmax > 0)
                ok = cond.rmax > AFTRAD;
            else if (cond.x2 - cond.x1 < 512 - (AFKMAX - AFKMIN))
                ok &= (cond.x1 & 511) < AFKMAX && (cond.x1 & 511) > AFKMIN - (cond.x2 - cond.x1);
            else if (cond.z2 - cond.z1 < 512 - (AFKMAX - AFKMIN))
                ok &= (cond.z1 & 511) < AFKMAX && (cond.z1 & 511) > AFKMIN - (cond.z2 - cond.z1);
            if (!ok)
            {
                int button = warn(this, tr("Bad Area for Quad-Structure"),
                    tr("The selected area does not contain a range where a quad-structure can generate."),
                    tr("Continue anyway?"), QMessageBox::Ok | QMessageBox::Cancel);
                return button != QMessageBox::Cancel;
            }
        }
    }
    return true;
}

static uint16_t tristateFlags(QCheckBox *cb, uint16_t flg)
{
    uint16_t ret = 0;
    if (cb->checkState() != Qt::Unchecked)
    {
        ret |= flg;
        if (cb->checkState() == Qt::Checked)
            ret |= Condition::VAR_NOT;
    }
    return ret;
}


void ConditionDialog::onReject()
{
    if (!resolveLuaChanges())
        return;
    close();
}

void ConditionDialog::onAccept()
{
    on_pushLuaSave_clicked();
    if (ui->textEditLua->document()->isModified())
        return;

    Condition c = currentCondition();
    if (!warnIfBad(c))
        return;
    if (hasBaseline)
    {   // only the result column changed: the condition as it came in with
        // the new column, so that the Seed Finder keeps its results (it
        // drops them for any other difference)
        Condition a = c, b = baseline;
        a.setValueChoice(VALUE_AUTO);
        b.setValueChoice(VALUE_AUTO);
        if (c.valueChoice() != baseline.valueChoice() && a.toHex() == b.toHex())
        {
            const int choice = c.valueChoice();
            c = original;
            c.setValueChoice(choice);
        }
    }
    cond = c;
    emit setCond(item, cond, 1);
    item = 0;
    close();
}

void ConditionDialog::on_comboScale_activated(int)
{
    updateMode();
}

void ConditionDialog::on_comboRelative_activated(int)
{
    QPalette pal;
    if (ui->comboRelative->currentText().contains(WARNING_CHAR))
        pal.setColor(QPalette::Normal, QPalette::Button, QColor(255,0,0,127));
    ui->comboRelative->setPalette(pal);
    updateMode();
}

void ConditionDialog::on_buttonUncheck_clicked()
{
    for (const auto& it : biomecboxes)
        it.second->setCheckState(Qt::Unchecked);
}

void ConditionDialog::on_buttonInclude_clicked()
{
    for (const auto& it : biomecboxes)
        it.second->setCheckState(it.second->isEnabled() ? Qt::PartiallyChecked : Qt::Unchecked);
}

void ConditionDialog::on_buttonExclude_clicked()
{
    for (const auto& it : biomecboxes)
        it.second->setCheckState(it.second->isEnabled() ? Qt::Checked : Qt::Unchecked);
}

void ConditionDialog::on_buttonAreaInfo_clicked()
{
    InfoPopup::toggle(ui->buttonAreaInfo, tr("Help: area entry"),
        tr(
        "<html><head/><body><p>"
        "The area can be entered via <b>custom</b> rectangle, that is defined "
        "by its two opposing corners, relative to a center point. These bounds "
        "are inclusive."
        "</p><p>"
        "Alternatively, the area can be defined as a <b>centered square</b> "
        "with a certain side length. In this case the area has the bounds: "
        "[-X/2, +X/2] on both axes, rounding down and bounds included. For "
        "example a centered square with side 3 will go from -2 to 1 for both "
        "the X and Z axes."
        "</p><p>"
        "Some filters have a scaling associated with them. This means the "
        "condition only checks on a grid with that spacing. An area with a "
        "range from -21 to 21 at scale 1:16 may effectively be expanded to "
        "-32 to 31, and get sampled at -32, -16, 0 and 16."
        "</p></body></html>"
        ));
}

void ConditionDialog::on_buttonFromVisible_clicked()
{
    if (!mapview)
        return;
    int x1, z1, x2, z2;
    mapview->getVisible(&x1, &z1, &x2, &z2);
    ui->lineEditX1->setText(QString::number(x1));
    ui->lineEditZ1->setText(QString::number(z1));
    ui->lineEditX2->setText(QString::number(x2));
    ui->lineEditZ2->setText(QString::number(z2));
    ui->radioRadius->setChecked(false);
    ui->radioCustom->setChecked(true);
    updateMode();
}

// The radio buttons are exclusive, so each switch toggles two of them: only
// the one that becomes checked updates the (expensive) dialog layout.
void ConditionDialog::on_radioRadius_toggled(bool checked)
{
    if (checked)
        updateMode();
}

void ConditionDialog::on_radioSquare_toggled(bool checked)
{
    if (checked)
        updateMode();
}

void ConditionDialog::on_radioCustom_toggled(bool checked)
{
    if (checked)
        updateMode();
}

void ConditionDialog::on_lineSquare_editingFinished()
{
    int64_t v = ui->lineSquare->text().toInt();
    int area = (int) std::min<int64_t>((v+1) * (v+1), INT_MAX);
    for (int i = 0; i < 9; i++)
    {
        if (tempsboxes[i])
            tempsboxes[i]->setMaximum(area);
    }
}

void ConditionDialog::on_ConditionDialog_finished(int result)
{
    if (item)
        emit setCond(item, cond, result);
    item = 0;
}

void ConditionDialog::onCheckStartChanged(int checked)
{   // synchronize stat piece checkboxes
    ui->checkStartPieces->setChecked(checked);
    ui->checkStartBastion->setChecked(checked);
    ui->checkStartPortal->setChecked(checked);
    ui->scrollVillagePieces->setEnabled(checked);
    ui->scrollBastionPieces->setEnabled(checked);
    ui->scrollPortalPieces->setEnabled(checked);
    // the pieces matter only while the choice is on
    ui->scrollVillagePieces->setVisible(checked);
    ui->scrollBastionPieces->setVisible(checked);
    ui->scrollPortalPieces->setVisible(checked);
    if (detailsSpacer)
        updateDetailsSpace();
}

void ConditionDialog::getClimateLimits(int limok[6][2], int limex[6][2])
{
    getClimateLimits(climaterange[0], limok);
    getClimateLimits(climaterange[1], limex);

    // the required climates can be complete or partial
    // for the partial (default) requirement, we flip the bounds
    for (int i = 0; i < 6; i++)
    {
        if (!climatecomplete[i])
            continue;
        if (climatecomplete[i]->isChecked())
        {
            int tmp = limok[i][0];
            limok[i][0] = limok[i][1];
            limok[i][1] = tmp;
        }
        if (climaterange[0][i])
        {
            QColor col = QColor(Qt::darkCyan);
            if (climatecomplete[i]->isChecked())
                col = QColor(Qt::darkGreen);
            climaterange[0][i]->setHighlight(col, QColor(QColor::Invalid));
        }
    }
}

void ConditionDialog::getClimateLimits(LabeledRange *ranges[6], int limits[6][2])
{
    for (int i = 0; i < 6; i++)
    {
        int lmin = INT_MIN, lmax = INT_MAX;
        if (ranges[i])
        {
            lmin = ranges[i]->slider->pos0;
            if (lmin == ranges[i]->slider->vmin)
                lmin = INT_MIN;
            lmax = ranges[i]->slider->pos1;
            if (lmax == ranges[i]->slider->vmax)
                lmax = INT_MAX;
        }
        limits[i][0] = lmin;
        limits[i][1] = lmax;
    }
}

void ConditionDialog::setClimateLimits(LabeledRange *ranges[6], int limits[6][2], bool complete)
{
    for (int i = 0; i < 6; i++)
    {
        if (!ranges[i])
            continue;
        int lmin = limits[i][0], lmax = limits[i][1];
        if (complete && climatecomplete[i])
        {
            climatecomplete[i]->setChecked(lmin > lmax);
        }
        if (lmin > lmax)
        {
            int tmp = lmin;
            lmin = lmax;
            lmax = tmp;
        }
        if (lmin == INT_MIN)
            lmin = ranges[i]->slider->vmin;
        if (lmax == INT_MAX)
            lmax = ranges[i]->slider->vmax;
        ranges[i]->setValues(lmin, lmax);
    }
}

void ConditionDialog::onClimateLimitChanged()
{
    int limok[6][2], limex[6][2];
    char ok[256], ex[256];

    getClimateLimits(limok, limex);

    getPossibleBiomesForLimits(ok, wi.mc, limok);
    getPossibleBiomesForLimits(ex, wi.mc, limex);

    for (auto& it : noisebiomes)
    {
        int id = it.first;
        NoiseBiomeIndicator *cb = it.second;

        Qt::CheckState state = Qt::Unchecked;
        if (ok[id]) state = Qt::PartiallyChecked;
        if (!ex[id]) state = Qt::Checked;
        cb->setCheckState(state);
    }
}

void ConditionDialog::on_lineBiomeSize_textChanged(const QString &)
{
    int filterindex = filterType;
    double area = ui->lineBiomeSize->text().toInt();
    QString s;
    if (filterindex == F_BIOME_CENTER_256)
        s = tr("cells, about %1 chunks").arg(area * 256);
    else
        s = tr("cells, %1 chunks").arg(area / 16.0);
    ui->labelBiomeSize->setText(s);
}

bool ConditionDialog::resolveLuaChanges()
{
    if (!ui->textEditLua->document()->isModified())
        return true;

    int button = QMessageBox::warning(this, tr("Unsaved changes"),
        tr("Save changes to the Lua script?"),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
    if (button == QMessageBox::Cancel)
        return false;
    if (button == QMessageBox::Discard)
        return true;

    if (luahash)
        on_pushLuaSave_clicked();
    else
        on_pushLuaSaveAs_clicked();
    return !ui->textEditLua->document()->isModified();
}

void ConditionDialog::on_comboLua_currentIndexChanged(int)
{
    const int previous = ui->comboLua->findData(QVariant::fromValue(luahash));
    if (!resolveLuaChanges())
    {
        QSignalBlocker blocker(ui->comboLua);
        ui->comboLua->setCurrentIndex(previous);
        return;
    }
    ui->tabLuaOutput->setEnabled(false);
    ui->tabWidgetLua->tabBar()->setTabTextColor(
            ui->tabWidgetLua->indexOf(ui->tabLuaOutput), QColor(QColor::Invalid));
    ui->labelLuaCall->setText("");
    ui->textEditLuaOut->document()->setPlainText("");
    ui->textEditLua->document()->setPlainText("");
    ui->textEditLua->document()->setModified(false);
    luahash = 0;
    uint64_t hash = ui->comboLua->currentData().toULongLong();
    QMap<uint64_t, QString> scripts;
    getScripts(scripts);
    if (!scripts.contains(hash))
        return;
    QString path = scripts.value(hash);
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return;
    QTextStream stream(&file);
    QString text = stream.readAll();
    LuaOutput& lo = g_lua_output[cond.save];
    QMutexLocker locker(&lo.mutex);
    if (lo.hash == hash)
    {
        QString call = lo.time.toString() + ": " + QString::asprintf(
            "function %s(seed=%" PRId64 ", at={x=%d, z=%d}, ...)",
            lo.func, lo.seed, lo.at.x, lo.at.z);
        ui->labelLuaCall->setText(call);
        ui->textEditLuaOut->document()->setPlainText(lo.msg);
        ui->tabLuaOutput->setEnabled(true);
        ui->tabWidgetLua->tabBar()->setTabTextColor(
                ui->tabWidgetLua->indexOf(ui->tabLuaOutput), QColor(255,0,0));
    }
    ui->textEditLua->document()->setPlainText(text);
    ui->textEditLua->document()->setModified(false);
    luahash = hash;
}

void ConditionDialog::on_pushLuaSave_clicked()
{
    if (luahash == 0)
    {
        if (!ui->textEditLua->document()->isEmpty())
            on_pushLuaSaveAs_clicked();
        return;
    }
    QMap<uint64_t, QString> scripts;
    getScripts(scripts);
    if (!scripts.contains(luahash))
        return;
    QFile file(scripts.value(luahash));
    if (!file.open(QIODevice::WriteOnly))
        return;
    QTextStream stream(&file);
    stream << ui->textEditLua->document()->toPlainText();
    ui->textEditLua->document()->setModified(false);
}

void ConditionDialog::onLuaSaveAs(const QString& fileName)
{
    if (fileName.isEmpty())
        return;
    QString fnam = fileName;
    if (!fnam.endsWith(".lua"))
        fnam += ".lua";
    QFile file(fnam);
    if (!file.open(QIODevice::WriteOnly))
        return;
    QTextStream stream(&file);
    stream << ui->textEditLua->document()->toPlainText();
    stream.flush();
    file.close();
    ui->textEditLua->document()->setModified(false);
    uint64_t hash = getScriptHash(QFileInfo(fnam));
    ui->comboLua->addItem(QFileInfo(fnam).baseName(), QVariant::fromValue(hash));
    ui->comboLua->setCurrentIndex(ui->comboLua->count() - 1);
}

void ConditionDialog::on_pushLuaSaveAs_clicked()
{
#if WASM
    QFileDialog *dialog = new QFileDialog(this, tr("Save lua script"), getLuaDir(), tr("Lua script (*.lua)"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setAcceptMode(QFileDialog::AcceptSave);
    dialog->setSupportedSchemes(QStringList("file"));
    connect(dialog, &QFileDialog::fileSelected, this, &ConditionDialog::onLuaSaveAs);
    dialog->show();
#else
    QString fileName = QFileDialog::getSaveFileName(
        this, tr("Save lua script"), getLuaDir(), tr("Lua script (*.lua)"));
    onLuaSaveAs(fileName);
#endif
}

void ConditionDialog::on_pushLuaOpen_clicked()
{
    QDesktopServices::openUrl(getLuaDir());
}

void ConditionDialog::on_pushLuaExample_clicked()
{
    QStringList examples = {
        tr("Empty check functions"),
        tr("Village along the way from A to B"),
    };
    QMap<QString, QString> code = {
        {   examples[0],
            "-- check48() is an optional function to check 48-bit seed bases.\n"
            "function check48(seed, at, deps)\n"
            "\t-- Return a position (x, z), or nil to fail the check.\n"
            "\treturn at.x, at.z\n"
            "end\n\n"
            "-- check() determines if the condition passes.\n"
            "-- seed: current seed\n"
            "-- at  : {x, z} where the condition is tested\n"
            "-- deps: list of {x, z, id, parent} entries for the dependent\n"
            "--       conditions (i.e. those later in the condition list)\n"
            "function check(seed, at, deps)\n"
            "\t-- Return a position (x, z), or nil to fail the check.\n"
            "\treturn at.x, at.z\n"
            "end"
        },
        {   examples[1],
            "-- Look for a village located between the first two dependent conditions\n"
            "function check(seed, at, deps)\n"
            "\tif #deps < 2 then return nil end -- fail with no dependencies\n"
            "\tlocal a, b = deps[1], deps[2]\n"
            "\tvils = getStructures(Village, a.x, a.z, b.x, b.z)\n"
            "\tif vils == nil then return nil end\n"
            "\tfor i = 1, #vils do\n"
            "\t\t-- calculate the square distance to the line a -> b\n"
            "\t\tlocal dx, dz = b.x - a.x, b.z - a.z\n"
            "\t\tlocal d = dx * (vils[i].z - a.z) - dz * (vils[i].x - a.x)\n"
            "\t\td = (d * d) / (dx * dx + dz * dz + 1)\n"
            "\t\tif d < 32*32 then -- village within 32 blocks of the line\n"
            "\t\t\treturn vils[i].x, vils[i].z\n"
            "\t\tend\n"
            "\tend\n"
            "\treturn nil\n"
            "end"
        },
    };

    QInputDialog *dialog = new QInputDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(tr("Lua Examples"));
    dialog->setLabelText(tr("Replace editor content with example:"));
    dialog->setComboBoxItems(examples);
    dialog->setTextValue(examples.first());
    dialog->setComboBoxEditable(false);
    connect(dialog, &QInputDialog::textValueSelected, [=](const QString &text) {
        if (code.contains(text))
            ui->textEditLua->document()->setPlainText(code[text]);
    });
    dialog->show();
}

void ConditionDialog::on_comboHeightRange_currentIndexChanged(int index)
{
    LabeledRange *range = climaterange[0][NP_DEPTH];
    QColor ok = QColor(Qt::darkCyan);
    QColor nok = QColor::Invalid;
    if (index == 0) // inside
        range->setHighlight(ok, nok);
    else // outside
        range->setHighlight(nok, ok);
}

void ConditionDialog::on_pushInfoLua_clicked()
{
    InfoPopup::toggle(ui->pushInfoLua, tr("Help: Lua script"),
        tr(
        "<html><head/><body><p>"
        "Lua scripts allow the user to write custom filters. "
        "A valid Lua filtering script has to define a"
        "</p><p><b>check(seed, at, deps)</b></p><p>"
        "function, that evaluates when a seed satisfies the condition. "
        "It should return a <b>x, z</b> value pair that is the block position "
        "for other conditions to reference as the relative location. "
        "If the condition fails, the function can return <b>nil</b> instead."
        "</p><p>"
        "The arguments of <b>check()</b> are in order:</p><p>"
        "<dl><dt><b>seed</b>"
        "<dd>the current world seed"
        "<dt><b>at</b> = {x, z}"
        "<dd>the relative location of the parent condition"
        "<dt><b>deps</b> = [..]{x, z, id, parent}"
        "<dd>a list of tables with information on the dependent conditions "
        "(i.e. those later in the conditions list)"
        "</dl>"
        "</p><p>"
        "Optionally, the script can also define a <b>check48()</b> "
        "function, with a similar prototype, that tests whether a given "
        "48-bit seed base is worth investigating further."
        "</p><p>"
        "A few global symbols are predefined. These include the biome ID "
        "and structure type enums from the Seed Atlas engine, which means they can be "
        "referred to by their names (such as <b>flower_forest</b> or "
        "<b>Village</b>). Furthermore, the following functions are available:"
        "</p><p>"
        "<dl><dt><b>getBiomeAt(x, z)</b><dt><b>getBiomeAt(x, y, z)</b>"
        "<dd>returns the overworld biome at the given block coordinates"
        "</p><p>"
        "<dt><b>getStructures(type, x1, z1, x2, z2)</b>"
        "<dd>returns a list of <b>{x, z}</b> structure positions for the "
        "specified structure <b>type</b> within the area spanning the block "
        "positions <b>x1, z1</b> to <b>x2, z2</b>, or <b>nil</b> upon failure"
        "</p></body></html>"
        ));
}

void ConditionDialog::on_comboClimatePara_currentIndexChanged(int)
{
    ui->comboOctaves->clear();
    int loptidx = LOPT_NOISE_PARA + ui->comboClimatePara->currentData().toInt();
    for (int i = 0; ; i++)
    {
        LayerOptInfo info;
        if (!getLayerOptionInfo(&info, loptidx, i, wi))
            break;
        ui->comboOctaves->addItem(info.summary);
        ui->comboOctaves->setItemData(ui->comboOctaves->count()-1, info.tooltip, Qt::ToolTipRole);
    }
    on_comboOctaves_currentIndexChanged(0);
}

void ConditionDialog::on_comboOctaves_currentIndexChanged(int)
{
    ui->comboOctaves->setToolTip(ui->comboOctaves->currentData(Qt::ToolTipRole).toString());
}

void ConditionDialog::on_comboY1_currentTextChanged(const QString &text)
{
    if (ui->comboY2->currentText() != text)
        ui->comboY2->setCurrentText(text);
}
void ConditionDialog::on_comboY2_currentTextChanged(const QString &text)
{
    if (ui->comboY1->currentText() != text)
        ui->comboY1->setCurrentText(text);
}


// ---------------------------------------------------------------------------
// The type picker

enum { TypeRole = Qt::UserRole, SearchRole = Qt::UserRole + 1 };

ConditionTypePicker::ConditionTypePicker(int mc, bool showExpert, QWidget *parent)
    : QWidget(parent)
    , mc(mc)
    , showExpert(showExpert)
{
    setObjectName("conditionPicker");
    QVBoxLayout *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);

    QHBoxLayout *top = new QHBoxLayout;
    search = new QLineEdit(this);
    search->setObjectName("conditionSearch");
    search->setPlaceholderText(tr("Search, e.g. village, jungle, spawn"));
    search->setClearButtonEnabled(true);
    search->installEventFilter(this);
    buttonKeep = new QPushButton(this);
    buttonKeep->setToolTip(tr("Close the list and keep the current type"));
    connect(buttonKeep, &QPushButton::clicked, this, &ConditionTypePicker::cancelled);
    top->addWidget(search, 1);
    top->addWidget(buttonKeep);
    layout->addLayout(top);

    list = new QTreeWidget(this);
    list->setObjectName("conditionTypes");
    list->setColumnCount(2);
    list->setHeaderHidden(true);
    list->setRootIsDecorated(false);
    list->setItemsExpandable(false);
    list->setIndentation(0);
    list->setUniformRowHeights(false);
    list->setSelectionMode(QAbstractItemView::SingleSelection);
    list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list->header()->setStretchLastSection(false);
    list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    list->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    const int icon = fontMetrics().height() + 6;
    list->setIconSize(QSize(icon, icon));
    list->installEventFilter(this);
    layout->addWidget(list, 1);

    labelEmpty = new QLabel(tr("Nothing found. Try another word, or turn on \"Show expert types\"."), this);
    labelEmpty->setObjectName("conditionHint");
    labelEmpty->setWordWrap(true);
    labelEmpty->hide();
    layout->addWidget(labelEmpty);

    checkExpert = new QCheckBox(tr("Show expert types"), this);
    checkExpert->setToolTip(tr("Also list the types for advanced searches: groups (OR, NOT), "
        "Lua scripts, coordinate conversions, area scans, raw climate values and the "
        "biome layers of versions up to 1.17"));
    checkExpert->setChecked(showExpert);
    layout->addWidget(checkExpert);

    connect(search, &QLineEdit::textChanged, this, &ConditionTypePicker::applyFilter);
    connect(checkExpert, &QCheckBox::toggled, this, [this](bool on) {
        setShowExpert(on);
        emit expertToggled(on);
    });
    connect(list, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem *item) {
        const int type = item ? item->data(0, TypeRole).toInt() : 0;
        if (type > 0 && (item->flags() & Qt::ItemIsEnabled))
            emit typeChosen(type);
    });

    fill();
}

void ConditionTypePicker::fill()
{
    list->clear();
    const QColor muted = palette().color(QPalette::PlaceholderText);
    QTreeWidgetItem *headings[TG_MAX] = {};
    for (int g = 0; g < TG_MAX; g++)
    {
        QTreeWidgetItem *h = new QTreeWidgetItem(list);
        h->setText(0, filterGroupName(g).toUpper());
        h->setFlags(Qt::ItemIsEnabled);
        h->setFirstColumnSpanned(true);
        QFont font = h->font(0);
        font.setBold(true);
        font.setPointSizeF(font.pointSizeF() * 0.85);
        h->setFont(0, font);
        h->setForeground(0, muted);
        h->setSizeHint(0, QSize(0, fontMetrics().height() + 14));
        headings[g] = h;
    }
    for (int type : filterTypeOrder())
    {
        const FilterInfo& ft = g_filterinfo.list[type];
        QTreeWidgetItem *item = new QTreeWidgetItem(headings[filterGroup(type)]);
        item->setText(0, filterDisplayName(type));
        const QString icon = filterIconName(type);
        if (!icon.isEmpty())
            item->setIcon(0, getIcon(icon, list->iconSize().width()));
        item->setData(0, TypeRole, type);
        const QString brief = filterBrief(type);
        // matches the display name, the sentence, the group and the former name
        item->setData(0, SearchRole, QStringList{filterDisplayName(type), brief,
            filterGroupName(filterGroup(type)), QApplication::translate("Filter", ft.name)}
            .join(' ').toLower());
        QString tip = brief;
        if (!filterAvailable(type, mc))
        {   // listed, but not available in this version, with the reason
            item->setFlags(Qt::NoItemFlags);
            item->setText(1, filterVersionNote(type));
            item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
            item->setForeground(1, muted);
            tip = tr("Only in Minecraft %1.").arg(filterVersionNote(type))
                + (brief.isEmpty() ? "" : "\n" + brief);
        }
        item->setToolTip(0, tip);
        item->setToolTip(1, tip);
    }
    list->expandAll();
    applyFilter();
}

void ConditionTypePicker::applyFilter()
{
    const QStringList words = search->text().toLower().split(' ', Qt::SkipEmptyParts);
    bool any = false;
    for (int g = 0; g < list->topLevelItemCount(); g++)
    {
        QTreeWidgetItem *h = list->topLevelItem(g);
        bool visible = false;
        for (int i = 0; i < h->childCount(); i++)
        {
            QTreeWidgetItem *item = h->child(i);
            const int type = item->data(0, TypeRole).toInt();
            bool show = showExpert || !filterIsExpert(type) || type == current;
            const QString hay = item->data(0, SearchRole).toString();
            for (const QString& w : words)
                show = show && hay.contains(w);
            item->setHidden(!show);
            visible |= show;
        }
        h->setHidden(!visible);
        any |= visible;
    }
    labelEmpty->setVisible(!any);
}

void ConditionTypePicker::setCurrentType(int type)
{
    current = type;
    buttonKeep->setVisible(type > 0);
    buttonKeep->setText(tr("Keep \"%1\"").arg(filterDisplayName(type)));
    applyFilter();
    list->clearSelection();
    for (QTreeWidgetItemIterator it(list); *it; ++it)
    {
        if ((*it)->data(0, TypeRole).toInt() == type && type > 0)
        {
            (*it)->setSelected(true);
            list->setCurrentItem(*it);
            list->scrollToItem(*it);
        }
    }
}

void ConditionTypePicker::setShowExpert(bool show)
{
    showExpert = show;
    if (checkExpert->isChecked() != show)
        checkExpert->setChecked(show);
    applyFilter();
}

void ConditionTypePicker::setSearchText(const QString& text)
{
    search->setText(text);
}

void ConditionTypePicker::focusSearch()
{
    search->setFocus();
}

void ConditionTypePicker::chooseFirstMatch()
{
    QTreeWidgetItem *item = list->currentItem();
    if (!item || item->isHidden() || !item->data(0, TypeRole).toInt())
    {
        item = nullptr;
        for (QTreeWidgetItemIterator it(list); *it && !item; ++it)
            if (!(*it)->isHidden() && !(*it)->parent()->isHidden()
                && (*it)->data(0, TypeRole).toInt() > 0 && ((*it)->flags() & Qt::ItemIsEnabled))
                item = *it;
    }
    if (item && (item->flags() & Qt::ItemIsEnabled))
        emit typeChosen(item->data(0, TypeRole).toInt());
}

bool ConditionTypePicker::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::KeyPress)
    {
        QKeyEvent *key = static_cast<QKeyEvent *>(event);
        if (key->key() == Qt::Key_Escape && current > 0)
        {   // back to the current type instead of closing the editor
            emit cancelled();
            return true;
        }
        if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)
        {
            if (watched == search)
                list->setCurrentItem(nullptr);
            chooseFirstMatch();
            return true;
        }
        if (watched == search && key->key() == Qt::Key_Down)
        {
            for (QTreeWidgetItemIterator it(list); *it; ++it)
            {
                if (!(*it)->isHidden() && (*it)->parent() && !(*it)->parent()->isHidden()
                    && ((*it)->flags() & Qt::ItemIsEnabled))
                {
                    list->setCurrentItem(*it);
                    break;
                }
            }
            list->setFocus();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void ConditionDialog::applyTestPreset(const QString& spec)
{
    const QStringList parts = spec.split(':');
    int type = 0;
    if (!parts.isEmpty() && !parts[0].isEmpty())
    {
        bool ok = false;
        type = parts[0].toInt(&ok);
        if (!ok)
        {   // a display name or a technical name, case insensitive
            type = 0;
            for (int t = 1; t < FILTER_MAX && !type; t++)
            {
                const char *name = g_filterinfo.list[t].name;
                if (parts[0].compare(filterDisplayName(t), Qt::CaseInsensitive) == 0
                    || (name && parts[0].compare(QString(name), Qt::CaseInsensitive) == 0))
                    type = t;
            }
        }
    }
    if (type > 0 && type < FILTER_MAX)
        setType(type);
    for (int i = 1; i < parts.size(); i++)
    {
        const QString opt = parts[i].section('=', 0, 0);
        const QString val = parts[i].section('=', 1);
        if (opt == "picker")
            setPickerOpen(true);
        else if (opt == "search")
            picker->setSearchText(val);
        else if (opt == "expert")
            picker->setShowExpert(true);
        else if (opt == "circle" && ui->radioRadius->isEnabled())
            ui->radioRadius->setChecked(true);
        else if (opt == "square" && ui->radioSquare->isEnabled())
            ui->radioSquare->setChecked(true);
        else if (opt == "custom" && ui->radioCustom->isEnabled())
            ui->radioCustom->setChecked(true);
        else if (opt == "count")
            ui->spinBox->setValue(val.toInt());
        else if (opt == "include" || opt == "exclude")
        {
            for (const QString& id : val.split(','))
                if (biomecboxes.count(id.toInt()))
                    biomecboxes[id.toInt()]->setCheckState(
                        opt == "include" ? Qt::PartiallyChecked : Qt::Checked);
        }
    }
    updateMode();
    updateSummary();
}
