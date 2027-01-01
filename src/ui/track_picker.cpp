#include "track_picker.h"
#include "app/preferences.h"
#include "theme.h"
#include "track_color.h"
#include <QApplication>
#include <QFrame>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QListView>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QStyledItemDelegate>
#include <QToolTip>
#include <QVBoxLayout>
#include <algorithm>
#include <utility>

namespace rock {
namespace {
constexpr int enableWidth=38,soloWidth=44,rowHeight=52;
void swatch(QPainter& p,const QRectF& r,QColor color,const QString& text={}){
    p.setPen(Qt::NoPen);p.setBrush(color);p.drawRoundedRect(r,3.5,3.5);
    if(text.isEmpty())return;
    auto font=p.font();font.setBold(true);font.setPixelSize(r.height()>17?12:10);p.setFont(font);
    p.setPen(color.lightnessF()>.63?Qt::black:Qt::white);p.drawText(r,Qt::AlignCenter,text);
}
void check(QPainter& p,QPoint center,QColor color){
    p.setPen(QPen(color,1.8,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
    p.drawPolyline(QPolygonF{center+QPoint(-5,0),center+QPoint(-1,4),center+QPoint(5,-4)});
}
class PickerPopup final : public QFrame {
public:
    explicit PickerPopup(QWidget* parent):QFrame(parent,Qt::Popup|Qt::FramelessWindowHint){
        setAttribute(Qt::WA_TranslucentBackground);
        setObjectName("trackPopup");setProperty("opaqueWorkspace",true);
    }
protected:
    void paintEvent(QPaintEvent*) override{
        // Only the four corners are transparent, including with a wallpaper.
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Theme::color("#c4d3da"));p.setBrush(Theme::color("#ffffff"));
        p.drawRoundedRect(QRectF(rect()).adjusted(.5,.5,-.5,-.5),8,8);
    }
};
// Keep the menu symbols independent of system font coverage.
class PickerButton final : public QPushButton {
public:
    enum Kind {All,Participation};
    PickerButton(Kind kind,QWidget* parent):QPushButton(parent),kind_(kind){
        setCheckable(true);setCursor(Qt::PointingHandCursor);
        setObjectName(kind==All?"showAllTracks":"trackParticipation");
        setText(kind==All?"全部音轨":"参与转换");
    }
protected:
    void paintEvent(QPaintEvent* event) override{
        QPushButton::paintEvent(event);
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);
        const auto color=Theme::color(isChecked()?"#0e796c":"#516c7c");
        p.setPen(QPen(color,1.5,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
        const int mid=height()/2;
        if(kind_==All){
            p.translate(19,mid);
            p.drawPolygon(QPolygon{{-7,-3},{0,-7},{7,-3},{0,1}});
            for(int y:{0,3})p.drawPolyline(QPolygon{{-7,y},{0,y+4},{7,y}});
            if(isChecked())check(p,{width()-36,0},color);
        }else{
            for(int dy:{-3,3}){
                const int x=15+dy;
                p.drawLine(9,mid+dy,x-2,mid+dy);p.drawLine(x+2,mid+dy,21,mid+dy);
                p.drawEllipse(QPoint(x,mid+dy),2,2);
            }
            const int x=width()-14,d=isChecked()?-2:2;
            p.drawPolyline(QPolygon{{x-4,mid-d},{x,mid+d},{x+4,mid-d}});
        }
    }
private:
    Kind kind_;
};
}

class TrackPicker::Delegate final : public QStyledItemDelegate {
public:
    explicit Delegate(TrackPicker* owner):QStyledItemDelegate(owner),owner_(owner){}
    QSize sizeHint(const QStyleOptionViewItem&,const QModelIndex&) const override{return {150,rowHeight};}
    void paint(QPainter* p,const QStyleOptionViewItem& option,const QModelIndex& index) const override{
        const int id=index.row()-1;
        if(id<0||id>=int(owner_->rows_.size()))return;
        const auto& row=owner_->rows_[id];
        const bool current=owner_->currentIndex()==index.row();
        p->save();p->setRenderHint(QPainter::Antialiasing);
        QRect r=option.rect;
        if(current||(option.state&(QStyle::State_MouseOver|QStyle::State_Selected))){
            p->setPen(Qt::NoPen);p->setBrush(Theme::color(current?"#e5f3ef":"#f0f4f6"));
            p->drawRoundedRect(r.adjusted(0,1,0,-1),5,5);
        }
        const QPoint mid=r.center();
        if(owner_->expanded_){
            QRect box(0,0,15,15);box.moveCenter({r.left()+enableWidth/2,mid.y()});
            p->setOpacity(owner_->changesEnabled_?1:.45);
            p->setPen(QPen(Theme::color(row.enabled?"#178e80":"#8397a3"),1));
            p->setBrush(Theme::color(row.enabled?"#178e80":"#ffffff"));p->drawRoundedRect(box,3,3);
            if(row.enabled)check(*p,box.center(),Theme::color("#178e80").lightnessF()>.6?Qt::black:Qt::white);
            r.setLeft(r.left()+enableWidth);
        }
        const QRectF chip(r.left()+soloWidth/2-10,mid.y()-10,20,20);
        p->setOpacity(!row.enabled||!owner_->changesEnabled_?.4:owner_->soloCount_&&!row.solo?.55:1.);
        auto color=trackColor(id);
        if(row.solo){
            p->setBrush(Qt::NoBrush);p->setPen(QPen(color,1.5));
            p->drawRoundedRect(chip.adjusted(-2.5,-2.5,2.5,2.5),5,5);
        }
        swatch(*p,chip,color,row.solo?"S":"");
        p->setOpacity(row.enabled?1:.62);
        auto font=option.font;font.setPixelSize(12);font.setBold(false);p->setFont(font);
        const QString count=row.added?QString("%1 + %2").arg(row.count).arg(row.added):QString::number(row.count);
        const int countWidth=p->fontMetrics().horizontalAdvance(count)+12;
        r.adjust(soloWidth,0,-10,0);
        p->setPen(Theme::color("#516c7c"));
        p->drawText(r,Qt::AlignVCenter|Qt::AlignRight,count);
        r.adjust(0,0,-countWidth,0);
        font.setWeight(QFont::DemiBold);p->setFont(font);
        p->setPen(Theme::color(current?"#0e796c":"#203d4e"));
        p->drawText(r.adjusted(0,4,0,-24),Qt::AlignVCenter|Qt::AlignLeft,
                    p->fontMetrics().elidedText(row.name,Qt::ElideRight,r.width()));
        font.setPixelSize(11);font.setBold(false);p->setFont(font);
        QString detail=row.channel;
        if(!row.enabled)detail+="  ·  未参与";
        else if(row.solo)detail+="  ·  独奏";
        if(current)detail+="  ·  当前显示";
        p->setPen(Theme::color(row.solo||current?"#0e796c":"#627c8a"));
        p->drawText(r.adjusted(0,24,0,-4),Qt::AlignVCenter|Qt::AlignLeft,
                    p->fontMetrics().elidedText(detail,Qt::ElideRight,r.width()));
        p->restore();
    }
private:
    TrackPicker* owner_;
};

TrackPicker::TrackPicker(QWidget* parent):QComboBox(parent){
    setObjectName("trackFilter");setAccessibleName("音轨显示与独奏");
    setCursor(Qt::PointingHandCursor);setFocusPolicy(Qt::StrongFocus);
    setSizeAdjustPolicy(AdjustToMinimumContentsLengthWithIcon);
    setProperty("opaqueWorkspace",true);
    Theme::setStyle(this,"QComboBox#trackFilter {padding:0;min-height:0;border:0;background:transparent;}");
    popup_=new PickerPopup(this);
    popup_->installEventFilter(this);
    Theme::setStyle(popup_,R"(
        QFrame#trackPopup QPushButton {padding:5px 8px;background:transparent;border:none;text-align:left;}
        QFrame#trackPopup QPushButton#showAllTracks {padding:5px 32px 5px 38px;}
        QFrame#trackPopup QPushButton#trackParticipation {padding:5px 26px 5px 29px;font-weight:400;}
        QFrame#trackPopup QPushButton:hover, QFrame#trackPopup QPushButton:focus {background:#e9f3f7;}
        QFrame#trackPopup QPushButton:checked {color:#0e796c;background:#e5f3ef;}
        QFrame#trackPopup QLabel {font-size:11px;color:#627c8a;}
        QListView#trackRows[opaqueWorkspace=true] {background:#ffffff;border:none;outline:none;}
    )");
    auto* layout=new QVBoxLayout(popup_);layout->setContentsMargins(6,6,6,6);layout->setSpacing(3);
    auto makeButton=[this](const QString& text,const char* id){
        auto* b=new QPushButton(text,popup_);b->setObjectName(id);b->setCursor(Qt::PointingHandCursor);
        return b;
    };
    all_=new PickerButton(PickerButton::All,popup_);all_->setFixedHeight(32);
    all_->setToolTip("恢复显示全部音轨，保留当前独奏设置");layout->addWidget(all_);
    connect(all_,&QPushButton::clicked,this,[this]{choose(0);});
    auto* labels=new QHBoxLayout;labels->setContentsMargins(0,0,10,0);labels->setSpacing(0);
    auto column=[&](const QString& text,int width){
        auto* label=new QLabel(text);label->setFixedHeight(22);
        if(width){label->setFixedWidth(width);label->setAlignment(Qt::AlignCenter);}
        labels->addWidget(label,width?0:1);return label;
    };
    enableLabel_=column("参与",enableWidth);column("独奏",soloWidth);column("音轨 / 通道",0);
    column("音符",0)->setAlignment(Qt::AlignVCenter|Qt::AlignRight);
    layout->addLayout(labels);
    list_=new QListView(popup_);list_->setObjectName("trackRows");list_->setProperty("opaqueWorkspace",true);
    list_->setAccessibleName("音轨列表，回车切换显示，空格切换独奏，Shift+空格只听当前轨，Ctrl+空格切换参与转换");
    list_->setModel(model());list_->setItemDelegate(new Delegate(this));list_->setUniformItemSizes(true);
    list_->setFrameShape(QFrame::NoFrame);list_->setMouseTracking(true);list_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);list_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    list_->viewport()->setCursor(Qt::PointingHandCursor);
    list_->viewport()->installEventFilter(this);list_->installEventFilter(this);layout->addWidget(list_,1);
    auto* line=new QFrame;line->setFixedHeight(1);Theme::setStyle(line,"background:#e0e9ed;border:none;");layout->addWidget(line);
    auto* foot=new QHBoxLayout;foot->setSpacing(2);
    options_=new PickerButton(PickerButton::Participation,popup_);foot->addWidget(options_);foot->addStretch();
    enableAll_=makeButton("全选","allTracks");disableAll_=makeButton("全不选","noTracks");
    clearSolo_=makeButton("取消独奏","clearSolo");
    for(auto* b:{enableAll_,disableAll_,clearSolo_})foot->addWidget(b);
    layout->addLayout(foot);
    connect(options_,&QPushButton::toggled,this,[this](bool open){expanded_=open;refreshPopup();placePopup();});
    connect(enableAll_,&QPushButton::clicked,this,[this]{emit allRequested(true);});
    connect(disableAll_,&QPushButton::clicked,this,[this]{emit allRequested(false);});
    connect(clearSolo_,&QPushButton::clicked,this,&TrackPicker::clearSoloRequested);
    connect(this,&QComboBox::currentIndexChanged,this,[this](int index){
        if(index>0)preferred_=index-1;
        refreshPopup();
    });
    connect(&Preferences::instance(),&Preferences::themeChanged,this,[this]{update();list_->viewport()->update();});
    setTracks({});
}

void TrackPicker::setTracks(const std::vector<Track>& tracks){
    hidePopup();
    const QSignalBlocker blocker(this);
    clear();rows_.clear();rows_.reserve(tracks.size());preferred_=-1;
    addItem("全部音轨",-1);
    for(const auto& t:tracks){
        auto name=QString::fromUtf8(t.name).simplified();
        if(name.isEmpty())name=QString("音轨 %1").arg(t.source+1);
        const auto channel=QString("轨 %1 · CH %2").arg(t.source+1).arg(t.channel+1);
        addItem(name+QString(" · CH %1").arg(t.channel+1),int(rows_.size()));
        rows_.push_back({name,channel,t.source+1,t.count});
    }
    list_->setRowHidden(0,true);setCurrentIndex(0);
    soloCount_=0;firstSolo_=-1;setEnabled(!rows_.empty());refreshPopup();
}

void TrackPicker::sync(const Settings& settings,const std::vector<int>& added){
    soloCount_=0;firstSolo_=-1;
    for(size_t i=0;i<rows_.size();++i){
        auto& r=rows_[i];r.added=added.at(i);
        r.enabled=settings.enabled.at(i);r.solo=r.enabled&&settings.solo.at(i);
        if(r.solo){
            if(!soloCount_)firstSolo_=int(i);
            ++soloCount_;
        }
    }
    refreshPopup();
}

void TrackPicker::setChangesEnabled(bool enabled){
    if(changesEnabled_==enabled)return;
    changesEnabled_=enabled;
    for(auto* b:{enableAll_,disableAll_,clearSolo_})b->setEnabled(enabled);
    list_->viewport()->update();
}

void TrackPicker::refreshPopup(){
    const int id=currentIndex()-1;
    const QString name=id>=0?rows_[id].name+" · "+rows_[id].channel:QString("全部音轨");
    const auto solo=soloCount_?QString("\n%1 条音轨独奏").arg(soloCount_):QString();
    setToolTip(name+solo+"\n点击轨名筛选显示，点击色块切换独奏\nShift + 点击色块只听该轨，试听不中断");
    setAccessibleDescription(name+solo);update();
    if(!popup_->isVisible())return;
    all_->setChecked(id<0);
    const auto count=std::count_if(rows_.begin(),rows_.end(),[](const Row& r){return r.enabled;});
    options_->setText(QString("参与转换  %1/%2").arg(count).arg(rows_.size()));
    enableLabel_->setVisible(expanded_);enableAll_->setVisible(expanded_);disableAll_->setVisible(expanded_);
    clearSolo_->setVisible(!expanded_&&soloCount_>0);
    list_->viewport()->update();
}

void TrackPicker::placePopup(){
    const QPoint anchor=mapToGlobal(QPoint(0,0));
    const auto screen=QGuiApplication::screenAt(mapToGlobal(rect().center()));
    const QRect bounds=(screen?screen:this->screen())->availableGeometry().adjusted(5,5,-5,-5);
    const int w=std::min(bounds.width(),expanded_?414:376);
    const int below=bounds.bottom()-anchor.y()-height()-3,above=anchor.y()-bounds.top()-4;
    const int desired=rows_.empty()?110:rowHeight*std::min(7,int(rows_.size()))+111;
    const bool down=below>=desired||below>=above;
    const int h=std::min(desired,std::max(170,down?below:above));
    popup_->setGeometry(std::clamp(anchor.x(),bounds.left(),bounds.right()-w+1),
                        down?anchor.y()+height()+4:anchor.y()-h-4,w,h);
}

void TrackPicker::showPopup(){
    if(rows_.empty()||!isEnabled())return;
    if(popup_->isVisible()){hidePopup();return;}
    pressedRow_=-1;placePopup();popup_->show();refreshPopup();
    const auto selected=model()->index(std::max(1,currentIndex()),0);
    list_->setCurrentIndex(selected);list_->scrollTo(selected,QAbstractItemView::EnsureVisible);
    list_->setFocus(Qt::PopupFocusReason);update();
}
void TrackPicker::hidePopup(){
    if(popup_->isVisible())popup_->hide();
    QComboBox::hidePopup();update();
}
void TrackPicker::choose(int index){
    setCurrentIndex(index);hidePopup();
}
TrackPicker::Part TrackPicker::partAt(const QPoint& pos,int row) const{
    const int x=pos.x()-list_->visualRect(model()->index(row,0)).left();
    const int off=expanded_?enableWidth:0;
    return x<off?Part::Enabled:x<off+soloWidth?Part::Solo:Part::Name;
}
void TrackPicker::activate(int row,Part part,bool exclusive){
    if(row<1||row>int(rows_.size()))return;
    const int id=row-1;
    if(part==Part::Name){choose(row);return;}
    if(!changesEnabled_)return;
    if(part==Part::Enabled)emit participationToggled(id);
    else if(rows_[id].enabled)emit soloToggled(id,exclusive);
}
bool TrackPicker::eventFilter(QObject* watched,QEvent* event){
    if(watched==popup_&&event->type()==QEvent::Hide){
        pressedRow_=-1;update();
    }
    if(watched==popup_&&event->type()==QEvent::MouseButtonPress){
        // A second click on the selector dismisses the menu without reopening it.
        const auto global=static_cast<QMouseEvent*>(event)->globalPosition().toPoint();
        if(rect().contains(mapFromGlobal(global)))popup_->setAttribute(Qt::WA_NoMouseReplay);
    }
    if(list_&&watched==list_->viewport()){
        if(event->type()==QEvent::ToolTip){
            const auto* tip=static_cast<QHelpEvent*>(event);
            const int row=list_->indexAt(tip->pos()).row();
            if(row<1||row>int(rows_.size()))return true;
            const auto& item=rows_[row-1];
            const auto part=partAt(tip->pos(),row);
            const QString text=part==Part::Name?item.name+" · "+item.channel+"\n点击轨名只改变显示范围":
                !changesEnabled_?"演奏期间无法更改音轨设置":part==Part::Enabled?"勾选参与转换，取消勾选即静音":
                !item.enabled?"请先在「参与转换」中启用该轨":
                item.solo?"取消该轨独奏\nShift + 点击只听该轨":"独奏该轨（可多选）\nShift + 点击只听该轨";
            QToolTip::showText(tip->globalPos(),text,list_->viewport());return true;
        }
        if(event->type()==QEvent::MouseButtonPress||event->type()==QEvent::MouseButtonRelease){
            const auto* mouse=static_cast<QMouseEvent*>(event);
            if(mouse->button()!=Qt::LeftButton)return false;
            const auto pos=mouse->position().toPoint();
            const auto index=list_->indexAt(pos);
            if(event->type()==QEvent::MouseButtonPress){
                pressedRow_=index.row();
                if(pressedRow_>0)pressedPart_=partAt(pos,pressedRow_);
            }else{
                const int row=std::exchange(pressedRow_,-1);
                if(row>0&&index.row()==row&&pressedPart_==partAt(pos,row)){
                    // Focusing a partly visible row may scroll it. Wait until release
                    // so the click cannot land on an adjacent track.
                    list_->setCurrentIndex(index);
                    activate(row,pressedPart_,mouse->modifiers().testFlag(Qt::ShiftModifier));
                }
            }
            return true;
        }
    }
    if((watched==list_||watched==popup_)&&event->type()==QEvent::KeyPress){
        const auto* key=static_cast<QKeyEvent*>(event);
        if(key->key()==Qt::Key_Escape){hidePopup();return true;}
        if(watched==list_){
            if(key->key()==Qt::Key_Return||key->key()==Qt::Key_Enter){activate(list_->currentIndex().row(),Part::Name);return true;}
            if(key->key()==Qt::Key_Space){
                if(!key->isAutoRepeat())activate(list_->currentIndex().row(),
                    key->modifiers()&Qt::ControlModifier?Part::Enabled:Part::Solo,
                    key->modifiers().testFlag(Qt::ShiftModifier));
                return true;
            }
        }
    }
    return QComboBox::eventFilter(watched,event);
}
void TrackPicker::keyPressEvent(QKeyEvent* event){
    if(event->key()==Qt::Key_Return||event->key()==Qt::Key_Enter||event->key()==Qt::Key_Space){
        showPopup();return;
    }
    QComboBox::keyPressEvent(event);
}
void TrackPicker::paintEvent(QPaintEvent*){
    QPainter p(this);p.setRenderHint(QPainter::Antialiasing);
    const bool open=popup_->isVisible(),highlight=open||hasFocus();
    if(!isEnabled())p.setOpacity(.6);
    p.setPen(Theme::color(highlight?"#178e80":"#c4d3da"));
    p.setBrush(Theme::color(open?"#e5f3ef":underMouse()?"#e9f3f7":"#ffffff"));
    p.drawRoundedRect(QRectF(rect()).adjusted(.5,.5,-.5,-.5),5,5);
    const int id=currentIndex()-1,mid=height()/2;
    int left=4,right=width()-16;
    if(id>=0){
        swatch(p,QRectF(left,mid-4,9,9),trackColor(id));left+=11;
    }
    if(soloCount_>0){
        const int w=soloCount_>1?19:14;
        right-=w;
        const QString badge=soloCount_==1?"S":soloCount_<10?QString("S%1").arg(soloCount_):"S+";
        swatch(p,QRectF(right,mid-8,w,16),soloCount_==1?trackColor(firstSolo_):Theme::color("#526fa8"),badge);
        right-=2;
    }
    auto font=this->font();font.setPixelSize(12);p.setFont(font);
    const auto color=Theme::color(open?"#0e796c":"#203d4e");p.setPen(color);
    const QString text=id<0?QString("全部音轨"):QString("轨 %1").arg(rows_[id].number);
    p.drawText(QRect(left,0,right-left,height()),Qt::AlignCenter,p.fontMetrics().elidedText(text,Qt::ElideRight,right-left));
    p.setPen(QPen(color,1.4,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
    const int d=open?-2:2;
    p.drawPolyline(QPolygon{QPoint(width()-12,mid-d),QPoint(width()-8,mid+d),QPoint(width()-4,mid-d)});
}
}
