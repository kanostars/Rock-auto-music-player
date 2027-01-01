#pragma once
#include "core/music.h"
#include <QComboBox>

class QFrame;
class QLabel;
class QListView;
class QPushButton;

namespace rock {
// The combo's current data is only a view filter. The colored swatches
// and participation checkboxes edit the song's conversion settings.
class TrackPicker final : public QComboBox {
    Q_OBJECT
public:
    explicit TrackPicker(QWidget* parent=nullptr);
    void setTracks(const std::vector<Track>& tracks);
    void sync(const Settings& settings,const std::vector<int>& added);
    void setChangesEnabled(bool enabled);
    int preferredTrack() const {return preferred_;}
    void showPopup() override;
    void hidePopup() override;
signals:
    void soloToggled(int track,bool exclusive);
    void participationToggled(int track);
    void allRequested(bool enabled);
    void clearSoloRequested();
protected:
    void paintEvent(QPaintEvent*) override;
    bool eventFilter(QObject*,QEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
private:
    enum class Part { Name, Solo, Enabled };
    struct Row {
        QString name,channel;
        int number{},count{},added{};
        bool enabled{},solo{};
    };
    std::vector<Row> rows_;
    int preferred_{-1},soloCount_{},firstSolo_{-1};
    bool expanded_{},changesEnabled_{true};
    QFrame* popup_{};
    QListView* list_{};
    QLabel* enableLabel_{};
    QPushButton *all_{},*options_{},*enableAll_{},*disableAll_{},*clearSolo_{};
    void refreshPopup();
    void placePopup();
    void choose(int index);
    Part partAt(const QPoint& pos,int row) const;
    void activate(int row,Part part,bool exclusive=false);
    int pressedRow_{-1};
    Part pressedPart_{Part::Name};
    class Delegate;
};
}
