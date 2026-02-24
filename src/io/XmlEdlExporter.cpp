/**
 * @file XmlEdlExporter.cpp
 * @brief FCPXML v1.10 / CMX3600 EDL エクスポーター実装
 *
 * 編集タイムラインを 2 種類の標準交換フォーマットで出力する。
 *
 * FCPXML v1.10:
 *   Final Cut Pro X 10.6 以降でインポート可能な XML 形式。
 *   時刻は "N/Ds" (rational number) 形式で表現する。
 *
 * CMX3600 EDL:
 *   多くの NLE でサポートされる業界標準の編集決定リスト形式。
 *   最初のビデオトラックのみ出力する。
 */

#include "pbVideoEngine/XmlEdlExporter.h"
#include "pbVideoEngine/Types.h"

#include <fstream>
#include <sstream>
#include <iomanip>
#include <map>
#include <algorithm>
#include <cstdint>

namespace pbve {

// ============================================================
// 内部ヘルパー関数
// ============================================================

namespace {

/**
 * @brief PTS を FCPXML の有理数時刻文字列 "N/Ds" に変換する
 *
 * FCPXML では時刻を "N/Ds" 形式（分子/分母 + "s"）で表現する。
 * 例: 30fps の場合 1 フレーム = "1001/30000s"（29.97fps drop-frame）
 *     または "1/30s"（30fps non-drop）
 *
 * ここでは分子・分母を timeBase から計算する。
 * PTS × timeBase.num / timeBase.den = 秒数 であるため
 * N = pts * timeBase.num、D = timeBase.den として "N/Ds" を構成する。
 *
 * @param pts PTS 値
 * @param tb タイムベース
 * @return "N/Ds" 形式の文字列（0 の場合は "0s"）
 */
std::string ptsToFcpXmlTime(int64_t pts, const TimeBase& tb) {
    if (pts <= 0) return "0s";
    if (tb.den <= 0 || tb.num <= 0) return "0s";

    // N = pts * tb.num（分子）、D = tb.den（分母）
    // 最大公約数で約分して整数を小さくする
    int64_t num = pts * static_cast<int64_t>(tb.num);
    int64_t den = static_cast<int64_t>(tb.den);

    // 最大公約数を求めてユークリッド互除法で約分する
    auto gcd = [](int64_t a, int64_t b) -> int64_t {
        if (a < 0) a = -a;
        if (b < 0) b = -b;
        while (b != 0) { int64_t t = b; b = a % b; a = t; }
        return a;
    };
    int64_t g = gcd(num, den);
    if (g > 0) { num /= g; den /= g; }

    // 分母が 1 の場合は整数秒として "Ns" 形式で返す
    if (den == 1) {
        return std::to_string(num) + "s";
    }
    return std::to_string(num) + "/" + std::to_string(den) + "s";
}

/**
 * @brief ファイルパスを FCPXML 用の file:// URI に変換する
 *
 * macOS/Linux の絶対パスを file:// URI に変換する。
 * スペースや特殊文字はパーセントエンコードする。
 *
 * @param filePath ローカルファイルパス
 * @return "file:///..." 形式の URI 文字列
 */
std::string filePathToUri(const std::string& filePath) {
    if (filePath.empty()) return "";

    std::string result = "file://";

    // 絶対パスでなければそのまま追加する
    if (!filePath.empty() && filePath[0] != '/') {
        result += "/";
    }

    // パーセントエンコード（スペースや日本語等の非 ASCII 文字）
    for (unsigned char c : filePath) {
        if (std::isalnum(c) || c == '/' || c == '.' || c == '-' || c == '_' || c == '~') {
            result += static_cast<char>(c);
        } else {
            // 16 進数エンコードする
            char buf[4];
            std::snprintf(buf, sizeof(buf), "%%%02X", c);
            result += buf;
        }
    }
    return result;
}

/**
 * @brief XML 文字列内の特殊文字をエスケープする
 *
 * XML での予約文字（<, >, &, ", '）をエスケープする。
 *
 * @param str 入力文字列
 * @return エスケープ済み文字列
 */
std::string xmlEscape(const std::string& str) {
    std::string result;
    result.reserve(str.size());
    for (char c : str) {
        switch (c) {
            case '&':  result += "&amp;";  break;
            case '<':  result += "&lt;";   break;
            case '>':  result += "&gt;";   break;
            case '"':  result += "&quot;"; break;
            case '\'': result += "&apos;"; break;
            default:   result += c;        break;
        }
    }
    return result;
}

/**
 * @brief ファイルパスからファイル名（拡張子なし）を取得する
 *
 * @param filePath ファイルパス
 * @return ファイル名（拡張子なし）
 */
std::string fileNameWithoutExtension(const std::string& filePath) {
    // パスの最後の '/' 以降を取得する
    const size_t slashPos = filePath.rfind('/');
    std::string name = (slashPos != std::string::npos)
        ? filePath.substr(slashPos + 1)
        : filePath;

    // 拡張子を除去する
    const size_t dotPos = name.rfind('.');
    if (dotPos != std::string::npos) {
        name = name.substr(0, dotPos);
    }
    return name;
}

/**
 * @brief タイムラインのフレームレートを fps の TimeBase として推定する
 *
 * 各クリップのタイムベースから fps を推定する。
 * 推定できない場合は 30fps (1/30) を返す。
 *
 * @param timeline 編集タイムライン
 * @return fps の TimeBase（num=fps分子, den=1 または DropFrame 分母）
 */
TimeBase estimateFps(const EditTimeline& timeline) {
    // 最初のクリップのタイムベースを fps として使用する
    for (TrackId tid : timeline.getAllTrackIds()) {
        const Track* track = timeline.getTrack(tid);
        if (!track || track->clips.empty()) continue;
        const Clip& clip = track->clips[0];
        // タイムベース tb: PTS 単位 → 秒 = pts * tb.num / tb.den
        // fps = tb.den / tb.num（整数フレームレート換算）
        if (clip.timeBase.num > 0 && clip.timeBase.den > 0) {
            return TimeBase{clip.timeBase.den, clip.timeBase.num};
        }
    }
    // デフォルト 30fps
    return TimeBase{30, 1};
}

/**
 * @brief FCPXML ドキュメント文字列を生成する内部関数
 *
 * タイムラインの全トラックを spine 要素として出力する。
 * 各クリップのアセットを resources 要素に登録する。
 *
 * @param timeline 編集タイムライン
 * @param projectName プロジェクト名
 * @return FCPXML 文字列
 */
std::string buildFcpXmlString(const EditTimeline& timeline,
                               const std::string& projectName) {
    std::ostringstream xml;

    // タイムラインのタイムベースと FPS を推定する
    const TimeBase tl_tb = [&]() -> TimeBase {
        TimeBase tb = timeline.getTimeBase();
        if (tb.num > 0 && tb.den > 0) return tb;
        return TimeBase{1, 90000};  // デフォルトタイムベース
    }();

    const TimeBase fps = estimateFps(timeline);
    const int64_t totalDuration = timeline.getDuration();

    // ============================================================
    // アセット収集: ファイルパス → リソース ID のマップを構築する
    // ============================================================
    std::map<std::string, int> assetIdMap;  ///< filePath → asset index
    int assetCounter = 2;                    ///< r1 はフォーマット用、r2 以降をアセットに使用

    for (TrackId tid : timeline.getAllTrackIds()) {
        const Track* track = timeline.getTrack(tid);
        if (!track) continue;
        for (const Clip& clip : track->clips) {
            if (!clip.source.filePath.empty()
                && assetIdMap.find(clip.source.filePath) == assetIdMap.end()) {
                assetIdMap[clip.source.filePath] = assetCounter++;
            }
        }
    }

    // ============================================================
    // XML ヘッダと DOCTYPE
    // ============================================================
    xml << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    xml << "<!DOCTYPE fcpxml>\n";
    xml << "<fcpxml version=\"1.10\">\n";

    // ============================================================
    // resources セクション: フォーマット定義とアセット登録
    // ============================================================
    xml << "  <resources>\n";

    // フォーマット定義 (r1): タイムラインの基本フォーマット
    // name は FCP の既定フォーマット名に準じた命名規則を使用する
    const int fpsInt = (fps.den > 0) ? fps.num / fps.den : 30;
    xml << "    <format id=\"r1\""
        << " name=\"FFVideoFormat1080p" << fpsInt << "\""
        << " frameDuration=\"" << ptsToFcpXmlTime(1, fps) << "\""
        << " width=\"1920\""
        << " height=\"1080\""
        << " colorSpace=\"1-1-1 (Rec. 709)\""
        << "/>\n";

    // アセット登録: 各ユニークファイルパスをアセットとして登録する
    for (const auto& [filePath, assetIdx] : assetIdMap) {
        const std::string name = xmlEscape(fileNameWithoutExtension(filePath));
        const std::string uri = xmlEscape(filePathToUri(filePath));
        xml << "    <asset id=\"r" << assetIdx << "\""
            << " name=\"" << name << "\""
            << " src=\"" << uri << "\""
            << " hasVideo=\"1\""
            << " hasAudio=\"1\""
            << "/>\n";
    }

    xml << "  </resources>\n";

    // ============================================================
    // library → event → project → sequence → spine
    // ============================================================
    const std::string safeProjectName = xmlEscape(projectName);

    xml << "  <library>\n";
    xml << "    <event name=\"" << safeProjectName << "\">\n";
    xml << "      <project name=\"" << safeProjectName << "\">\n";
    xml << "        <sequence"
        << " format=\"r1\""
        << " duration=\"" << ptsToFcpXmlTime(totalDuration, tl_tb) << "\""
        << " tcStart=\"0s\""
        << " tcFormat=\"NDF\""
        << ">\n";
    xml << "          <spine>\n";

    // 全トラックの全クリップを spine に出力する
    // （複数トラックは lane 属性で区別する: lane=0 がプライマリトラック）
    int laneIndex = 0;
    for (TrackId tid : timeline.getAllTrackIds()) {
        const Track* track = timeline.getTrack(tid);
        if (!track || track->clips.empty()) {
            laneIndex++;
            continue;
        }

        for (const Clip& clip : track->clips) {
            if (!clip.isValid()) continue;

            // アセット ID を取得する
            const auto it = assetIdMap.find(clip.source.filePath);
            if (it == assetIdMap.end()) continue;
            const int assetId = it->second;

            // クリップ属性を計算する
            const int64_t clipDuration = clip.timelineDurationPts();
            const std::string clipName = xmlEscape(fileNameWithoutExtension(clip.source.filePath));
            const TimeBase clipTb = (clip.timeBase.num > 0 && clip.timeBase.den > 0)
                ? clip.timeBase
                : tl_tb;

            // offset: タイムライン上の開始位置
            const std::string offsetStr = ptsToFcpXmlTime(clip.timelineStartPts, tl_tb);
            // duration: クリップの尺
            const std::string durStr = ptsToFcpXmlTime(clipDuration, tl_tb);
            // start: ソース内の開始位置（in 点）
            const std::string startStr = ptsToFcpXmlTime(clip.sourceInPts, clipTb);
            // end: ソース内の終了位置（out 点）
            const std::string endStr = ptsToFcpXmlTime(clip.sourceOutPts, clipTb);

            xml << "            <clip"
                << " name=\"" << clipName << "\""
                << " offset=\"" << offsetStr << "\""
                << " duration=\"" << durStr << "\""
                << " start=\"" << startStr << "\""
                << " tcFormat=\"NDF\"";

            // プライマリトラック以外は lane 属性を付加する
            if (laneIndex > 0) {
                xml << " lane=\"" << laneIndex << "\"";
            }
            xml << ">\n";

            // ビデオストリームが存在する場合は video 要素を出力する
            if (clip.source.videoStreamIndex >= 0) {
                xml << "              <video"
                    << " ref=\"r" << assetId << "\""
                    << " offset=\"0s\""
                    << " duration=\"" << durStr << "\""
                    << " start=\"" << startStr << "\""
                    << "/>\n";
            }

            // 音声ストリームが存在する場合は audio 要素を出力する
            if (clip.source.audioStreamIndex >= 0) {
                xml << "              <audio"
                    << " ref=\"r" << assetId << "\""
                    << " offset=\"0s\""
                    << " duration=\"" << durStr << "\""
                    << " start=\"" << startStr << "\""
                    << " role=\"dialogue\""
                    << "/>\n";
            }

            xml << "            </clip>\n";
        }

        laneIndex++;
    }

    xml << "          </spine>\n";
    xml << "        </sequence>\n";
    xml << "      </project>\n";
    xml << "    </event>\n";
    xml << "  </library>\n";
    xml << "</fcpxml>\n";

    return xml.str();
}

/**
 * @brief CMX3600 EDL 文字列を生成する内部関数
 *
 * タイムラインの最初のビデオトラックのクリップを EDL 形式で出力する。
 * 各クリップは 1 イベントとして記録される。
 *
 * EDL レコードフォーマット:
 *   イベント番号(3桁)  リール名(8桁)  V/A  C  SRC_IN SRC_OUT REC_IN REC_OUT
 *
 * @param timeline 編集タイムライン
 * @param title EDL タイトル
 * @return EDL 文字列
 */
std::string buildEdlString(const EditTimeline& timeline,
                            const std::string& title) {
    std::ostringstream edl;

    // タイムラインのタイムベースを取得する
    const TimeBase tl_tb = [&]() -> TimeBase {
        TimeBase tb = timeline.getTimeBase();
        if (tb.num > 0 && tb.den > 0) return tb;
        return TimeBase{1, 90000};
    }();

    // FPS を推定する（タイムコード変換に必要）
    const TimeBase fps = estimateFps(timeline);

    // ============================================================
    // EDL ヘッダ
    // ============================================================
    edl << "TITLE: " << title << "\n";

    // ドロップフレーム判定 (29.97fps: num=30000, den=1001)
    const bool isDropFrame = (fps.num == 30000 && fps.den == 1001)
                           || (fps.num == 60000 && fps.den == 1001);
    edl << "FCM: " << (isDropFrame ? "DROP FRAME" : "NON-DROP FRAME") << "\n";
    edl << "\n";

    // ============================================================
    // 最初のビデオトラックを探す
    // ============================================================
    const Track* videoTrack = nullptr;
    for (TrackId tid : timeline.getAllTrackIds()) {
        const Track* track = timeline.getTrack(tid);
        if (track && track->isVideo() && !track->mute) {
            videoTrack = track;
            break;
        }
    }

    if (!videoTrack) {
        // ビデオトラックが存在しない場合はヘッダのみ返す
        return edl.str();
    }

    // ============================================================
    // イベント出力
    // ============================================================
    // クリップをタイムライン開始 PTS 順にソートする
    std::vector<const Clip*> sortedClips;
    sortedClips.reserve(videoTrack->clips.size());
    for (const Clip& clip : videoTrack->clips) {
        if (clip.isValid()) {
            sortedClips.push_back(&clip);
        }
    }
    std::sort(sortedClips.begin(), sortedClips.end(),
        [](const Clip* a, const Clip* b) {
            return a->timelineStartPts < b->timelineStartPts;
        });

    int eventNum = 1;
    for (const Clip* clip : sortedClips) {
        // クリップのタイムベースを取得する（なければタイムラインのタイムベースを使用）
        const TimeBase clipTb = (clip->timeBase.num > 0 && clip->timeBase.den > 0)
            ? clip->timeBase
            : tl_tb;

        // リール名: ファイル名の最初の 8 文字（英数字大文字）
        std::string reelName = fileNameWithoutExtension(clip->source.filePath);
        // リール名を 8 文字に切り詰めて大文字に変換する
        if (reelName.size() > 8) reelName = reelName.substr(0, 8);
        for (char& c : reelName) c = static_cast<char>(std::toupper(c));
        // 8 文字未満の場合はスペースで右パディングする
        while (reelName.size() < 8) reelName += ' ';

        // ソースタイムコード（in/out 点）
        const Timecode srcIn  = ptsToTimecode(clip->sourceInPts,  clipTb, fps);
        const Timecode srcOut = ptsToTimecode(clip->sourceOutPts, clipTb, fps);

        // レコーダータイムコード（タイムライン上の in/out 点）
        const Timecode recIn  = ptsToTimecode(clip->timelineStartPts,         tl_tb, fps);
        const Timecode recOut = ptsToTimecode(clip->timelineEndPts(),          tl_tb, fps);

        // EDL 行を構築する
        // フォーマット: イベント番号(3桁) + リール名(8桁) + トラック + カット + タイムコード×4
        edl << std::setw(3) << std::setfill('0') << eventNum
            << "  " << reelName
            << "  V     C        "
            << timecodeToString(srcIn)  << " "
            << timecodeToString(srcOut) << " "
            << timecodeToString(recIn)  << " "
            << timecodeToString(recOut) << "\n";

        // ソースファイルパスをコメントとして付加する（多くの NLE が対応）
        edl << "* FROM CLIP NAME: " << fileNameWithoutExtension(clip->source.filePath) << "\n";
        edl << "* SOURCE FILE: " << clip->source.filePath << "\n";
        edl << "\n";

        eventNum++;
    }

    return edl.str();
}

} // namespace (anonymous)

// ============================================================
// XmlEdlExporter 実装
// ============================================================

XmlEdlExporter::XmlEdlExporter() = default;
XmlEdlExporter::~XmlEdlExporter() = default;

/**
 * @brief FCPXML v1.10 形式でファイルに書き出す
 */
bool XmlEdlExporter::exportFcpXml(const EditTimeline& timeline,
                                   const std::string& outputPath,
                                   const std::string& projectName) const {
    const std::string xmlStr = generateFcpXmlString(timeline, projectName);
    if (xmlStr.empty()) return false;

    std::ofstream file(outputPath, std::ios::out | std::ios::trunc);
    if (!file.is_open()) {
        // ファイルを開けない場合は false を返す
        return false;
    }

    file << xmlStr;
    if (!file.good()) {
        // 書き込み中にエラーが発生した場合は false を返す
        return false;
    }

    return true;
}

/**
 * @brief CMX3600 EDL 形式でファイルに書き出す
 */
bool XmlEdlExporter::exportEdl(const EditTimeline& timeline,
                                const std::string& outputPath,
                                const std::string& title) const {
    const std::string edlStr = generateEdlString(timeline, title);
    if (edlStr.empty()) return false;

    std::ofstream file(outputPath, std::ios::out | std::ios::trunc);
    if (!file.is_open()) {
        return false;
    }

    file << edlStr;
    if (!file.good()) {
        return false;
    }

    return true;
}

/**
 * @brief FCPXML 文字列を生成して返す
 */
std::string XmlEdlExporter::generateFcpXmlString(const EditTimeline& timeline,
                                                   const std::string& projectName) const {
    return buildFcpXmlString(timeline, projectName);
}

/**
 * @brief EDL 文字列を生成して返す
 */
std::string XmlEdlExporter::generateEdlString(const EditTimeline& timeline,
                                               const std::string& title) const {
    return buildEdlString(timeline, title);
}

} // namespace pbve
