#pragma once
#include "core/music.h"
#include <QIcon>
#include <QWidget>
#include <array>

class QLabel;
class QPushButton;

namespace rock {
class SongTitle;
class EditorHeader final : public QWidget {
public:
    explicit EditorHeader(QWidget* parent=nullptr);
    void setSongTitle(const QString& text);
    void setSummary(const Song& song,const Conversion& result,int originals,int added);
    void clear();
protected:
    void resizeEvent(QResizeEvent*) override;
private:
    SongTitle* title_;
    QLabel* stats_;
    QStringList variants_;
    void arrange();
};

class EditorTools final : public QWidget {
public:
    enum Command {Add,Remove,PointDelete,Undo,Redo,Export,Hand,Keys,Reset,Cut,Insert,Fit,Expand,Total};
    explicit EditorTools(QWidget* parent=nullptr);
    QPushButton* button(Command action) const {return buttons_[action];}
    void setSelectionSize(size_t count);
    void setDetached(bool detached);
protected:
    void resizeEvent(QResizeEvent*) override;
private:
    std::array<QPushButton*,Total> buttons_{};
    std::array<QString,Total> captions_{};
    std::array<QIcon,Total> icons_{};
    bool detached_{};
    void refreshIcons();
    void arrange();
};
}
