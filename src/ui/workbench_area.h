#pragma once
#include <QComboBox>
#include <QWidget>
#include <array>

class QPushButton;
class QSplitter;

namespace rock {
QWidget* makeWorkbenchLogo(QPushButton* iconButton);

class WorkbenchComboBox final : public QComboBox {
protected:
    void paintEvent(QPaintEvent* event) override;
};

// The two side cards share the editor's splitter on a desktop. In a narrow
// window the same widgets open over the editor, without changing saved widths.
class WorkbenchArea final : public QWidget {
    Q_OBJECT
public:
    enum Panel { Library, Parameters, Transport };
    WorkbenchArea(QWidget* library,QWidget* editor,QWidget* parameters);
    QWidget* switches() const {return switches_;}
    bool expanded(Panel panel) const;
    void savePanelState() const;
    void reveal(Panel panel);
    bool handleShortcut(QKeyEvent* event,bool transportOnly);
    bool dismissDrawer();
    void replaceEditor(QWidget* editor);
    QList<int> panelSizes() const;
    void restorePanelSizes(const QList<int>& sizes,bool restoringRecent);
signals:
    void transportChanged(bool visible);
protected:
    void resizeEvent(QResizeEvent* event) override;
    bool eventFilter(QObject* watched,QEvent* event) override;
private:
    void setExpanded(Panel panel,bool visible);
    void arrange(bool initial=false);
    void refreshSwitches();
    int preferredWidth(int side) const;
    QSplitter* splitter_{};
    std::array<QWidget*,2> cards_{},docks_{};
    std::array<int,2> widths_{};
    std::array<bool,3> visible_{};
    std::array<QPushButton*,3> buttons_{};
    QWidget *switches_{},*shade_{};
    bool compact_{};
    int drawer_{-1};
};
}
