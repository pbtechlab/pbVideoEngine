/**
 * @file EditHistory.cpp
 * @brief Undo/Redo 編集コマンドの実装
 *
 * EditCommand サブクラスの具体的な操作実装と、
 * EditHistory による履歴管理ロジックを提供する。
 */

#include "pbVideoEngine/EditCommand.h"

#include <algorithm>
#include <stdexcept>

namespace pbve {

// ============================================================
// AddClipCommand — クリップ追加コマンド
// ============================================================

AddClipCommand::AddClipCommand(EditTimeline& tl, TrackId trackId, const Clip& clip)
    : timeline_(tl)
    , trackId_(trackId)
    , clip_(clip)
{
}

void AddClipCommand::execute() {
    // タイムラインにクリップを追加し、採番された ID を保存する
    addedClipId_ = timeline_.addClip(trackId_, clip_);
}

void AddClipCommand::undo() {
    // execute() で追加したクリップを削除して元に戻す
    if (addedClipId_ != kInvalidClipId) {
        timeline_.removeClip(addedClipId_);
        addedClipId_ = kInvalidClipId;
    }
}

std::string AddClipCommand::description() const {
    return "クリップ追加: " + clip_.source.filePath;
}

// ============================================================
// RemoveClipCommand — クリップ削除コマンド
// ============================================================

RemoveClipCommand::RemoveClipCommand(EditTimeline& tl, ClipId clipId)
    : timeline_(tl)
    , clipId_(clipId)
{
}

void RemoveClipCommand::execute() {
    // 削除前にクリップ情報とトラック ID を保存しておく（undo 用）
    const Clip* clip = timeline_.getClip(clipId_);
    if (!clip) {
        // 対象クリップが存在しない場合は何もしない
        return;
    }
    savedClip_ = *clip;

    // クリップが所属するトラックを検索して保存する
    // （removeClip 後はトラック情報が消えるため事前に取得する）
    trackId_ = kInvalidTrackId;
    for (TrackId tid : timeline_.getAllTrackIds()) {
        const Track* track = timeline_.getTrack(tid);
        if (!track) continue;
        for (const Clip& c : track->clips) {
            if (c.id == clipId_) {
                trackId_ = tid;
                break;
            }
        }
        if (trackId_ != kInvalidTrackId) break;
    }

    // クリップを削除する
    timeline_.removeClip(clipId_);
}

void RemoveClipCommand::undo() {
    // 保存しておいたクリップを元のトラックに復元する
    if (trackId_ == kInvalidTrackId || !savedClip_.isValid()) {
        return;
    }
    // addClip は新しい ID を採番するが、savedClip_ の id を使って
    // 元の ID で復元したいため、savedClip_ の id をそのまま渡す
    // （EditTimeline::addClip が id フィールドを無視して再採番する場合は
    //   undo 後の ID が変わる可能性があるため注意）
    ClipId restoredId = timeline_.addClip(trackId_, savedClip_);
    // undo 後の参照 ID を更新する（再採番された場合に追跡できるよう保持）
    clipId_ = restoredId;
}

std::string RemoveClipCommand::description() const {
    return "クリップ削除: " + savedClip_.source.filePath;
}

// ============================================================
// MoveClipCommand — クリップ移動コマンド
// ============================================================

MoveClipCommand::MoveClipCommand(EditTimeline& tl, ClipId clipId, int64_t newStartPts)
    : timeline_(tl)
    , clipId_(clipId)
    , newStartPts_(newStartPts)
{
}

void MoveClipCommand::execute() {
    // 現在の開始 PTS を保存しておく（undo 用）
    const Clip* clip = timeline_.getClip(clipId_);
    if (clip) {
        oldStartPts_ = clip->timelineStartPts;
    }
    // クリップを新しい位置に移動する
    timeline_.moveClip(clipId_, newStartPts_);
}

void MoveClipCommand::undo() {
    // 元の開始 PTS に戻す
    timeline_.moveClip(clipId_, oldStartPts_);
}

std::string MoveClipCommand::description() const {
    return "クリップ移動: ID=" + std::to_string(clipId_)
         + " PTS " + std::to_string(oldStartPts_)
         + " -> " + std::to_string(newStartPts_);
}

// ============================================================
// TrimClipInCommand — クリップ in 点トリムコマンド
// ============================================================

TrimClipInCommand::TrimClipInCommand(EditTimeline& tl, ClipId clipId, int64_t newInPts)
    : timeline_(tl)
    , clipId_(clipId)
    , newInPts_(newInPts)
{
}

void TrimClipInCommand::execute() {
    // 現在の in 点 PTS を保存しておく（undo 用）
    const Clip* clip = timeline_.getClip(clipId_);
    if (clip) {
        oldInPts_ = clip->sourceInPts;
    }
    // in 点を新しい値にトリムする
    timeline_.trimClipIn(clipId_, newInPts_);
}

void TrimClipInCommand::undo() {
    // 元の in 点 PTS に戻す
    timeline_.trimClipIn(clipId_, oldInPts_);
}

std::string TrimClipInCommand::description() const {
    return "クリップ in 点トリム: ID=" + std::to_string(clipId_)
         + " PTS " + std::to_string(oldInPts_)
         + " -> " + std::to_string(newInPts_);
}

// ============================================================
// EditHistory — Undo/Redo 履歴管理
// ============================================================

EditHistory::EditHistory(int maxHistorySize)
    : maxHistorySize_(maxHistorySize)
{
}

EditHistory::~EditHistory() = default;

/**
 * @brief コマンドを実行して Undo スタックに追加する
 *
 * 実行手順:
 * 1. Redo スタックをクリアする（新規操作後は Redo 不可）
 * 2. コマンドの execute() を呼び出す
 * 3. Undo スタックの先頭に積む
 * 4. maxHistorySize_ を超えた場合は最古（末尾）のコマンドを削除する
 */
void EditHistory::execute(std::unique_ptr<EditCommand> cmd) {
    if (!cmd) return;

    // 新規操作が行われたため Redo スタックをクリアする
    redoStack_.clear();

    // コマンドを実行する
    cmd->execute();

    // Undo スタックの先頭（最新）に積む
    undoStack_.push_front(std::move(cmd));

    // 最大サイズを超えた場合は最古（末尾）を削除する
    while (static_cast<int>(undoStack_.size()) > maxHistorySize_) {
        undoStack_.pop_back();
    }
}

/**
 * @brief 直前の操作を元に戻す
 *
 * Undo スタックの先頭コマンドを取り出して undo() を呼び、
 * Redo スタックの先頭に積む。
 */
bool EditHistory::undo() {
    if (undoStack_.empty()) return false;

    // Undo スタックの先頭（最新）を取り出す
    auto cmd = std::move(undoStack_.front());
    undoStack_.pop_front();

    // コマンドを元に戻す
    cmd->undo();

    // Redo スタックの先頭に積む
    redoStack_.push_front(std::move(cmd));

    return true;
}

/**
 * @brief 直前の Undo をやり直す
 *
 * Redo スタックの先頭コマンドを取り出して execute() を呼び、
 * Undo スタックの先頭に積む。
 */
bool EditHistory::redo() {
    if (redoStack_.empty()) return false;

    // Redo スタックの先頭（最新）を取り出す
    auto cmd = std::move(redoStack_.front());
    redoStack_.pop_front();

    // コマンドを再実行する
    cmd->execute();

    // Undo スタックの先頭に積む
    undoStack_.push_front(std::move(cmd));

    return true;
}

bool EditHistory::canUndo() const {
    return !undoStack_.empty();
}

bool EditHistory::canRedo() const {
    return !redoStack_.empty();
}

/**
 * @brief Undo スタックの説明リストを返す（先頭=最新）
 */
std::vector<std::string> EditHistory::getUndoHistory() const {
    std::vector<std::string> result;
    result.reserve(undoStack_.size());
    for (const auto& cmd : undoStack_) {
        result.push_back(cmd->description());
    }
    return result;
}

/**
 * @brief Redo スタックの説明リストを返す（先頭=最新）
 */
std::vector<std::string> EditHistory::getRedoHistory() const {
    std::vector<std::string> result;
    result.reserve(redoStack_.size());
    for (const auto& cmd : redoStack_) {
        result.push_back(cmd->description());
    }
    return result;
}

/**
 * @brief 全履歴をクリアする
 */
void EditHistory::clear() {
    undoStack_.clear();
    redoStack_.clear();
}

} // namespace pbve
