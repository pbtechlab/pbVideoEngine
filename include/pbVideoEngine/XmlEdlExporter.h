/**
 * @file XmlEdlExporter.h
 * @brief FCPXML / EDL エクスポーター
 *
 * 編集タイムラインを Final Cut Pro XML (FCPXML v1.10) および
 * CMX3600 EDL (Edit Decision List) 形式で書き出す機能を提供する。
 */
#pragma once
#include "Timeline.h"
#include <string>
#include <memory>

namespace pbve {

/**
 * @class XmlEdlExporter
 * @brief 編集タイムラインを FCPXML / CMX3600 EDL に書き出す
 *
 * FCPXML v1.10 形式は Final Cut Pro X 以降でインポート可能。
 * CMX3600 EDL 形式は多くの NLE (Premiere Pro, Avid 等) でインポート可能。
 *
 * どちらの形式も書き出し専用（インポートは対象外）。
 */
class XmlEdlExporter {
public:
    XmlEdlExporter();
    ~XmlEdlExporter();

    /// コピー禁止
    XmlEdlExporter(const XmlEdlExporter&) = delete;
    XmlEdlExporter& operator=(const XmlEdlExporter&) = delete;

    /**
     * @brief FCPXML v1.10 形式でファイルに書き出す
     *
     * タイムライン内の全トラック・全クリップを FCPXML の spine 構造として出力する。
     * 各クリップのファイルパスは file:// URI として resources/asset に登録される。
     *
     * @param timeline 書き出し対象タイムライン
     * @param outputPath 出力ファイルパス（拡張子 .fcpxml 推奨）
     * @param projectName FCPXML 内のプロジェクト・イベント名
     * @return ファイル書き込み成功時 true、失敗時 false
     */
    bool exportFcpXml(const EditTimeline& timeline,
                      const std::string& outputPath,
                      const std::string& projectName = "Untitled") const;

    /**
     * @brief CMX3600 EDL 形式でファイルに書き出す
     *
     * タイムラインの最初のビデオトラックのクリップのみを EDL として出力する。
     * 音声トラックや複数トラックの合成情報は含まれない。
     *
     * @param timeline 書き出し対象タイムライン（最初のビデオトラックのみ使用）
     * @param outputPath 出力ファイルパス（拡張子 .edl 推奨）
     * @param title EDL ヘッダに記載するタイトル名
     * @return ファイル書き込み成功時 true、失敗時 false
     */
    bool exportEdl(const EditTimeline& timeline,
                   const std::string& outputPath,
                   const std::string& title = "UNTITLED") const;

    /**
     * @brief FCPXML 文字列を生成して返す（ファイル書き出しなし）
     *
     * exportFcpXml() と同じ内容を文字列として返す。
     * プレビューやデバッグ用途に使用できる。
     *
     * @param timeline 書き出し対象タイムライン
     * @param projectName プロジェクト名
     * @return FCPXML 文字列（生成失敗時は空文字列）
     */
    std::string generateFcpXmlString(const EditTimeline& timeline,
                                     const std::string& projectName = "Untitled") const;

    /**
     * @brief EDL 文字列を生成して返す（ファイル書き出しなし）
     *
     * exportEdl() と同じ内容を文字列として返す。
     *
     * @param timeline 書き出し対象タイムライン
     * @param title タイトル名
     * @return EDL 文字列（生成失敗時は空文字列）
     */
    std::string generateEdlString(const EditTimeline& timeline,
                                  const std::string& title = "UNTITLED") const;
};

} // namespace pbve
