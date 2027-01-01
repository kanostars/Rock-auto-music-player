#include "editor_header.h"
#include "app/preferences.h"
#include "theme.h"
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QTextDocumentFragment>
#include <QVariantAnimation>
#include <algorithm>

namespace rock {
class SongTitle final : public QLabel {
public:
    explicit SongTitle(QWidget* parent):QLabel(parent){
        setObjectName("songTitle");setProperty("role","title");setTextFormat(Qt::PlainText);
        scroll_.setLoopCount(-1);
        connect(&scroll_,&QVariantAnimation::valueChanged,this,[this](const QVariant& v){
            const int pos=v.toInt();
            if(pos!=offset_){offset_=pos;update();}
        });
    }
    void setSong(const QString& text){
        setText(text);setToolTip(text);restart();
    }
protected:
    void resizeEvent(QResizeEvent* e) override{QLabel::resizeEvent(e);restart();}
    void showEvent(QShowEvent* e) override{QLabel::showEvent(e);restart();}
    void hideEvent(QHideEvent* e) override{scroll_.stop();QLabel::hideEvent(e);}
    void changeEvent(QEvent* e) override{
        QLabel::changeEvent(e);
        if(e->type()==QEvent::FontChange||e->type()==QEvent::StyleChange)restart();
    }
    void enterEvent(QEnterEvent* e) override{
        if(scroll_.state()==QAbstractAnimation::Running)scroll_.pause();
        QLabel::enterEvent(e);
    }
    void leaveEvent(QEvent* e) override{
        if(scroll_.state()==QAbstractAnimation::Paused)scroll_.resume();
        QLabel::leaveEvent(e);
    }
    void paintEvent(QPaintEvent* e) override{
        if(scroll_.state()==QAbstractAnimation::Stopped){QLabel::paintEvent(e);return;}
        QPainter p(this);p.setPen(palette().windowText().color());p.setClipRect(contentsRect());
        p.drawText(contentsRect().adjusted(-offset_,0,0,0),Qt::AlignVCenter|Qt::AlignLeft|Qt::TextSingleLine,text());
    }
private:
    QVariantAnimation scroll_;
    int offset_{};
    void restart(){
        scroll_.stop();offset_=0;update();
        const int overflow=fontMetrics().horizontalAdvance(text())-contentsRect().width();
        if(!isVisible()||overflow<=0||width()<=0)return;
        // Hold both ends for a moment. Only the clipped title repaints.
        const int duration=2*(1200+overflow*32);
        const double rest=1200.0/duration;
        scroll_.setDuration(duration);
        scroll_.setKeyValues({{0.,0},{rest,0},{.5,overflow},{.5+rest,overflow},{1.,0}});
        scroll_.start();
        if(underMouse())scroll_.pause();
    }
};

EditorHeader::EditorHeader(QWidget* parent):QWidget(parent),title_(new SongTitle(this)),stats_(new QLabel(this)){
    setObjectName("editorHeader");setFixedHeight(28);setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
    stats_->setObjectName("songStatistics");stats_->setProperty("role","muted");
    stats_->setTextFormat(Qt::RichText);stats_->setWordWrap(false);
    stats_->setAlignment(Qt::AlignRight|Qt::AlignVCenter);
    title_->setSong("等待第一首旋律");
    variants_={"导入 MIDI 后，自动生成九键音符轨道"};
    connect(&Preferences::instance(),&Preferences::themeChanged,this,[this]{arrange();});
    arrange();
}
void EditorHeader::setSongTitle(const QString& text){title_->setSong(text);}
void EditorHeader::clear(){
    title_->setSong("尚未选择歌曲");variants_={"请导入 MIDI 文件"};arrange();
}
void EditorHeader::setSummary(const Song& song,const Conversion& r,int originals,int added){
    auto format=[&](QString text){
        return text.arg(song.format).arg(song.ppq).arg(song.tracks.size()).arg(originals)
                   .arg(added).arg(r.exact).arg(r.approximate).arg(r.skipped).arg(r.conflicts);
    };
    const QString full=format("SMF %1 / %2 PPQ · %3 个音轨 · <span style='color:#516c7c'>%4 个原始音符</span>"
        " · <span style='color:#526fa8'>新增 %5</span> · <span style='color:#178e80'>同音名 %6</span>"
        " · <span style='color:#a77722'>近似转换 %7</span> · <span style='color:#748593'>已跳过 %8</span>"
        " · <span style='color:#bd4f5b'>同键冲突 %9</span>");
    if(variants_.front()==full)return;
    variants_={full,
        format("SMF %1 / %2 PPQ · %3 轨 · 原始 %4 · 新增 %5 · <span style='color:#178e80'>同音名 %6</span>"
               " · <span style='color:#a77722'>近似 %7</span> · 跳过 %8 · <span style='color:#bd4f5b'>冲突 %9</span>"),
        format("SMF%1 / %2 · %3轨 · 原%4 · +%5 · 同%6 · 近%7 · 跳%8 · <span style='color:#bd4f5b'>冲%9</span>")};
    arrange();
}
void EditorHeader::resizeEvent(QResizeEvent* e){QWidget::resizeEvent(e);arrange();}
void EditorHeader::arrange(){
    const int available=std::max(0,width()-112);
    for(const auto& variant:variants_){
        Theme::setRichText(stats_,variant);
        if(stats_->sizeHint().width()<=available)break;
    }
    const QString plain=QTextDocumentFragment::fromHtml(variants_.front()).toPlainText();
    stats_->setToolTip(plain);stats_->setAccessibleName(plain);
    if(stats_->sizeHint().width()>available)
        Theme::setRichText(stats_,stats_->fontMetrics().elidedText(plain,Qt::ElideRight,available));
    const int w=std::min(available,stats_->sizeHint().width()+1);
    stats_->setGeometry(width()-w,0,w,height());
    title_->setGeometry(0,0,std::max(0,width()-w-12),height());
}

namespace {
QIcon editorIcon(EditorTools::Command action,bool detached){
    // Author the glyphs at 24 logical pixels with extra samples for high-DPI monitors.
    QPixmap pixmap(72,72);pixmap.setDevicePixelRatio(3);pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(Theme::color("#315162"),1.8,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
    auto line=[&](int x,int y,int a,int b){p.drawLine(x,y,a,b);};
    auto corner=[&](int x,int y,int u,int v){line(x,y,x+u,y);line(x,y,x,y+v);};
    switch(action){
    case EditorTools::Reset:
        p.setPen(QPen(Theme::color("#526fa8"),2,Qt::SolidLine,Qt::RoundCap));
        p.drawArc(3,3,18,18,20*16,145*16);p.drawArc(3,3,18,18,200*16,145*16);
        corner(21,9,-5,-5);corner(3,15,5,5);break;
    case EditorTools::Cut:
        p.drawEllipse(QPoint(6,6),3,3);p.drawEllipse(QPoint(6,18),3,3);
        line(8,8,21,21);line(8,16,21,3);break;
    case EditorTools::Insert:
        p.drawPolyline(QPolygon{{10,20},{3,20},{3,4},{19,4},{19,10}});
        p.setPen(QPen(Theme::color("#16865a"),2.4,Qt::SolidLine,Qt::RoundCap));
        line(17,12,17,22);line(12,17,22,17);break;
    case EditorTools::Fit:
        line(2,4,2,20);line(22,4,22,20);line(5,12,19,12);
        for(int y:{8,16}){line(9,y,5,12);line(15,y,19,12);}break;
    case EditorTools::Expand:
        for(int dx:{-1,1})for(int dy:{-1,1}){
            const int dist=detached?3:9,arm=detached?6:-6;
            corner(12+dist*dx,12+dist*dy,arm*dx,arm*dy);
        }break;
    case EditorTools::Undo:case EditorTools::Redo:
        if(action==EditorTools::Redo){p.translate(24,0);p.scale(-1,1);}
        line(9,4,3,10);line(3,10,9,16);line(3,10,15,10);
        p.drawArc(9,10,12,12,0,90*16);line(21,16,21,19);break;
    case EditorTools::Hand:
        p.drawRoundedRect(QRect(4,3,16,18),2,2);line(13,14,13,8);line(13,8,16,7);
        p.drawEllipse(QRect(8,13,5,4));break;
    case EditorTools::Keys:
        p.drawRoundedRect(QRect(2,5,20,14),2,2);line(8,15,16,15);
        for(int x:{6,10,14,18})for(int y:{9,12})p.drawPoint(x,y);break;
    case EditorTools::Export:
        line(12,3,12,15);line(7,10,12,15);line(17,10,12,15);
        p.drawPolyline(QPolygon{{4,15},{4,20},{20,20},{20,15}});break;
    case EditorTools::PointDelete:
        p.drawPolygon(QPolygon{{3,3},{9,19},{12,12},{19,9}});
        line(15,15,21,21);line(21,15,15,21);break;
    case EditorTools::Remove:
        line(4,6,20,6);line(9,3,15,3);p.drawPolyline(QPolygon{{6,6},{7,21},{17,21},{18,6}});
        line(10,10,10,17);line(14,10,14,17);break;
    case EditorTools::Add:
        p.drawEllipse(QRect(3,14,8,6));line(11,17,11,4);line(11,4,18,3);
        line(15,12,22,12);line(18,8,18,16);break;
    default:break;
    }
    return QIcon(pixmap);
}
}
EditorTools::EditorTools(QWidget* parent):QWidget(parent){
    setObjectName("editorTools");setFixedHeight(32);setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
    auto* layout=new QHBoxLayout(this);layout->setContentsMargins(0,0,0,0);layout->setSpacing(4);
    layout->setSizeConstraint(QLayout::SetNoConstraint);
    captions_={"添加音符","删除","点选删除","撤销","重做","导出 MIDI","复制手弹谱","复制键谱",
               "重置片段区间","删除片段","创建空片段","查看全部","全屏轨道"};
    const char* names[]={"addNoteButton","deleteNoteButton","deleteMode","undoButton","redoButton",
        "exportMidiButton","copyHandScoreButton","copyKeyScoreButton","resetTimelineRange","deleteTimeRange",
        "createTimeRange","fitButton","expandTrackButton"};
    for(int i=0;i<Total;++i){
        if(i==Export)layout->addSpacing(6);
        if(i==Reset)layout->addStretch();
        if(i==Fit){
            auto* divider=new QFrame;divider->setFixedSize(1,20);
            Theme::setStyle(divider,"background:#c4d3da;border:0;");layout->addWidget(divider);
        }
        auto* b=buttons_[i]=new QPushButton(this);
        b->setObjectName(names[i]);b->setAccessibleName(captions_[i]);b->setToolTip(captions_[i]);
        b->setIconSize({19,19});b->setCursor(Qt::PointingHandCursor);b->setFixedHeight(30);
        Theme::setStyle(b,"padding:0;");layout->addWidget(b);
        b->setEnabled(i>=Fit);
    }
    buttons_[Add]->setCheckable(true);buttons_[PointDelete]->setCheckable(true);
    connect(&Preferences::instance(),&Preferences::themeChanged,this,&EditorTools::refreshIcons);
    refreshIcons();setDetached(false);
}
void EditorTools::refreshIcons(){
    for(int i=0;i<Total;++i)icons_[i]=editorIcon(Command(i),detached_);
    arrange();
}
void EditorTools::setDetached(bool detached){
    detached_=detached;
    icons_[Expand]=editorIcon(Expand,detached_);buttons_[Expand]->setIcon(icons_[Expand]);
    buttons_[Expand]->setAccessibleName(detached?"返回主界面":"全屏轨道");
    buttons_[Expand]->setToolTip(detached?"返回主界面，保留当前编辑和播放状态":"全屏轨道，在独立窗口播放与编辑");
}
void EditorTools::setSelectionSize(size_t count){
    const QString caption=count>1?QString("删除 (%1)").arg(count):QString("删除");
    if(captions_[Remove]==caption)return;
    captions_[Remove]=caption;buttons_[Remove]->setAccessibleName(caption);arrange();
}
void EditorTools::resizeEvent(QResizeEvent* e){QWidget::resizeEvent(e);arrange();}
void EditorTools::arrange(){
    constexpr int square=30;
    std::array<int,Total> widths;
    int required=4*Total+7;
    for(int i=0;i<Total;++i){
        auto* b=buttons_[i];b->ensurePolished();
        widths[i]=i>=Reset?square:b->fontMetrics().horizontalAdvance(captions_[i])+16;
        required+=widths[i];
    }
    // Keep the five rightmost tools together. Compress less frequent actions
    // before the splitter or a large selection can force the window wider.
    for(auto i:{Undo,Redo,Hand,Keys,Remove,PointDelete,Export,Add}){
        if(required<=width())break;
        required-=widths[i]-square;widths[i]=square;
    }
    for(int i=0;i<Total;++i){
        const bool icon=widths[i]==square;
        auto* b=buttons_[i];b->setFixedWidth(widths[i]);
        b->setText(icon?QString():captions_[i]);b->setIcon(icon?icons_[i]:QIcon());
    }
}
}
