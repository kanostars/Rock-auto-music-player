#include "workbench_area.h"
#include "app/branding.h"
#include "app/preferences.h"
#include "theme.h"
#include <QApplication>
#include <QFrame>
#include <QGridLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QResizeEvent>
#include <QSettings>
#include <QSplitter>
#include <QVBoxLayout>
#include <algorithm>

namespace rock {
namespace {
constexpr const char* names[]{"曲目库","参数栏","播放栏"};
constexpr ShortcutAction shortcuts[]{ShortcutAction::ToggleLibrary,ShortcutAction::ToggleParameters,ShortcutAction::ToggleTransport};
constexpr const char* keys[]{"workbench/libraryVisible","workbench/parametersVisible","workbench/transportVisible"};
constexpr const char* widthKeys[]{"workbench/libraryWidth","workbench/parametersWidth"};
constexpr int gap=8;

QIcon panelIcon(int side,bool active){
    QPixmap image(40,40);image.setDevicePixelRatio(2);image.fill(Qt::transparent);
    QPainter p(&image);p.setRenderHint(QPainter::Antialiasing);
    const auto color=Theme::color(active?"#0e796c":"#627c8a");
    p.setPen(QPen(color,1.5));p.drawRoundedRect(QRectF(1.5,3,17,14),2,2);
    if(!active)p.setPen(QPen(color,1.35,Qt::DashLine));
    if(side==WorkbenchArea::Transport)p.drawLine(QPointF(2,11),QPointF(18,11));
    else{
        const qreal x=side==WorkbenchArea::Library?8:12;
        p.drawLine(QPointF(x,3),QPointF(x,17));
    }
    if(active){
        p.setPen(Qt::NoPen);p.setBrush(color);
        if(side==WorkbenchArea::Transport)p.drawRoundedRect(QRectF(4,13,12,2),1,1);
        else p.drawRoundedRect(QRectF(side==WorkbenchArea::Library?3.5:14,5,2.5,10),1,1);
    }
    return QIcon(image);
}
}

QWidget* makeWorkbenchLogo(QPushButton* button){
    auto* brand=new QWidget;
    brand->setObjectName("workbenchBrand");
    button->setObjectName("miniPlayerButton");button->setCursor(Qt::PointingHandCursor);
    button->setAccessibleName("进入小窗模式");
    button->setFixedSize(48,48);button->setIconSize(button->size());
    Theme::setStyle(button,"QPushButton {background:transparent;border:1px solid transparent;border-radius:10px;padding:0;}"
        "QPushButton:focus, QPushButton:hover {border-color:#8ac8bb;}");
    auto* grid=new QGridLayout(brand);grid->setContentsMargins(4,4,5,4);
    grid->setHorizontalSpacing(10);grid->setVerticalSpacing(1);grid->setSizeConstraint(QLayout::SetFixedSize);
    QPixmap icon(96,96);icon.setDevicePixelRatio(2);icon.fill(Qt::transparent);
    {
        QPainter painter(&icon);
        painter.setRenderHints(QPainter::Antialiasing|QPainter::SmoothPixmapTransform);
        QPainterPath mask;mask.addRoundedRect(QRectF(0,0,48,48),10,10);painter.setClipPath(mask);
        QApplication::windowIcon().paint(&painter,QRect(0,0,48,48));
    }
    button->setIcon(QIcon(icon));grid->addWidget(button,0,0,2,1,Qt::AlignVCenter);
    auto* name=new QLabel(QString::fromUtf8(appShortName));name->setObjectName("brandName");
    Theme::setStyle(name,"font-size:21px;font-weight:700;color:#183d4d;");
    grid->addWidget(name,0,1,Qt::AlignBaseline);
    auto* version=new QLabel(versionLabel());version->setObjectName("brandVersion");
    Theme::setStyle(version,"font-size:13px;font-weight:600;color:#0e796c;");
    grid->addWidget(version,0,2,Qt::AlignBaseline);
    auto* subtitle=new QLabel("MIDI → NINE KEYS");subtitle->setObjectName("brandSubtitle");
    auto font=subtitle->font();font.setLetterSpacing(QFont::AbsoluteSpacing,1.35);subtitle->setFont(font);
    Theme::setStyle(subtitle,"font-size:12px;font-weight:600;color:#526c7c;");
    grid->addWidget(subtitle,1,1,1,2,Qt::AlignLeft|Qt::AlignTop);
    return brand;
}

void WorkbenchComboBox::paintEvent(QPaintEvent* event){
    QComboBox::paintEvent(event);
    // The borderless drop-down in the workbench style leaves the arrow empty.
    QPainter p(this);p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(Theme::color("#526c7c"),1.5,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
    if(!isEnabled())p.setOpacity(.5);
    const int x=isRightToLeft()?14:width()-14,y=height()/2;
    p.drawPolyline(QPolygon{{x-4,y-2},{x,y+2},{x+4,y-2}});
}

WorkbenchArea::WorkbenchArea(QWidget* library,QWidget* editor,QWidget* parameters)
    :cards_{library,parameters}{
    setObjectName("workbenchArea");
    setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
    setMinimumSize(editor->minimumWidth(),editor->minimumSizeHint().height());
    splitter_=new QSplitter(this);splitter_->setObjectName("workspaceSplit");
    splitter_->setChildrenCollapsible(false);splitter_->setHandleWidth(gap);
    QSettings settings;
    for(int i:{Library,Parameters}){
        widths_[i]=settings.value(widthKeys[i],0).toInt();
        auto* dock=docks_[i]=new QWidget;
        auto* layout=new QVBoxLayout(dock);layout->setContentsMargins(0,0,0,0);
        layout->addWidget(cards_[i]);
        splitter_->addWidget(dock);
        if(i==Library)splitter_->addWidget(editor);
    }
    splitter_->setStretchFactor(1,1);
    connect(splitter_,&QSplitter::splitterMoved,this,[this](int,int handle){
        if(compact_)return;
        const int side=handle==1?Library:Parameters;
        if(!visible_[side])return;
        widths_[side]=docks_[side]->width();
        QSettings().setValue(widthKeys[side],widths_[side]);
    });
    shade_=new QFrame(this);shade_->setObjectName("workbenchShade");shade_->hide();
    Theme::setStyle(shade_,"QFrame#workbenchShade {background:rgba(8,20,30,65);border:none;border-radius:10px;}");
    shade_->installEventFilter(this);

    switches_=new QFrame(this);switches_->setObjectName("workbenchSwitches");
    auto* row=new QHBoxLayout(switches_);row->setContentsMargins(3,3,3,3);row->setSpacing(2);
    const char* ids[]{"toggleLibraryButton","toggleParametersButton","toggleTransportButton"};
    for(auto panel:{Library,Parameters,Transport}){
        visible_[panel]=settings.value(keys[panel],true).toBool();
        auto* b=buttons_[panel]=new QPushButton;
        b->setObjectName(ids[panel]);b->setCheckable(true);b->setAccessibleName(names[panel]);
        b->setCursor(Qt::PointingHandCursor);b->setFixedSize(36,28);b->setIconSize({20,20});
        row->addWidget(b);
        connect(b,&QPushButton::clicked,this,[this,panel](bool open){
            setExpanded(panel,open);
            savePanelState();
        });
    }
    Theme::setStyle(switches_,"QFrame#workbenchSwitches {background:#f0f4f6;border:1px solid #dce6eb;border-radius:9px;}"
        "QPushButton {background:transparent;border:1px solid transparent;padding:0;border-radius:5px;}"
        "QPushButton:checked {background:#e5f3ef;}"
        "QPushButton:hover,QPushButton:focus {background:#d8eee7;border-color:#8ac8bb;}");
    switches_->setSizePolicy(QSizePolicy::Fixed,QSizePolicy::Fixed);
    connect(&Preferences::instance(),&Preferences::themeChanged,this,&WorkbenchArea::refreshSwitches);
    connect(&Preferences::instance(),&Preferences::shortcutsChanged,this,&WorkbenchArea::refreshSwitches);
    refreshSwitches();
    for(int i:{Library,Parameters})docks_[i]->setVisible(visible_[i]);
}

bool WorkbenchArea::expanded(Panel panel) const {
    return compact_&&panel!=Transport?drawer_==panel:visible_[panel];
}
void WorkbenchArea::savePanelState() const {
    // The workbench itself can be hidden behind Settings or the mini player.
    // Store the three logical switch states, not QWidget::isVisible().
    QSettings settings;
    for(auto panel:{Library,Parameters,Transport})settings.setValue(keys[panel],expanded(panel));
    settings.sync();
}
void WorkbenchArea::refreshSwitches(){
    for(auto panel:{Library,Parameters,Transport}){
        auto* button=buttons_[panel];const bool open=expanded(panel);
        button->setChecked(open);
        const auto key=Preferences::instance().shortcut(shortcuts[panel]);
        const auto binding=key.isEmpty()?QStringLiteral("未设置快捷键"):key.toString(QKeySequence::NativeText);
        button->setToolTip(QString(open?"收起%1（%2）":"展开%1（%2）").arg(names[panel],binding));
        button->setIcon(panelIcon(panel,open));
    }
}
bool WorkbenchArea::handleShortcut(QKeyEvent* event,bool transportOnly){
    for(auto panel:{Library,Parameters,Transport}){
        if((transportOnly&&panel!=Transport)||!matchesShortcut(shortcuts[panel],event))continue;
        event->accept();
        if(event->type()==QEvent::KeyPress&&!event->isAutoRepeat())buttons_[panel]->click();
        return true;
    }
    return false;
}
void WorkbenchArea::setExpanded(Panel panel,bool visible){
    if(compact_&&panel!=Transport)drawer_=visible?int(panel):-1;
    else visible_[panel]=visible;
    if(panel==Transport)emit transportChanged(visible);
    refreshSwitches();arrange();
}
void WorkbenchArea::reveal(Panel panel){
    if(!expanded(panel))setExpanded(panel,true);
}
bool WorkbenchArea::dismissDrawer(){
    if(drawer_<0)return false;
    setExpanded(Panel(drawer_),false);
    savePanelState();return true;
}
bool WorkbenchArea::eventFilter(QObject* watched,QEvent* event){
    if(watched==shade_&&event->type()==QEvent::MouseButtonPress)return dismissDrawer();
    return QWidget::eventFilter(watched,event);
}
int WorkbenchArea::preferredWidth(int side) const {
    const auto* card=cards_[side];
    const int preferred=widths_[side]>0?widths_[side]:qRound(width()*(side==Library?.17:.22));
    return std::clamp(preferred,card->minimumWidth(),card->maximumWidth());
}
QList<int> WorkbenchArea::panelSizes() const {
    const int left=preferredWidth(Library),right=preferredWidth(Parameters);
    return {left,std::max(splitter_->widget(1)->minimumWidth(),width()-left-right-2*gap),right};
}
void WorkbenchArea::restorePanelSizes(const QList<int>& sizes,bool restoringRecent){
    if(sizes.size()!=3)return;
    // A drag after the last project save is still the user's latest preference.
    for(int i:{Library,Parameters})
        if(sizes[2*i]>0&&(!restoringRecent||widths_[i]<=0))widths_[i]=sizes[2*i];
    arrange();
}
void WorkbenchArea::replaceEditor(QWidget* editor){
    splitter_->replaceWidget(1,editor);editor->show();arrange();
}
void WorkbenchArea::resizeEvent(QResizeEvent* event){
    QWidget::resizeEvent(event);arrange(!event->oldSize().isValid());
}
void WorkbenchArea::arrange(bool initial){
    const int minCenter=minimumWidth();
    const int minLeft=cards_[Library]->minimumWidth(),minRight=cards_[Parameters]->minimumWidth();
    const bool compact=width()<minLeft+minCenter+minRight+2*gap;
    if(compact!=compact_){
        compact_=compact;
        if(!compact_&&drawer_>=0)visible_[drawer_]=true;
        drawer_=-1;
        // Restore a single open drawer on startup. A later resize to a narrow
        // window should still leave the editor unobstructed.
        if(initial&&compact_&&visible_[Library]!=visible_[Parameters])
            drawer_=visible_[Library]?Library:Parameters;
        for(int i:{Library,Parameters}){
            if(compact_)cards_[i]->setParent(this);
            else docks_[i]->layout()->addWidget(cards_[i]);
        }
        refreshSwitches();
    }
    for(int i:{Library,Parameters}){
        docks_[i]->setVisible(!compact_&&visible_[i]);
        cards_[i]->setVisible(expanded(Panel(i)));
    }
    splitter_->setGeometry(rect());
    shade_->setVisible(drawer_>=0);
    if(compact_){
        if(drawer_>=0){
            shade_->setGeometry(rect());shade_->raise();
            auto* panel=cards_[drawer_];
            const int w=std::max(preferredWidth(drawer_),drawer_==Library?240:310);
            panel->setGeometry(drawer_==Library?0:width()-w,0,w,height());panel->raise();
        }
        return;
    }
    int left=visible_[Library]?preferredWidth(Library):0;
    int right=visible_[Parameters]?preferredWidth(Parameters):0;
    const int space=width()-(visible_[Library]+visible_[Parameters])*gap;
    // Give up spare sidebar width before sacrificing the editor's tools.
    const int excess=left+right+minCenter-space;
    if(excess>0){
        const int a=std::max(0,left-minLeft),b=std::max(0,right-minRight);
        const int shrinkLeft=excess*a/(a+b);
        left-=shrinkLeft;right-=excess-shrinkLeft;
    }
    splitter_->setSizes({left,space-left-right,right});
}
}
