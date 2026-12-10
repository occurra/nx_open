// Copyright 2018-present Network Optix, Inc. Licensed under MPL 2.0: www.mozilla.org/MPL/2.0/

#pragma once

#include <functional>
#include <map>
#include <memory>

#include <QtCore/QCoreApplication>
#include <QtCore/QElapsedTimer>

#include <decoders/video/ffmpeg_video_decoder.h>
#include <nx/core/transcoding/filters/filter_chain.h>
#include <nx/media/ffmpeg/frame_info.h>
#include <nx/media/video_data_packet.h>
#include <transcoding/abstract_codec_transcoder.h>
#include <transcoding/transcoding_utils.h>

namespace nx::metric { struct Storage; }

NX_VMS_COMMON_API AVCodecID findVideoEncoder(const QString& codecName);

class NX_VMS_COMMON_API QnFfmpegVideoTranscoder: public AbstractCodecTranscoder
{
public:
    struct TranscodePolicy
    {
        bool useMultiThreadEncode = false;
        // The ceiling of the software encoder's threads: enough to keep a live transcode
        // real-time, small enough to run many at once; a file export raises it to fill the
        // machine.
        int maxEncoderThreads = 4;
        bool useRealTimeOptimization = false;
        bool disableTranscoding = false;
        // Allow a hardware encoder (and decoder) when one is available; the server gates this on
        // the useHwDecoder setting. When off, only software encoders are used.
        bool allowHardwareAcceleration = true;
        DecoderConfig decoderConfig;
        // Supplies the video decoder, e.g. the server's hardware-capable factory. An empty
        // function, or a null result, takes the built-in software decoder with decoderConfig.
        std::function<std::unique_ptr<QnAbstractVideoDecoder>(
            const QnConstCompressedVideoDataPtr& firstPacket)> createVideoDecoder;
    };

    struct Config: public TranscodePolicy
    {
        AVCodecID targetCodecId = AV_CODEC_ID_NONE;
        QSize outputResolutionLimit;
        // Source resolution, if empty - first video frame will be used (it can be low quality, and
        // in that case result will be transcoded to low quality resolution). So if source stream
        // has mixed high/low video data, set this option to high quality resolution.
        QSize sourceResolution;
        // Set output stream bitrate (bps).
        int bitrate = -1;
        int fixedFrameRate = 0;
        // Set codec-specific params for output stream.
        QnCodecParams::Value params;
        nx::vms::api::StreamQuality quality = nx::vms::api::StreamQuality::normal;
        // It used to skip some video frames inside GOP when transcoding is used.
        int64_t startTimeUs = 0;
        // Set this to true if stream will mux into RTP.
        bool rtpContatiner = false;
    };

public:
    QnFfmpegVideoTranscoder(const Config& config, nx::metric::Storage* metrics);
    ~QnFfmpegVideoTranscoder();

    QnFfmpegVideoTranscoder(const QnFfmpegVideoTranscoder&) = delete;
    QnFfmpegVideoTranscoder& operator=(const QnFfmpegVideoTranscoder&) = delete;

    // Should call before open
    void setFilterChain(nx::core::transcoding::FilterChainPtr filters);

    virtual int transcodePacket(
        const QnConstAbstractMediaDataPtr& media,
        QnAbstractMediaDataPtr* const result) override;
    virtual bool open(const QnConstCompressedVideoDataPtr& video);
    void close();
    AVCodecContext* getCodecContext();
    AVCodecParameters* getCodecParameters();

    //! Returns picture size (in pixels) of output video stream
    QSize getOutputResolution() const;

private:
    int transcodePacketImpl(
        const QnConstCompressedVideoDataPtr& video,
        QnAbstractMediaDataPtr* const result);
    bool prepareFilters(AVCodecID dstCodec, const QnConstCompressedVideoDataPtr& video);
    // Builds and opens the encoder context for one candidate codec. Returns false (without leaving
    // the context open) if it cannot open - e.g. a hardware encoder on a host with no device - so
    // the caller can fall back to the next candidate.
    bool openEncoder(const AVCodec* avCodec);
    std::pair<uint32_t, QnAbstractVideoDecoder*> getDecoder(
        const QnConstCompressedVideoDataPtr& video);

private:
    const Config m_config;
    uint32_t m_lastFlushedDecoder = 0;
    std::map<uint32_t, std::unique_ptr<QnAbstractVideoDecoder>> m_videoDecoders;
    nx::core::transcoding::FilterChainPtr m_filters;
    QSize m_outputResolutionLimit;
    QSize m_targetResolution;
    QSize m_sourceResolution;
    int m_bitrate = -1;

    AVCodecContext* m_encoderCtx = nullptr;
    int m_lastSrcWidth[CL_MAX_CHANNELS];
    int m_lastSrcHeight[CL_MAX_CHANNELS];
    QElapsedTimer m_encodeTimer;
    qint64 m_lastEncodedTime = AV_NOPTS_VALUE;
    qint64 m_averageCodingTimePerFrame = 0;
    qint64 m_averageVideoTimePerFrame = 0;
    qint64 m_droppedFrames = 0;
    CodecParametersConstPtr m_codecParamaters;
    nx::metric::Storage* m_metrics = nullptr;
    std::map<qint64, qint64> m_frameNumToPts;
    std::optional<int64_t> m_lastEncodedPts;
    nx::Uuid m_deviceId;
};

typedef QSharedPointer<QnFfmpegVideoTranscoder> QnFfmpegVideoTranscoderPtr;
