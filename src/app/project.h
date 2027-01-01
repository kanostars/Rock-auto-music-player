#pragma once
#include "core/music.h"
#include <QList>
#include <QString>
#include <functional>
#include <memory>
#include <optional>

namespace rock {
struct ProjectEditChange {
    int source{};
    std::optional<NoteEdit> before,after;
    bool operator==(const ProjectEditChange&) const = default;
};
struct ProjectTimelineState {
    Song song;
    NoteEdits edits;
    int first{},last{-1};
    bool operator==(const ProjectTimelineState&) const = default;
};
struct ProjectHistoryEntry {
    // Saved checkpoints and undo/redo share these immutable payloads.
    QList<ProjectEditChange> changes;
    std::shared_ptr<const ProjectTimelineState> before,after;
    ProjectHistoryEntry()=default;
    ProjectHistoryEntry(QList<ProjectEditChange> c):changes(std::move(c)){}
    ProjectHistoryEntry(ProjectTimelineState b,ProjectTimelineState a)
        :before(std::make_shared<const ProjectTimelineState>(std::move(b))),
         after(std::make_shared<const ProjectTimelineState>(std::move(a))){}
    bool operator==(const ProjectHistoryEntry&) const;
};
struct ProjectSession {
    QString path;
    std::shared_ptr<Song> song;
    Settings settings;
    std::shared_ptr<Conversion> result;
    NoteEdits edits;
    std::vector<ProjectHistoryEntry> history;
    size_t historyCursor{};
    int rangeFirst{},rangeLast{-1};
    void record(ProjectHistoryEntry entry);
};
struct ProjectOptions {
    int current{-1};
    int volume{60},playMode{3};
    int countdown{5};bool activateTarget{true};
    std::optional<Settings> pendingSettings;
};
struct ProjectState : ProjectOptions {
    std::vector<ProjectSession> sessions;
    double position{},zoom{80};
    int trackFilter{-1},tab{},horizontalScroll{},verticalScroll{};
    std::vector<int> selectedSources;
    QList<int> splitterSizes;
};
enum class ProjectStorage {Embedded,Linked};
enum class MissingMidiAction {Locate,Skip,Cancel};
struct MissingMidiResolution {MissingMidiAction action{MissingMidiAction::Cancel};QString path;};
struct ProjectLoadInfo {
    ProjectStorage storage{ProjectStorage::Embedded};
    std::vector<int> skippedOriginalIndexes;
    bool relocated{};
};
bool saveProject(const QString& path,const ProjectState&,ProjectStorage,QString& error);
bool loadProject(const QString& path,ProjectState& output,QString& error,
                 const std::function<MissingMidiResolution(const QString&)>& locateMissing={},
                 ProjectLoadInfo* info=nullptr);
// Compare live content directly to the last successful save/load. No JSON,
// selection, scroll position or playback cursor is needed for a dirty check.
class ProjectCheckpoint {
public:
    void reset(const std::vector<ProjectSession>& sessions,const ProjectOptions& options);
    bool matches(const std::vector<ProjectSession>& sessions,const ProjectOptions& options) const;
private:
    ProjectOptions options_;
    std::vector<ProjectSession> sessions_;
};
}
