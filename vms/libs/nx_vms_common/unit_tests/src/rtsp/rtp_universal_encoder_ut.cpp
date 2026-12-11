// Copyright 2018-present Network Optix, Inc. Licensed under MPL 2.0: www.mozilla.org/MPL/2.0/

#include <set>

#include <gtest/gtest.h>

#include <nx/media/audio_data_packet.h>
#include <nx/media/video_data_packet.h>
#include <nx/rtp/rtp.h>
#include <rtsp/rtp_universal_encoder.h>

extern "C" {
#include <libavcodec/avcodec.h>
}

namespace {

CodecParametersPtr opusCodecParameters(int channels)
{
    auto parameters = std::make_shared<CodecParameters>();
    auto* av = parameters->getAvCodecParameters();
    av->codec_type = AVMEDIA_TYPE_AUDIO;
    av->codec_id = AV_CODEC_ID_OPUS;
    av->sample_rate = 48000;
    av_channel_layout_default(&av->ch_layout, channels);
    return parameters;
}

CodecParametersPtr videoCodecParameters(AVCodecID codecId)
{
    auto parameters = std::make_shared<CodecParameters>();
    auto* av = parameters->getAvCodecParameters();
    av->codec_type = AVMEDIA_TYPE_VIDEO;
    av->codec_id = codecId;
    av->width = 640;
    av->height = 480;
    return parameters;
}

// As nx::webrtc::Transcoder::createRtpEncoder() configures it.
QnUniversalRtpEncoder::Config webRtcConfig()
{
    QnUniversalRtpEncoder::Config config;
    config.absoluteRtcpTimestamps = true;
    config.useRtcpNack = true;
    config.webRtcMode = true;
    return config;
}

int payloadTypeFromSdpMediaLine(const QString& sdp)
{
    for (const auto& line: sdp.split("\r\n"))
    {
        if (line.startsWith("m="))
            return line.section(' ', 3, 3).toInt();
    }
    return -1;
}

/** @return The payload type of the first RTP packet after the RTCP sender report, or -1. */
int payloadTypeOfFirstRtpPacket(QnUniversalRtpEncoder& encoder)
{
    nx::utils::ByteArray packet;
    const nx::rtp::RtpHeader* header = nullptr;
    do
    {
        packet.clear();
        if (!encoder.getNextPacket(packet) || (int) packet.size() < nx::rtp::RtpHeader::kSize)
            return -1;
        header = (const nx::rtp::RtpHeader*) packet.data();
    } while (header->isRtcp());
    return header->payloadType;
}

} // namespace

// Opus has no static RTP payload type, so the encoder falls back to kAudioPayloadType while
// ffmpeg's rtp muxer independently picks RTP_PT_PRIVATE + 1 for dynamic audio. getNextPacket()
// does not rewrite the payload type in the RTP header, so the two must agree or the browser sees
// a payload type its SDP never described and drops the track.
TEST(QnUniversalRtpEncoder, opusSdpMatchesRtpHeader)
{
    auto parameters = opusCodecParameters(2);

    QnUniversalRtpEncoder encoder(webRtcConfig(), nullptr);
    ASSERT_TRUE(encoder.open(parameters->getAvCodecParameters()));

    const QString sdp = encoder.getSdpMedia(/*isVideo*/ false, /*trackId*/ 0);
    EXPECT_EQ(payloadTypeFromSdpMediaLine(sdp), encoder.payloadType());

    // RFC 7587: Opus is always advertised as 48 kHz stereo regardless of the actual channel count.
    EXPECT_TRUE(sdp.contains(QString("a=rtpmap:%1 opus/48000/2").arg(encoder.payloadType())))
        << sdp.toStdString();

    // A 20 ms stereo SILK frame: TOC byte plus payload.
    uint8_t frame[80];
    memset(frame, 0x55, sizeof(frame));
    frame[0] = 0x0C;

    QnWritableCompressedAudioDataPtr audio(new QnWritableCompressedAudioData(sizeof(frame)));
    audio->compressionType = AV_CODEC_ID_OPUS;
    audio->context = parameters;
    audio->timestamp = 2'000'000;
    audio->m_data.write((const char*) frame, sizeof(frame));

    encoder.setDataPacket(audio);

    // With absoluteRtcpTimestamps the encoder emits its own RTCP sender report first; skip it.
    nx::utils::ByteArray packet;
    const nx::rtp::RtpHeader* header = nullptr;
    do
    {
        packet.clear();
        ASSERT_TRUE(encoder.getNextPacket(packet));
        ASSERT_GE((int) packet.size(), (int) nx::rtp::RtpHeader::kSize);
        header = (const nx::rtp::RtpHeader*) packet.data();
    } while (header->isRtcp());

    EXPECT_EQ((int) header->payloadType, encoder.payloadType());
}

// Adding a codec to kSrtpAudioCodecs is not enough on its own: the encoder refuses codecs outside
// isCodecSupported() and the WebRTC track is dropped rather than transcoded.
TEST(QnUniversalRtpEncoder, opusIsAccepted)
{
    for (int channels: {1, 2})
    {
        auto parameters = opusCodecParameters(channels);
        QnUniversalRtpEncoder encoder(webRtcConfig(), nullptr);
        EXPECT_TRUE(encoder.open(parameters->getAvCodecParameters())) << "channels: " << channels;
    }
}

// A browser rejects an m-line whose payload type changes its codec, as when a camera takes the
// m-line of a camera with another codec. Thus each video codec of a WebRTC session has its own
// payload type, the RTP packets carry it, and audio keeps its own.
TEST(QnUniversalRtpEncoder, webRtcVideoCodecsHaveTheirOwnPayloadTypes)
{
    std::set<int> payloadTypes;
    for (const auto codecId:
         {AV_CODEC_ID_H264, AV_CODEC_ID_H265, AV_CODEC_ID_AV1, AV_CODEC_ID_VP8})
    {
        auto parameters = videoCodecParameters(codecId);
        QnUniversalRtpEncoder encoder(webRtcConfig(), nullptr);
        ASSERT_TRUE(encoder.open(parameters->getAvCodecParameters())) << avcodec_get_name(codecId);

        const QString sdp = encoder.getSdpMedia(/*isVideo*/ true, /*trackId*/ 0);
        EXPECT_EQ(payloadTypeFromSdpMediaLine(sdp), encoder.payloadType()) << sdp.toStdString();
        EXPECT_NE(encoder.payloadType(), 97) << avcodec_get_name(codecId);
        payloadTypes.insert(encoder.payloadType());
    }
    EXPECT_EQ(payloadTypes.size(), 4U);
}

TEST(QnUniversalRtpEncoder, webRtcVideoRtpPacketsCarryThePayloadTypeOfTheSdp)
{
    auto parameters = videoCodecParameters(AV_CODEC_ID_VP8);
    QnUniversalRtpEncoder encoder(webRtcConfig(), nullptr);
    ASSERT_TRUE(encoder.open(parameters->getAvCodecParameters()));

    // A VP8 key frame: the frame tag, the start code and the size of the picture.
    uint8_t frame[64];
    memset(frame, 0x55, sizeof(frame));
    const uint8_t header[] = {0x10, 0x02, 0x00, 0x9D, 0x01, 0x2A, 0x80, 0x02, 0xE0, 0x01};
    memcpy(frame, header, sizeof(header));

    QnWritableCompressedVideoDataPtr video(new QnWritableCompressedVideoData(sizeof(frame)));
    video->compressionType = AV_CODEC_ID_VP8;
    video->context = parameters;
    video->timestamp = 2'000'000;
    video->flags |= QnAbstractMediaData::MediaFlags_AVKey;
    video->m_data.write((const char*) frame, sizeof(frame));

    encoder.setDataPacket(video);

    EXPECT_EQ(payloadTypeOfFirstRtpPacket(encoder), encoder.payloadType());
}

// A browser rejects an m-line whose payload type changes its H.264 profile, so the SDP declares
// the high profile for each H.264 stream, with the level of the stream.
TEST(QnUniversalRtpEncoder, webRtcSdpDeclaresTheH264HighProfile)
{
    // The SPS of the main profile at the level 3.0, and a PPS.
    const uint8_t extradata[] = {0x00, 0x00, 0x00, 0x01, 0x67, 0x4D, 0x00, 0x1E, 0x9A, 0x66, 0x02,
                                 0x80, 0x2D, 0xC8, 0x00, 0x00, 0x00, 0x01, 0x68, 0xEE, 0x3C, 0x80};
    auto parameters = videoCodecParameters(AV_CODEC_ID_H264);
    parameters->setExtradata(extradata, sizeof(extradata));

    QnUniversalRtpEncoder encoder(webRtcConfig(), nullptr);
    ASSERT_TRUE(encoder.open(parameters->getAvCodecParameters()));

    const QString sdp = encoder.getSdpMedia(/*isVideo*/ true, /*trackId*/ 0);
    EXPECT_TRUE(sdp.contains("profile-level-id=64001E", Qt::CaseInsensitive)) << sdp.toStdString();
}
