#pragma once
#include "core/music.h"
#include <QAbstractScrollArea>
#include <QPointer>
#include <QTimer>
#include <memory>
#include <set>

class QPainter;
namespace rock {
class PianoRoll : public QAbstractScrollArea {
    Q_OBJECT
public:
    explicit PianoRoll(QWidget* parent=nullptr);
    void setRulerControl(QWidget* control);
    void setMusic(std::shared_ptr<const Song> song, std::shared_ptr<const Conversion> result);
    void setPracticeMode(bool enabled,const Settings& settings={});
    void setPracticeKeys(const std::array<int,9>& keyLabels);
    void setTrackFilter(int track);
    void setZoom(double pixelsPerSecond);
    void fitAll();
    void setPlayhead(double seconds, bool follow=false);
    void setPlaybackRange(double first,double last){rangeStart_=first;rangeEnd_=last;viewport()->update();}
    void selectSource(int source, bool reveal=true);
    void selectSources(std::set<int> sources, bool reveal=false);
    const std::set<int>& selectedSources() const {return selection_;}
    void setDeleteMode(bool enabled);
    void setAddMode(bool enabled);
    bool addMode() const {return addMode_;}
    void setEditingEnabled(bool enabled);
    bool isEditing() const;
    int selectedSource() const {return selected_;}
    double zoom() const {return pixels_;}
signals:
    void noteSelected(int source);
    void seekRequested(double seconds);
    void zoomChanged(double pixels);
    void editStarted();
    void notesEdited(const std::vector<rock::MappedNote>& notes);
    void deleteRequested();
    void copyRequested();
    void cutRequested();
    void pasteRequested();
    void addRequested(double start, int target);
    void addModeChanged(bool enabled);
    void rangeEdited(double first,double last);
    void rangeBoundaryToPlayheadRequested(bool left,double seconds);
protected:
    bool event(QEvent*) override;
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    void contextMenuEvent(QContextMenuEvent*) override;
    void wheelEvent(QWheelEvent*) override;
private:
    QPointer<QWidget> rulerControl_;
    std::shared_ptr<const Song> song_;
    std::shared_ptr<const Conversion> result_;
    int filter_{-1}, selected_{-1};
    double pixels_{80}, playhead_{};
    double rangeStart_{},rangeEnd_{-1},savedRangeStart_{},savedRangeEnd_{};
    enum class Gesture {None, Move, LeftEdge, RightEdge, Box, RangeLeft, RangeRight};
    Gesture gesture_{Gesture::None};
    std::set<int> selection_, selectionBefore_;
    std::vector<MappedNote> originals_, previews_;
    bool additiveBox_{};
    QPointF pressPosition_, lastPointer_;
    double pressOffset_{};
    bool dragMoved_{}, deleteMode_{}, addMode_{}, editingEnabled_{true};
    bool practiceMode_{},editingBeforePractice_{true};
    Settings practiceSettings_;
    std::array<int,9> practiceKeys_{};
    struct BarSegment {double first{},last{},length{};quint64 number{1};};
    std::vector<BarSegment> bars_;
    QTimer dragScroll_;
    static constexpr int top_=44;
    int gutter_{92};
    int rowHeight() const;
    QRectF noteRect(const MappedNote& n) const;
    int hit(const QPointF& point) const;
    bool visibleNote(const MappedNote& n) const;
    bool editable(int source) const;
    Gesture partAt(int source, const QPointF& point) const;
    Gesture rangePartAt(const QPointF& point) const;
    bool draggingRange() const{return gesture_==Gesture::RangeLeft||gesture_==Gesture::RangeRight;}
    static std::pair<QRectF,QRectF> handles(const QRectF& rect);
    void updateGesture(const QPointF& point);
    void cancelGesture();
    void notifySelection();
    QRectF selectionRect() const;
    void transposeSelection(int delta);
    void updateRange();
    void rebuildBars();
    void drawPracticeRuler(QPainter& painter,double left,int width,int height);
};
}
