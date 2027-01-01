#include "main_window.h"
#include "core/midi_export.h"
#include "core/hand_score.h"
#include "piano_roll.h"
#include "track_picker.h"
#include "editor_header.h"
#include "workbench_area.h"
#include "playback_icons.h"
#include "wallpaper_layer.h"
#include "wallpaper_store.h"
#include "performance_panel.h"
#include "mini_player.h"
#include "settings_page.h"
#include "practice_page.h"
#include "time_seek_edit.h"
#include "project_export_dialog.h"
#include "log_dialog.h"
#include "help_guide.h"
#include "theme.h"
#include "app/preferences.h"
#include "app/export_paths.h"
#include "app/app_log.h"
#include "app/branding.h"
#include "platform/global_shortcut.h"
#include <QAbstractSpinBox>
#include <QApplication>
#include <QClipboard>
#include <QSettings>
#include "range_spinbox.h"
#include <QCloseEvent>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFormLayout>
#include <QFrame>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QKeyEvent>
#include <QKeySequenceEdit>
#include <QLineEdit>
#include <QListWidget>
#include <QMimeData>
#include <QMessageBox>
#include <QPainter>
#include <QMenu>
#include <QProgressBar>
#include <QResizeEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSaveFile>
#include <QScopedValueRollback>
#include <QShortcut>
#include <QSlider>
#include <QSignalBlocker>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QTabWidget>
#include <QTextEdit>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>
#include <cmath>
#include <limits>

namespace rock {
namespace {
QLabel* label(const QString& text,const char* role,QWidget* parent=nullptr) {
    auto* w=new QLabel(text,parent); w->setProperty("role",role);w->setTextFormat(Qt::PlainText);return w;
}
QPushButton* button(const QString& text,const char* name=nullptr) {
    auto* b=new QPushButton(text);b->setCursor(Qt::PointingHandCursor);if(name)b->setObjectName(name);return b;
}
// Ignored key events propagate through the parent widgets. Continue to
// respect the original focused input when a parent sees the same event.
QWidget* keyReceiver(QWidget* widget){
    auto* focus=QApplication::focusWidget();
    return focus&&widget->isAncestorOf(focus)?focus:widget;
}
QString noteName(int p) {return QString::fromStdString(pitchName(p));}
constexpr auto noteClipboardMime="application/x-rockautomusicplay-notes+json";
struct ClipboardNote {int track{},pitch{},velocity{},start{},end{},target{};bool skipped{};};
struct NoteClipboard {
    int ppq{};
    QString origin;
    std::map<int,Track> tracks;
    std::vector<ClipboardNote> notes;
};
QString clipboardOrigin(const Song* song) {
    return QString::number(QApplication::applicationPid())+":"+QString::number(reinterpret_cast<quintptr>(song),16);
}
std::optional<NoteClipboard> readNoteClipboard(const QByteArray& bytes) {
    if(bytes.isEmpty()||bytes.size()>64*1024*1024)return {};
    const auto document=QJsonDocument::fromJson(bytes);if(!document.isObject())return {};
    const auto object=document.object();
    auto integer=[](const QJsonValue& value,int low,int high)->std::optional<int>{
        if(!value.isDouble())return {};
        const double number=value.toDouble();
        if(!std::isfinite(number)||number<low||number>high||number!=std::floor(number))return {};
        return static_cast<int>(number);
    };
    if(integer(object["version"],1,1)!=1)return {};
    NoteClipboard result;const auto ppq=integer(object["ppq"],1,32767);if(!ppq)return {};result.ppq=*ppq;
    if(!object["origin"].isString()||object["origin"].toString().size()>256)return {};result.origin=object["origin"].toString();
    if(!object["tracks"].isArray()||!object["notes"].isArray())return {};
    const auto tracks=object["tracks"].toArray(),notes=object["notes"].toArray();
    if(tracks.isEmpty()||tracks.size()>4096||notes.isEmpty()||notes.size()>200000)return {};
    for(const auto& value:tracks){
        if(!value.isArray())return {};const auto tuple=value.toArray();if(tuple.size()!=4)return {};
        const auto id=integer(tuple[0],0,4095),source=integer(tuple[2],0,255),channel=integer(tuple[3],0,15);
        if(!id||!source||!channel||!tuple[1].isString()||tuple[1].toString().size()>32768)return {};
        const auto name=QByteArray::fromBase64Encoding(tuple[1].toString().toLatin1(),QByteArray::AbortOnBase64DecodingErrors);if(!name)return {};
        if(!result.tracks.emplace(*id,Track{name.decoded.toStdString(),*source,*channel,0}).second)return {};
    }
    for(const auto& value:notes){
        if(!value.isArray())return {};const auto tuple=value.toArray();if(tuple.size()!=7)return {};
        const auto track=integer(tuple[0],0,4095),pitch=integer(tuple[1],0,127),velocity=integer(tuple[2],1,127);
        const auto start=integer(tuple[3],0,std::numeric_limits<int>::max()-1),end=integer(tuple[4],1,std::numeric_limits<int>::max()),target=integer(tuple[5],0,8);
        if(!track||!pitch||!velocity||!start||!end||!target||*end<=*start||!tuple[6].isBool()||!result.tracks.contains(*track))return {};
        result.notes.push_back({*track,*pitch,*velocity,*start,*end,*target,tuple[6].toBool()});
    }
    return result;
}
// The mini player shares this model. Only change how the workbench draws it.
class LibraryDelegate final:public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* p,const QStyleOptionViewItem& option,const QModelIndex& index) const override{
        p->save();p->setRenderHint(QPainter::Antialiasing);
        auto area=option.rect.adjusted(0,2,0,-2);
        const bool selected=option.state&QStyle::State_Selected;
        if(selected||(option.state&QStyle::State_MouseOver)){
            p->setPen(Qt::NoPen);p->setBrush(Theme::color(selected?"#e5f3ef":"#f0f4f6"));
            p->drawRoundedRect(area,6,6);
        }
        auto font=option.font;font.setPixelSize(11);p->setFont(font);
        if(selected){
            auto accent=Theme::color("#178e80");
            p->setPen(Qt::NoPen);p->setBrush(accent);
            p->drawRoundedRect(area.adjusted(0,12,3-area.width(),-12),1.5,1.5);
            p->setPen(QPen(accent,1.8,Qt::SolidLine,Qt::RoundCap));
            int x=area.left()+12,y=area.center().y();
            for(int h:{2,6,3,4}){p->drawLine(x,y-h,x,y+h);x+=4;}
        }else{
            p->setPen(Theme::color("#627c8a"));
            p->drawText(QRect(area.left(),area.top(),35,area.height()),Qt::AlignCenter,QString::number(index.row()+1).rightJustified(2,'0'));
        }
        const auto text=index.data().toString();
        area.adjust(35,0,-8,0);
        p->setPen(Theme::color("#516c7c"));
        p->drawText(area.adjusted(0,22,0,0),Qt::AlignVCenter,p->fontMetrics().elidedText(text.section('\n',1),Qt::ElideRight,area.width()));
        font.setPixelSize(13);font.setWeight(selected?QFont::DemiBold:QFont::Normal);p->setFont(font);
        p->setPen(Theme::color("#203d4e"));
        p->drawText(area.adjusted(0,0,0,-20),Qt::AlignVCenter,p->fontMetrics().elidedText(text.section('\n',0,0),Qt::ElideRight,area.width()));
        p->restore();
    }
};
class PageHeaderLabel final:public QLabel {
public:
    PageHeaderLabel(){setProperty("role","brand");setTextFormat(Qt::PlainText);setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);setMinimumWidth(0);}
    void setTitle(const QString& text){fullText_=text;setToolTip(text);refreshText();}
protected:
    void resizeEvent(QResizeEvent* event) override{QLabel::resizeEvent(event);refreshText();}
    void changeEvent(QEvent* event) override{QLabel::changeEvent(event);if(event->type()==QEvent::FontChange||event->type()==QEvent::StyleChange)refreshText();}
private:
    QString fullText_;
    void refreshText(){setText(QFontMetrics(font()).elidedText(fullText_,Qt::ElideRight,contentsRect().width()));}
};
}
MainWindow::MainWindow(QWidget* parent):QMainWindow(parent) {
    Theme::initialize();
    Theme::prepareWindow(this);
    setWindowTitle(QString::fromUtf8(appDisplayName));resize(1460,900);setMinimumSize(840,600);setAcceptDrops(true);
    buildUi();
    centralWidget()->setProperty("wallpaperTint",.28);auto* wallpaper=new WallpaperLayer(centralWidget());wallpaper->setObjectName("mainWallpaperLayer");wallpaper->lower();wallpaper->show();
    connect(wallpaper,&WallpaperLayer::playbackError,this,[this](const QString& error){status_->setText("壁纸播放失败："+error);WallpaperStore::instance().clearSelection();});
    savedProject_.reset(sessions_,projectOptions());
    projectCheck_.setSingleShot(true);projectCheck_.setInterval(120);
    connect(&projectCheck_,&QTimer::timeout,this,&MainWindow::updateProjectIndicator);
    updateProjectIndicator();
    for(size_t i=0;i<globalShortcuts_.size();++i)globalShortcuts_[i]=new GlobalShortcut(0x5243+static_cast<int>(i),this);
    connect(globalShortcuts_[0],&GlobalShortcut::activated,performance_,[this]{performance_->navigateSong(true);syncMiniPlayer();});
    connect(globalShortcuts_[1],&GlobalShortcut::activated,performance_,[this]{performance_->navigateSong(false);syncMiniPlayer();});
    connect(globalShortcuts_[2],&GlobalShortcut::activated,this,&MainWindow::toggleMiniPlayer);
    connect(qApp,&QApplication::focusChanged,this,[this]{updateGlobalShortcuts();});
    updateShortcuts();connect(&Preferences::instance(),&Preferences::shortcutsChanged,this,&MainWindow::updateShortcuts);
    miniPerformance_=QSettings().value("miniPlayer/performance",true).toBool();
    miniRefresh_.setInterval(80);connect(&miniRefresh_,&QTimer::timeout,this,&MainWindow::syncMiniPlayer);
    connect(&importWatcher_,&QFutureWatcher<std::vector<Loaded>>::finished,this,[this] {
        auto loaded=importWatcher_.result();
        busy_=false;performance_->setLibraryBusy(false);import_->setEnabled(true);workspace_->setEnabled(true);editorPanel_->setEnabled(true);progress_->hide();cancelButton_->hide();updateEditActions();
        if(closeAfterImport_){
            QTimer::singleShot(0,this,[this]{closeAfterImport_=false;close();});return;
        }
        if(cancel_->load()) {AppLog::instance().write(LogLevel::Info,"MIDI 导入","导入已取消，已有曲目保留。");status_->setText("导入已取消，已有曲目保留。");return;}
        QStringList errors;int last=-1;const int firstImported=static_cast<int>(sessions_.size());
        for(auto& item:loaded) {
            if(!item.error.isEmpty()) {AppLog::instance().write(LogLevel::Error,"MIDI 导入",item.session.path+"："+item.error);errors<<QFileInfo(item.session.path).fileName()+"："+item.error;continue;}
            sessions_.push_back(std::move(item.session));
            const auto& session=sessions_.back();
            AppLog::instance().write(LogLevel::Info,"MIDI 导入",QString("读取成功：%1 · %2 个音符 · %3 个音轨 · %4 处冲突").arg(session.path).arg(session.song->notes.size()).arg(session.song->tracks.size()).arg(session.result->conflicts));
            for(size_t i=0;i<std::min<size_t>(20,session.song->warnings.size());++i)AppLog::instance().write(LogLevel::Warning,"MIDI 解析",QString("%1：%2").arg(QFileInfo(session.path).fileName(),QString::fromUtf8(session.song->warnings[i])));
            if(session.song->warnings.size()>20)AppLog::instance().write(LogLevel::Warning,"MIDI 解析",QString("其余 %1 条解析提示请查看转换报告。").arg(session.song->warnings.size()-20));
            auto* row=new QListWidgetItem(QFileInfo(session.path).completeBaseName()+"\n"+QString("%1 音符 · %2 个音轨").arg(session.song->notes.size()).arg(session.song->tracks.size()));
            row->setToolTip(session.path);row->setSizeHint(QSize(180,66));library_->addItem(row);last=library_->count()-1;
            row->setData(Qt::UserRole,session.result->duration);
        }
        if(last>=0) library_->setCurrentRow(last);
        AppLog::instance().write(LogLevel::Info,"MIDI 导入",QString("导入完成：新增 %1 首，失败 %2 首，曲目库共 %3 首。").arg(static_cast<int>(sessions_.size())-firstImported).arg(errors.size()).arg(sessions_.size()));
        if(!errors.isEmpty()) {status_->setText("导入失败："+errors.join("；"));status_->setToolTip(errors.join('\n'));}
        promptImportConflicts(firstImported);
    });
    connect(&importWatcher_,&QFutureWatcher<std::vector<Loaded>>::finished,this,&MainWindow::updateHelpGuideAvailability);
    connect(performance_,&PerformancePanel::activeChanged,this,&MainWindow::updateHelpGuideAvailability);
    timer_.setInterval(16);
    connect(&timer_,&QTimer::timeout,this,[this]{
        const auto* r=currentResult();if(!r){pausePreview();return;}
        position_=std::min(selectedRange().second,audio_.position());
        roll_->setPlayhead(position_,true);refreshClock();
        if(audio_.finished()){pausePreview();performance_->previewFinished();}
        else if(!audio_.running()){AppLog::instance().write(LogLevel::Error,"试听","音频输出已中断。");pausePreview();status_->setText("音频输出已中断，请检查系统默认输出设备后重新试听。");}
    });
    qApp->installEventFilter(this);
}
MainWindow::~MainWindow() {closing_=true;finishHelpGuide();if(practicePage_)practicePage_->stop();qApp->removeEventFilter(this);for(auto* shortcut:globalShortcuts_)shortcut->disable();miniRefresh_.stop();delete mini_;audio_.pause();if(cancel_)cancel_->store(true);importWatcher_.waitForFinished();}
const Conversion* MainWindow::currentResult() const {return current_>=0?sessions_[current_].result.get():nullptr;}

void MainWindow::buildUi() {

    auto* root=new QWidget;root->setObjectName("root");setCentralWidget(root);
    auto* outer=new QVBoxLayout(root);outerLayout_=outer;outer->setContentsMargins(16,14,16,10);outer->setSpacing(10);
    auto* header=new QFrame;header->setObjectName("header");header->setMinimumHeight(76);
    auto* headerRow=new QHBoxLayout(header);headerRow->setContentsMargins(14,9,14,9);headerRow->setSpacing(16);
    auto* brandBox=new QVBoxLayout;brandBox->setSpacing(5);
    miniPlayerButton_=new QPushButton;
    headerLogo_=makeWorkbenchLogo(miniPlayerButton_);
    brandBox->addWidget(headerLogo_,0,Qt::AlignLeft);
    connect(miniPlayerButton_,&QPushButton::clicked,this,&MainWindow::openMiniPlayer);
    headerPageTitle_=new PageHeaderLabel;headerPageTitle_->setObjectName("pageHeaderTitle");brandBox->addWidget(headerPageTitle_);headerPageTitle_->hide();
    headerSubtitle_=label({},"muted");headerSubtitle_->setObjectName("pageHeaderSubtitle");headerSubtitle_->hide();brandBox->addWidget(headerSubtitle_);headerRow->addLayout(brandBox,1);
    auto* top=new QHBoxLayout;top->setSpacing(6);headerRow->addLayout(top);
    projectMenu_=button("工程","projectMenuButton");
    auto* projectMenu=new QMenu(projectMenu_);
    auto* saveProjectAction=projectMenu->addAction("保存工程");saveProjectAction->setObjectName("saveProjectAction");
    auto* exportProjectAction=projectMenu->addAction("另存为工程…");exportProjectAction->setObjectName("exportProjectAction");
    auto* importProjectAction=projectMenu->addAction("导入工程…");importProjectAction->setObjectName("importProjectAction");
    projectMenu_->setMenu(projectMenu);projectMenu_->setToolTip("保存工作台状态，或导入工程替换当前工作台");top->addWidget(projectMenu_);
    connect(exportProjectAction,&QAction::triggered,this,&MainWindow::exportWorkbenchProject);
    connect(saveProjectAction,&QAction::triggered,this,[this]{saveWorkbenchProject(false);});
    connect(importProjectAction,&QAction::triggered,this,&MainWindow::importWorkbenchProject);
    import_=button("＋  导入 MIDI","importButton");import_->setMinimumWidth(126);top->addWidget(import_);outer->addWidget(header);
    settingsNavigation_=button("设置","settingsNavigation");settingsNavigation_->setCheckable(true);top->addWidget(settingsNavigation_);
    setupHelpGuide(top);
    practiceBack_=button("返回工作台","practiceBackButton");top->addWidget(practiceBack_);practiceBack_->hide();
    connect(practiceBack_,&QPushButton::clicked,this,&MainWindow::leavePractice);
    connect(settingsNavigation_,&QPushButton::toggled,this,&MainWindow::showAppSettings);
    connect(import_,&QPushButton::clicked,this,&MainWindow::importMidiFiles);

    auto* left=new QFrame;left->setObjectName("panel");left->setMinimumWidth(200);left->setMaximumWidth(390);
    auto* ll=new QVBoxLayout(left);ll->setContentsMargins(14,16,14,14);ll->setSpacing(12);
    auto* libraryHeading=new QHBoxLayout;
    auto* libraryIcon=new QLabel;
    auto refreshIcon=[libraryIcon]{libraryIcon->setPixmap(playlistIcon(PlaylistIcon::List).pixmap(18,18));};
    connect(&Preferences::instance(),&Preferences::themeChanged,libraryIcon,refreshIcon);refreshIcon();
    libraryHeading->addWidget(libraryIcon);libraryHeading->addWidget(label("曲目库","section"));libraryHeading->addStretch();
    libraryCount_=label("共 0 首","muted");libraryCount_->setObjectName("librarySongCount");libraryHeading->addWidget(libraryCount_);ll->addLayout(libraryHeading);
    auto* divider=new QFrame;divider->setFixedHeight(1);Theme::setStyle(divider,"background:#e0e9ed;border:none;");ll->addWidget(divider);
    library_=new QListWidget;library_->setObjectName("songList");library_->setMinimumHeight(120);ll->addWidget(library_,1);
    library_->setItemDelegate(new LibraryDelegate(library_));library_->setUniformItemSizes(true);
    library_->setMouseTracking(true);library_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    const auto refreshCount=[count=libraryCount_,library=library_]{count->setText(QString("共 %1 首").arg(library->count()));};
    // modelReset also fires during destruction; disconnect when the label is deleted.
    connect(library_->model(),&QAbstractItemModel::rowsInserted,libraryCount_,refreshCount);
    connect(library_->model(),&QAbstractItemModel::rowsRemoved,libraryCount_,refreshCount);
    connect(library_->model(),&QAbstractItemModel::modelReset,libraryCount_,refreshCount);
    connect(library_,&QListWidget::currentRowChanged,this,&MainWindow::selectSong);

    auto* center=new QFrame;editorPanel_=center;center->setObjectName("panel");center->setMinimumWidth(490);
    auto* cl=new QVBoxLayout(center);cl->setContentsMargins(18,18,18,16);cl->setSpacing(14);
    editorHeader_=new EditorHeader;cl->addWidget(editorHeader_);
    editorTools_=new EditorTools;cl->addWidget(editorTools_);
    addNote_=editorTools_->button(EditorTools::Add);
    deleteNote_=editorTools_->button(EditorTools::Remove);
    deleteMode_=editorTools_->button(EditorTools::PointDelete);
    undo_=editorTools_->button(EditorTools::Undo);
    redo_=editorTools_->button(EditorTools::Redo);
    exportMidi_=editorTools_->button(EditorTools::Export);
    copyHandScore_=editorTools_->button(EditorTools::Hand);
    copyKeyScore_=editorTools_->button(EditorTools::Keys);
    resetRange_=editorTools_->button(EditorTools::Reset);
    deleteRange_=editorTools_->button(EditorTools::Cut);
    createRange_=editorTools_->button(EditorTools::Insert);
    auto* fit=editorTools_->button(EditorTools::Fit);
    fit->setToolTip("查看全部，缩放标尺以显示整首曲目");
    connect(editorTools_->button(EditorTools::Expand),&QPushButton::clicked,this,[this]{
        if(trackWindow_&&trackWindow_->isVisible())trackWindow_->close();else openTrackWindow();
    });
    deleteMode_->setToolTip("开启后直接点击音符删除；关闭后可拖动音符及两端");
    exportMidi_->setToolTip("左键导出完整九键谱，右键导出绿色边界间的所选区间");
    connect(exportMidi_,&QPushButton::clicked,this,&MainWindow::exportCurrentMidi);
    exportMidi_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(exportMidi_,&QWidget::customContextMenuRequested,this,[this](const QPoint&){exportMidiFile(true);});
    copyHandScore_->setToolTip("左键复制手弹谱，右键导出 TXT：每拍一组，每 4 拍换行，空拍为 —，方括号内的按键同时按下");
    copyKeyScore_->setToolTip("左键复制键谱，右键导出 TXT：# BPM: 速度，随后为大写按键:到下一次按键的拍数");
    for(const auto& [control,format]:{std::pair{copyHandScore_,TextScoreFormat::Hand},std::pair{copyKeyScore_,TextScoreFormat::Keys}}){
        control->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(control,&QPushButton::clicked,this,[this,format]{copyCurrentScore(format);});
        connect(control,&QWidget::customContextMenuRequested,this,[this,format](const QPoint&){exportCurrentScore(format);});
    }
    resetRange_->setToolTip("重置片段区间：覆盖整首歌");
    deleteRange_->setToolTip("删除片段：删除所选时间（所有音轨），后续音符前移，可撤销");
    createRange_->setToolTip("创建空片段：在区间起点插入等长空白，后续音符后移，可撤销");
    connect(resetRange_,&QPushButton::clicked,this,[this]{if(current_<0)return;pausePreview();auto& s=sessions_[current_];s.rangeFirst=0;s.rangeLast=-1;refreshRange();});
    connect(deleteRange_,&QPushButton::clicked,this,&MainWindow::deleteRange);
    connect(createRange_,&QPushButton::clicked,this,&MainWindow::createRange);
    roll_=new PianoRoll;cl->addWidget(roll_,1);
    filter_=new TrackPicker;roll_->setRulerControl(filter_);
    connect(filter_,&TrackPicker::soloToggled,this,[this](int id,bool exclusive){
        if(!canChangeTracks())return;
        auto settings=sessions_[current_].settings;
        if(!settings.enabled[id])return;
        if(exclusive)std::fill(settings.solo.begin(),settings.solo.end(),false);
        settings.solo[id]=exclusive||!settings.solo[id];
        applyTrackSettings(std::move(settings));
    });
    connect(filter_,&TrackPicker::participationToggled,this,[this](int id){
        if(!canChangeTracks())return;
        auto settings=sessions_[current_].settings;
        settings.enabled[id]=!settings.enabled[id];
        if(!settings.enabled[id])settings.solo[id]=false;
        applyTrackSettings(std::move(settings));
    });
    connect(filter_,&TrackPicker::clearSoloRequested,this,[this]{
        if(!canChangeTracks())return;
        auto settings=sessions_[current_].settings;
        std::fill(settings.solo.begin(),settings.solo.end(),false);
        applyTrackSettings(std::move(settings));
    });
    connect(filter_,&TrackPicker::allRequested,this,[this](bool enabled){
        if(!canChangeTracks())return;
        auto settings=sessions_[current_].settings;
        std::fill(settings.enabled.begin(),settings.enabled.end(),enabled);
        if(!enabled)std::fill(settings.solo.begin(),settings.solo.end(),false);
        applyTrackSettings(std::move(settings));
    });
    connect(roll_,&PianoRoll::rangeEdited,this,&MainWindow::changeRange);
    connect(roll_,&PianoRoll::rangeBoundaryToPlayheadRequested,this,&MainWindow::moveRangeBoundaryToPlayhead);
    auto* legend=new QHBoxLayout;auto* legendText=label("● 原样保留    ● 近似转换    ● 同键冲突","muted");legendText->setTextFormat(Qt::RichText);
    Theme::setRichText(legendText,"同音名无框　<span style='color:#f2c94c'>□</span> 近似　<span style='color:#355ee8'>□</span> 已编辑　<span style='color:#ed4545'>□</span> 冲突　<span style='color:#b7c1cb'>■</span> 跳过");
    legendText->setToolTip("音符填充色对应标尺左上角音轨菜单中的色块；边框表示转换状态，冲突优先显示红框。选中音符的填充色会变亮。");legend->addWidget(legendText);legend->addStretch();
    practiceButton_=button("跟练练习","practiceButton");practiceButton_->setEnabled(false);practiceButton_->setToolTip("进入当前曲目的自动预览与按组跟弹练习");Theme::setStyle(practiceButton_,"padding:6px 10px;");legend->addWidget(practiceButton_);connect(practiceButton_,&QPushButton::clicked,this,&MainWindow::openPractice);
    auto* minus=button("−");auto* plus=button("＋");minus->setFixedWidth(34);plus->setFixedWidth(34);zoomText_=label("80 px/s","muted");legend->addWidget(minus);legend->addWidget(zoomText_);legend->addWidget(plus);cl->addLayout(legend);
    connect(minus,&QPushButton::clicked,this,[this]{roll_->setZoom(roll_->zoom()/1.4);});connect(plus,&QPushButton::clicked,this,[this]{roll_->setZoom(roll_->zoom()*1.4);});
    zoomText_->setMinimumWidth(64);
    connect(roll_,&PianoRoll::zoomChanged,this,[this](double p){zoomText_->setText(QString::number(p,'f',p<1?2:0)+" px/s");});
    connect(filter_,qOverload<int>(&QComboBox::currentIndexChanged),this,[this]{roll_->setTrackFilter(filter_->currentData().toInt());});
    connect(fit,&QPushButton::clicked,roll_,&PianoRoll::fitAll);connect(roll_,&PianoRoll::noteSelected,this,&MainWindow::showNote);
    connect(roll_,&PianoRoll::seekRequested,this,[this](double t){if(performance_->active())return;pausePreview();position_=t;roll_->setPlayhead(t);refreshClock();});
    connect(roll_,&PianoRoll::editStarted,this,[this]{pausePreview();});
    connect(roll_,&PianoRoll::notesEdited,this,&MainWindow::editNotes);
    connect(roll_,&PianoRoll::deleteRequested,this,&MainWindow::deleteNotes);
    connect(roll_,&PianoRoll::copyRequested,this,[this]{copyNotes();});
    connect(roll_,&PianoRoll::cutRequested,this,[this]{copyNotes(true);});
    connect(roll_,&PianoRoll::pasteRequested,this,&MainWindow::pasteNotes);
    connect(roll_,&PianoRoll::addRequested,this,&MainWindow::addNote);
    connect(addNote_,&QPushButton::toggled,this,[this](bool enabled){
        if(enabled)deleteMode_->setChecked(false);
        roll_->setAddMode(enabled);
        if(enabled){roll_->setFocus();status_->setText("添加模式 · 点击九键行空白处创建一拍音符 · 再点按钮或 "+Preferences::instance().shortcutText(ShortcutAction::CancelEdit)+" 退出");}
    });
    connect(roll_,&PianoRoll::addModeChanged,addNote_,&QPushButton::setChecked);
    connect(deleteMode_,&QPushButton::toggled,this,[this](bool enabled){if(enabled)addNote_->setChecked(false);});
    connect(deleteNote_,&QPushButton::clicked,this,&MainWindow::deleteNotes);
    connect(deleteMode_,&QPushButton::toggled,roll_,&PianoRoll::setDeleteMode);
    connect(undo_,&QPushButton::clicked,this,[this]{stepHistory(false);});
    connect(redo_,&QPushButton::clicked,this,[this]{stepHistory(true);});
    auto* undoShortcut=new QShortcut(roll_);editorShortcuts_[0]=undoShortcut;
    undoShortcut->setContext(Qt::WidgetWithChildrenShortcut);connect(undoShortcut,&QShortcut::activated,this,[this]{stepHistory(false);});
    for(int index:{1,2}) {
        auto* shortcut=new QShortcut(roll_);editorShortcuts_[index]=shortcut;shortcut->setContext(Qt::WidgetWithChildrenShortcut);
        connect(shortcut,&QShortcut::activated,this,[this]{stepHistory(true);});
    }

    auto* right=new QFrame;right->setObjectName("panel");right->setMinimumWidth(282);right->setMaximumWidth(430);
    auto* rl=new QVBoxLayout(right);rl->setContentsMargins(6,4,6,10);tabs_=new QTabWidget;tabs_->setObjectName("workbenchTabs");rl->addWidget(tabs_);
    auto* scroll=new QScrollArea;scroll->setWidgetResizable(true);auto* settings=new QWidget;settings->setObjectName("settingsPage");Theme::setStyle(settings,"QWidget#settingsPage {background:white;}");auto* sl=new QVBoxLayout(settings);sl->setContentsMargins(14,18,14,14);sl->setSpacing(7);
    sl->addWidget(label("音高适配","section"));octaveMode_=new WorkbenchComboBox;octaveMode_->setObjectName("octaveMode");octaveMode_->addItems({"自动移调适配（推荐）","不整体移调（仍折叠八度）"});sl->addWidget(octaveMode_);
    octaveInfo_=label("导入后显示整体移调与八度折叠","muted");octaveInfo_->setObjectName("octaveInfo");octaveInfo_->setWordWrap(true);sl->addWidget(octaveInfo_);
    sl->addWidget(label("适配后仍不支持的音符","section"));strategy_=new WorkbenchComboBox;strategy_->setObjectName("strategyCombo");strategy_->addItems({"转换成最近音","直接跳过"});sl->addWidget(strategy_);
    auto* help=label("自动尝试 −12～+12 半音移调，优先保留同音名。逐音选择最近的同音名八度；无同音名时才取最近音或跳过，等距取低。手工修改保留。","muted");help->setWordWrap(true);sl->addWidget(help);
    sl->addSpacing(5);sl->addWidget(label("节奏与速度","section"));tempoMode_=new WorkbenchComboBox;tempoMode_->setObjectName("tempoMode");tempoMode_->addItems({"跟随 MIDI 原曲速度","使用固定 BPM"});sl->addWidget(tempoMode_);
    auto* form=new QFormLayout;form->setSpacing(10);bpm_=new RangeDoubleSpinBox("固定 BPM");bpm_->setObjectName("bpmSpin");bpm_->setRange(20,400);bpm_->setDecimals(1);bpm_->setValue(120);bpm_->setEnabled(false);
    speed_=new RangeDoubleSpinBox("播放倍率");speed_->setObjectName("speedSpin");speed_->setRange(.25,3);speed_->setSingleStep(.05);speed_->setDecimals(2);speed_->setValue(1);speed_->setSuffix(" ×");
    form->addRow("固定 BPM",bpm_);form->addRow("播放倍率",speed_);sl->addLayout(form);
    sl->addSpacing(5);sl->addWidget(label("同键触发检查","section"));auto* timing=new QFormLayout;timing->setSpacing(10);
    hold_=new RangeIntSpinBox("按下时长");hold_->setRange(1,1000);hold_->setValue(30);hold_->setSuffix(" ms");hold_->setObjectName("holdSpin");
    gap_=new RangeIntSpinBox("松开后间隔");gap_->setRange(0,1000);gap_->setValue(20);gap_->setSuffix(" ms");gap_->setObjectName("gapSpin");timing->addRow("按下时长",hold_);timing->addRow("松开后间隔",gap_);sl->addLayout(timing);
    auto invalid=[this](const QString& message){pausePreview();showWarning("参数超出有效范围",message);};
    for(auto* spin:{bpm_,speed_}){static_cast<RangeDoubleSpinBox*>(spin)->rejected=invalid;spin->setToolTip(QString("有效范围：%1～%2%3").arg(spin->minimum()).arg(spin->maximum()).arg(spin->suffix()));}
    for(auto* spin:{hold_,gap_}){static_cast<RangeIntSpinBox*>(spin)->rejected=invalid;spin->setToolTip(QString("有效范围：%1～%2 ms").arg(spin->minimum()).arg(spin->maximum()));}
    auto* hint=label("不同键可同时按下，和弦不计入过密冲突。","muted");hint->setWordWrap(true);sl->addWidget(hint);
    dirty_=label("设置已应用","muted");dirty_->setObjectName("settingsState");sl->addWidget(dirty_);
    apply_=button("应用设置 · 重新转换","primary");apply_->setEnabled(false);sl->addWidget(apply_);sl->addStretch();scroll->setWidget(settings);tabs_->addTab(scroll,"转换设置");
    auto* detailPage=new QWidget;auto* dl=new QVBoxLayout(detailPage);dl->setContentsMargins(16,24,16,20);
    dl->addWidget(label("音符详情","section"));details_=label("点击轨道上的音符，查看原始音高、转换结果与时间。","muted");details_->setObjectName("noteDetails");details_->setWordWrap(true);details_->setTextInteractionFlags(Qt::TextSelectableByMouse);details_->setAlignment(Qt::AlignTop);dl->addWidget(details_,1);tabs_->addTab(detailPage,"音符详情");
    auto* outputScroll=new QScrollArea;outputScroll->setWidgetResizable(true);
    performance_=new PerformancePanel;performance_->setLibrary(library_);outputScroll->setWidget(performance_);tabs_->addTab(outputScroll,"自动演奏");
    ll->addWidget(performance_->playlistControls());performance_->playlistControls()->show();
    connect(apply_,&QPushButton::clicked,this,&MainWindow::applySettings);
    connect(strategy_,qOverload<int>(&QComboBox::currentIndexChanged),this,&MainWindow::markDirty);
    connect(octaveMode_,qOverload<int>(&QComboBox::currentIndexChanged),this,&MainWindow::markDirty);
    connect(tempoMode_,qOverload<int>(&QComboBox::currentIndexChanged),this,[this](int i){bpm_->setEnabled(i==1);markDirty();});
    for(auto* spin:{bpm_,speed_})connect(spin,qOverload<double>(&QDoubleSpinBox::valueChanged),this,&MainWindow::markDirty);
    for(auto* spin:{hold_,gap_})connect(spin,qOverload<int>(&QSpinBox::valueChanged),this,&MainWindow::markDirty);
    center->setMinimumWidth(std::max(center->minimumWidth(),cl->minimumSize().width()));
    workspace_=new WorkbenchArea(left,center,right);outer->addWidget(workspace_,1);
    headerRow->insertWidget(1,workspace_->switches());
    roll_->setFocus(Qt::OtherFocusReason);

    auto* transport=new QFrame;transportPanel_=transport;transport->setObjectName("transport");auto* tl=transportRow_=new QHBoxLayout(transport);tl->setContentsMargins(14,10,14,10);
    play_=button("手碟试听","playButton");play_->setEnabled(false);tl->addWidget(play_);
    transportCore_=new QWidget;transportCore_->setObjectName("transportCore");
    auto* core=new QHBoxLayout(transportCore_);core->setContentsMargins(0,0,0,0);core->setSpacing(8);
    stop_=button("停止","stopButton");stop_->setEnabled(false);stop_->setToolTip("停止播放并回到区间起点");core->addWidget(stop_);
    clock_=new TimeSeekEdit;clock_->setProperty("role","section");clock_->setObjectName("previewClock");core->addWidget(clock_);
    connect(clock_,&TimeSeekEdit::seekRequested,this,&MainWindow::seekPreviewTime);
    core->addWidget(performance_->transportControls());performance_->transportControls()->show();tl->addWidget(transportCore_);
    tl->addStretch();summary_=label("等待导入","muted");
    tl->addWidget(label("音量","muted"));auto* volume=new QSlider(Qt::Horizontal);volume_=volume;volume->setObjectName("volumeSlider");volume->setRange(0,100);volume->setValue(60);volume->setFixedWidth(70);volume->setToolTip("试听音量 60%（0 为静音）");tl->addWidget(volume);
    connect(volume,&QSlider::valueChanged,this,[this,volume](int value){audio_.setVolume(value/100.f);volume->setToolTip(QString("试听音量 %1%（0 为静音）").arg(value));scheduleProjectCheck();});
    auto* diagnostics=button("转换报告","reportButton");tl->addWidget(diagnostics);outer->addWidget(transport);
    connect(diagnostics,&QPushButton::clicked,this,&MainWindow::showDiagnostics);
    connect(play_,&QPushButton::clicked,this,&MainWindow::togglePlayback);
    connect(stop_,&QPushButton::clicked,this,[this]{performance_->stopPerformance();pausePreview(true);});
    statusPanel_=new QWidget;statusPanel_->setObjectName("workbenchStatus");
    auto* statusLine=statusRow_=new QHBoxLayout(statusPanel_);statusLine->setContentsMargins(0,0,0,0);status_=label("就绪 · 支持 SMF 0 / 1 · 本地导入，无需驱动","muted");status_->setObjectName("statusText");status_->setWordWrap(true);statusLine->addWidget(status_,1);
    progress_=new QProgressBar;progress_->setRange(0,0);progress_->setMaximumWidth(120);progress_->setMaximumHeight(5);progress_->hide();statusLine->addWidget(progress_);
    cancelButton_=button("取消导入");cancelButton_->hide();statusLine->addWidget(cancelButton_);connect(cancelButton_,&QPushButton::clicked,this,[this]{if(cancel_){AppLog::instance().write(LogLevel::Info,"MIDI 导入","请求取消导入。");cancel_->store(true);}});
    statusLine->addWidget(summary_);outer->addWidget(statusPanel_);
    connect(workspace_,&WorkbenchArea::transportChanged,this,&MainWindow::setTransportExpanded);
    setTransportExpanded(workspace_->expanded(WorkbenchArea::Transport));
    appSettings_=new SettingsPage;outer->insertWidget(2,appSettings_,1);appSettings_->hide();
    connect(appSettings_,&SettingsPage::openLogsRequested,this,&MainWindow::openLogs);
    connect(performance_,&PerformancePanel::activeChanged,appSettings_,&SettingsPage::setPerformanceActive);
    connect(performance_,&PerformancePanel::keyboardDiscoveryActiveChanged,appSettings_,&SettingsPage::setKeyboardDiscoveryActive);
    connect(appSettings_,&SettingsPage::driverInspectionActiveChanged,performance_,&PerformancePanel::setDriverInspectionActive);
    practicePage_=new PracticePage;outer->insertWidget(2,practicePage_,1);practicePage_->hide();
    connect(practicePage_,&PracticePage::miniModeChanged,this,[this](bool enabled){
        if(enabled){
            clock_->cancelEditing();miniRefresh_.stop();if(mini_)mini_->hide();hide();
        }else if(!closing_&&!isVisible()){
            show();raise();activateWindow();
        }
        updateGlobalShortcuts();
    });
    connect(practicePage_,&PracticePage::miniRestoreRequested,this,&MainWindow::restoreMainWindow);

    connect(performance_,&PerformancePanel::songChangeRequested,this,[this](int row){if(!busy_)library_->setCurrentRow(row);});
    connect(performance_,&PerformancePanel::previewStartRequested,this,[this]{pausePreview(true);startPreview();});
    connect(performance_,&PerformancePanel::songRemoveRequested,this,&MainWindow::removeSong);
    connect(performance_,&PerformancePanel::songMoveRequested,this,&MainWindow::moveSong);
    connect(performance_,&PerformancePanel::sourcePositionChanged,this,[this](double seconds){
        position_=std::clamp(seconds,0.0,currentResult()?currentResult()->duration:0.0);
        roll_->setPlayhead(position_,true);
        // Publish the shared position without feeding it back into the output controller.
        clock_->setPosition(position_,currentResult()?currentResult()->duration:0);
    });
    connect(performance_,&PerformancePanel::startRequested,this,&MainWindow::togglePerformance);
    connect(performance_,&PerformancePanel::projectOptionsChanged,this,&MainWindow::scheduleProjectCheck);
    connect(performance_,&PerformancePanel::outputSelectionRequested,this,[this,outputScroll](QWidget* control,const QString& message){
        if(mini_&&mini_->isVisible())restoreMainWindow();
        if(trackWindow_&&trackWindow_->isVisible())trackWindow_->close();
        if(practicePage_->isVisible()||practicePage_->miniMode())leavePractice();
        if(appSettings_->isVisible())settingsNavigation_->setChecked(false);
        workspace_->reveal(WorkbenchArea::Parameters);
        tabs_->setCurrentWidget(outputScroll);status_->setText(message);
        if(control)outputScroll->ensureWidgetVisible(control,20,30);
    });
    connect(performance_,&PerformancePanel::targetActivationRequested,this,[this]{
        if(!mini_||!mini_->isVisible())openMiniPlayer();
    });
    connect(performance_,&PerformancePanel::activeChanged,this,[this,settings](bool active){
        settings->setEnabled(!active);
        roll_->setEditingEnabled(!active&&!timer_.isActive());if(active){addNote_->setChecked(false);deleteMode_->setChecked(false);}
        updateEditActions();
    });
    connect(performance_,&PerformancePanel::statusChanged,status_,&QLabel::setText);
}

void MainWindow::setTransportExpanded(bool expanded){
    // Keep one clock, one stop action and one performance controller in both
    // layouts. Hiding the transport never calls a seek or a playback method.
    if(expanded){
        if(transportCore_->parentWidget()!=transportPanel_)transportRow_->insertWidget(1,transportCore_);
    }else statusRow_->addWidget(transportCore_);
    performance_->setNavigationVisible(expanded);
    summary_->setVisible(expanded);
    Theme::setStyle(transportCore_,expanded?QString():QStringLiteral("QPushButton {padding:5px 10px;}"));
    transportPanel_->setVisible(expanded);
    transportCore_->show();
}

void MainWindow::showAppSettings(bool show){
    if(show)clock_->cancelEditing();
    if(!show){appSettings_->closeWindows();if(logWindow_)logWindow_->close();}
    if(practicePage_&&(practicePage_->isVisible()||practicePage_->miniMode()))leavePractice();
    if(show&&trackWindow_&&trackWindow_->isVisible())trackWindow_->close();
    workspace_->setVisible(!show);appSettings_->setVisible(show);transportPanel_->setVisible(!show&&workspace_->expanded(WorkbenchArea::Transport));statusPanel_->setVisible(!show);import_->setVisible(!show);
    projectMenu_->setVisible(!show);settingsNavigation_->setText(show?"返回工作台":"设置");
    if(show)setPageHeader("设置中心","点击应用图标，在独立小窗中调整设置。");else setPageHeader();
}
void MainWindow::openLogs(){
    if(!logWindow_){logWindow_=new LogDialog(this);logWindow_->setAttribute(Qt::WA_DeleteOnClose);}
    logWindow_->show();logWindow_->raise();logWindow_->activateWindow();
}
void MainWindow::setPageHeader(const QString& title,const QString& subtitle){
    const bool page=!title.isEmpty();headerLogo_->setVisible(!page);headerPageTitle_->setVisible(page);
    workspace_->switches()->setVisible(!page);headerSubtitle_->setVisible(page);
    static_cast<PageHeaderLabel*>(headerPageTitle_)->setTitle(title);
    headerSubtitle_->setText(subtitle);
}
void MainWindow::openPractice(){
    if(current_<0||busy_||performance_->active()||roll_->isEditing())return;
    if(settingsPending_){showWarning("请先应用参数","转换参数已修改，请先应用设置，再进入歌曲练习。");return;}
    const auto& session=sessions_[current_];
    if(!session.result||!std::any_of(session.result->notes.begin(),session.result->notes.end(),[](const auto& note){return note.target>=0&&note.target<9;})){
        showWarning("暂无可练习音符","当前曲目没有可弹的九键音符，请检查音轨和转换设置。");return;
    }
    if(helpGuideWindow_)helpGuideWindow_->close();
    clock_->cancelEditing();pausePreview();appSettings_->closeWindows();if(logWindow_)logWindow_->close();if(trackWindow_&&trackWindow_->isVisible())trackWindow_->close();
    addNote_->setChecked(false);deleteMode_->setChecked(false);
    practicePage_->setSong(QFileInfo(session.path).completeBaseName(),std::make_shared<Song>(*session.song),
                           std::make_shared<Conversion>(*session.result),session.settings);
    practicePage_->setVolume(volume_->value());
    workspace_->hide();appSettings_->hide();transportPanel_->hide();statusPanel_->hide();import_->hide();projectMenu_->hide();settingsNavigation_->hide();
    setPageHeader(practicePage_->pageTitle(),practicePage_->pageSubtitle());practiceBack_->show();
    practicePage_->show();practicePage_->setFocus();updateGlobalShortcuts();
}
void MainWindow::leavePractice(){
    if(!practicePage_||(!practicePage_->isVisible()&&!practicePage_->miniMode()))return;
    AppLog::instance().write(LogLevel::Info,"跟练","离开歌曲练习，返回工作台。");
    practicePage_->stop();const auto [first,last]=selectedRange();position_=std::clamp(practicePage_->position(),first,last);
    practicePage_->hide();workspace_->show();transportPanel_->setVisible(workspace_->expanded(WorkbenchArea::Transport));statusPanel_->show();import_->show();projectMenu_->show();settingsNavigation_->show();
    practiceBack_->hide();setPageHeader();
    roll_->setPlayhead(position_,true);refreshClock();updateGlobalShortcuts();updateEditActions();
}
void MainWindow::updateShortcuts(){
    updateGlobalShortcuts();
    auto& preferences=Preferences::instance();const ShortcutAction actions[]{ShortcutAction::Undo,ShortcutAction::Redo,ShortcutAction::RedoAlternate};
    for(size_t i=0;i<editorShortcuts_.size();++i){editorShortcuts_[i]->setKey(preferences.shortcut(actions[i]));editorShortcuts_[i]->setAutoRepeat(false);}
    if(fullscreenShortcut_)fullscreenShortcut_->setKey(preferences.shortcut(ShortcutAction::Fullscreen));
    undo_->setToolTip("撤销音符编辑（"+preferences.shortcutText(ShortcutAction::Undo)+"）");redo_->setToolTip("重做音符编辑（"+preferences.shortcutText(ShortcutAction::Redo)+" / "+preferences.shortcutText(ShortcutAction::RedoAlternate)+"）");
    deleteNote_->setToolTip("删除选中音符（"+preferences.shortcutText(ShortcutAction::DeleteNotes)+"），可撤销");
    play_->setToolTip("试听播放 / 暂停（"+preferences.shortcutText(ShortcutAction::Preview)+"），工作台非输入控件获得焦点时生效");
    roll_->setToolTip(preferences.shortcutText(ShortcutAction::RangeLeftToPlayhead)+" 左边界移至蓝色播放标\n"+preferences.shortcutText(ShortcutAction::RangeRightToPlayhead)+" 右边界移至蓝色播放标\n音轨区获得焦点时生效");
    miniPlayerButton_->setToolTip("点击图标进入小窗模式（"+preferences.shortcutText(ShortcutAction::MiniMode)+" 切换）");
    import_->setToolTip("导入 MIDI（"+preferences.shortcutText(ShortcutAction::ImportMidi)+"）\n导入的文件只在本地处理");
    exportMidi_->setToolTip("左键导出完整九键谱（"+preferences.shortcutText(ShortcutAction::ExportMidi)+"），右键导出绿色边界间的所选区间；包含音符编辑与已应用的节奏设置");
    findChild<QAction*>("saveProjectAction")->setText("保存工程\t"+preferences.shortcutText(ShortcutAction::SaveProject));
    findChild<QAction*>("exportProjectAction")->setText("另存为工程…\t"+preferences.shortcutText(ShortcutAction::ExportProject));
    findChild<QAction*>("importProjectAction")->setText("导入工程…\t"+preferences.shortcutText(ShortcutAction::ImportProject));
    addNote_->setToolTip("开启后点击九键行空白位置添加一拍音符（力度 100）；可连续添加，"+preferences.shortcutText(ShortcutAction::CancelEdit)+" 退出。\n添加到显示筛选指定的音轨；显示全部时优先使用最近选择的可播放音轨。");
    if(trackWindow_){if(auto* hint=trackWindow_->findChild<QLabel*>("trackShortcutHint"))hint->setText(preferences.shortcutText(ShortcutAction::Preview)+" 试听 / 暂停 · Esc 返回工作台 · "+preferences.shortcutText(ShortcutAction::Fullscreen)+" 切换全屏");if(auto* full=trackWindow_->findChild<QPushButton*>("trackFullscreenButton"))full->setText("切换全屏 · "+preferences.shortcutText(ShortcutAction::Fullscreen));}
    if(current_>=0)showNote(roll_->selectedSource());
}
void MainWindow::updateGlobalShortcuts(){
    bool inhibited=closing_||!guideTopicId_.isEmpty()||QApplication::activeModalWidget()||QApplication::activePopupWidget();
    const bool practicing=practicePage_&&(practicePage_->isVisible()||practicePage_->miniMode());
    for(auto* focus=QApplication::focusWidget();focus;focus=focus->parentWidget())if(qobject_cast<QKeySequenceEdit*>(focus)||qobject_cast<TimeSeekEdit*>(focus)){inhibited=true;break;}
    constexpr ShortcutAction actions[]{ShortcutAction::PerformancePrevious,ShortcutAction::PerformanceNext,ShortcutAction::MiniMode};
    auto& preferences=Preferences::instance();
    // Release all changed combinations first so users can swap two bindings.
    for(size_t i=0;i<globalShortcuts_.size();++i)if(inhibited||(practicing&&i<2)||globalShortcuts_[i]->key()!=preferences.shortcut(actions[i]))globalShortcuts_[i]->disable();
    if(inhibited)return;
    for(size_t i=0;i<globalShortcuts_.size();++i){
        if(practicing&&i<2)continue;
        QString error;if(!globalShortcuts_[i]->enable(preferences.shortcut(actions[i]),error))status_->setText(error);
    }
}
void MainWindow::toggleMiniPlayer(){
    if(busy_||!guideTopicId_.isEmpty()||roll_->isEditing()||QApplication::activeModalWidget()||QApplication::activePopupWidget())return;
    if((practicePage_&&practicePage_->miniMode())||(mini_&&mini_->isVisible()))restoreMainWindow();else openMiniPlayer();
}
void MainWindow::togglePerformance(){
    if(busy_)return;
    const bool wasMini=mini_&&mini_->isVisible();
    if(!performance_->active()){
        pausePreview();if(current_<0||!validateParameters())return;
        if(!performance_->ensureOutputReady())return;
        if(settingsPending_)applySettings();
    }
    miniPerformance_=true;performance_->startPerformance();
    if(!wasMini&&!performance_->active()&&mini_&&mini_->isVisible())restoreMainWindow();
    syncMiniPlayer();
}
void MainWindow::openMiniPlayer(){
    if(busy_||!guideTopicId_.isEmpty()||roll_->isEditing()||QApplication::activeModalWidget()||QApplication::activePopupWidget())return;
    if(helpGuideWindow_)helpGuideWindow_->close();
    if(practicePage_&&(practicePage_->isVisible()||practicePage_->miniMode())){
        if(!practicePage_->miniMode())practicePage_->enterMiniMode(screen());
        return;
    }
    clock_->cancelEditing();
    appSettings_->closeWindows();if(logWindow_)logWindow_->close();
    if(trackWindow_&&trackWindow_->isVisible())trackWindow_->close();
    if(!mini_){
        mini_=new MiniPlayer(library_);
        connect(mini_,&MiniPlayer::restoreRequested,this,&MainWindow::restoreMainWindow);
        connect(mini_,&MiniPlayer::quitRequested,this,&MainWindow::quitFromMiniPlayer);
        connect(mini_,&MiniPlayer::sourceRequested,this,[this](bool output){
            if(busy_||miniPerformance_==output){syncMiniPlayer();return;}
            pausePreview();performance_->stopPerformance();miniPerformance_=output;QSettings().setValue("miniPlayer/performance",output);syncMiniPlayer();
        });
        connect(mini_,&MiniPlayer::playRequested,this,[this]{if(miniPerformance_)togglePerformance();else togglePlayback();syncMiniPlayer();});
        connect(mini_,&MiniPlayer::navigateRequested,performance_,&PerformancePanel::navigateSong);
        connect(mini_,&MiniPlayer::modeRequested,performance_,&PerformancePanel::cyclePlayMode);
        connect(mini_,&MiniPlayer::moveRequested,this,&MainWindow::moveSong);
        connect(mini_,&MiniPlayer::removeRequested,this,&MainWindow::removeSong);
        connect(mini_,&MiniPlayer::songPlayRequested,this,[this](int row){
            if(busy_||row<0||row>=static_cast<int>(sessions_.size()))return;
            performance_->stopPerformance();pausePreview();
            library_->setCurrentRow(row);miniSeekResume_=false;miniSeekSong_.reset();
            position_=selectedRange().first;roll_->setPlayhead(position_);refreshClock();
            if(miniPerformance_)togglePerformance();else startPreview();
            syncMiniPlayer();
        });
        connect(mini_,&MiniPlayer::volumeRequested,volume_,&QSlider::setValue);
        connect(mini_,&MiniPlayer::seekStarted,this,[this]{
            miniSeekResume_=false;miniSeekSong_.reset();
            if(busy_||current_<0)return;
            miniSeekPerformance_=miniPerformance_;miniSeekSong_=sessions_[current_].song;
            if(miniSeekPerformance_)performance_->beginSeek();
            else {miniSeekResume_=timer_.isActive();pausePreview();}
        });
        connect(mini_,&MiniPlayer::seekRequested,this,[this](double seconds){
            const bool sameSong=current_>=0&&miniSeekSong_==sessions_[current_].song;
            const bool resume=miniSeekResume_&&sameSong;
            miniSeekResume_=false;miniSeekSong_.reset();
            if(!sameSong||miniSeekPerformance_!=miniPerformance_)return;
            if(busy_||!currentResult()||!std::isfinite(seconds))return;
            if(miniSeekPerformance_){
                if(performance_->active())performance_->seekPerformance(seconds);
                else {const auto [first,last]=selectedRange();position_=std::clamp(seconds,first,last);roll_->setPlayhead(position_);refreshClock();}
                syncMiniPlayer();return;
            }
            if(performance_->active())return;
            pausePreview();position_=std::clamp(seconds,0.0,currentResult()->duration);roll_->setPlayhead(position_);refreshClock();
            if(resume)startPreview();syncMiniPlayer();
        });
    }
    if(performance_->active())miniPerformance_=true;else if(timer_.isActive())miniPerformance_=false;
    mini_->present(screen());syncMiniPlayer();miniRefresh_.start();hide();
}
void MainWindow::restoreMainWindow(){
    if(practicePage_&&practicePage_->miniMode())practicePage_->leaveMiniMode();
    miniRefresh_.stop();show();raise();activateWindow();if(mini_)mini_->hide();
    if(practicePage_&&practicePage_->isVisible())practicePage_->setFocus();
}
void MainWindow::syncMiniPlayer(){
    if(!mini_||!mini_->isVisible())return;
    if(performance_->active())miniPerformance_=true;else if(timer_.isActive())miniPerformance_=false;
    MiniPlayerState s;s.title=current_>=0?QFileInfo(sessions_[current_].path).completeBaseName():"尚无曲目";
    s.performance=miniPerformance_;s.position=position_;s.duration=currentResult()?currentResult()->duration:0;s.busy=busy_;s.volume=volume_->value();
    std::tie(s.rangeFirst,s.rangeLast)=selectedRange();s.mode=performance_->playMode();s.modeEnabled=performance_->canChangePlayMode();s.seekEnabled=current_>=0;
    s.detail=status_->text();s.canPlay=current_>=0&&(miniPerformance_||play_->isEnabled());
    s.outputReady=performance_->active()||performance_->outputReady();
    if(miniPerformance_){
        const auto snapshot=performance_->snapshot();s.playing=performance_->active()&&(snapshot.state==PerformanceState::Playing||snapshot.state==PerformanceState::Countdown);
        QString state="待演奏";
        switch(snapshot.state){
        case PerformanceState::Countdown:state=QString("倒计时 %1 秒").arg(static_cast<int>(std::ceil(snapshot.countdown)));break;
        case PerformanceState::Playing:state="演奏中";break;
        case PerformanceState::Paused:state="已暂停";break;
        case PerformanceState::Finished:state="已完成";break;
        case PerformanceState::Stopped:state="已终止";break;
        case PerformanceState::Failed:state="输出失败";break;
        default:break;
        }
        if(!performance_->active()&&!performance_->outputReady())state="待设置输出";
        s.status="自动演奏 · "+state;s.detail=performance_->statusText();
    }else{s.playing=timer_.isActive();s.status=s.playing?"本地试听 · 播放中":"本地试听 · 已暂停";}
    if(current_<0)s.status="返回主窗口导入 MIDI";if(busy_)s.status="正在导入…";mini_->setState(s);
}
void MainWindow::quitFromMiniPlayer(){
    // All exit paths use closeEvent; quit() would bypass a cancelled save prompt.
    // QWidget::close records visibility before closeEvent, so restore first
    // to let lastWindowClosed end the application after an accepted close.
    if((practicePage_&&practicePage_->miniMode())||(mini_&&mini_->isVisible()))restoreMainWindow();
    close();
}

void MainWindow::openTrackWindow() {
    if(trackWindow_&&trackWindow_->isVisible()){trackWindow_->raise();trackWindow_->activateWindow();return;}
    if(busy_||roll_->isEditing())return;
    if(!trackWindow_) {
        trackWindow_=new QWidget(this,Qt::Window);trackWindow_->setObjectName("trackWindow");Theme::prepareWindow(trackWindow_);
        trackWindow_->setProperty("wallpaperTint",.28);auto* wallpaper=new WallpaperLayer(trackWindow_);wallpaper->lower();wallpaper->show();
        trackWindow_->setWindowTitle("九键轨道 · 播放与编辑");trackWindow_->setMinimumSize(960,600);trackWindow_->resize(1280,800);
        auto* layout=new QVBoxLayout(trackWindow_);layout->setContentsMargins(16,12,16,12);layout->setSpacing(10);
        auto* bar=new QHBoxLayout;bar->addWidget(label("轨道工作台","section"));
        auto* shortcutHint=label({},"muted");shortcutHint->setObjectName("trackShortcutHint");bar->addWidget(shortcutHint);bar->addStretch();
        auto* fullscreen=button("切换全屏","trackFullscreenButton");bar->addWidget(fullscreen);layout->addLayout(bar);
        auto toggleFullscreen=[this]{if(trackWindow_->isFullScreen())trackWindow_->showNormal();else trackWindow_->showFullScreen();};
        connect(fullscreen,&QPushButton::clicked,this,toggleFullscreen);
        auto* shortcut=new QShortcut(Preferences::instance().shortcut(ShortcutAction::Fullscreen),trackWindow_);fullscreenShortcut_=shortcut;shortcut->setAutoRepeat(false);
        connect(shortcut,&QShortcut::activated,this,toggleFullscreen);
        updateShortcuts();
        editorPlaceholder_=new QWidget;editorPlaceholder_->setMinimumWidth(490);
        auto* placeholderLayout=new QVBoxLayout(editorPlaceholder_);placeholderLayout->addStretch();
        auto* info=label("音符轨道已在独立窗口打开\n可继续在此切换曲目和调整转换设置","muted");info->setAlignment(Qt::AlignCenter);placeholderLayout->addWidget(info);
        auto* activate=button("前往轨道窗口","activateTrackWindowButton");placeholderLayout->addWidget(activate);
        connect(activate,&QPushButton::clicked,this,&MainWindow::openTrackWindow);
        auto* restore=button("将轨道放回主界面","restoreTrackButton");placeholderLayout->addWidget(restore);
        connect(restore,&QPushButton::clicked,trackWindow_,&QWidget::close);placeholderLayout->addStretch();
    }
    // Move the live editor and transport together: history, selection, shortcuts and audio keep their state.
    workspace_->replaceEditor(editorPlaceholder_);
    auto* layout=static_cast<QVBoxLayout*>(trackWindow_->layout());
    layout->addWidget(editorPanel_,1);layout->addWidget(transportPanel_);layout->addWidget(statusPanel_);
    editorPanel_->show();transportPanel_->setVisible(workspace_->expanded(WorkbenchArea::Transport));statusPanel_->show();
    editorTools_->setDetached(true);
    trackWindow_->showFullScreen();trackWindow_->raise();trackWindow_->activateWindow();roll_->setFocus();
}
void MainWindow::restoreTrackPanel() {
    if(!trackWindow_||editorPanel_->window()!=trackWindow_)return;
    workspace_->replaceEditor(editorPanel_);
    // Retain the placeholder under the main window so it is also destroyed on application exit.
    editorPlaceholder_->setParent(centralWidget());editorPlaceholder_->hide();
    outerLayout_->addWidget(transportPanel_);outerLayout_->addWidget(statusPanel_);
    transportPanel_->setVisible(workspace_->expanded(WorkbenchArea::Transport));statusPanel_->show();
    editorTools_->setDetached(false);
    updateEditActions();
    raise();activateWindow();roll_->setFocus();
}
bool MainWindow::eventFilter(QObject* watched,QEvent* event) {
    if(watched==trackWindow_&&event->type()==QEvent::Close)restoreTrackPanel();
    if(event->type()==QEvent::ShortcutOverride||event->type()==QEvent::KeyPress||event->type()==QEvent::KeyRelease){
        auto* widget=qobject_cast<QWidget*>(watched);auto* key=static_cast<QKeyEvent*>(event);
        // The popup uses Space for solo and Escape for closing, even in the detached editor.
        if(filter_&&widget&&widget->window()->windowType()==Qt::Popup&&widget->window()->parentWidget()==filter_)return false;
        // Settings windows own their input, including Space on buttons and shortcut capture.
        if(widget&&((appSettings_&&appSettings_->isAncestorOf(widget)&&(widget->window()!=this||key->key()==Qt::Key_Space))||
                    (logWindow_&&widget->window()==logWindow_)||
                    (helpGuideWindow_&&widget->window()==helpGuideWindow_)))return QMainWindow::eventFilter(watched,event);
        // The editor owns standard clipboard keys, even when a custom app shortcut uses them.
        if(roll_&&widget&&(widget==roll_||roll_->isAncestorOf(widget))&&
           (key->matches(QKeySequence::Copy)||key->matches(QKeySequence::Cut)||key->matches(QKeySequence::Paste)))return false;
    }
    if(!closing_&&!closePromptOpen_&&!QApplication::activeModalWidget()&&!QApplication::activePopupWidget()&&
       (event->type()==QEvent::ShortcutOverride||event->type()==QEvent::KeyPress||event->type()==QEvent::KeyRelease)){
        auto* widget=qobject_cast<QWidget*>(watched);auto* key=static_cast<QKeyEvent*>(event);
        if(widget&&(widget->window()==this||(trackWindow_&&widget->window()==trackWindow_))){
            // Shortcut editors must receive the combination instead of opening a file dialog.
            bool capturing=false,typing=false;
            for(auto* input=keyReceiver(widget);input;input=input->parentWidget()){
                if(qobject_cast<QKeySequenceEdit*>(input)){capturing=true;break;}
                if(qobject_cast<QLineEdit*>(input)||qobject_cast<QAbstractSpinBox*>(input)
                   ||qobject_cast<QTextEdit*>(input)||qobject_cast<QPlainTextEdit*>(input))typing=true;
            }
            if(!capturing&&!typing&&!busy_&&!roll_->isEditing()&&guideTopicId_.isEmpty()
               &&workspace_->isVisible()&&workspace_->handleShortcut(key,widget->window()==trackWindow_))return true;
            if(!capturing)for(const auto action:{ShortcutAction::ExportMidi,ShortcutAction::SaveProject,ShortcutAction::ExportProject,ShortcutAction::ImportMidi,ShortcutAction::ImportProject}){
                if(!matchesShortcut(action,key))continue;
                key->accept();
                if(event->type()==QEvent::KeyPress&&!key->isAutoRepeat()&&!busy_&&!closeAfterImport_&&!roll_->isEditing()){
                    switch(action){
                    case ShortcutAction::ExportMidi:exportCurrentMidi();break;
                    case ShortcutAction::SaveProject:saveWorkbenchProject(false);break;
                    case ShortcutAction::ExportProject:exportWorkbenchProject();break;
                    case ShortcutAction::ImportMidi:importMidiFiles();break;
                    case ShortcutAction::ImportProject:importWorkbenchProject();break;
                    default:break;
                    }
                }
                return true;
            }
        }
    }
    if(!closing_&&!QApplication::activeModalWidget()&&!QApplication::activePopupWidget()&&
       (event->type()==QEvent::ShortcutOverride||event->type()==QEvent::KeyPress||event->type()==QEvent::KeyRelease)){
        auto* widget=qobject_cast<QWidget*>(watched);auto* key=static_cast<QKeyEvent*>(event);
        if(widget&&key->key()==Qt::Key_Escape&&key->modifiers()==Qt::NoModifier){
            const auto* window=widget->window();
            if(key->isAutoRepeat()&&(window==this||window==trackWindow_)){
                // Holding Escape after returning must not clear the selection.
                key->accept();return true;
            }
            const bool track=trackWindow_&&trackWindow_->isVisible()&&window==trackWindow_;
            const bool practice=window==this&&practicePage_&&practicePage_->isVisible();
            const bool settings=window==this&&appSettings_->isVisible();
            if(window==this&&!practice&&!settings&&event->type()==QEvent::KeyPress&&workspace_->dismissDrawer()){
                key->accept();return true;
            }
            if(track||practice||settings){
                // Reserve Escape before editable controls or custom shortcuts
                // consume it. Returning must not submit an unfinished time.
                key->accept();
                if(event->type()==QEvent::KeyPress&&!key->isAutoRepeat()){
                    if(track){clock_->cancelEditing();addNote_->setChecked(false);editorPanel_->hide();trackWindow_->close();}
                    else if(practice)leavePractice();
                    else settingsNavigation_->setChecked(false);
                }
                return true;
            }
        }
    }
    if(practicePage_&&(practicePage_->isVisible()||practicePage_->miniMode()))return QMainWindow::eventFilter(watched,event);
    if(!closing_&&(event->type()==QEvent::ShortcutOverride||event->type()==QEvent::KeyPress||event->type()==QEvent::KeyRelease)){
        auto* widget=qobject_cast<QWidget*>(watched);auto* key=static_cast<QKeyEvent*>(event);
        const auto* window=widget?widget->window():nullptr;
        const bool playbackWindow=widget&&(window==this||window==trackWindow_||window==mini_);
        bool ownedWindow=playbackWindow;
        for(auto* parent=widget;!ownedWindow&&parent;parent=parent->parentWidget())ownedWindow=parent==this||parent==mini_;
        if(widget&&ownedWindow){
            const bool preview=matchesShortcut(ShortcutAction::Preview,key);
            if(key->key()==Qt::Key_Space||(preview&&playbackWindow)){
                // Space on a guided output selector operates the field or its
                // refresh button. It must not start preview behind the popup.
                if(performance_->isAncestorOf(keyReceiver(widget)))return false;
                // Text entry and shortcut capture keep their normal key handling.
                for(auto* input=keyReceiver(widget);input;input=input->parentWidget())if(qobject_cast<QLineEdit*>(input)||qobject_cast<QAbstractSpinBox*>(input)||qobject_cast<QKeySequenceEdit*>(input)||qobject_cast<QTextEdit*>(input)||qobject_cast<QPlainTextEdit*>(input))return false;
                // Reserve press and release so a focused button never sees Space.
                key->accept();
                const bool auditionSurface=(window==this&&!appSettings_->isVisible())||window==trackWindow_||(window==mini_&&!miniPerformance_);
                if(event->type()==QEvent::KeyPress&&!key->isAutoRepeat()&&preview&&auditionSurface&&!busy_&&!roll_->isEditing()&&!performance_->active()&&!QApplication::activeModalWidget()){
                    togglePlayback();syncMiniPlayer();
                }
                return true;
            }
        }
    }
    return QMainWindow::eventFilter(watched,event);
}
void MainWindow::closeEvent(QCloseEvent* event) {
    finishHelpGuide();if(helpGuideWindow_)helpGuideWindow_->close();
    if(closing_){QMainWindow::closeEvent(event);return;}
    if(closePromptOpen_){event->ignore();return;}
    if(busy_){
        AppLog::instance().write(LogLevel::Info,"应用","请求退出，先取消正在进行的 MIDI 导入。");
        closeAfterImport_=true;if(cancel_)cancel_->store(true);
        status_->setText("正在取消 MIDI 导入，完成后确认是否保存当前工程…");event->ignore();return;
    }
    const QScopedValueRollback<bool> promptGuard(closePromptOpen_,true);
    clock_->cancelEditing();
    if((practicePage_&&practicePage_->miniMode())||(mini_&&mini_->isVisible()))restoreMainWindow();
    if(practicePage_)practicePage_->stop();
    performance_->stopPerformance();pausePreview();
    roll_->setEditingEnabled(false); // Cancel an unfinished drag before capturing committed edits.
    if(hasUnsavedProjectChanges()){
        QMessageBox prompt(QMessageBox::Question,"保存工程后退出？","当前工程有未保存的修改。\n是否保存曲目、转换参数和编辑记录后退出？",QMessageBox::Save|QMessageBox::Discard|QMessageBox::Cancel,roll_->window());
        prompt.setObjectName("saveProjectOnExitPrompt");prompt.setTextFormat(Qt::PlainText);
        prompt.button(QMessageBox::Save)->setText("保存并退出");prompt.button(QMessageBox::Discard)->setText("不保存退出");prompt.button(QMessageBox::Cancel)->setText("取消");
        prompt.setDefaultButton(QMessageBox::Save);prompt.setEscapeButton(QMessageBox::Cancel);
        const auto choice=prompt.exec();
        AppLog::instance().write(LogLevel::Info,"工程",choice==QMessageBox::Save?"退出前选择保存工程。":choice==QMessageBox::Discard?"退出前选择放弃未保存修改。":"取消退出。");
        if((choice!=QMessageBox::Save&&choice!=QMessageBox::Discard)||(choice==QMessageBox::Save&&!saveWorkbenchProject(false))){
            event->ignore();roll_->setEditingEnabled(true);updateGlobalShortcuts();updateEditActions();return;
        }
    }
    closing_=true;for(auto* shortcut:globalShortcuts_)shortcut->disable();
    workspace_->savePanelState();
    AppLog::instance().write(LogLevel::Info,"应用","确认退出，正在停止播放并释放资源。");
    if(practicePage_)practicePage_->stop();
    performance_->stopPerformance();
    miniRefresh_.stop();audio_.pause();timer_.stop();if(mini_)mini_->hide();
    if(trackWindow_)trackWindow_->close();
    QMainWindow::closeEvent(event);
}

void MainWindow::openFiles(const QStringList& paths){
    if(paths.isEmpty()||busy_||!guideTopicId_.isEmpty()||closing_||closeAfterImport_||closePromptOpen_||QApplication::activeModalWidget())return;
    QStringList midi,projects;
    for(const auto& path:paths){
        const QFileInfo file(path);if(!file.isFile())continue;
        const auto suffix=file.suffix().toLower();
        if(suffix=="rockproj")projects.append(file.absoluteFilePath());
        else if(suffix=="mid"||suffix=="midi")midi.append(file.absoluteFilePath());
    }
    if(!projects.isEmpty()){
        if(projects.size()!=1||!midi.isEmpty()){showWarning("请单独打开工程","工程会替换整个工作台，请每次单独打开一个工程文件。MIDI 文件可批量导入。");return;}
        importProjectFile(projects.front());
    }else if(!midi.isEmpty())importFiles(midi);
    else showWarning("无法打开文件","请选择存在的 MIDI（.mid / .midi）或工作台工程（.rockproj）文件。");
}
void MainWindow::importMidiFiles(){
    if(busy_||closing_||closeAfterImport_||closePromptOpen_||roll_->isEditing())return;
    clock_->cancelEditing();if(practicePage_->isVisible()||practicePage_->miniMode())practicePage_->stop();
    QFileDialog dialog(roll_->window(),"选择 MIDI 文件",{},"MIDI 文件 (*.mid *.midi)");
    dialog.setObjectName("importMidiDialog");dialog.setAcceptMode(QFileDialog::AcceptOpen);dialog.setFileMode(QFileDialog::ExistingFiles);
    if(dialog.exec()==QDialog::Accepted)importFiles(dialog.selectedFiles());
}
void MainWindow::importFiles(const QStringList& paths) {
    if(paths.isEmpty()||busy_||closeAfterImport_||closePromptOpen_)return;
    if(practicePage_&&(practicePage_->isVisible()||practicePage_->miniMode()))leavePractice();
    if(auto* prompt=findChild<QMessageBox*>("importConflictDialog");prompt&&prompt->isVisible())return;
    AppLog::instance().write(LogLevel::Info,"MIDI 导入",QString("开始批量导入 %1 个文件。").arg(paths.size()));
    settingsNavigation_->setChecked(false);
    clock_->cancelEditing();
    performance_->stopPerformance();performance_->setLibraryBusy(true);
    pausePreview();busy_=true;updateHelpGuideAvailability();import_->setEnabled(false);updateEditActions();workspace_->setEnabled(false);editorPanel_->setEnabled(false);progress_->show();cancelButton_->show();
    status_->setText("正在读取 MIDI 并转换九键音符…");cancel_=std::make_shared<std::atomic_bool>(false);
    importWatcher_.setFuture(QtConcurrent::run([paths,cancel=cancel_] {
        std::vector<Loaded> loaded;
        for(const auto& path:paths) {
            if(cancel->load())break;
            Loaded item;item.session.path=path;
            try {
                QFile file(path);
                if(!file.open(QIODevice::ReadOnly))throw std::runtime_error("无法打开文件。");
                if(file.size()>32*1024*1024)throw std::runtime_error("文件超过 32 MB 限制。");
                auto bytes=file.readAll();
                if(file.error()!=QFile::NoError)throw std::runtime_error("文件读取失败。");
                item.session.song=std::make_shared<Song>(parseMidi(bytes.toStdString(),cancel.get()));
                item.session.settings=defaultSettings(*item.session.song);
                item.session.result=std::make_shared<Conversion>(convert(*item.session.song,item.session.settings));
            } catch(const std::exception& e) {item.error=QString::fromUtf8(e.what());}
            loaded.push_back(std::move(item));
        }
        return loaded;
    }));
}
void MainWindow::promptImportConflicts(int firstImported){
    std::vector<std::shared_ptr<Song>> affected;int conflicts=0,notes=0;
    QStringList names;
    for(int i=firstImported;i<static_cast<int>(sessions_.size());++i){
        const auto& s=sessions_[i];if(!s.result->conflicts)continue;
        affected.push_back(s.song);conflicts+=s.result->conflicts;
        notes+=static_cast<int>(resolveSameKeyConflicts(*s.result,s.settings,false).size());
        names<<QFileInfo(s.path).fileName();
    }
    if(affected.empty())return;
    auto* box=new QMessageBox(QMessageBox::Warning,"导入曲目存在同键冲突",
        QString("本次导入的 %1 首曲目存在 %2 处同键过密冲突。\n按当前按下时长与松开间隔，需要处理 %3 个音符。\n\n跳过：保留在“已跳过”行，不参与试听、演奏或导出。\n删除：从当前曲谱移除，可撤销。\n保留：维持原样，消除冲突后才能试听或演奏。\n\n跳过和删除均可通过撤销恢复；原 MIDI 文件不会修改。").arg(affected.size()).arg(conflicts).arg(notes),QMessageBox::NoButton,roll_->window());
    box->setObjectName("importConflictDialog");box->setAttribute(Qt::WA_DeleteOnClose);box->setTextFormat(Qt::PlainText);
    box->setDetailedText(names.join('\n'));box->setWindowModality(Qt::WindowModal);
    Theme::setStyle(box,"QMessageBox {background:#eef3f5;} QLabel {color:#203d4e;}");
    auto* skip=box->addButton("跳过冲突音符",QMessageBox::ActionRole);skip->setObjectName("skipImportConflicts");
    auto* remove=box->addButton("删除冲突音符",QMessageBox::DestructiveRole);remove->setObjectName("deleteImportConflicts");
    auto* keep=box->addButton("保留",QMessageBox::RejectRole);keep->setObjectName("keepImportConflicts");
    box->setDefaultButton(keep);box->setEscapeButton(keep);
    connect(box,&QMessageBox::finished,this,[this,box,skip,remove,affected](int){
        const bool deleting=box->clickedButton()==remove;
        if(!deleting&&box->clickedButton()!=skip)return;
        int changed=0;
        for(auto& s:sessions_){
            if(std::find(affected.begin(),affected.end(),s.song)==affected.end())continue;
            const auto edits=resolveSameKeyConflicts(*s.result,s.settings,deleting);
            QList<EditChange> changes;
            changes.reserve(edits.size());
            for(const auto& [source,edit]:edits){
                std::optional<NoteEdit> before;
                if(auto it=s.edits.find(source);it!=s.edits.end())before=it->second;
                changes.push_back({source,before,edit});s.edits[source]=edit;
            }
            if(changes.empty())continue;
            changed+=static_cast<int>(changes.size());
            s.record(std::move(changes));
            s.result=std::make_shared<Conversion>(convert(*s.song,s.settings,s.edits));
        }
        if(current_>=0)refreshResult(false);
        AppLog::instance().write(LogLevel::Info,"音符编辑",QString("导入冲突处理：%1 %2 个音符。").arg(deleting?"删除":"跳过").arg(changed));
        status_->setText(QString("已%1 %2 个冲突音符，可在对应曲目中撤销。").arg(deleting?"删除":"跳过").arg(changed));
    });
    box->open();
}
void MainWindow::selectSong(int index) {
    if(busy_||index<0||index>=static_cast<int>(sessions_.size()))return;
    clock_->cancelEditing();
    if(practicePage_&&(practicePage_->isVisible()||practicePage_->miniMode()))leavePractice();
    performance_->stopPerformance();
    pausePreview(true);current_=index;updating_=true;deleteMode_->setChecked(false);addNote_->setChecked(false);
    const auto& s=sessions_[index];const auto& settings=s.settings;
    AppLog::instance().write(LogLevel::Info,"曲目库",QString("选择曲目 %1 / %2：%3").arg(index+1).arg(sessions_.size()).arg(QFileInfo(s.path).fileName()));
    editorHeader_->setSongTitle(QFileInfo(s.path).completeBaseName());
    filter_->setTracks(s.song->tracks);
    octaveMode_->setCurrentIndex(settings.autoTranspose?0:1);
    strategy_->setCurrentIndex(settings.nearest?0:1);tempoMode_->setCurrentIndex(settings.fixedTempo?1:0);bpm_->setValue(settings.bpm);speed_->setValue(settings.speed);hold_->setValue(settings.holdMs);gap_->setValue(settings.gapMs);
    updating_=false;settingsPending_=false;dirty_->setText("设置已应用");apply_->setEnabled(true);tabs_->setEnabled(true);
    roll_->setTrackFilter(-1);refreshResult(true);
}
void MainWindow::moveSong(int from,int to){
    if(busy_||from<0||to<0||from>=static_cast<int>(sessions_.size())||to>=static_cast<int>(sessions_.size())||from==to)return;
    performance_->stopPerformance();pausePreview();
    const auto selected=current_>=0?sessions_[current_].song:nullptr;
    const QSignalBlocker blocker(library_);
    if(from<to)std::rotate(sessions_.begin()+from,sessions_.begin()+from+1,sessions_.begin()+to+1);
    else std::rotate(sessions_.begin()+to,sessions_.begin()+from,sessions_.begin()+from+1);
    auto* item=library_->takeItem(from);library_->insertItem(to,item);
    for(int i=0;i<static_cast<int>(sessions_.size());++i)if(sessions_[i].song==selected){current_=i;break;}
    library_->setCurrentRow(current_); // Reorder keeps the same session, edits and playhead.
    performance_->stopPerformance(); // Rebuild navigation history with the new row indexes.
    scheduleProjectCheck();
}
void MainWindow::removeSong(int index){
    if(busy_||index<0||index>=static_cast<int>(sessions_.size()))return;
    AppLog::instance().write(LogLevel::Info,"曲目库","移除曲目："+QFileInfo(sessions_[index].path).fileName());
    clock_->cancelEditing();
    performance_->stopPerformance();pausePreview();
    const bool removedCurrent=index==current_;
    {const QSignalBlocker blocker(library_);
        sessions_.erase(sessions_.begin()+index);delete library_->takeItem(index);
        if(removedCurrent)current_=-1;else if(current_>index)--current_;
        library_->setCurrentRow(removedCurrent?std::min(index,static_cast<int>(sessions_.size())-1):current_);
    }
    if(sessions_.empty())clearSong();
    else if(removedCurrent)selectSong(library_->currentRow());
    else performance_->stopPerformance();
    scheduleProjectCheck();
}
void MainWindow::clearSong(){
    clock_->cancelEditing();
    current_=-1;updating_=true;settingsPending_=false;position_=0;
    {const QSignalBlocker blocker(performance_);performance_->setSong({}, {}, {}, {});}
    filter_->setTracks({});
    deleteMode_->setChecked(false);addNote_->setChecked(false);roll_->setMusic({},{});roll_->setTrackFilter(-1);roll_->setPlayhead(0);
    editorHeader_->clear();summary_->clear();details_->clear();
    octaveInfo_->setText("导入后显示整体移调与八度折叠");dirty_->setText("设置已应用");
    play_->setEnabled(false);stop_->setEnabled(false);apply_->setEnabled(false);tabs_->setEnabled(true);
    status_->setText("曲目库为空，请导入 MIDI。");updating_=false;refreshRange();updateEditActions();refreshClock();
}
void MainWindow::markDirty() {if(!updating_&&current_>=0){settingsPending_=true;dirty_->setText("有未应用设置 · 点击下方应用");scheduleProjectCheck();}}
void MainWindow::showWarning(const QString& title,const QString& message) {
    AppLog::instance().write(title.contains("失败")?LogLevel::Error:LogLevel::Warning,"工作台",title+"："+message);
    if((practicePage_&&practicePage_->miniMode())||(mini_&&mini_->isVisible()))restoreMainWindow();
    status_->setText(message.section('\n',0,0));
    if(auto* existing=findChild<QMessageBox*>("validationWarning");existing&&existing->isVisible()){existing->raise();return;}
    auto* box=new QMessageBox(QMessageBox::Warning,title,message,QMessageBox::Ok,roll_->window());
    box->setObjectName("validationWarning");box->setAttribute(Qt::WA_DeleteOnClose);box->setTextFormat(Qt::PlainText);
    Theme::setStyle(box,"QMessageBox {background:#eef3f5;} QLabel {color:#203d4e;}");
    box->button(QMessageBox::Ok)->setText("知道了");box->setWindowModality(Qt::WindowModal);box->open();
}
bool MainWindow::validateParameters() {
    for(auto* spin:{bpm_,speed_})if(!static_cast<RangeDoubleSpinBox*>(spin)->commitInput())return false;
    for(auto* spin:{hold_,gap_})if(!static_cast<RangeIntSpinBox*>(spin)->commitInput())return false;
    if(auto* warning=findChild<QMessageBox*>("validationWarning");warning&&warning->isVisible())return false;
    return true;
}
void MainWindow::applySettings() {
    if(current_<0||!validateParameters())return;auto& s=sessions_[current_].settings;
    s.autoTranspose=octaveMode_->currentIndex()==0;
    s.nearest=strategy_->currentIndex()==0;s.fixedTempo=tempoMode_->currentIndex()==1;s.bpm=bpm_->value();s.speed=speed_->value();s.holdMs=hold_->value();s.gapMs=gap_->value();
    settingsPending_=false;dirty_->setText("设置已应用");recalculate();
    AppLog::instance().write(LogLevel::Info,"转换",QString("已应用 %1：%2 · BPM %3 · 倍率 %4 · 按下 %5 ms · 间隔 %6 ms · 冲突 %7 处").arg(QFileInfo(sessions_[current_].path).fileName(),s.fixedTempo?"固定速度":"跟随原曲").arg(s.bpm).arg(s.speed).arg(s.holdMs).arg(s.gapMs).arg(sessions_[current_].result->conflicts));
}
void MainWindow::recalculate() {
    if(current_<0)return;
    pausePreview(true);
    auto& s=sessions_[current_];
    s.result=std::make_shared<Conversion>(convert(*s.song,s.settings,s.edits));refreshResult();
}
void MainWindow::applyTrackSettings(Settings settings) {
    auto& s=sessions_[current_];
    if(settings==s.settings)return;
    auto result=std::make_shared<Conversion>(convert(*s.song,settings,s.edits));
    if(timer_.isActive()){
        // Only commit the track changes once the new audio is ready. A range
        // conflict must neither stop the current preview nor change the menu.
        const auto [first,last]=selectedRange(result.get());
        const auto segment=playbackRange(*result,first,last,settings);
        QString error;
        if(!audio_.updatePreview(*s.song,segment,error)){
            status_->setText("音轨未切换 · "+error+" · 保留原试听设置");
            return;
        }
        position_=std::min(last,audio_.position());
    }
    s.settings=std::move(settings);s.result=std::move(result);
    refreshResult();
    if(timer_.isActive()){
        roll_->setPlayhead(position_,true);
        int enabled=0,solos=0;
        for(size_t i=0;i<s.settings.enabled.size();++i)if(s.settings.enabled[i]){
            ++enabled;if(s.settings.solo[i])++solos;
        }
        QString mode="全部音轨已静音";
        if(solos)mode=QString("%1 条音轨独奏").arg(solos);
        else if(enabled)mode=QString("%1 条音轨参与试听").arg(enabled);
        status_->setText("手碟试听中 · "+mode+" · Shift + 点击色块只听该轨");
    }
}
void MainWindow::refreshResult(bool fit) {
    const auto& s=sessions_[current_];const auto& r=*s.result;
    if(auto* item=library_->item(current_))item->setData(Qt::UserRole,r.duration);
    const QSignalBlocker positionBlocker(performance_);
    performance_->setSong(s.song,s.result,s.path,s.settings);
    std::vector<int> added(s.song->tracks.size());int originalCount=0,addedCount=0;
    for(size_t i=0;i<s.song->notes.size();++i) {
        const auto& n=s.song->notes[i];
        if(!n.added){if(!n.derived)++originalCount;continue;}
        if(auto it=s.edits.find(static_cast<int>(i));it!=s.edits.end()&&!it->second.deleted){++added[n.track];++addedCount;}
    }
    editorHeader_->setSummary(*s.song,r,originalCount,addedCount);
    // Adding or pasting into an empty MIDI creates the first track.
    if(filter_->count()!=int(s.song->tracks.size())+1)filter_->setTracks(s.song->tracks);
    filter_->sync(s.settings,added);
    octaveInfo_->setText(QString("已应用：%1，整体 %2 半音\n同音名映射 %3（其中八度折叠 %4），近似替代 %5。")
        .arg(s.settings.autoTranspose?"自动移调":"不整体移调").arg(r.transpose).arg(r.exact).arg(r.octaveFolded).arg(r.approximate));
    roll_->setMusic(s.song,s.result);if(fit)roll_->fitAll();
    summary_->setText(QString("映射 %1 · 手改 %2 · 删除 %3 · 和弦 %4 · 排除 %5").arg(r.exact+r.approximate+r.edited).arg(r.edited).arg(r.deleted).arg(r.chords).arg(r.excluded));
    play_->setToolTip(r.conflicts>0?QString("存在 %1 处同键冲突，需消除后才能试听").arg(r.conflicts):"试听播放 / 暂停（"+Preferences::instance().shortcutText(ShortcutAction::Preview)+"）");
    details_->setText("点击轨道上的音符，查看原始音高、转换结果与时间。");
    if(s.song->notes.empty())status_->setText("文件中没有有效音符，仅包含空轨道或元事件。");
    else status_->setText(QString("%1 次同键重合已合并 · %2 条导入提示 · 编辑即时生效，可撤销；重新转换保留手工修改").arg(r.merged).arg(s.song->warnings.size()));
    if(roll_->selectedSource()>=0)showNote(roll_->selectedSource());
    refreshRange();updateEditActions();refreshClock();
}
bool MainWindow::canChangeTracks() const {
    return !updating_&&current_>=0&&!busy_&&!roll_->isEditing()&&(!performance_||!performance_->active());
}
void MainWindow::togglePlayback() {
    if(busy_)return;
    if(performance_->active())performance_->stopPerformance();
    if(timer_.isActive()){pausePreview();return;}
    startPreview();
}
void MainWindow::startPreview() {
    const auto* r=currentResult();if(!r||!play_->isEnabled())return;
    if(!validateParameters())return;
    if(settingsPending_){showWarning("请先应用参数","转换参数已修改，请先点击“应用设置 · 重新转换”，检查更新后的同键冲突后再试听。");return;}
    const auto [first,last]=selectedRange();if(last<=first)return;
    auto segment=playbackRange(*r,first,last,sessions_[current_].settings);
    if(segment.conflicts>0) {
        showWarning("存在同键冲突，无法试听",QString("所选区间有 %1 处同键过密冲突，已阻止音频播放。\n\n请通过转换报告定位冲突，降低播放倍率、缩短按下时长/松开后间隔，或移动、删除冲突音符。重新转换并消除冲突后再试听。\n不同键的和弦不会阻止播放。").arg(segment.conflicts));return;
    }
    if(position_<first||position_>=last)position_=first;
    QString error;
    if(!audio_.play(*sessions_[current_].song,segment,position_,error,last)){AppLog::instance().write(LogLevel::Error,"试听",error);status_->setText(error);return;}
    AppLog::instance().write(LogLevel::Info,"试听",QString("开始试听 %1：%2 → %3 秒 · 音量 %4%%").arg(QFileInfo(sessions_[current_].path).fileName()).arg(position_,0,'f',2).arg(last,0,'f',2).arg(volume_->value()));
    timer_.start();performance_->setPreviewPlaying(true);deleteMode_->setChecked(false);roll_->setEditingEnabled(false);updateEditActions();
    play_->setText("暂停试听");status_->setText("手碟试听中 · 音符编辑已锁定 · "+Preferences::instance().shortcutText(ShortcutAction::Preview)+" 暂停/继续");
}
void MainWindow::showNote(int source) {
    updateEditActions();
    auto& shortcuts=Preferences::instance();
    if(source<0){details_->setText(QString("空白处拖动框选多个音符。拖动中间移动，拖动两端调整时长，%1 / %2 调整音高，%3 删除。").arg(shortcuts.shortcutText(ShortcutAction::PitchUp),shortcuts.shortcutText(ShortcutAction::PitchDown),shortcuts.shortcutText(ShortcutAction::DeleteNotes)));return;}
    if(roll_->selectedSources().size()>1) {
        details_->setText(QString("已选中 %1 个音符\n\n拖动中间：整体移动时间与音高\n拖动任一两端：批量延长或缩短\n%2 / %3：升降一个九键音级\n%4：批量删除\n%5：撤销整次编辑\n\n音高限于 B（A2）～U（E4），整组到边界即停止。\n\nCtrl 点击增减选择，Shift 点击追加；Ctrl/Shift 框选追加。已跳过音符仅参与删除。").arg(roll_->selectedSources().size()).arg(shortcuts.shortcutText(ShortcutAction::PitchUp),shortcuts.shortcutText(ShortcutAction::PitchDown),shortcuts.shortcutText(ShortcutAction::DeleteNotes),shortcuts.shortcutText(ShortcutAction::Undo)));return;
    }
    if(current_<0)return;const auto& s=sessions_[current_];if(source>=static_cast<int>(s.song->notes.size()))return;
    const auto& n=s.song->notes[source];const auto& m=s.result->notes[source];
    QString target=m.target<0?"未映射":QString("%1  /  %2").arg(QChar(keys[m.target])).arg(noteName(pitches[m.target]));
    QString reason=m.mapping==Mapping::Edited?(n.added?"手工新增（重新转换会保留）":"手工编辑（重新转换会保留）"):m.mapping==Mapping::Deleted?"已手工删除（可撤销）":m.mapping==Mapping::Exact?(pitches[m.target]!=n.pitch+s.result->transpose?"同音名八度折叠":s.result->transpose?"整体移调后准确映射":"原样保留"):m.mapping==Mapping::Approximate?"无同音名，替代为最近音":m.mapping==Mapping::Skipped?"无同音名，按当前策略跳过":"音轨未参与转换";
    if(m.mapping==Mapping::ConflictSkipped)reason=n.added?"粘贴的跳过音符（可撤销，重新转换会保留）":"导入时跳过同键冲突（可撤销，重新转换会保留）";
    if(m.mapping==Mapping::Exact||m.mapping==Mapping::Approximate||m.mapping==Mapping::Skipped)
        reason+=QString("\n整体移调：%1 半音").arg(s.result->transpose);
    if(m.mapping==Mapping::Exact&&pitches[m.target]!=n.pitch+s.result->transpose)
        reason+=QString("\n移调后再折叠：%1 半音").arg(pitches[m.target]-n.pitch-s.result->transpose);
    details_->setText(QString("原始音高\n%1  ·  MIDI %2\n\n目标按键 / 音高\n%3\n\n转换结果\n%4\n\n开始时间     %5 s\n持续时间     %6 s\n原始力度     %7\n\n音轨 %8 / 通道 %9%10")
        .arg(noteName(n.pitch)).arg(n.pitch).arg(target,reason).arg(m.start,0,'f',3).arg(m.duration,0,'f',3).arg(n.velocity)
        .arg(s.song->tracks[n.track].source+1).arg(s.song->tracks[n.track].channel+1)
        .arg(m.target>=0?QString("\n音高偏移     %1 半音%2").arg(pitches[m.target]-n.pitch).arg(m.conflict?"\n\n⚠ 同键重复触发过密":""):""));
    tabs_->setCurrentIndex(1);
}
void MainWindow::showDiagnostics() {
    if(current_<0)return;auto& s=sessions_[current_];
    auto* dialog=new QDialog(roll_->window());Theme::prepareWindow(dialog);dialog->setObjectName("conversionReport");dialog->setAttribute(Qt::WA_DeleteOnClose);dialog->setWindowTitle("转换报告");dialog->resize(900,560);
    Theme::setStyle(dialog,"QDialog#conversionReport {background:#eef3f5;} QDialog#conversionReport QLabel {color:#203d4e;} QTableWidget {background:white; color:#203d4e; alternate-background-color:#f5f9fa; selection-background-color:#d9eeea; selection-color:#203d4e;}");
    auto* layout=new QVBoxLayout(dialog);
    QString warnings;for(const auto& warning:s.song->warnings)warnings+=QString::fromUtf8(warning)+"\n";
    warnings.prepend(QString("整体移调：%1 半音；同音名映射 %2，其中八度折叠 %3（不计入近似替代）。\n").arg(s.result->transpose).arg(s.result->exact).arg(s.result->octaveFolded));
    auto* summary=new QLabel(QString("同音名 %1 · 近似 %2 · 跳过 %3 · 排除 %4 · 同键冲突 %5\n手工编辑 %6 · 手工删除 %7\n%8\n全部音符按开始时间排列；每页显示 200 条。\n双击记录定位音符（已删除或已排除音符仅显示详情）。")
        .arg(s.result->exact).arg(s.result->approximate).arg(s.result->skipped).arg(s.result->excluded).arg(s.result->conflicts).arg(s.result->edited).arg(s.result->deleted).arg(warnings));summary->setWordWrap(true);summary->setTextFormat(Qt::PlainText);layout->addWidget(summary);
    auto* table=new QTableWidget(0,6);table->setObjectName("conversionTable");table->setHorizontalHeaderLabels({"开始 / 秒","原始音","目标音","目标键","音轨","状态"});table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);table->horizontalHeader()->setSectionResizeMode(5,QHeaderView::ResizeToContents);table->setEditTriggers(QAbstractItemView::NoEditTriggers);table->setSelectionBehavior(QAbstractItemView::SelectRows);table->setAlternatingRowColors(true);layout->addWidget(table);
    std::vector<const MappedNote*> ordered;ordered.reserve(s.result->notes.size());
    for(const auto& m:s.result->notes)if(!s.song->notes[m.source].added||s.edits.contains(m.source))ordered.push_back(&m);
    std::stable_sort(ordered.begin(),ordered.end(),[](const auto* a,const auto* b){return a->startTick<b->startTick;});
    constexpr int pageSize=200;
    const int pageCount=std::max(1,(static_cast<int>(ordered.size())+pageSize-1)/pageSize);
    auto* navigation=new QHBoxLayout;
    auto* range=label("","muted");range->setObjectName("reportRecordRange");navigation->addWidget(range);navigation->addStretch();
    auto* first=button("首页","reportFirstPage");auto* previous=button("上一页","reportPreviousPage");
    auto* next=button("下一页","reportNextPage");auto* last=button("末页","reportLastPage");
    for(auto* control:{first,previous,next,last})control->setAutoDefault(false);
    auto* page=new QSpinBox;page->setObjectName("reportPage");page->setRange(1,pageCount);page->setKeyboardTracking(false);
    page->setPrefix("第 ");page->setSuffix(QString(" / %1 页").arg(pageCount));page->setToolTip("输入页码并按回车跳转");page->setEnabled(pageCount>1);
    navigation->addWidget(first);navigation->addWidget(previous);navigation->addWidget(page);navigation->addWidget(next);navigation->addWidget(last);layout->addLayout(navigation);
    // Keep the conversion snapshot alive while later pages reference its notes.
    auto renderPage=[table,range,first,previous,next,last,pageCount,song=s.song,result=s.result,ordered=std::move(ordered)](int value) {
        const int begin=(value-1)*pageSize,end=std::min(begin+pageSize,static_cast<int>(ordered.size()));
        table->setUpdatesEnabled(false);table->clearContents();table->setRowCount(end-begin);
        for(int index=begin;index<end;++index) {
            const auto& m=*ordered[index];const auto& n=song->notes[m.source];const int row=index-begin;
            QString state=m.mapping==Mapping::Deleted?"手工删除":m.mapping==Mapping::Excluded?"音轨已排除":m.mapping==Mapping::Skipped?"无同音名，跳过":m.mapping==Mapping::Edited?"手工编辑":m.mapping==Mapping::Exact?(pitches[m.target]!=n.pitch+result->transpose?"同音名 · 八度折叠":result->transpose?"整体移调 · 准确":"原音准确映射"):"无同音名 · 近似替代";
            if(m.mapping==Mapping::ConflictSkipped)state=n.added?"已跳过（粘贴）":"同键冲突，已跳过";
            if(n.added&&m.mapping==Mapping::Edited)state="手工新增";
            if(m.conflict)state+=" · 同键过密";
            QStringList values{QString::number(m.start,'f',3),noteName(n.pitch),m.target<0?"—":noteName(pitches[m.target]),m.target<0?"—":QString(QChar(keys[m.target])),QString::number(song->tracks[n.track].source+1),state};
            for(int c=0;c<6;++c)table->setItem(row,c,new QTableWidgetItem(values[c]));table->item(row,0)->setData(Qt::UserRole,m.source);
            table->setVerticalHeaderItem(row,new QTableWidgetItem(QString::number(index+1)));
        }
        table->clearSelection();table->setCurrentCell(-1,-1);table->scrollToTop();table->setUpdatesEnabled(true);
        range->setText(ordered.empty()?"共 0 条记录":QString("显示 %1–%2 / %3 条记录").arg(begin+1).arg(end).arg(ordered.size()));
        first->setEnabled(value>1);previous->setEnabled(value>1);next->setEnabled(value<pageCount);last->setEnabled(value<pageCount);
    };
    renderPage(1);connect(page,qOverload<int>(&QSpinBox::valueChanged),dialog,renderPage);
    connect(first,&QPushButton::clicked,dialog,[page]{page->setValue(1);});
    connect(previous,&QPushButton::clicked,dialog,[page]{page->setValue(page->value()-1);});
    connect(next,&QPushButton::clicked,dialog,[page]{page->setValue(page->value()+1);});
    connect(last,&QPushButton::clicked,dialog,[page,pageCount]{page->setValue(pageCount);});
    connect(table,&QTableWidget::cellDoubleClicked,dialog,[this,table,dialog](int row,int){
        int source=table->item(row,0)->data(Qt::UserRole).toInt();filter_->setCurrentIndex(0);roll_->selectSource(source);showNote(source);dialog->accept();
    });
    auto* close=new QDialogButtonBox(QDialogButtonBox::Close);close->button(QDialogButtonBox::Close)->setText("关闭");close->button(QDialogButtonBox::Close)->setAutoDefault(false);connect(close,&QDialogButtonBox::rejected,dialog,&QDialog::reject);layout->addWidget(close);dialog->setModal(true);dialog->show();
}
void MainWindow::exportCurrentMidi(){exportMidiFile(false);}
void MainWindow::exportMidiFile(bool selectedRegion){
    if(current_<0||busy_||performance_->active()||roll_->isEditing())return;
    if(practicePage_->isVisible()||practicePage_->miniMode())practicePage_->stop();pausePreview();
    if(!validateParameters())return;
    if(settingsPending_){showWarning("请先应用参数","转换参数已修改，请先应用设置，再导出当前曲目的 MIDI。");return;}
    const auto& session=sessions_[current_];
    std::string bytes;
    try{
        if(selectedRegion){
            const auto [first,last]=selectedRange();
            bytes=exportMidiRange(*session.song,*session.result,session.settings,
                                 tickAtSeconds(*session.song,session.settings,first),tickAtSeconds(*session.song,session.settings,last));
        }else bytes=exportMidi(*session.song,*session.result,session.settings);
    }
    catch(const std::exception& e){showWarning("导出失败",QString::fromUtf8(e.what()));return;}
    const QFileInfo source(session.path);
    QString directory,error;
    if(!prepareExportDirectory(ExportKind::Midi,directory,error)){
        AppLog::instance().write(LogLevel::Warning,"MIDI 导出",error);
        QMessageBox::warning(roll_->window(),"默认导出目录不可用",error+"\n\n请在保存窗口选择其他位置。");
        directory=QFileInfo(directory).absolutePath();
    }
    QFileDialog dialog(roll_->window(),selectedRegion?"导出所选区间 MIDI":"导出当前曲目 MIDI",directory,"MIDI 文件 (*.mid *.midi)");
    dialog.setObjectName(selectedRegion?"exportMidiRangeDialog":"exportMidiDialog");dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setFileMode(QFileDialog::AnyFile);dialog.setDefaultSuffix("mid");
    dialog.selectFile(source.completeBaseName()+(selectedRegion?"_九键_所选区间.mid":"_九键.mid"));
    if(dialog.exec()!=QDialog::Accepted||dialog.selectedFiles().isEmpty())return;
    const auto path=dialog.selectedFiles().front();QSaveFile file(path);
    if(!file.open(QIODevice::WriteOnly)||file.write(bytes.data(),static_cast<qint64>(bytes.size()))!=static_cast<qint64>(bytes.size())||!file.commit()){
        showWarning("导出失败","无法保存 MIDI："+file.errorString());return;
    }
    rememberExportDirectory(ExportKind::Midi,path);
    AppLog::instance().write(LogLevel::Info,"MIDI 导出",QString("%1导出成功：%2 · %3 字节").arg(selectedRegion?"所选区间":"完整曲目",path).arg(bytes.size()));
    status_->setText(QString(selectedRegion?"已导出所选区间 MIDI：":"已导出当前曲目 MIDI：")+QFileInfo(path).fileName());status_->setToolTip(path);
}
bool MainWindow::currentScoreText(TextScoreFormat format,QString& text){
    if(current_<0||busy_||performance_->active())return false;
    if(!validateParameters())return false;
    if(settingsPending_){showWarning("请先应用参数","转换参数已修改，请先应用设置，再复制或导出当前曲目的文字谱。");return false;}
    const auto& session=sessions_[current_];
    try{
        text=QString::fromUtf8(format==TextScoreFormat::Hand?
            exportHandScore(*session.song,*session.result,session.settings):
            exportKeyScore(*session.song,*session.result,session.settings));
    }catch(const std::exception& e){showWarning("生成文字谱失败",QString::fromUtf8(e.what()));return false;}
    return true;
}
void MainWindow::copyCurrentScore(TextScoreFormat format){
    QString text;if(!currentScoreText(format,text))return;
    QApplication::clipboard()->setText(text);
    AppLog::instance().write(LogLevel::Info,"文字谱",QString("已复制%1：%2").arg(format==TextScoreFormat::Hand?"手弹谱":"键谱",QFileInfo(sessions_[current_].path).fileName()));
    status_->setText(QString("已复制%1：%2 · 可直接粘贴。")
        .arg(format==TextScoreFormat::Hand?"手弹谱":"键谱",QFileInfo(sessions_[current_].path).completeBaseName()));status_->setToolTip({});
}
void MainWindow::exportCurrentScore(TextScoreFormat format){
    QString text;if(!currentScoreText(format,text))return;
    const QString name=format==TextScoreFormat::Hand?"手弹谱":"键谱";
    const QFileInfo source(sessions_[current_].path);
    QFileDialog dialog(roll_->window(),"导出当前曲目"+name,source.absolutePath(),"文本文件 (*.txt)");
    dialog.setObjectName(format==TextScoreFormat::Hand?"exportHandScoreDialog":"exportKeyScoreDialog");
    dialog.setAcceptMode(QFileDialog::AcceptSave);dialog.setFileMode(QFileDialog::AnyFile);dialog.setDefaultSuffix("txt");
    dialog.selectFile(source.completeBaseName()+"_"+name+".txt");
    if(dialog.exec()!=QDialog::Accepted||dialog.selectedFiles().isEmpty())return;
    const auto path=dialog.selectedFiles().front();const auto bytes=text.toUtf8();QSaveFile file(path);
    if(!file.open(QIODevice::WriteOnly)||file.write(bytes)!=bytes.size()||!file.commit()){
        showWarning("导出失败","无法保存 "+name+"："+file.errorString());return;
    }
    status_->setText("已导出"+name+" TXT："+QFileInfo(path).fileName());status_->setToolTip(path);
    AppLog::instance().write(LogLevel::Info,"文字谱","导出成功："+path);
}
ProjectOptions MainWindow::projectOptions() const{
    ProjectOptions p;
    p.current=current_;p.volume=volume_->value();p.playMode=performance_->playMode();
    p.countdown=performance_->countdown();p.activateTarget=performance_->activatesTarget();
    if(settingsPending_&&current_>=0){
        auto draft=sessions_[current_].settings;draft.autoTranspose=octaveMode_->currentIndex()==0;draft.nearest=strategy_->currentIndex()==0;
        draft.fixedTempo=tempoMode_->currentIndex()==1;draft.bpm=bpm_->value();draft.speed=speed_->value();draft.holdMs=hold_->value();draft.gapMs=gap_->value();p.pendingSettings=std::move(draft);
    }
    return p;
}
ProjectState MainWindow::captureProject() const{
    ProjectState p{projectOptions()};
    p.sessions=sessions_;p.position=position_;p.zoom=roll_->zoom();
    if(practicePage_&&(practicePage_->isVisible()||practicePage_->miniMode()))p.position=practicePage_->position();
    for(auto& s:p.sessions)s.song=std::make_shared<Song>(*s.song);
    p.trackFilter=current_<0?-1:filter_->currentData().toInt();p.tab=tabs_->currentIndex();
    p.horizontalScroll=roll_->horizontalScrollBar()->value();p.verticalScroll=roll_->verticalScrollBar()->value();
    p.splitterSizes=workspace_->panelSizes();
    p.selectedSources.assign(roll_->selectedSources().begin(),roll_->selectedSources().end());
    return p;
}
void MainWindow::restoreProject(ProjectState state,bool restoringRecent){
    clock_->cancelEditing();
    if(practicePage_->isVisible()||practicePage_->miniMode())leavePractice();
    if(trackWindow_&&trackWindow_->isVisible())trackWindow_->close();
    settingsNavigation_->setChecked(false);performance_->stopPerformance();pausePreview();
    miniSeekResume_=false;miniSeekSong_.reset();
    busy_=true;performance_->setLibraryBusy(true);clearSong();
    {
        const QSignalBlocker blocker(library_);library_->clear();sessions_=std::move(state.sessions);
        for(const auto& s:sessions_){
            auto* row=new QListWidgetItem(QFileInfo(s.path).completeBaseName()+"\n"+QString("%1 音符 · %2 个音轨").arg(s.song->notes.size()).arg(s.song->tracks.size()));
            row->setToolTip(s.path);row->setSizeHint(QSize(180,66));row->setData(Qt::UserRole,s.result->duration);library_->addItem(row);
        }
        library_->setCurrentRow(state.current);
    }
    busy_=false;performance_->setLibraryBusy(false);
    if(state.current>=0){
        selectSong(state.current);
        filter_->setCurrentIndex(filter_->findData(state.trackFilter));
        const auto [first,last]=selectedRange();position_=std::clamp(state.position,first,last);roll_->setPlayhead(position_);
        roll_->selectSources(std::set<int>(state.selectedSources.begin(),state.selectedSources.end()));
        if(state.pendingSettings){
            const auto& s=*state.pendingSettings;updating_=true;
            octaveMode_->setCurrentIndex(s.autoTranspose?0:1);strategy_->setCurrentIndex(s.nearest?0:1);tempoMode_->setCurrentIndex(s.fixedTempo?1:0);
            bpm_->setValue(s.bpm);speed_->setValue(s.speed);hold_->setValue(s.holdMs);gap_->setValue(s.gapMs);updating_=false;markDirty();
        }
    }
    tabs_->setCurrentIndex(state.tab);volume_->setValue(state.volume);
    while(performance_->playMode()!=state.playMode)performance_->cyclePlayMode();
    performance_->setStartOptions(state.countdown,state.activateTarget);
    workspace_->restorePanelSizes(state.splitterSizes,restoringRecent);
    roll_->setZoom(state.zoom);roll_->horizontalScrollBar()->setValue(state.horizontalScroll);roll_->verticalScrollBar()->setValue(state.verticalScroll);
    refreshClock();updateEditActions();if(current_>=0)showNote(roll_->selectedSource());syncMiniPlayer();
}
void MainWindow::exportWorkbenchProject(){
    saveWorkbenchProject(true);
}
bool MainWindow::hasUnsavedProjectChanges() const{
    return projectNeedsSave_||!savedProject_.matches(sessions_,projectOptions());
}
void MainWindow::scheduleProjectCheck(){
    if(!closing_&&!busy_&&!updating_&&!projectCheck_.isActive())projectCheck_.start();
}
void MainWindow::updateProjectIndicator(){
    if(busy_||updating_)return;
    const bool modified=hasUnsavedProjectChanges();
    projectMenu_->setText(modified?"工程 *":"工程");
    projectMenu_->setProperty("projectModified",modified);
    const auto name=projectPath_.isEmpty()?QString("尚未保存工程"):QFileInfo(projectPath_).fileName();
    projectMenu_->setToolTip(QString("%1%2\n%3保存当前工程，或另存为新工程。")
        .arg(name,modified?" · 有未保存的修改":"",projectPath_.isEmpty()?QString():projectPath_+'\n'));
}
void MainWindow::restoreRecentProject(){
    if(busy_||!sessions_.empty()||!projectPath_.isEmpty())return;
    const auto path=QSettings().value("project/lastPath").toString();
    if(path.isEmpty())return;
    if(!QFileInfo(path).isFile()){
        AppLog::instance().write(LogLevel::Warning,"工程","最近工程不存在，跳过自动恢复："+path);
        status_->setText("最近工程文件不存在，已打开空工作台。可从“工程”菜单重新导入。");return;
    }
    AppLog::instance().write(LogLevel::Info,"工程","自动恢复最近工程："+path);
    importProjectFile(path,true);
}
bool MainWindow::writeWorkbenchProject(const QString& path,ProjectState state,ProjectStorage storage){
    AppLog::instance().write(LogLevel::Info,"工程",QString("开始保存工程：%1 · %2 首曲目 · %3").arg(path).arg(state.sessions.size()).arg(storage==ProjectStorage::Embedded?"内嵌 MIDI":"引用本地 MIDI"));
    QString error;if(!saveProject(path,state,storage,error)){showWarning("保存工程失败",error);return false;}
    // Keep references chosen during export for the next regular save.
    for(size_t i=0;i<sessions_.size()&&i<state.sessions.size();++i){
        sessions_[i].path=state.sessions[i].path;
        if(auto* row=library_->item(static_cast<int>(i))){
            row->setText(QFileInfo(sessions_[i].path).completeBaseName()+"\n"+QString("%1 音符 · %2 个音轨").arg(sessions_[i].song->notes.size()).arg(sessions_[i].song->tracks.size()));row->setToolTip(sessions_[i].path);
        }
    }
    if(current_>=0)editorHeader_->setSongTitle(QFileInfo(sessions_[current_].path).completeBaseName());
    projectPath_=path;projectStorage_=storage;projectNeedsSave_=false;savedProject_.reset(sessions_,projectOptions());
    projectCheck_.stop();updateProjectIndicator();
    rememberExportDirectory(ExportKind::Project,path);
    AppLog::instance().write(LogLevel::Info,"工程","工程保存成功："+path);
    QSettings().setValue("project/lastPath",path);status_->setText(QString("已保存工程：%1 · %2 首曲目").arg(QFileInfo(path).fileName()).arg(state.sessions.size()));status_->setToolTip(path);return true;
}
bool MainWindow::saveWorkbenchProject(bool saveAs){
    if(busy_||performance_->active()||roll_->isEditing())return false;
    clock_->cancelEditing();if(current_>=0&&!validateParameters())return false;
    if(practicePage_->isVisible()||practicePage_->miniMode())practicePage_->stop();pausePreview();
    if(!saveAs&&!projectPath_.isEmpty())return writeWorkbenchProject(projectPath_,captureProject(),projectStorage_);
    auto state=captureProject();ProjectExportDialog options(state,roll_->window());
    if(options.exec()!=QDialog::Accepted)return false;
    const auto paths=options.songPaths();
    for(size_t i=0;i<state.sessions.size();++i){
        if(paths[static_cast<int>(i)].isEmpty()){showWarning("无法导出工程","请为每首曲目保留来源路径或选择 MIDI 文件。");return false;}
        state.sessions[i].path=paths[static_cast<int>(i)];
    }
    QString directory,error;
    if(!prepareExportDirectory(ExportKind::Project,directory,error)){
        AppLog::instance().write(LogLevel::Warning,"工程",error);
        QMessageBox::warning(roll_->window(),"默认导出目录不可用",error+"\n\n请在保存窗口选择其他位置。");
        directory=QFileInfo(directory).absolutePath();
    }
    QFileDialog dialog(roll_->window(),"导出工作台工程",directory,"工作台工程 (*.rockproj)");
    dialog.setObjectName("saveProjectDialog");dialog.setAcceptMode(QFileDialog::AcceptSave);dialog.setFileMode(QFileDialog::AnyFile);dialog.setDefaultSuffix("rockproj");
    dialog.selectFile("project.rockproj");
    if(dialog.exec()!=QDialog::Accepted||dialog.selectedFiles().isEmpty())return false;
    return writeWorkbenchProject(dialog.selectedFiles().front(),std::move(state),options.storage());
}
void MainWindow::importWorkbenchProject(){
    if(busy_||performance_->active()||roll_->isEditing())return;
    clock_->cancelEditing();if(practicePage_->isVisible()||practicePage_->miniMode())practicePage_->stop();
    QFileDialog dialog(roll_->window(),"导入工作台工程",QSettings().value("project/lastPath").toString(),"工作台工程 (*.rockproj)");
    dialog.setObjectName("importProjectDialog");dialog.setAcceptMode(QFileDialog::AcceptOpen);dialog.setFileMode(QFileDialog::ExistingFile);
    if(dialog.exec()==QDialog::Accepted&&!dialog.selectedFiles().isEmpty())importProjectFile(dialog.selectedFiles().front());
}
bool MainWindow::importProjectFile(const QString& path,bool restoringRecent){
    if(busy_||performance_->active()||roll_->isEditing())return false;
    AppLog::instance().write(LogLevel::Info,"工程","开始导入工程："+path);
    ProjectState state;ProjectLoadInfo info;QString error;bool locateCancelled=false;std::map<QString,QString> located;
    const auto locate=[this,&locateCancelled,&located](const QString& expected){
        if(auto it=located.find(expected);it!=located.end())return MissingMidiResolution{MissingMidiAction::Locate,it->second};
        AppLog::instance().write(LogLevel::Warning,"工程","引用 MIDI 无法读取或已变化："+expected);
        QMessageBox prompt(QMessageBox::Warning,"重新定位引用 MIDI","工程引用的 MIDI 找不到或内容已经改变：\n"+expected+"\n\n选择 MIDI：定位同一份原始文件。\n取消当前 MIDI 导入：跳过这一首，继续导入其他曲目。\n直接取消导入：保留当前工作台，结束此次工程导入。",QMessageBox::NoButton,roll_->window());
        prompt.setObjectName("locateProjectMidiPrompt");prompt.setTextFormat(Qt::PlainText);
        auto* choose=prompt.addButton("选择 MIDI",QMessageBox::ActionRole);choose->setObjectName("locateProjectMidi");
        auto* skip=prompt.addButton("取消当前 MIDI 导入",QMessageBox::ActionRole);skip->setObjectName("skipProjectMidi");
        auto* cancel=prompt.addButton("直接取消导入",QMessageBox::RejectRole);cancel->setObjectName("cancelProjectImport");prompt.setDefaultButton(choose);prompt.setEscapeButton(cancel);
        for(;;){
            prompt.exec();
            if(prompt.clickedButton()==skip){AppLog::instance().write(LogLevel::Info,"工程","跳过当前引用 MIDI："+expected);return MissingMidiResolution{MissingMidiAction::Skip,{}};}
            if(prompt.clickedButton()!=choose){AppLog::instance().write(LogLevel::Info,"工程","取消工程导入，保留原工作台。");locateCancelled=true;return MissingMidiResolution{};}
            const auto path=QFileDialog::getOpenFileName(roll_->window(),"重新定位工程 MIDI",QFileInfo(expected).absolutePath(),"MIDI 文件 (*.mid *.midi)");
            if(!path.isEmpty()){AppLog::instance().write(LogLevel::Info,"工程","重新定位 MIDI："+path);located[expected]=path;return MissingMidiResolution{MissingMidiAction::Locate,path};}
            // Cancelling the file picker returns to the three explicit choices.
        }
    };
    if(!loadProject(path,state,error,locate,&info)){
        if(locateCancelled)status_->setText("已取消工程导入，当前工作台保留。");else showWarning("导入工程失败",error);return false;
    }
    if(state.sessions.empty()&&!info.skippedOriginalIndexes.empty()){
        AppLog::instance().write(LogLevel::Warning,"工程","工程中的曲目已全部跳过，保留原工作台。");
        status_->setText("工程中的曲目已全部跳过，当前工作台保留。");return false;
    }
    if(!sessions_.empty()){
        QMessageBox prompt(QMessageBox::Warning,"替换当前工作台",QString("当前工作台有 %1 首曲目。\n导入工程将替换曲目列表、转换参数和全部编辑记录，未保存的工作将丢失。\n\n将导入 %2 首曲目，跳过 %3 首。是否继续？").arg(sessions_.size()).arg(state.sessions.size()).arg(info.skippedOriginalIndexes.size()),QMessageBox::Yes|QMessageBox::Cancel,roll_->window());
        prompt.setObjectName("replaceProjectPrompt");prompt.setTextFormat(Qt::PlainText);prompt.button(QMessageBox::Yes)->setText("覆盖并导入");prompt.button(QMessageBox::Cancel)->setText("取消");prompt.setDefaultButton(QMessageBox::Cancel);prompt.setEscapeButton(QMessageBox::Cancel);
        if(prompt.exec()!=QMessageBox::Yes){AppLog::instance().write(LogLevel::Info,"工程","取消覆盖工作台，工程未导入。");status_->setText("已取消工程导入，当前工作台保留。");return false;}
    }
    restoreProject(std::move(state),restoringRecent);QSettings().setValue("project/lastPath",path);
    projectPath_=path;projectStorage_=info.storage;projectNeedsSave_=info.relocated||!info.skippedOriginalIndexes.empty();
    savedProject_.reset(sessions_,projectOptions());
    projectCheck_.stop();updateProjectIndicator();
    AppLog::instance().write(LogLevel::Info,"工程",QString("工程导入成功：%1 · 共 %2 首 · 跳过 %3 首").arg(path).arg(sessions_.size()).arg(info.skippedOriginalIndexes.size()));
    status_->setText(QString("已导入工程：%1 · 共 %2 首 · 跳过 %3 首 · 播放处于暂停状态").arg(QFileInfo(path).fileName()).arg(sessions_.size()).arg(info.skippedOriginalIndexes.size()));status_->setToolTip(path);return true;
}
void MainWindow::pausePreview(bool reset) {
    bool wasPlaying=timer_.isActive();timer_.stop();audio_.pause();play_->setText("手碟试听");
    if(performance_)performance_->setPreviewPlaying(false);
    roll_->setEditingEnabled(!performance_||!performance_->active());updateEditActions();
    if(wasPlaying&&currentResult()){position_=std::min(selectedRange().second,audio_.position());AppLog::instance().write(LogLevel::Info,"试听",QString("%1 · 位置 %2 秒").arg(audio_.finished()?"试听结束":"暂停试听").arg(position_,0,'f',2));roll_->setPlayhead(position_);status_->setText(audio_.finished()?"试听结束。":"试听已暂停，再次点击可从当前位置继续。");}
    if(reset){position_=selectedRange().first;roll_->setPlayhead(position_);}refreshClock();
}
void MainWindow::refreshClock() {
    clock_->setPosition(position_,currentResult()?currentResult()->duration:0);
    if(performance_){const QSignalBlocker blocker(performance_);performance_->setPreviewPosition(position_);}
}
void MainWindow::seekPreviewTime(double seconds) {
    if(!currentResult()||busy_||roll_->isEditing()||!std::isfinite(seconds))return;
    AppLog::instance().write(LogLevel::Info,"播放",QString("请求跳转到 %1 秒 · %2").arg(seconds,0,'f',2).arg(performance_->active()?"自动演奏":"试听"));
    if(performance_->active()){
        performance_->beginSeek();performance_->seekPerformance(seconds);return;
    }
    const bool resume=timer_.isActive();pausePreview();
    const auto [first,last]=selectedRange();position_=std::clamp(seconds,first,last);
    roll_->setPlayhead(position_,true);refreshClock();
    if(resume&&position_<last)startPreview();
}
void MainWindow::addNote(double start,int target) {
    if(performance_->active())return;
    if(current_<0||busy_||timer_.isActive()||roll_->isEditing()||!std::isfinite(start)||start<0||target<0||target>=9)return;
    auto& s=sessions_[current_];
    if(s.song->notes.size()>=200000){status_->setText("已达到每曲目 20 万音符上限，无法继续添加。");return;}
    int startTick=tickAtSeconds(*s.song,s.settings,start);
    int length=std::max(1,s.song->ppq);
    if(startTick>std::numeric_limits<int>::max()-length){status_->setText("该位置超出可编辑的时间范围。");return;}
    // An empty imported MIDI has no channel tracks. Create a session-only lane.
    if(s.song->tracks.empty()) {
        s.song->tracks.push_back({"手工音轨",0,0,0});s.settings.enabled.push_back(true);s.settings.solo.push_back(false);
    }
    bool anySolo=false;
    for(size_t i=0;i<s.settings.enabled.size();++i)if(s.settings.enabled[i]&&s.settings.solo[i])anySolo=true;
    auto playable=[&](int track){return track>=0&&track<static_cast<int>(s.song->tracks.size())&&s.settings.enabled[track]&&(!anySolo||s.settings.solo[track]);};
    int track=filter_->currentData().toInt();
    if(track<0) {
        track=filter_->preferredTrack();
        if(!playable(track)) {
            track=-1;for(size_t i=0;i<s.song->tracks.size();++i)if(playable(static_cast<int>(i))){track=static_cast<int>(i);break;}
        }
    }
    if(!playable(track)){status_->setText("请先启用目标音轨，并确认它在当前独奏范围内，再添加音符。");return;}
    int source=static_cast<int>(s.song->notes.size());
    s.song->notes.push_back({track,pitches[target],100,startTick,startTick+length,true});
    commitEdits({{source,{startTick,startTick+length,target,false}}});
    roll_->selectSource(source,false);showNote(source);
    status_->setText(QString("已添加 %1 · 一拍 · 力度 100 · 可继续点击添加，Esc 退出").arg(QChar(keys[target])));
}
void MainWindow::editNotes(const std::vector<MappedNote>& notes) {
    if(performance_->active())return;
    if(current_<0||busy_||timer_.isActive()||roll_->isEditing())return;
    const auto& s=sessions_[current_];
    NoteEdits edits;
    for(const auto& n:notes) {
        if(!std::isfinite(n.start)||!std::isfinite(n.duration)||n.start<0||n.duration<=0||n.target<0||n.target>=9)return;
        int startTick=std::min(tickAtSeconds(*s.song,s.settings,n.start),std::numeric_limits<int>::max()-1);
        int endTick=std::max(startTick+1,tickAtSeconds(*s.song,s.settings,n.start+n.duration));
        edits.insert_or_assign(edits.end(),n.source,NoteEdit{startTick,endTick,n.target,false});
    }
    commitEdits(edits);
}
void MainWindow::deleteNotes() {
    if(performance_->active())return;
    if(current_<0||busy_||timer_.isActive()||roll_->isEditing())return;
    const auto& result=*sessions_[current_].result;
    NoteEdits edits;
    for(int source:roll_->selectedSources()) {
        const auto& note=result.notes[source];
        if(note.mapping!=Mapping::Deleted&&note.mapping!=Mapping::Excluded)
            edits.emplace_hint(edits.end(),source,NoteEdit{note.startTick,note.endTick,note.target,true});
    }
    commitEdits(edits);
}
void MainWindow::copyNotes(bool cut) {
    if(current_<0||busy_||timer_.isActive()||performance_->active()||roll_->isEditing())return;
    const auto& session=sessions_[current_];
    int first=std::numeric_limits<int>::max();std::vector<int> sources;
    for(int source:roll_->selectedSources()){
        if(source<0||source>=static_cast<int>(session.result->notes.size()))continue;
        const auto& mapped=session.result->notes[source];
        if(mapped.mapping==Mapping::Deleted||mapped.mapping==Mapping::Excluded)continue;
        sources.push_back(source);first=std::min(first,mapped.startTick);
    }
    if(sources.empty()){status_->setText("请先框选或点选要复制的音符。");return;}
    QJsonArray notes,tracks;std::set<int> includedTracks;NoteEdits deletions;
    for(int source:sources){
        const auto& mapped=session.result->notes[source];const auto& note=session.song->notes[source];
        if(includedTracks.insert(note.track).second){
            const auto& track=session.song->tracks[note.track];
            tracks.append(QJsonArray{note.track,QString::fromLatin1(QByteArray::fromStdString(track.name).toBase64()),track.source,track.channel});
        }
        const bool skipped=mapped.mapping==Mapping::Skipped||mapped.mapping==Mapping::ConflictSkipped;
        int target=mapped.target;
        if(target<0){
            const auto edit=session.edits.find(source);
            target=edit!=session.edits.end()&&edit->second.target>=0?edit->second.target:nearestTarget(note.pitch+session.result->transpose);
        }
        notes.append(QJsonArray{note.track,note.pitch,note.velocity,mapped.startTick-first,mapped.endTick-first,target,skipped});
        deletions[source]={mapped.startTick,mapped.endTick,mapped.target,true};
    }
    const auto bytes=QJsonDocument(QJsonObject{{"version",1},{"ppq",session.song->ppq},{"origin",clipboardOrigin(session.song.get())},{"tracks",tracks},{"notes",notes}}).toJson(QJsonDocument::Compact);
    auto* mime=new QMimeData;mime->setData(noteClipboardMime,bytes);QApplication::clipboard()->setMimeData(mime);
    const auto* saved=QApplication::clipboard()->mimeData();
    if(!saved||saved->data(noteClipboardMime)!=bytes){status_->setText("无法写入剪贴板，音符已保留，请重试。");return;}
    if(cut){
        const double cursor=position_;commitEdits(deletions);
        position_=cursor;roll_->setPlayhead(cursor);refreshClock();
    }
    status_->setText(QString("已%1 %2 个音符 · 在目标位置放置蓝色游标后按 Ctrl+V 粘贴%3").arg(cut?"剪切":"复制").arg(sources.size()).arg(cut?" · 可撤销":""));
}
void MainWindow::pasteNotes() {
    if(current_<0||busy_||timer_.isActive()||performance_->active()||roll_->isEditing()||!std::isfinite(position_))return;
    const auto* mime=QApplication::clipboard()->mimeData();
    if(!mime||!mime->hasFormat(noteClipboardMime))return;
    const auto clipboard=readNoteClipboard(mime->data(noteClipboardMime));
    if(!clipboard){status_->setText("剪贴板中的音符数据无效，请重新复制音符。");return;}
    auto& session=sessions_[current_];
    if(session.song->notes.size()+clipboard->notes.size()>200000){status_->setText("粘贴后将超过每曲目 20 万音符上限，请减少所选音符。");return;}
    bool anySolo=false;
    for(size_t i=0;i<session.song->tracks.size();++i)if(session.settings.enabled[i]&&session.settings.solo[i])anySolo=true;
    auto playable=[&](int track){return track>=0&&track<static_cast<int>(session.song->tracks.size())&&session.settings.enabled[track]&&(!anySolo||session.settings.solo[track]);};
    int fallback=filter_->currentData().toInt();
    if(!playable(fallback))fallback=filter_->preferredTrack();
    if(!playable(fallback)){fallback=-1;for(size_t i=0;i<session.song->tracks.size();++i)if(playable(static_cast<int>(i))){fallback=static_cast<int>(i);break;}}
    const bool emptyTracks=session.song->tracks.empty(),sameSong=clipboard->origin==clipboardOrigin(session.song.get());
    if(fallback<0&&!emptyTracks){status_->setText("请先启用目标音轨，并确认它在当前独奏范围内，再粘贴音符。");return;}
    auto sameTrack=[](const Track& left,const Track& right){return left.name==right.name&&left.source==right.source&&left.channel==right.channel;};
    std::map<int,int> targetTracks;
    for(const auto& [source,track]:clipboard->tracks){
        int destination=-1;
        if(sameSong&&source<static_cast<int>(session.song->tracks.size())&&sameTrack(track,session.song->tracks[source])){
            if(!playable(source)){status_->setText("所复制音符的原音轨已静音或不在独奏范围内，请先启用这些音轨再粘贴。");return;}
            destination=source;
        }else{
            if(source<static_cast<int>(session.song->tracks.size())&&playable(source)&&sameTrack(track,session.song->tracks[source]))destination=source;
            if(destination<0)for(size_t i=0;i<session.song->tracks.size();++i)if(playable(static_cast<int>(i))&&sameTrack(track,session.song->tracks[i])){destination=static_cast<int>(i);break;}
        }
        targetTracks[source]=destination>=0?destination:(emptyTracks?0:fallback);
    }
    const int cursor=tickAtSeconds(*session.song,session.settings,std::max(0.0,position_));
    std::vector<Note> additions;NoteEdits edits;std::set<int> selected;
    additions.reserve(clipboard->notes.size());
    for(const auto& copied:clipboard->notes){
        const auto offset=[&](int tick){return std::llround(double(tick)*session.song->ppq/clipboard->ppq);};
        const qint64 start=qint64(cursor)+offset(copied.start),end=std::max(start+1,qint64(cursor)+offset(copied.end));
        if(start>=std::numeric_limits<int>::max()||end>std::numeric_limits<int>::max()){status_->setText("粘贴位置超出可编辑的时间范围，请将游标向前移动。");return;}
        const int source=static_cast<int>(session.song->notes.size()+additions.size());
        additions.push_back({targetTracks.at(copied.track),copied.pitch,copied.velocity,static_cast<int>(start),static_cast<int>(end),true});
        edits.emplace_hint(edits.end(),source,NoteEdit{static_cast<int>(start),static_cast<int>(end),copied.target,false,copied.skipped});
        selected.insert(selected.end(),source);
    }
    // Keep new source IDs stable so the whole paste uses the existing undo and project format.
    if(emptyTracks){
        session.song->tracks.push_back({"手工音轨",0,0,0});session.settings.enabled.push_back(true);session.settings.solo.push_back(false);
    }
    const double playhead=position_;session.song->notes.insert(session.song->notes.end(),additions.begin(),additions.end());commitEdits(edits);
    position_=playhead;roll_->setPlayhead(playhead);refreshClock();
    roll_->selectSources(std::move(selected),true);showNote(roll_->selectedSource());
    status_->setText(QString("已在蓝色游标处粘贴 %1 个音符 · 保留音高、拍长与相对位置 · 可撤销").arg(additions.size()));
}
void MainWindow::commitEdits(const NoteEdits& edits) {
    if(current_<0)return;auto& s=sessions_[current_];
    QList<EditChange> changes;
    changes.reserve(edits.size());
    for(const auto& [source,edit]:edits) {
        if(source<0||source>=static_cast<int>(s.song->notes.size()))return;
        std::optional<NoteEdit> before;
        if(auto it=s.edits.find(source);it!=s.edits.end())before=it->second;
        if(before&&*before==edit)continue;
        // Rounding a sub-tick movement should not create a spurious edit.
        if(source<static_cast<int>(s.result->notes.size())) {
            const auto& current=s.result->notes[source];
            if(!edit.deleted&&!edit.skipped&&current.target>=0&&current.startTick==edit.startTick&&current.endTick==edit.endTick&&current.target==edit.target)continue;
        }
        changes.push_back({source,before,edit});
    }
    if(changes.empty())return;
    AppLog::instance().write(LogLevel::Debug,"音符编辑",QString("提交 %1 个音符的修改。").arg(changes.size()));
    for(const auto& change:changes)s.edits.insert_or_assign(s.edits.end(),change.source,*change.after);
    s.record(std::move(changes));
    recalculate();
    showNote(roll_->selectedSource());
}
void MainWindow::stepHistory(bool redo) {
    if(performance_->active())return;
    if(current_<0||busy_||timer_.isActive()||roll_->isEditing())return;auto& s=sessions_[current_];
    if((redo&&s.historyCursor==s.history.size())||(!redo&&s.historyCursor==0))return;
    AppLog::instance().write(LogLevel::Debug,"音符编辑",redo?"重做一次编辑。":"撤销一次编辑。");
    const auto& entry=s.history[redo?s.historyCursor++:--s.historyCursor];
    if(entry.before){
        const auto& state=redo?*entry.after:*entry.before;
        // Later undone additions retain their source IDs for a subsequent redo.
        auto restored=state.song;
        if(s.song->notes.size()>restored.notes.size()){
            const auto oldSize=restored.notes.size();restored.notes.insert(restored.notes.end(),s.song->notes.begin()+oldSize,s.song->notes.end());
            for(size_t i=oldSize;i<restored.notes.size();++i)restored.notes[i].added=true;
        }
        if(s.song->tracks.size()>restored.tracks.size())restored.tracks.insert(restored.tracks.end(),s.song->tracks.begin()+restored.tracks.size(),s.song->tracks.end());
        *s.song=std::move(restored);s.edits=state.edits;s.rangeFirst=state.first;s.rangeLast=state.last;recalculate();return;
    }
    const auto& changes=entry.changes;
    std::set<int> selected;
    for(const auto& change:changes) {
        const auto& edit=redo?change.after:change.before;
        if(edit)s.edits.insert_or_assign(s.edits.end(),change.source,*edit);else s.edits.erase(change.source);
        selected.insert(selected.end(),change.source);
    }
    recalculate();roll_->selectSources(std::move(selected),true);showNote(roll_->selectedSource());
}
void MainWindow::updateEditActions() {
    scheduleProjectCheck();
    bool hasSong=current_>=0, editable=hasSong&&!timer_.isActive()&&(!performance_||!performance_->active());
    const auto* r=currentResult();
    // Muting the last track during preview must leave Pause and Stop usable.
    const bool canPreview=timer_.isActive()||(r&&r->exact+r->approximate+r->edited>0);
    play_->setEnabled(canPreview);stop_->setEnabled(canPreview);
    filter_->setChangesEnabled(canChangeTracks());
    projectMenu_->setEnabled(!busy_&&!roll_->isEditing()&&(!performance_||!performance_->active()));
    exportMidi_->setEnabled(hasSong&&!busy_&&(!performance_||!performance_->active()));
    copyHandScore_->setEnabled(exportMidi_->isEnabled());
    copyKeyScore_->setEnabled(exportMidi_->isEnabled());
    practiceButton_->setEnabled(hasSong&&!busy_&&(!performance_||!performance_->active()));
    clock_->setEnabled(hasSong&&!busy_&&!roll_->isEditing());
    resetRange_->setEnabled(editable&&!busy_);
    deleteRange_->setEnabled(editable&&!busy_&&selectedRange().second>selectedRange().first);
    createRange_->setEnabled(deleteRange_->isEnabled());
    addNote_->setEnabled(editable);
    deleteMode_->setEnabled(editable);deleteNote_->setEnabled(editable&&roll_->selectedSource()>=0);
    editorTools_->setSelectionSize(roll_->selectedSources().size());
    undo_->setEnabled(editable&&sessions_[current_].historyCursor>0);
    redo_->setEnabled(editable&&sessions_[current_].historyCursor<sessions_[current_].history.size());
}
std::pair<double,double> MainWindow::selectedRange(const Conversion* replacement) const {
    if(current_<0)return {0,0};const auto& s=sessions_[current_];
    const double duration=replacement?replacement->duration:s.result?s.result->duration:0;
    const double first=std::clamp(secondsAtTick(*s.song,s.settings,s.rangeFirst),0.0,duration);
    const double last=s.rangeLast<0?duration:std::clamp(secondsAtTick(*s.song,s.settings,s.rangeLast),first,duration);
    return {first,last};
}
void MainWindow::refreshRange(){
    const auto [first,last]=selectedRange();
    roll_->setPlaybackRange(first,last);performance_->setPlaybackRange(first,last);
    if(position_<first||position_>last){position_=first;roll_->setPlayhead(position_);}
    refreshClock();updateEditActions();
}
void MainWindow::changeRange(double start,double end){
    if(current_<0||busy_||performance_->active())return;pausePreview();auto& s=sessions_[current_];
    int first=tickAtSeconds(*s.song,s.settings,start),last=tickAtSeconds(*s.song,s.settings,end);
    if(last<=first){refreshRange();return;}
    s.rangeFirst=first;s.rangeLast=end>=s.result->duration-1e-9?-1:last;
    position_=selectedRange().first;roll_->setPlayhead(position_,true);refreshRange();
}
void MainWindow::moveRangeBoundaryToPlayhead(bool left,double seconds){
    if(current_<0||busy_||performance_->active()||roll_->isEditing()||!std::isfinite(seconds))return;
    auto& s=sessions_[current_];if(!s.result||s.result->duration<=0)return;
    const auto [first,last]=selectedRange();
    const int tick=tickAtSeconds(*s.song,s.settings,std::clamp(seconds,0.0,s.result->duration));
    const int firstTick=tickAtSeconds(*s.song,s.settings,first),lastTick=tickAtSeconds(*s.song,s.settings,last);
    if((left&&tick>=lastTick)||(!left&&tick<=firstTick)){
        status_->setText(left?"左边界需早于右边界，请先调整右边界或重置区间。":"右边界需晚于左边界，请先调整左边界或重置区间。");return;
    }
    pausePreview();
    if(left)s.rangeFirst=tick;else s.rangeLast=tick>=tickAtSeconds(*s.song,s.settings,s.result->duration)?-1:tick;
    // Keep the blue marker at the chosen boundary after quantizing to MIDI ticks.
    position_=std::clamp(secondsAtTick(*s.song,s.settings,tick),0.0,s.result->duration);roll_->setPlayhead(position_,true);refreshRange();
    status_->setText(QString("%1边界已移至蓝色播放标 · %2 s").arg(left?"左":"右").arg(position_,0,'f',3));
}
void MainWindow::deleteRange(){
    if(current_<0||busy_||timer_.isActive()||performance_->active()||roll_->isEditing())return;
    auto& s=sessions_[current_];const auto [first,last]=selectedRange();
    const int a=tickAtSeconds(*s.song,s.settings,first),b=tickAtSeconds(*s.song,s.settings,last);if(b<=a)return;
    TimelineState before{*s.song,s.edits,s.rangeFirst,s.rangeLast};
    deleteTimeRange(*s.song,s.edits,a,b);
    s.result=std::make_shared<Conversion>(convert(*s.song,s.settings,s.edits));
    // Keep the handles at their displayed times, including across a tempo splice.
    // Only clamp when the shortened song can no longer contain the old interval.
    s.rangeFirst=tickAtSeconds(*s.song,s.settings,std::min(first,s.result->duration));
    s.rangeLast=s.result->duration>0?tickAtSeconds(*s.song,s.settings,std::min(last,s.result->duration)):-1;
    TimelineState after{*s.song,s.edits,s.rangeFirst,s.rangeLast};
    s.record({std::move(before),std::move(after)});
    pausePreview(true);refreshResult();position_=std::min(first,s.result->duration);roll_->setPlayhead(position_);refreshClock();
    status_->setText(QString("已删除 %1 秒片段，后续音符与变速点已前移；保留区间位置，超出曲尾时收回，可撤销。").arg(last-first,0,'f',2));
}
void MainWindow::createRange(){
    if(current_<0||busy_||timer_.isActive()||performance_->active()||roll_->isEditing())return;
    auto& s=sessions_[current_];const auto [first,last]=selectedRange();
    const int a=tickAtSeconds(*s.song,s.settings,first),b=tickAtSeconds(*s.song,s.settings,last);if(b<=a)return;
    TimelineState before{*s.song,s.edits,s.rangeFirst,s.rangeLast},after=before;
    try{insertBlankRange(after.song,after.edits,a,b);}catch(const std::exception& error){showWarning("无法创建空片段",QString::fromUtf8(error.what()));return;}
    after.first=a;after.last=b;*s.song=after.song;s.edits=after.edits;s.rangeFirst=a;s.rangeLast=b;
    s.record({std::move(before),std::move(after)});
    recalculate();position_=first;roll_->setPlayhead(first,true);refreshClock();
    status_->setText(QString("已插入 %1 秒空片段，后续音符已后移；绿色区间覆盖新空白，可撤销。").arg(last-first,0,'f',2));
}
void MainWindow::dragEnterEvent(QDragEnterEvent* e) {
    if(busy_||!guideTopicId_.isEmpty()||closing_||closePromptOpen_||QApplication::activeModalWidget()||!e->mimeData()->hasUrls())return;
    for(const auto& u:e->mimeData()->urls())if(u.isLocalFile()){
        const QFileInfo file(u.toLocalFile());const auto suffix=file.suffix().toLower();
        if(file.isFile()&&(suffix=="mid"||suffix=="midi"||suffix=="rockproj")){e->acceptProposedAction();break;}
    }
}
void MainWindow::dropEvent(QDropEvent* e) {
    QStringList paths;for(const auto& u:e->mimeData()->urls())if(u.isLocalFile())paths<<u.toLocalFile();
    if(!paths.isEmpty()){openFiles(paths);e->acceptProposedAction();}
}
}
