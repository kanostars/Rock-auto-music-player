#include "performance_panel.h"
#include "playback_icons.h"
#include "theme.h"
#include "workbench_area.h"
#include "app/app_log.h"
#include "app/preferences.h"
#include <QCheckBox>
#include <QComboBox>
#include <QEvent>
#include <QFormLayout>
#include <QFileInfo>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QRandomGenerator>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTimer>
#include <QVariantAnimation>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>
#include <cmath>
#include <limits>
namespace rock {
namespace {
QLabel* text(const QString& value,const char* role){auto* w=new QLabel(value);w->setProperty("role",role);w->setTextFormat(Qt::PlainText);return w;}
QPushButton* button(const QString& value,const char* name){auto* w=new QPushButton(value);w->setObjectName(name);w->setCursor(Qt::PointingHandCursor);return w;}
QString performanceStateName(PerformanceState state){
    switch(state){
    case PerformanceState::Idle:return "空闲";
    case PerformanceState::Countdown:return "开始倒计时";
    case PerformanceState::Playing:return "正在演奏";
    case PerformanceState::Paused:return "演奏暂停";
    case PerformanceState::Finished:return "演奏完成";
    case PerformanceState::Stopped:return "演奏终止";
    case PerformanceState::Failed:return "演奏失败";
    }
    return {};
}
}
// Paint over the current row without changing the combo's margins, focus
// policy or hit area. Animating this small rectangle avoids restyling the page.
class OutputHighlight final:public QWidget {
public:
    explicit OutputHighlight(QWidget* parent):QWidget(parent){
        setObjectName("performanceOutputHighlight");
        setAttribute(Qt::WA_TransparentForMouseEvents);setAttribute(Qt::WA_NoSystemBackground);
        hide();
        pulse_.setDuration(720);pulse_.setLoopCount(2);
        pulse_.setKeyValues({{0.,0.},{.5,1.},{1.,0.}});
        pulse_.setEasingCurve(QEasingCurve::InOutSine);
        connect(&pulse_,&QVariantAnimation::valueChanged,this,[this]{update();});
    }
    void pointTo(QWidget* target,bool animate=true){
        pulse_.stop();pulse_.setCurrentTime(0);
        if(target_)target_->removeEventFilter(this);
        target_=target;
        if(!target_){hide();return;}
        target_->installEventFilter(this);
        align();raise();show();update();
        if(animate&&Theme::currentThemeId()!="high-contrast")pulse_.start();
    }
protected:
    bool eventFilter(QObject* watched,QEvent* event) override{
        if(watched==target_&&(event->type()==QEvent::Resize||event->type()==QEvent::Move))align();
        return QWidget::eventFilter(watched,event);
    }
    void paintEvent(QPaintEvent*) override{
        const double phase=pulse_.currentValue().toDouble();
        const QColor amber=Preferences::instance().darkTheme()?QColor("#ffbd58"):QColor("#bd6900");
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);
        const auto box=QRectF(rect()).adjusted(pad+.75,pad+.75,-pad-.75,-pad-.75);
        for(int r=pad;r>0;--r){
            auto glow=amber;glow.setAlpha(qRound((1.-r/double(pad+1))*(35+100*phase)));
            p.setPen(QPen(glow,1.4));p.drawRoundedRect(box.adjusted(-r,-r,r,r),6+r,6+r);
        }
        auto tint=amber;tint.setAlpha(qRound(8+24*phase));
        p.setBrush(tint);p.setPen(QPen(amber,1.6+phase*.7));p.drawRoundedRect(box,6,6);
    }
private:
    static constexpr int pad=6;
    QPointer<QWidget> target_;
    QVariantAnimation pulse_;
    void align(){setGeometry(target_->geometry().adjusted(-pad,-pad,pad,pad));}
};

PerformancePanel::PerformancePanel(QWidget* parent):QWidget(parent){
    setObjectName("performancePanel");Theme::setStyle(this,"QWidget#performancePanel {background:white;}");
    auto* layout=new QVBoxLayout(this);layout->setContentsMargins(14,18,14,14);layout->setSpacing(12);
    highlight_=new OutputHighlight(this);
    auto* heading=new QHBoxLayout;heading->addWidget(text("演奏输出","section"));heading->addStretch();
    readiness_=text("待设置","muted");readiness_->setObjectName("outputReadiness");heading->addWidget(readiness_);
    layout->addLayout(heading);
    auto addSelector=[&](const QString& name,const char* objectName,const char* refreshName,const char* statusName,const QString& refreshText,QComboBox*& combo,QPushButton*& refresh,QLabel*& status){
        auto* title=text(name,"section");layout->addWidget(title);auto* row=new QHBoxLayout;row->setSpacing(9);
        combo=new WorkbenchComboBox;combo->setObjectName(objectName);combo->setMinimumWidth(80);combo->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
        combo->setPlaceholderText("请选择"+name);combo->setAccessibleName(name);title->setBuddy(combo);
        combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);combo->setEnabled(false);row->addWidget(combo,1);layout->addLayout(row);
        refresh=button({},refreshName);refresh->setToolTip(refreshText);refresh->setAccessibleName(refreshText);
        refresh->setIcon(playlistIcon(PlaylistIcon::Refresh));refresh->setIconSize({20,20});
        refresh->setFixedSize(38,38);Theme::setStyle(refresh,"padding:0;");row->addWidget(refresh);
        status=text("尚未查找，请点击"+refreshText,"muted");status->setObjectName(statusName);status->setWordWrap(true);layout->addWidget(status);
        connect(combo,qOverload<int>(&QComboBox::currentIndexChanged),this,[this,combo,status,name](int index){
            combo->setToolTip(index>=0?combo->itemData(index,Qt::ToolTipRole).toString():QString());
            if(index>=0){status->setText("已选择"+name);Theme::setStyle(status,"color:#16865a;");}if(start_)updateControls();
            if(index>=0&&guidedOutput_)QTimer::singleShot(0,this,[this]{if(guidedOutput_&&isVisible()&&!running_&&!libraryBusy_&&!driverInspectionActive_)ensureOutputReady();});
        });
    };
    addSelector("输出键盘","performanceKeyboard","refreshKeyboardsButton","keyboardDiscoveryStatus","刷新键盘",keyboards_,refreshKeyboards_,keyboardStatus_);
    addSelector("目标窗口","performanceWindow","refreshWindowsButton","windowDiscoveryStatus","刷新窗口",windows_,refreshWindows_,windowStatus_);
    connect(refreshKeyboards_,&QPushButton::clicked,this,[this]{refreshDevices(true);});
    connect(refreshWindows_,&QPushButton::clicked,this,[this]{refreshDevices(false);});
    connect(&keyboardWatcher_,&QFutureWatcher<DiscoveryResult>::finished,this,[this]{discoveryFinished(true);});
    connect(&windowWatcher_,&QFutureWatcher<DiscoveryResult>::finished,this,[this]{discoveryFinished(false);});
    auto* form=new QFormLayout;countdown_=new QSpinBox;countdown_->setObjectName("performanceCountdown");
    countdown_->setRange(1,std::numeric_limits<int>::max());countdown_->setValue(5);countdown_->setSuffix(" 秒");countdown_->setButtonSymbols(QAbstractSpinBox::NoButtons);form->addRow("开始倒计时",countdown_);layout->addLayout(form);
    activate_=new QCheckBox("立即打开目标窗口");activate_->setObjectName("activatePerformanceWindow");activate_->setChecked(true);layout->addWidget(activate_);
    connect(countdown_,qOverload<int>(&QSpinBox::valueChanged),this,&PerformancePanel::projectOptionsChanged);
    connect(activate_,&QCheckBox::toggled,this,&PerformancePanel::projectOptionsChanged);
    state_=text("请刷新并选择输出键盘和目标窗口。","muted");state_->setObjectName("performanceState");state_->setWordWrap(true);layout->addWidget(state_);
    auto* hint=text("共用工作台的曲目、音符、时间与已应用参数。设置 BPM、速度或按键时长后，请先应用转换设置。","muted");hint->setWordWrap(true);layout->addWidget(hint);
    layout->addStretch();shortcutHint_=text({},"muted");shortcutHint_->setWordWrap(true);layout->addWidget(shortcutHint_);
    auto updateHint=[this]{auto& p=Preferences::instance();shortcutHint_->setText(p.shortcutText(ShortcutAction::PerformancePause)+" 暂停 / 继续 · "+p.shortcutText(ShortcutAction::PerformanceStop)+" 终止\n"+p.shortcutText(ShortcutAction::PerformancePrevious)+" 上一首 · "+p.shortcutText(ShortcutAction::PerformanceNext)+" 下一首\n"+p.shortcutText(ShortcutAction::MiniMode)+" 主窗口 / 小窗切换\n目标窗口离开前台时暂停。自动演奏期间锁定音符编辑，终止后恢复。\n测试按键已移至顶部的设置页面。");};
    updateHint();connect(&Preferences::instance(),&Preferences::shortcutsChanged,this,updateHint);

    playlistControls_=new QWidget(this);auto* actions=new QHBoxLayout(playlistControls_);actions->setContentsMargins(0,0,0,0);actions->setSpacing(6);
    moveUp_=button({},"movePerformanceSongUp");moveDown_=button({},"movePerformanceSongDown");removeSong_=button({},"removePerformanceSong");playMode_=button({},"performancePlayMode");
    for(auto* action:{moveUp_,moveDown_,removeSong_,playMode_}){
        action->setIconSize(QSize(22,22));action->setFixedHeight(34);action->setMinimumWidth(32);
        action->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);Theme::setStyle(action,"padding:4px;");actions->addWidget(action,1);
    }
    moveUp_->setIcon(playlistIcon(PlaylistIcon::Up));moveUp_->setToolTip("上移曲目");moveUp_->setAccessibleName("上移曲目");
    moveDown_->setIcon(playlistIcon(PlaylistIcon::Down));moveDown_->setToolTip("下移曲目");moveDown_->setAccessibleName("下移曲目");
    removeSong_->setIcon(playlistIcon(PlaylistIcon::Remove));removeSong_->setAccessibleName("删除曲目");
    removeSong_->setToolTip("删除曲目：移出曲目库并清除该曲目的会话编辑，不删除 MIDI 文件。");
    Theme::setStyle(playMode_,"QPushButton {padding:4px;background:#e5f3ef;border-color:#badfd5;} QPushButton:hover {background:#d8eee7;} QPushButton:disabled {background:#f5f7f8;border-color:#e6edf0;}");
    updatePlayMode();
    connect(moveUp_,&QPushButton::clicked,this,[this]{if(library_)emit songMoveRequested(library_->currentRow(),library_->currentRow()-1);});
    connect(moveDown_,&QPushButton::clicked,this,[this]{if(library_)emit songMoveRequested(library_->currentRow(),library_->currentRow()+1);});
    connect(removeSong_,&QPushButton::clicked,this,[this]{if(library_)emit songRemoveRequested(library_->currentRow());});
    connect(playMode_,&QPushButton::clicked,this,&PerformancePanel::cyclePlayMode);
    transportControls_=new QWidget(this);auto* transport=new QHBoxLayout(transportControls_);transport->setContentsMargins(0,0,0,0);transport->setSpacing(6);
    previousSong_=button({},"previousPerformanceSong");nextSong_=button({},"nextPerformanceSong");start_=button("开始演奏","startPerformanceButton");
    previousSong_->setIcon(playlistIcon(PlaylistIcon::Previous));previousSong_->setAccessibleName("上一首");
    nextSong_->setIcon(playlistIcon(PlaylistIcon::Next));nextSong_->setAccessibleName("下一首");
    for(auto* action:{previousSong_,nextSong_}){
        action->setIconSize({19,19});action->setFixedSize(35,35);Theme::setStyle(action,"padding:0;");
    }
    auto updateTransportHints=[this]{auto& p=Preferences::instance();previousSong_->setToolTip("上一首（"+p.shortcutText(ShortcutAction::PerformancePrevious)+"）");nextSong_->setToolTip("下一首（"+p.shortcutText(ShortcutAction::PerformanceNext)+"）");};updateTransportHints();connect(&Preferences::instance(),&Preferences::shortcutsChanged,this,updateTransportHints);
    transport->addWidget(previousSong_);transport->addWidget(nextSong_);transport->addWidget(start_);
    connect(previousSong_,&QPushButton::clicked,this,[this]{navigateSong(true);});connect(nextSong_,&QPushButton::clicked,this,[this]{navigateSong(false);});
    connect(start_,&QPushButton::clicked,this,&PerformancePanel::startRequested);
    timer_=new QTimer(this);timer_->setInterval(16);connect(timer_,&QTimer::timeout,this,&PerformancePanel::updatePerformance);updateControls();
}
void PerformancePanel::setNavigationVisible(bool visible){
    previousSong_->setVisible(visible);nextSong_->setVisible(visible);
}
void PerformancePanel::updatePlayMode(){
    const QStringList names{"顺序播放","单曲循环","随机播放","单曲播放（结束后停止）"};
    const PlaylistIcon icons[]{PlaylistIcon::Loop,PlaylistIcon::Single,PlaylistIcon::Shuffle,PlaylistIcon::Once};
    playMode_->setIcon(playlistIcon(icons[playModeIndex_]));playMode_->setAccessibleName(names[playModeIndex_]);
    playMode_->setToolTip(names[playModeIndex_]+" · 试听与自动演奏共用\n点击切换为"+names[(playModeIndex_+1)%4]);
}
void PerformancePanel::cyclePlayMode(){if(libraryBusy_||(running_&&controller_.snapshot().state!=PerformanceState::Paused))return;playModeIndex_=(playModeIndex_+1)%4;updatePlayMode();resetQueue();emit projectOptionsChanged();}
int PerformancePanel::countdown() const{return countdown_->value();}
bool PerformancePanel::activatesTarget() const{return activate_->isChecked();}
void PerformancePanel::setStartOptions(int countdown,bool activateTarget){if(running_)return;countdown_->setValue(countdown);activate_->setChecked(activateTarget);}
bool PerformancePanel::outputReady() const{return keyboards_->currentIndex()>=0&&windows_->currentIndex()>=0;}
bool PerformancePanel::ensureOutputReady(){
    if(running_)return true;
    QString unavailable;
    if(libraryBusy_)unavailable="正在导入或处理曲目，请稍后开始演奏。";
    else if(driverInspectionActive_)unavailable="正在检测 Interception 驱动，请稍后开始演奏。";
    else if(!song_||!result_)unavailable="请先导入并选择 MIDI 曲目。";
    if(!unavailable.isEmpty()){
        outputBlockedHint_=libraryBusy_||driverInspectionActive_?unavailable:QString();
        clearOutputSelectionGuide();state_->setText(unavailable);Theme::setStyle(state_,"color:#a77722;");emit statusChanged(unavailable);return false;
    }
    if(outputReady()){
        if(guidedOutput_){
            clearOutputSelectionGuide();
            state_->setText("输出已就绪，点击开始演奏。");Theme::setStyle(state_,"color:#16865a;");emit statusChanged(state_->text());
            start_->setFocus(Qt::OtherFocusReason);
        }
        return true;
    }
    const bool keyboard=keyboards_->currentIndex()<0;
    guidedOutput_=keyboard?1:2;
    const bool attempted=keyboard?keyboardDiscoveryAttempted_:windowDiscoveryAttempted_;
    if(!attempted&&(keyboard?keyboards_:windows_)->count()==0)refreshDevices(keyboard);
    focusOutputSelection(keyboard);return false;
}
void PerformancePanel::clearOutputSelectionGuide(){
    guidedOutput_=0;highlight_->pointTo(nullptr);
}
void PerformancePanel::focusOutputSelection(bool keyboard){
    auto* combo=keyboard?keyboards_:windows_;auto* refresh=keyboard?refreshKeyboards_:refreshWindows_;
    auto* status=keyboard?keyboardStatus_:windowStatus_;
    const bool searching=!refresh->isEnabled();
    const QString name=keyboard?"输出键盘":"目标窗口";
    QString message;
    if(searching)message="正在查找"+name+"，完成后请手动选择。";
    else if(combo->count()>0)message="请选择"+name+"。";
    else message=keyboard?"未找到可用输出键盘，请检查连接及 Interception 驱动，再点击刷新键盘。":"未找到可用目标窗口，请打开游戏，再点击刷新窗口。";
    if(combo->isEnabled()){
        status->setText("空格展开列表，方向键选择，回车确认。");Theme::setStyle(status,"color:#a77722;");
        state_->setText(keyboard&&windows_->currentIndex()<0?"选好键盘后，接着选择目标窗口。":"选好后，请再次点击「开始演奏」。");
    }else state_->setText(message);
    Theme::setStyle(state_,"color:#a77722;");
    QWidget* target=searching||combo->isEnabled()?static_cast<QWidget*>(combo):refresh;
    emit outputSelectionRequested(target,message);emit statusChanged(message);
    highlight_->pointTo(target,!searching);
    // A transient search message must not become a permanent Tab stop.
    if(searching)status->setFocus(Qt::OtherFocusReason);
    else target->setFocus(Qt::OtherFocusReason);
}
QString PerformancePanel::statusText() const{return state_->text();}
void PerformancePanel::setLibrary(QListWidget* library){
    library_=library;
    connect(library_,&QListWidget::currentRowChanged,this,[this]{updateControls();});
    connect(library_->model(),&QAbstractItemModel::rowsInserted,this,[this]{updateControls();});
    connect(library_->model(),&QAbstractItemModel::rowsRemoved,this,[this]{updateControls();});updateControls();
}
void PerformancePanel::setLibraryBusy(bool busy){libraryBusy_=busy;updateControls();}
void PerformancePanel::setDriverInspectionActive(bool active){driverInspectionActive_=active;updateControls();}
void PerformancePanel::resetQueue(){
    randomRemaining_.clear();songHistory_.clear();historyCursor_=-1;
    if(library_&&library_->currentIndex().isValid()){songHistory_.push_back(library_->currentIndex().row());historyCursor_=0;}
}
int PerformancePanel::nextSong(bool natural){
    const int count=library_?library_->count():0,current=library_?library_->currentRow():-1;
    if(count==0||current<0)return -1;
    if(natural&&playModeIndex_==3)return -1;
    if(natural&&playModeIndex_==1)return current;
    if(historyCursor_+1<static_cast<int>(songHistory_.size()))return songHistory_[++historyCursor_];
    int next=(current+1)%count;
    if(playModeIndex_==2&&count>1){
        if(randomRemaining_.empty()){
            for(int row=0;row<count;++row)if(row!=current)randomRemaining_.push_back(row);
            std::shuffle(randomRemaining_.begin(),randomRemaining_.end(),*QRandomGenerator::global());
        }
        next=randomRemaining_.back();randomRemaining_.pop_back();
    }
    songHistory_.push_back(next);historyCursor_=static_cast<int>(songHistory_.size())-1;
    // Bound the navigation history during long continuous performances.
    if(songHistory_.size()>256){songHistory_.erase(songHistory_.begin());--historyCursor_;}
    return next;
}
void PerformancePanel::navigateSong(bool previous){
    if(libraryBusy_||!library_||!library_->currentIndex().isValid())return;
    if(historyCursor_<0)resetQueue();
    int row;
    if(previous){
        if(historyCursor_>0)row=songHistory_[--historyCursor_];
        else {const int count=library_->model()->rowCount();row=(library_->currentIndex().row()+count-1)%count;
            songHistory_.insert(songHistory_.begin(),row);historyCursor_=0;}
    }else row=nextSong(false);
    const auto state=controller_.snapshot().state;
    switchSong(row,state==PerformanceState::Playing||state==PerformanceState::Countdown,previewPlaying_);
}
void PerformancePanel::previewFinished(){
    if(running_||libraryBusy_)return;
    const int row=nextSong(true);
    if(row>=0)switchSong(row,false,true);
}
void PerformancePanel::switchSong(int row,bool continuePlaying,bool preview){
    if(libraryBusy_||!library_||!library_->model()||row<0||row>=library_->model()->rowCount()){queueActive_=false;return;}
    switchingSong_=true;stopPerformance();
    emit songChangeRequested(row); // The shared library owner selects the session synchronously.
    setPreviewPosition(rangeStart_);switchingSong_=false;
    queueActive_=continuePlaying;
    if(continuePlaying&&library_->currentIndex().row()==row&&song_&&result_)beginSong();
    else queueActive_=false;
    if(preview&&library_->currentRow()==row&&song_&&result_)emit previewStartRequested();
}
void PerformancePanel::setSong(std::shared_ptr<const Song> song,std::shared_ptr<const Conversion> result,const QString& path,const Settings& settings){
    const bool changed=song_!=song;
    if(changed||running_||!previewPlaying_)stopPerformance();
    song_=std::move(song);result_=std::move(result);settings_=settings;
    songName_=QFileInfo(path).fileName();
    if(changed){clearOutputSelectionGuide();position_=0;rangeStart_=0;rangeEnd_=-1;}
    if(!song_||!result_){song_.reset();result_.reset();position_=0;state_->setText("曲目库为空，请导入 MIDI。");}
    else if(changed&&!switchingSong_)state_->setText(outputReady()?"输出已就绪，点击开始演奏。":"请刷新并选择输出键盘和目标窗口。");
    setPreviewPosition(position_);updateControls();
}
void PerformancePanel::setPreviewPosition(double seconds){
    position_=std::clamp(std::isfinite(seconds)?seconds:0.0,0.0,result_?result_->duration:0.0);
    emit sourcePositionChanged(position_);
}
void PerformancePanel::refreshDevices(bool keyboard) {
    if(running_||(keyboard&&driverInspectionActive_))return;
    auto& watcher=keyboard?keyboardWatcher_:windowWatcher_;if(watcher.isRunning())return;
    (keyboard?keyboardDiscoveryAttempted_:windowDiscoveryAttempted_)=true;
    AppLog::instance().write(LogLevel::Info,"设备",keyboard?"开始查找输出键盘。":"开始查找目标窗口。");
    auto* combo=keyboard?keyboards_:windows_;auto* refresh=keyboard?refreshKeyboards_:refreshWindows_;
    auto* status=keyboard?keyboardStatus_:windowStatus_;
    {const QSignalBlocker blocker(combo);combo->clear();combo->setCurrentIndex(-1);}
    combo->setToolTip({});combo->setEnabled(false);refresh->setEnabled(false);
    if(guidedOutput_==(keyboard?1:2))highlight_->pointTo(combo,false);
    Theme::setStyle(status,"color:#8397a3;");status->setText(keyboard?"正在查找键盘…":"正在查找窗口…");
    if(keyboard)emit keyboardDiscoveryActiveChanged(true);
    const auto query=keyboard?discoverKeyboards:discoverWindows;
    // The worker owns its callable and never touches widgets, including after this page is closed.
    watcher.setFuture(QtConcurrent::run([query]{
        try{return query();}catch(...){return DiscoveryResult{{},"查找失败，请重试。"};}
    }));
    updateControls();
}
void PerformancePanel::discoveryFinished(bool keyboard) {
    auto* combo=keyboard?keyboards_:windows_;auto* refresh=keyboard?refreshKeyboards_:refreshWindows_;
    auto* status=keyboard?keyboardStatus_:windowStatus_;
    const auto result=(keyboard?keyboardWatcher_:windowWatcher_).result();refresh->setEnabled(true);
    const QString name=keyboard?"输出键盘":"目标窗口";
    AppLog::instance().write(!result.error.isEmpty()?LogLevel::Error:result.choices.empty()?LogLevel::Warning:LogLevel::Info,"设备",
        result.error.isEmpty()?QString("%1查找完成，找到 %2 个。").arg(name).arg(static_cast<int>(result.choices.size())):QString("%1查找失败：%2").arg(name,result.error));
    {const QSignalBlocker blocker(combo);
        for(const auto& choice:result.choices) {
            combo->addItem(choice.label,choice.id);int row=combo->count()-1;
            combo->setItemData(row,choice.detail,Qt::ToolTipRole);combo->setItemData(row,choice.processId,Qt::UserRole+1);
        }
        combo->setCurrentIndex(-1); // Never silently select the first discovered item.
    }
    if(!result.error.isEmpty()) {
        combo->clear();combo->setEnabled(false);status->setText(result.error);Theme::setStyle(status,"color:#bd4f5b;");
    } else if(combo->count()==0) {
        status->setText(keyboard?"未找到键盘，请检查连接后重试。":"未找到窗口，请打开目标程序后重试。");Theme::setStyle(status,"color:#a77722;");
    } else {
        combo->setEnabled(true);status->setText(QString("找到 %1 个%2，请手动选择。").arg(combo->count()).arg(keyboard?"键盘":"窗口"));Theme::setStyle(status,"color:#16865a;");
    }
    updateControls();
    if(keyboard)emit keyboardDiscoveryActiveChanged(false);
    if(guidedOutput_==(keyboard?1:2)){
        if(isVisible()&&!libraryBusy_&&!driverInspectionActive_)focusOutputSelection(keyboard);
        else clearOutputSelectionGuide();
    }
}
PerformancePanel::~PerformancePanel(){controller_.stop();}
void PerformancePanel::stopPerformance(){if(!switchingSong_){queueActive_=false;resetQueue();}controller_.stop();if(timer_)updatePerformance();}
void PerformancePanel::updateControls(){
    const bool available=song_&&result_;
    const bool ready=available&&outputReady();
    if(!outputBlockedHint_.isEmpty()&&!libraryBusy_&&!driverInspectionActive_){
        const bool showingBlockedHint=state_->text()==outputBlockedHint_;
        outputBlockedHint_.clear();
        if(showingBlockedHint&&available&&!running_){
            state_->setText(ready?"输出已就绪，点击开始演奏。":"请先选择输出键盘和目标窗口。");
            Theme::setStyle(state_,ready?"color:#16865a;":"color:#bd4f5b;");emit statusChanged(state_->text());
        }
    }
    start_->setEnabled(!libraryBusy_&&(running_||(available&&!driverInspectionActive_)));
    const int visualState=ready||running_?1:0;
    if(startVisualState_!=visualState){
        startVisualState_=visualState;
        readiness_->setText(startVisualState_?"已就绪":"待设置");
        Theme::setStyle(readiness_,startVisualState_?"color:#16865a;":"color:#627c8a;");
        Theme::setStyle(start_,visualState?
            "QPushButton {background:#16865a;border-color:#16865a;color:white;} QPushButton:hover {background:#126b48;} QPushButton:disabled {background:#f5f7f8;border-color:#e6edf0;color:#afbdc5;}":
            "QPushButton {background:#fbebed;border-color:#cf7580;color:#b64957;} QPushButton:hover {border-color:#b64957;} QPushButton:disabled {background:#fbebed;border-color:#cf7580;color:#b64957;}");
    }
    const QString startHint=libraryBusy_?"正在处理曲目，请稍后。":driverInspectionActive_?"正在检测 Interception 驱动，请稍后。":!available?"请先导入 MIDI 曲目。":running_?"暂停 / 继续演奏":ready?"输出已就绪，开始自动演奏。":"点击前往选择输出键盘和目标窗口。";
    if(start_->toolTip()!=startHint)start_->setToolTip(startHint);
    refreshKeyboards_->setEnabled(!running_&&!driverInspectionActive_&&!keyboardWatcher_.isRunning());refreshWindows_->setEnabled(!running_&&!windowWatcher_.isRunning());
    keyboards_->setEnabled(!running_&&!driverInspectionActive_&&!keyboardWatcher_.isRunning()&&keyboards_->count()>0);windows_->setEnabled(!running_&&!windowWatcher_.isRunning()&&windows_->count()>0);
    activate_->setEnabled(!running_);
    countdown_->setEnabled(!running_);
    playMode_->setEnabled(canChangePlayMode());if(library_)library_->setEnabled(!libraryBusy_);
    const int count=library_?library_->count():0,row=library_?library_->currentRow():-1;
    const bool selected=!libraryBusy_&&row>=0&&row<count;
    previousSong_->setEnabled(selected&&count>1);nextSong_->setEnabled(selected&&count>1);
    removeSong_->setEnabled(selected);moveUp_->setEnabled(selected&&row>0);moveDown_->setEnabled(selected&&row+1<count);
}
void PerformancePanel::updatePerformance(){
    const auto s=controller_.snapshot();
    // Record transitions once, including pause reasons supplied by global shortcuts or target checks.
    if(s.state!=snapshot_.state||s.message!=snapshot_.message){
        const auto level=s.state==PerformanceState::Failed?LogLevel::Error:
            s.state==PerformanceState::Paused&&s.message.contains("目标窗口")?LogLevel::Warning:LogLevel::Info;
        AppLog::instance().write(level,"自动演奏",QString("%1 · %2 秒%3")
            .arg(performanceStateName(s.state)).arg(s.position,0,'f',2)
            .arg(s.message.isEmpty()?QString():QString(" · %1").arg(s.message)));
    }
    snapshot_=s;const bool wasRunning=running_;running_=s.active();
    if(wasRunning||running_)setPreviewPosition(s.position);
    if(!s.message.isEmpty())state_->setText(s.state==PerformanceState::Countdown?QString("倒计时 %1 秒 · %2").arg(static_cast<int>(std::ceil(s.countdown))).arg(s.message):s.message);
    Theme::setStyle(state_,s.state==PerformanceState::Failed?"color:#bd4f5b;":"color:#16865a;");
    start_->setText(s.state==PerformanceState::Paused?"继续演奏":running_?"暂停演奏":"开始演奏");
    updateControls();if(!running_)timer_->stop();
    if(wasRunning!=running_)emit activeChanged(running_);
    emit statusChanged(state_->text());
    if(wasRunning&&!running_&&!switchingSong_&&queueActive_){
        if(s.state==PerformanceState::Finished){const int row=nextSong(true);if(row>=0){switchSong(row,true);return;}}
        queueActive_=false;
    }
}
void PerformancePanel::startPerformance(){
    if(running_){controller_.togglePause();updatePerformance();return;}
    if(!ensureOutputReady())return;
    resetQueue();queueActive_=true;
    if(result_&&(position_<rangeStart_||position_>=(rangeEnd_<0?result_->duration:rangeEnd_)))setPreviewPosition(rangeStart_);
    beginSong();
}
void PerformancePanel::beginSeek(){if(running_){controller_.beginSeek();updatePerformance();}}
void PerformancePanel::seekPerformance(double seconds){
    if(!running_||libraryBusy_||!result_||!std::isfinite(seconds))return;
    const double end=rangeEnd_<0?result_->duration:std::min(rangeEnd_,result_->duration);
    if(end<=rangeStart_){controller_.cancelSeek();return;}
    const double position=std::clamp(seconds,rangeStart_,end);
    AppLog::instance().write(LogLevel::Info,"自动演奏",QString("定位到 %1 秒。").arg(position,0,'f',2));
    try{
        // The new plan includes earlier strikes when rewinding. At the exact
        // range end, use an empty tail and let the engine finish naturally.
        auto plan=makePerformancePlan(*result_,std::min(position,std::nextafter(end,rangeStart_)),settings_.holdMs,settings_.gapMs,end);
        plan.start=position;controller_.seek(std::move(plan));updatePerformance();
    }catch(const std::exception& e){
        AppLog::instance().write(LogLevel::Error,"自动演奏",QString("定位失败：%1").arg(QString::fromUtf8(e.what())));
        controller_.cancelSeek(QString::fromUtf8(e.what()));updatePerformance();
        Theme::setStyle(state_,"color:#bd4f5b;");
    }
}
void PerformancePanel::beginSong(){
    if(driverInspectionActive_){
        queueActive_=false;state_->setText("正在检测 Interception 驱动，请稍后开始演奏。");Theme::setStyle(state_,"color:#a77722;");emit statusChanged(state_->text());return;
    }
    if(libraryBusy_||!song_||!result_||keyboards_->currentIndex()<0||windows_->currentIndex()<0){queueActive_=false;return;}
    QString error;
    try{auto plan=makePerformancePlan(*result_,position_,settings_.holdMs,settings_.gapMs,rangeEnd_);
        countdown_->interpretText();plan.countdownSeconds=countdown_->value();
        AppLog::instance().write(LogLevel::Info,"自动演奏",QString("开始演奏 %1 · 起点 %2 秒 · 速度 %3× · 倒计时 %4 秒 · 按下 %5 ms / 间隔 %6 ms")
            .arg(songName_).arg(position_,0,'f',2).arg(settings_.speed,0,'g',4).arg(plan.countdownSeconds).arg(settings_.holdMs).arg(settings_.gapMs));
        OutputTarget target{keyboards_->currentData().toString(),windows_->currentData().toULongLong(),windows_->currentData(Qt::UserRole+1).toUInt()};
        // Finish local focus changes before handing the foreground to the target.
        running_=true;updateControls();emit activeChanged(true);
        if(activate_->isChecked())emit targetActivationRequested();
        if(controller_.start(std::move(plan),target,activate_->isChecked(),error)){timer_->start();updatePerformance();return;}
    }catch(const std::exception& e){error=QString::fromUtf8(e.what());}
    AppLog::instance().write(LogLevel::Error,"自动演奏",QString("演奏启动失败：%1").arg(error));
    queueActive_=false;running_=false;updateControls();emit activeChanged(false);
    snapshot_.state=PerformanceState::Failed;snapshot_.message=error;
    state_->setText(error);Theme::setStyle(state_,"color:#bd4f5b;");emit statusChanged(error);
}
}
