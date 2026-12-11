// Copyright 2026-present Occurra. All rights reserved.

#include <chrono>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include <nx/network/socket_global.h>
#include <nx/network/ssl/certificate.h>
#include <nx/network/ssl/context.h>
#include <nx/vms/common/system_context.h>
#include <nx/webrtc/webrtc_session.h>
#include <nx/webrtc/webrtc_streamer.h>

namespace nx::webrtc::test {

namespace {

/** A camera that has no stream of its own, so the test gives it an m-line. */
class SilentProvider: public AbstractCameraDataProvider
{
public:
    explicit SilentProvider(const nx::Uuid& deviceId) { setDeviceId(deviceId); }

    virtual bool canAcceptData() const override { return true; }
    virtual void putData(const QnAbstractDataPacketPtr& /*data*/) override {}
    virtual void clearUnprocessedData() override {}

    virtual bool isStarted() const override { return false; }
    virtual bool addVideoTranscoder(
        QnFfmpegVideoTranscoder::Config /*config*/,
        const nx::core::transcoding::Settings& /*transcodingSettings*/) override
    {
        return false;
    }
    virtual bool addAudioTranscoder(AVCodecID /*codec*/) override { return false; }
    virtual bool isTranscodingEnabled(QnAbstractMediaData::DataType /*dataType*/) const override
    {
        return false;
    }
    virtual CodecParametersConstPtr getVideoCodecParameters() const override { return nullptr; }
    virtual CodecParametersConstPtr getAudioCodecParameters() const override { return nullptr; }

    virtual bool isLiveMode() const override { return true; }
    virtual bool paused() const override { return m_isPaused; }
    virtual bool play(int64_t /*positionUs*/, bool /*useAudioLastGop*/, bool /*keyframeOnly*/)
        override
    {
        return true;
    }
    virtual bool changeQuality(nx::vms::api::StreamIndex /*stream*/) override { return true; }
    virtual bool pause() override
    {
        m_isPaused = true;
        return true;
    }
    virtual bool resume(std::optional<int64_t> /*positionUs*/, std::optional<int> /*marker*/)
        override
    {
        return true;
    }
    virtual bool nextFrame(std::optional<int64_t> /*positionUs*/) override { return true; }
    virtual bool previousFrame(std::optional<int64_t> /*positionUs*/) override { return true; }
    virtual void stop() override {}

private:
    bool m_isPaused = false;
};

} // namespace

/** Covers the m-lines and the pause of the cameras that setCameras brings in. */
class WebRtcSession: public ::testing::Test
{
protected:
    virtual void SetUp() override
    {
        m_socketGlobals = std::make_unique<nx::network::SocketGlobalsHolder>();
        const auto pem =
            nx::network::ssl::makeCertificateAndKey({"Common Name", "US", "Organization"});
        ASSERT_TRUE(nx::network::ssl::Context::instance()->setDefaultCertificate(pem));
        m_systemContext = std::make_unique<nx::vms::common::SystemContext>(
            /*peerId*/ nx::Uuid::createUuid());
        m_session = std::make_unique<Session>(
            m_systemContext.get(),
            /*sessionPool*/ nullptr,
            [](nx::Uuid deviceId,
               std::optional<std::chrono::milliseconds> /*positionMs*/,
               nx::vms::api::StreamIndex /*stream*/,
               std::optional<float> /*speedOpt*/,
               std::string_view /*sessionId*/)
            {
                return std::make_shared<SilentProvider>(deviceId);
            },
            Session::generateLocalUfrag(),
            nx::network::SocketAddress(),
            SessionConfig(),
            /*stunServers*/ std::vector<nx::network::SocketAddress>(),
            Purpose::send);
        m_session->setTranscodingParams({});

        m_firstMid = addCamera(m_first);
        m_secondMid = addCamera(m_second);
        ASSERT_LT(m_firstMid, m_secondMid);
    }

    virtual void TearDown() override
    {
        m_session.reset(); //< SystemContextAware must go before the context it points at.
        m_systemContext.reset();
        m_socketGlobals.reset();
    }

    /** @return The mid of the camera. */
    int addCamera(const nx::Uuid& deviceId)
    {
        m_session->createProvider(deviceId, std::nullopt, {}, std::nullopt);
        auto track = std::make_unique<Track>();
        track->deviceId = deviceId;
        track->trackType = TrackType::video;
        track->offerState = TrackState::active; //< addTrack reclaims a parked track's m-line.
        m_session->tracks()->addTrack(std::move(track));
        return midOf(deviceId);
    }

    /** @return The mid of the camera, or -1 if it has no m-line. */
    int midOf(const nx::Uuid& deviceId)
    {
        const auto track = m_session->tracks()->videoTrack(deviceId);
        return track ? track->mid : -1;
    }

    void setCameras(const std::vector<Session::CameraRequest>& cameras)
    {
        m_session->setCameras(cameras, /*positionMs*/ std::nullopt);
    }

    /** Sends the set while an offer waits for its answer, then lands the answer. */
    void setCamerasDuringOffer(const std::vector<Session::CameraRequest>& cameras)
    {
        m_session->markOfferSent();
        setCameras(cameras);
        ASSERT_FALSE(m_session->provider(m_third));
        m_session->onOfferAnswered();
        ASSERT_TRUE(m_session->provider(m_third));
    }

    void removeVideoTracks() { m_session->tracks()->tracks().clear(); }

    void pauseAll()
    {
        for (const auto& provider: m_session->allProviders())
            provider->pause();
    }

    bool isPaused(const nx::Uuid& deviceId) { return m_session->provider(deviceId)->paused(); }

    const nx::Uuid m_first = nx::Uuid::createUuid();
    const nx::Uuid m_second = nx::Uuid::createUuid();
    const nx::Uuid m_third = nx::Uuid::createUuid();
    const nx::Uuid m_fourth = nx::Uuid::createUuid();
    int m_firstMid = -1;
    int m_secondMid = -1;

private:
    std::unique_ptr<nx::network::SocketGlobalsHolder> m_socketGlobals;
    std::unique_ptr<nx::vms::common::SystemContext> m_systemContext;
    std::unique_ptr<Session> m_session;
};

TEST_F(WebRtcSession, arrivingCamerasTakeTheMlinesThatThePeerNames)
{
    setCameras({{m_third, {}, m_secondMid}, {m_fourth, {}, m_firstMid}});

    EXPECT_EQ(midOf(m_third), m_secondMid);
    EXPECT_EQ(midOf(m_fourth), m_firstMid);
    EXPECT_EQ(midOf(m_first), -1);
    EXPECT_EQ(midOf(m_second), -1);
}

TEST_F(WebRtcSession, arrivingCamerasTakeTheLowestMlinesWhenThePeerNamesNone)
{
    setCameras({{m_third}, {m_fourth}});

    EXPECT_EQ(midOf(m_third), m_firstMid);
    EXPECT_EQ(midOf(m_fourth), m_secondMid);
}

TEST_F(WebRtcSession, aMlineThatStaysIsNotGivenAway)
{
    // The peer names the m-line of a camera that it keeps.
    setCameras({{m_first}, {m_third, {}, m_firstMid}});

    EXPECT_EQ(midOf(m_first), m_firstMid);
    EXPECT_NE(midOf(m_third), m_firstMid);
}

TEST_F(WebRtcSession, aCameraThatLeftHasNoMlineWhenItTakesTheMlineOfAnotherCamera)
{
    setCameras({{m_first}});
    ASSERT_EQ(midOf(m_second), -1);

    setCameras({{m_second, {}, m_firstMid}});

    EXPECT_EQ(midOf(m_second), m_firstMid);
    EXPECT_EQ(midOf(m_first), -1);
}

TEST_F(WebRtcSession, aCameraOfAKeptSetStartsPausedInAPausedSession)
{
    pauseAll();
    ASSERT_NO_FATAL_FAILURE(setCamerasDuringOffer({{m_first}, {m_second}, {m_third}}));

    EXPECT_TRUE(isPaused(m_third));
}

TEST_F(WebRtcSession, aCameraOfAKeptSetStartsPausedWhenItReplacesThePausedCameras)
{
    removeVideoTracks(); //< A camera with no m-line is replaced without a stream status.
    pauseAll();
    ASSERT_NO_FATAL_FAILURE(setCamerasDuringOffer({{m_third}}));

    EXPECT_TRUE(isPaused(m_third));
}

TEST_F(WebRtcSession, aCameraOfAKeptSetPlaysInAPlayingSession)
{
    ASSERT_NO_FATAL_FAILURE(setCamerasDuringOffer({{m_first}, {m_second}, {m_third}}));

    EXPECT_FALSE(isPaused(m_third));
}

} // namespace nx::webrtc::test
