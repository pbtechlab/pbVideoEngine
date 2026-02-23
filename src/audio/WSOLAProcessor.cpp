/**
 * @file WSOLAProcessor.cpp
 * @brief WSOLA（Waveform Similarity Overlap-Add）タイムストレッチ実装
 *
 * アルゴリズム概要:
 *   1. 入力サンプルを inputBuf_ に蓄積する
 *   2. ratio に応じた readPos_ 移動量で入力消費速度を制御する
 *      - ratio < 1.0（スロー再生）: 入力消費を遅くして出力を伸ばす
 *      - ratio > 1.0（高速再生）: 入力消費を早くして出力を縮める
 *   3. [-SEARCH_WIN, +SEARCH_WIN] 範囲でクロスコリレーション最大点を探す
 *   4. コサイン窓を使った OLA（Overlap-Add）でブレンドする
 *   5. outputBuf_ が FRAME_SIZE 以上になったら AudioFrame として返す
 *
 *   preservePitch=false の場合は線形補間による単純リサンプルを行う。
 *
 * スレッドセーフ: 呼び出し元でロックすること（本実装に内部ロックなし）
 */

#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif

#include "pbVideoEngine/WSOLAProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdint>
#include <vector>
#include <limits>

namespace pbve {

namespace {

// ---------------------------------------------------------------
// WSOLA 固定パラメータ
// ---------------------------------------------------------------
constexpr int FRAME_SIZE  = 1024; // 処理単位フレームサイズ（サンプル数/ch）
constexpr int OVERLAP     = 512;  // オーバーラップ長（サンプル数/ch）
constexpr int HOP_SIZE    = FRAME_SIZE - OVERLAP; // 実質的な送り量
constexpr int SEARCH_WIN  = 256;  // 類似度探索窓 [-SEARCH_WIN, +SEARCH_WIN]

/**
 * @brief コサイン（ハニング）フェード窓を生成する
 * @param len 窓サイズ
 * @return 窓係数配列
 */
std::vector<float> makeCosineWindow(int len) {
    std::vector<float> w(len);
    constexpr float pi = static_cast<float>(M_PI);
    for (int i = 0; i < len; ++i) {
        // 0→1 のフェードイン窓（ハニング半窓）
        w[i] = 0.5f * (1.0f - std::cos(pi * i / (len - 1)));
    }
    return w;
}

/**
 * @brief 2 つのフロートバッファ間の正規化クロスコリレーション値を計算する
 * @param a バッファA（長さ len）
 * @param b バッファB（長さ len）
 * @param len 比較サンプル数
 * @return 相関値（-1.0〜1.0、大きいほど類似）
 */
float crossCorrelation(const float* a, const float* b, int len) {
    float sumAB = 0.0f;
    float sumAA = 0.0f;
    float sumBB = 0.0f;
    for (int i = 0; i < len; ++i) {
        sumAB += a[i] * b[i];
        sumAA += a[i] * a[i];
        sumBB += b[i] * b[i];
    }
    float denom = std::sqrt(sumAA * sumBB);
    if (denom < 1e-10f) return 0.0f;
    return sumAB / denom;
}

} // namespace

// ---------------------------------------------------------------
// Impl 構造体（内部実装）
// ---------------------------------------------------------------
struct WSOLAProcessor::Impl {
    // 初期化パラメータ
    int sampleRate = 44100;
    int channels   = 2;
    bool initialized = false;

    // 変換パラメータ
    double ratio           = 1.0;  // タイムストレッチ比率
    bool   preservePitch   = true; // true=WSOLA、false=リサンプル

    // 内部バッファ（インターリーブ S16）
    std::vector<int16_t> inputBuf;  // 入力蓄積バッファ
    std::vector<int16_t> outputBuf; // 出力蓄積バッファ

    // 状態変数
    double readPos = 0.0; // 入力バッファの現在読み取り位置（小数点精度）

    // OLA 前フレーム保持（オーバーラップブレンド用）
    // channels × FRAME_SIZE サイズの float バッファ（平面形式）
    std::vector<float> prevFrame;

    // コサイン窓（初期化時に生成）
    std::vector<float> cosWin;

    // PTS 追跡（最後に処理した入力フレームの情報）
    int64_t lastPts         = 0;
    int     lastTimeBaseNum = 1;
    int     lastTimeBaseDen = 44100;

    // ============================================================
    // ユーティリティメソッド（Impl のメンバーとして定義することで
    // private な Impl へのアクセスを回避する）
    // ============================================================

    /**
     * @brief inputBuf の指定オフセットから ch0 のみを float バッファに読む
     *        （クロスコリレーション計算用）
     */
    void readInputMonoFloat(float* buf, int offset, int numSamples) const {
        const int totalInterleavedSamples = (int)inputBuf.size();
        for (int i = 0; i < numSamples; ++i) {
            const int srcIdx = (offset + i) * channels;
            if (srcIdx + channels - 1 >= totalInterleavedSamples) {
                buf[i] = 0.0f;
            } else {
                // チャンネル 0 のみ使用して相関計算する
                buf[i] = inputBuf[srcIdx] * (1.0f / 32768.0f);
            }
        }
    }

    /**
     * @brief inputBuf の指定オフセットから全チャンネル分の平面 float を展開する
     *        planes[ch][sample] の形式で返す
     */
    void readInputPlanes(std::vector<std::vector<float>>& planes,
                         int offset, int numSamples) const {
        const int totalSamples = (int)inputBuf.size();
        planes.assign(channels, std::vector<float>(numSamples, 0.0f));
        for (int i = 0; i < numSamples; ++i) {
            const int srcBase = (offset + i) * channels;
            for (int ch = 0; ch < channels; ++ch) {
                const int idx = srcBase + ch;
                if (idx >= totalSamples) {
                    planes[ch][i] = 0.0f;
                } else {
                    planes[ch][i] = inputBuf[idx] * (1.0f / 32768.0f);
                }
            }
        }
    }

    /**
     * @brief AudioFrame を inputBuf にインターリーブ S16 形式で追記する
     */
    void appendAudioFrame(const AudioFrame& input) {
        if (input.data.empty()) return;

        const bool isPlanar = (input.data.size() > 1);
        const int numSamples = input.numSamples;
        const int ch = channels;

        if (isPlanar) {
            // 平面形式 → インターリーブに変換して蓄積する
            inputBuf.reserve(inputBuf.size() + numSamples * ch);
            for (int i = 0; i < numSamples; ++i) {
                for (int c = 0; c < ch; ++c) {
                    if (c < (int)input.data.size()) {
                        const size_t off = static_cast<size_t>(i) * sizeof(int16_t);
                        if (off + sizeof(int16_t) <= input.data[c].size()) {
                            int16_t s;
                            std::memcpy(&s, input.data[c].data() + off, sizeof(int16_t));
                            inputBuf.push_back(s);
                        } else {
                            inputBuf.push_back(0);
                        }
                    } else {
                        inputBuf.push_back(0);
                    }
                }
            }
        } else {
            // インターリーブ形式: data[0] に全サンプルが格納されている
            const auto& plane = input.data[0];
            const size_t numBytes = numSamples * ch * sizeof(int16_t);
            const size_t copyBytes = std::min(numBytes, plane.size());
            const size_t oldSize = inputBuf.size();
            inputBuf.resize(oldSize + copyBytes / sizeof(int16_t));
            std::memcpy(inputBuf.data() + oldSize,
                        plane.data(),
                        copyBytes);
        }
    }

    /**
     * @brief WSOLA で出力サンプルを 1 ホップ分生成する
     * @return 成功なら生成した出力サンプル数、入力不足なら -1
     */
    int processOneHop() {
        const int bufSamples = (int)inputBuf.size() / channels; // 1ch あたりのサンプル数
        const int intReadPos = static_cast<int>(readPos);

        // 探索に最低必要なサンプル数を確認する
        const int needed = intReadPos + FRAME_SIZE + SEARCH_WIN + 1;
        if (needed > bufSamples) {
            // 入力不足のためスキップする
            return -1;
        }

        // -------------------------------------------------------
        // 1. 探索窓内でクロスコリレーション最大のオフセットを求める
        // -------------------------------------------------------
        std::vector<float> refBuf(OVERLAP, 0.0f);  // 前フレーム末尾（参照）
        std::vector<float> candBuf(OVERLAP, 0.0f); // 候補ブロック

        // 前フレームの末尾 OVERLAP サンプルを ch0 から参照バッファにコピーする
        {
            const int startInPrev = FRAME_SIZE - OVERLAP;
            for (int i = 0; i < OVERLAP; ++i) {
                // prevFrame は平面形式: [ch0 × FRAME_SIZE][ch1 × FRAME_SIZE]...
                refBuf[i] = prevFrame[0 * FRAME_SIZE + startInPrev + i];
            }
        }

        int bestOffset = 0;
        float bestCorr = -std::numeric_limits<float>::max();

        for (int offset = -SEARCH_WIN; offset <= SEARCH_WIN; ++offset) {
            const int candStart = intReadPos + offset;
            if (candStart < 0 || candStart + OVERLAP > bufSamples) continue;

            readInputMonoFloat(candBuf.data(), candStart, OVERLAP);

            const float corr = crossCorrelation(refBuf.data(), candBuf.data(), OVERLAP);
            if (corr > bestCorr) {
                bestCorr = corr;
                bestOffset = offset;
            }
        }

        // 最適な読み取り開始位置
        const int actualStart = intReadPos + bestOffset;

        // -------------------------------------------------------
        // 2. OLA（Overlap-Add）で前フレームとブレンドする
        // -------------------------------------------------------
        std::vector<std::vector<float>> newPlanes;
        readInputPlanes(newPlanes, actualStart, FRAME_SIZE);

        // ブレンド済み出力フレームを生成する
        std::vector<float> outFrame(channels * FRAME_SIZE, 0.0f);

        for (int c = 0; c < channels; ++c) {
            const float* prev = prevFrame.data() + c * FRAME_SIZE;
            const float* newF = newPlanes[c].data();
            float* out = outFrame.data() + c * FRAME_SIZE;

            // オーバーラップ部分: コサイン窓でクロスフェードする
            for (int i = 0; i < OVERLAP; ++i) {
                const float fadeIn  = cosWin[i];
                const float fadeOut = 1.0f - fadeIn;
                // 前フレームの末尾 OVERLAP 部分とブレンドする
                const int prevIdx = (FRAME_SIZE - OVERLAP) + i;
                out[i] = fadeOut * prev[prevIdx] + fadeIn * newF[i];
            }

            // オーバーラップ以降はそのまま新フレームを使う
            for (int i = OVERLAP; i < FRAME_SIZE; ++i) {
                out[i] = newF[i];
            }
        }

        // -------------------------------------------------------
        // 3. 出力バッファに追記する（インターリーブ S16 形式）
        // -------------------------------------------------------
        const int addSamples = FRAME_SIZE;
        const size_t oldOutSize = outputBuf.size();
        outputBuf.resize(oldOutSize + addSamples * channels);
        int16_t* dst = outputBuf.data() + oldOutSize;

        for (int i = 0; i < addSamples; ++i) {
            for (int c = 0; c < channels; ++c) {
                const float v = std::clamp(outFrame[c * FRAME_SIZE + i], -1.0f, 1.0f);
                dst[i * channels + c] = static_cast<int16_t>(std::lroundf(v * 32767.0f));
            }
        }

        // -------------------------------------------------------
        // 4. 前フレームを更新する
        // -------------------------------------------------------
        for (int c = 0; c < channels; ++c) {
            std::copy(newPlanes[c].data(),
                      newPlanes[c].data() + FRAME_SIZE,
                      prevFrame.data() + c * FRAME_SIZE);
        }

        // -------------------------------------------------------
        // 5. readPos を ratio に応じて進める
        //    出力 1 ホップ（HOP_SIZE サンプル）に対して
        //    入力消費量 = HOP_SIZE × ratio サンプル
        // -------------------------------------------------------
        const double inputHop = HOP_SIZE * ratio;
        readPos += inputHop;

        // 消費済みの入力（intReadPos + bestOffset 分）をバッファから削除する
        // readPos は現在のバッファ先頭からの相対位置なので、
        // 先頭に消費済み分がある場合は erase して readPos を調整する
        const int consumeBefore = intReadPos + bestOffset;
        if (consumeBefore > 0 && consumeBefore * channels <= (int)inputBuf.size()) {
            inputBuf.erase(inputBuf.begin(),
                           inputBuf.begin() + consumeBefore * channels);
            readPos -= consumeBefore;
        }

        return FRAME_SIZE;
    }

    /**
     * @brief 線形補間リサンプル（preservePitch=false 用）
     *        入力バッファを全消費して出力バッファに追記する
     */
    void processResample() {
        const int inSamples = (int)inputBuf.size() / channels;
        if (inSamples < 2) return;

        // 出力サンプル数 = 入力サンプル数 / ratio
        const int outSamples = std::max(1, static_cast<int>(inSamples / ratio));

        const size_t oldOutSize = outputBuf.size();
        outputBuf.resize(oldOutSize + outSamples * channels);
        int16_t* dst = outputBuf.data() + oldOutSize;

        for (int i = 0; i < outSamples; ++i) {
            // 入力バッファ上の読み取り位置（実数）
            const double srcPos = i * ratio;
            int i0 = static_cast<int>(srcPos);
            int i1 = std::min(i0 + 1, inSamples - 1);
            const double frac = srcPos - i0;
            i0 = std::min(i0, inSamples - 1);

            for (int c = 0; c < channels; ++c) {
                const float s0 = inputBuf[i0 * channels + c] * (1.0f / 32768.0f);
                const float s1 = inputBuf[i1 * channels + c] * (1.0f / 32768.0f);
                const float v = std::clamp(
                    static_cast<float>(s0 * (1.0 - frac) + s1 * frac),
                    -1.0f, 1.0f);
                dst[i * channels + c] = static_cast<int16_t>(std::lroundf(v * 32767.0f));
            }
        }

        // 入力バッファを全消費する
        inputBuf.clear();
        readPos = 0.0;
    }

    /**
     * @brief 出力バッファから AudioFrame を切り出す（インターリーブ S16）
     * @param numSamples 切り出すサンプル数（1ch あたり）
     * @return AudioFrame（空の場合は isValid()==false）
     */
    AudioFrame extractOutputFrame(int numSamples) {
        const int available = (int)outputBuf.size() / channels;
        const int take = std::min(numSamples, available);
        if (take <= 0) return {};

        AudioFrame out;
        out.pts        = lastPts;
        out.timeBase   = { lastTimeBaseNum, lastTimeBaseDen };
        out.sampleRate = sampleRate;
        out.channels   = channels;
        out.numSamples = take;
        out.format     = SampleFormat::S16; // 常に S16 インターリーブで返す

        // data[0] にインターリーブ S16 データを格納する
        out.data.resize(1);
        out.data[0].resize(static_cast<size_t>(take) * channels * sizeof(int16_t));
        std::memcpy(out.data[0].data(),
                    outputBuf.data(),
                    take * channels * sizeof(int16_t));

        // 使用済み先頭を削除する
        const size_t removeSamples = take * channels;
        outputBuf.erase(outputBuf.begin(),
                        outputBuf.begin() + removeSamples);

        // PTS を消費サンプル数分だけ前進させる
        lastPts += take;

        return out;
    }
};

// ---------------------------------------------------------------
// コンストラクタ / デストラクタ
// ---------------------------------------------------------------
WSOLAProcessor::WSOLAProcessor()
    : m_impl(std::make_unique<Impl>()) {}

WSOLAProcessor::~WSOLAProcessor() {}

// ---------------------------------------------------------------
// 初期化
// ---------------------------------------------------------------
bool WSOLAProcessor::init(int sampleRate, int channels) {
    if (sampleRate <= 0 || channels <= 0 || channels > 8) return false;

    m_impl->sampleRate  = sampleRate;
    m_impl->channels    = channels;
    m_impl->initialized = true;

    // コサイン窓を事前生成する
    m_impl->cosWin = makeCosineWindow(OVERLAP);

    // 前フレームバッファを確保してゼロ初期化する（平面形式: channels × FRAME_SIZE）
    m_impl->prevFrame.assign(channels * FRAME_SIZE, 0.0f);

    // 内部バッファをクリアする
    m_impl->inputBuf.clear();
    m_impl->outputBuf.clear();
    m_impl->readPos = 0.0;

    return true;
}

// ---------------------------------------------------------------
// 比率設定
// ---------------------------------------------------------------
void WSOLAProcessor::setRatio(double ratio, bool preservePitch) {
    // 安全な範囲にクランプする（0.1 倍速〜10 倍速）
    m_impl->ratio         = std::clamp(ratio, 0.1, 10.0);
    m_impl->preservePitch = preservePitch;
}

// ---------------------------------------------------------------
// リセット
// ---------------------------------------------------------------
void WSOLAProcessor::reset() {
    m_impl->inputBuf.clear();
    m_impl->outputBuf.clear();
    m_impl->readPos = 0.0;
    if (!m_impl->prevFrame.empty()) {
        std::fill(m_impl->prevFrame.begin(), m_impl->prevFrame.end(), 0.0f);
    }
}

// ---------------------------------------------------------------
// アクセサ
// ---------------------------------------------------------------
double WSOLAProcessor::getRatio() const { return m_impl->ratio; }
bool   WSOLAProcessor::isPreservePitch() const { return m_impl->preservePitch; }

// ---------------------------------------------------------------
// process() メイン処理
// ---------------------------------------------------------------
AudioFrame WSOLAProcessor::process(const AudioFrame& input) {
    if (!m_impl->initialized || !input.isValid()) return {};

    // PTS 情報を更新する
    m_impl->lastPts         = input.pts;
    m_impl->lastTimeBaseNum = input.timeBase.num;
    m_impl->lastTimeBaseDen = input.timeBase.den;

    // 入力バッファに追記する
    m_impl->appendAudioFrame(input);

    // 等速（ratio ≈ 1.0）なら変換不要で直接出力バッファに移す
    if (std::abs(m_impl->ratio - 1.0) <= 0.001) {
        const size_t oldSize = m_impl->outputBuf.size();
        m_impl->outputBuf.resize(oldSize + m_impl->inputBuf.size());
        std::memcpy(m_impl->outputBuf.data() + oldSize,
                    m_impl->inputBuf.data(),
                    m_impl->inputBuf.size() * sizeof(int16_t));
        m_impl->inputBuf.clear();
        m_impl->readPos = 0.0;
    } else if (m_impl->preservePitch) {
        // WSOLA モード: 出力バッファが十分溜まるまでホップ処理を繰り返す
        const int ch = m_impl->channels;
        while (true) {
            const int result = m_impl->processOneHop();
            if (result < 0) break; // 入力不足のため待機する

            // 出力バッファが十分溜まったら抜ける
            const int outAvail = (int)m_impl->outputBuf.size() / ch;
            if (outAvail >= FRAME_SIZE * 2) break;
        }
    } else {
        // リサンプルモード（ピッチ非保持）
        m_impl->processResample();
    }

    // 出力バッファが FRAME_SIZE 以上あれば AudioFrame を返す
    const int ch = m_impl->channels;
    const int outAvail = (int)m_impl->outputBuf.size() / ch;
    if (outAvail >= FRAME_SIZE) {
        return m_impl->extractOutputFrame(FRAME_SIZE);
    }

    return {}; // 出力不足（次の入力待ち）
}

// ---------------------------------------------------------------
// flush(): EOS 時に残余バッファを全て返す
// ---------------------------------------------------------------
AudioFrame WSOLAProcessor::flush() {
    if (!m_impl->initialized) return {};

    // 残余入力があればゼロパディングして処理を完結させる
    if (!m_impl->inputBuf.empty()) {
        const int ch = m_impl->channels;
        // ゼロパディングして残バッファが処理できるようにする
        const int padNeeded = (FRAME_SIZE + SEARCH_WIN) * 2 * ch;
        m_impl->inputBuf.resize(m_impl->inputBuf.size() + padNeeded, 0);

        if (m_impl->preservePitch) {
            while (true) {
                const int result = m_impl->processOneHop();
                if (result < 0) break;
            }
        } else {
            m_impl->processResample();
        }
        m_impl->inputBuf.clear();
    }

    // 残余出力バッファを全て返す
    const int ch = m_impl->channels;
    const int outAvail = (int)m_impl->outputBuf.size() / ch;
    if (outAvail > 0) {
        return m_impl->extractOutputFrame(outAvail);
    }

    return {};
}

} // namespace pbve
