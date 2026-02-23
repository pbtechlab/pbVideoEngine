/**
 * @file EditCommand.h
 * @brief Undo/Redo 用編集コマンドインターフェース
 *
 * Command パターンによる可逆操作の基底クラスと具体的なコマンド実装を提供する。
 * EditHistory クラスで Undo/Redo スタックを管理する。
 */
#pragma once
#include "Timeline.h"
#include <memory>
#include <string>
#include <deque>
#include <vector>
#include <functional>

namespace pbve {

/**
 * @class EditCommand
 * @brief 可逆操作の基底クラス（Command パターン）
 *
 * すべての編集操作はこのクラスを継承して実装する。
 * execute() で操作を実行し、undo() で元に戻す。
 */
class EditCommand {
public:
    virtual ~EditCommand() = default;

    /// コマンドを実行する
    virtual void execute() = 0;

    /// コマンドを元に戻す
    virtual void undo() = 0;

    /// このコマンドの説明文字列を返す（UI 表示用）
    virtual std::string description() const = 0;
};

// ============================================================
// 具体的なコマンド実装
// ============================================================

/**
 * @class AddClipCommand
 * @brief クリップ追加コマンド
 *
 * 指定トラックにクリップを追加する。
 * undo() では追加したクリップを削除して元の状態に戻す。
 */
class AddClipCommand : public EditCommand {
public:
    /**
     * @brief コンストラクタ
     * @param tl 操作対象タイムライン
     * @param trackId クリップを追加するトラックの ID
     * @param clip 追加するクリップ（ID は execute() 時に自動採番される）
     */
    AddClipCommand(EditTimeline& tl, TrackId trackId, const Clip& clip);

    void execute() override;
    void undo() override;
    std::string description() const override;

private:
    EditTimeline& timeline_;   ///< 操作対象タイムライン
    TrackId trackId_;          ///< 追加先トラック ID
    Clip clip_;                ///< 追加するクリップのテンプレート
    ClipId addedClipId_ = kInvalidClipId;  ///< execute() で採番されたクリップ ID
};

/**
 * @class RemoveClipCommand
 * @brief クリップ削除コマンド
 *
 * 指定クリップを削除する。
 * undo() では削除前のクリップを元のトラックに復元する。
 */
class RemoveClipCommand : public EditCommand {
public:
    /**
     * @brief コンストラクタ
     * @param tl 操作対象タイムライン
     * @param clipId 削除するクリップの ID
     */
    RemoveClipCommand(EditTimeline& tl, ClipId clipId);

    void execute() override;
    void undo() override;
    std::string description() const override;

private:
    EditTimeline& timeline_;         ///< 操作対象タイムライン
    ClipId clipId_;                  ///< 削除対象クリップ ID
    TrackId trackId_ = kInvalidTrackId;  ///< 削除前に所属していたトラック ID
    Clip savedClip_;                 ///< undo() 復元用に保存したクリップ
};

/**
 * @class MoveClipCommand
 * @brief クリップ移動コマンド
 *
 * タイムライン上のクリップ開始位置を変更する。
 * undo() では元の開始 PTS に戻す。
 */
class MoveClipCommand : public EditCommand {
public:
    /**
     * @brief コンストラクタ
     * @param tl 操作対象タイムライン
     * @param clipId 移動対象クリップ ID
     * @param newStartPts 移動後のタイムライン開始 PTS
     */
    MoveClipCommand(EditTimeline& tl, ClipId clipId, int64_t newStartPts);

    void execute() override;
    void undo() override;
    std::string description() const override;

private:
    EditTimeline& timeline_;     ///< 操作対象タイムライン
    ClipId clipId_;              ///< 移動対象クリップ ID
    int64_t newStartPts_;        ///< 移動後の開始 PTS
    int64_t oldStartPts_ = 0;    ///< 元の開始 PTS（undo 用）
};

/**
 * @class TrimClipInCommand
 * @brief クリップトリムコマンド（in 点）
 *
 * クリップのソース in 点（ソース内開始 PTS）を変更する。
 * undo() では元の in 点に戻す。
 */
class TrimClipInCommand : public EditCommand {
public:
    /**
     * @brief コンストラクタ
     * @param tl 操作対象タイムライン
     * @param clipId トリム対象クリップ ID
     * @param newInPts 新しいソース内 in 点 PTS
     */
    TrimClipInCommand(EditTimeline& tl, ClipId clipId, int64_t newInPts);

    void execute() override;
    void undo() override;
    std::string description() const override;

private:
    EditTimeline& timeline_;     ///< 操作対象タイムライン
    ClipId clipId_;              ///< トリム対象クリップ ID
    int64_t newInPts_;           ///< 新しい in 点 PTS
    int64_t oldInPts_ = 0;       ///< 元の in 点 PTS（undo 用）
};

// ============================================================
// EditHistory — Undo/Redo 履歴管理
// ============================================================

/**
 * @class EditHistory
 * @brief Undo/Redo 履歴管理クラス
 *
 * EditCommand の実行履歴を管理し、Undo/Redo を提供する。
 * 最大履歴サイズを超えた場合は古いコマンドを自動削除する。
 *
 * 使用例:
 * @code
 *   EditHistory history;
 *   history.execute(std::make_unique<AddClipCommand>(timeline, trackId, clip));
 *   history.undo();   // クリップ追加を元に戻す
 *   history.redo();   // クリップ追加をやり直す
 * @endcode
 */
class EditHistory {
public:
    /**
     * @brief コンストラクタ
     * @param maxHistorySize Undo スタックの最大サイズ（古いものは自動削除）
     */
    explicit EditHistory(int maxHistorySize = 100);
    ~EditHistory();

    /// コピー禁止（履歴は共有されるべきでない）
    EditHistory(const EditHistory&) = delete;
    EditHistory& operator=(const EditHistory&) = delete;

    /**
     * @brief コマンドを実行して Undo スタックに追加する
     *
     * execute() を呼び出した後に Undo スタックに積む。
     * Redo スタックはクリアされる（新規操作後は Redo 不可）。
     * maxHistorySize 超過時は最古のコマンドを削除する。
     *
     * @param cmd 実行するコマンド（所有権を移譲する）
     */
    void execute(std::unique_ptr<EditCommand> cmd);

    /**
     * @brief 直前の操作を元に戻す
     * @return Undo を実行した場合 true、スタックが空の場合 false
     */
    bool undo();

    /**
     * @brief 直前の Undo をやり直す
     * @return Redo を実行した場合 true、スタックが空の場合 false
     */
    bool redo();

    /// Undo 可能かどうかを返す
    bool canUndo() const;

    /// Redo 可能かどうかを返す
    bool canRedo() const;

    /**
     * @brief Undo スタックの説明リストを返す（先頭=最新）
     * @return 各コマンドの description() 文字列の vector
     */
    std::vector<std::string> getUndoHistory() const;

    /**
     * @brief Redo スタックの説明リストを返す（先頭=最新）
     * @return 各コマンドの description() 文字列の vector
     */
    std::vector<std::string> getRedoHistory() const;

    /// 全履歴をクリアする
    void clear();

private:
    int maxHistorySize_;                                   ///< Undo スタックの最大サイズ
    std::deque<std::unique_ptr<EditCommand>> undoStack_;   ///< Undo スタック（先頭=最新）
    std::deque<std::unique_ptr<EditCommand>> redoStack_;   ///< Redo スタック（先頭=最新）
};

} // namespace pbve
