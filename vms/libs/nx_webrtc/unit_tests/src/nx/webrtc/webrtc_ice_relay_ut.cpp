// Copyright 2018-present Network Optix, Inc. Licensed under MPL 2.0: www.mozilla.org/MPL/2.0/

#include <array>
#include <chrono>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include <nx/network/socket_common.h>
#include <nx/network/socket_global.h>
#include <nx/network/ssl/certificate.h>
#include <nx/network/ssl/context.h>
#include <nx/network/stun/message.h>
#include <nx/network/stun/message_parser.h>
#include <nx/network/stun/message_serializer.h>
#include <nx/network/stun/stun_attributes.h>
#include <nx/network/system_socket.h>
#include <nx/utils/time.h>
#include <nx/utils/timer_manager.h>
#include <nx/utils/uuid.h>
#include <nx/vms/common/system_context.h>
#include <nx/webrtc/webrtc_ice.h>
#include <nx/webrtc/webrtc_ice_relay.h>
#include <nx/webrtc/webrtc_session.h>
#include <nx/webrtc/webrtc_session_pool.h>
#include <nx/webrtc/webrtc_utils.h>

namespace nx::webrtc::test {

using namespace std::chrono;

namespace stun = nx::network::stun;

namespace {

constexpr char kPeerUfrag[] = "peer";
constexpr char kPeerPwd[] = "0123456789abcdef0123456789";
constexpr auto kAnswerTimeout = 3s;

/** An address that the relay sees as the one of the browser; nothing is sent to it. */
const nx::network::SocketAddress kPeerAddress("192.0.2.10:50000");

nx::Buffer serialize(const stun::Message& message, bool addFingerprint)
{
    stun::MessageSerializer serializer;
    serializer.setAlwaysAddFingerprint(addFingerprint);
    return serializer.serialized(message);
}

std::optional<stun::Message> parse(const nx::Buffer& data)
{
    stun::Message message;
    stun::MessageParser parser;
    parser.setMessage(&message);
    size_t parsed = 0;
    if (parser.parse(data, &parsed) != nx::network::server::ParserState::done)
        return std::nullopt;
    return message;
}

stun::Message successResponse(const stun::Message& request)
{
    return stun::Message(
        stun::Header(
            stun::MessageClass::successResponse,
            request.header.method,
            request.header.transactionId));
}

/** A TURN server without authorization, and the browser behind it. */
class TurnServer
{
public:
    TurnServer()
    {
        EXPECT_TRUE(
            m_socket.bind(nx::network::SocketAddress(nx::network::HostAddress::localhost, 0)));
        EXPECT_TRUE(m_socket.setRecvTimeout(milliseconds(kAnswerTimeout).count()));
    }

    TurnServerInfo info() const
    {
        const nx::network::SocketAddress address(
            nx::network::HostAddress::localhost,
            m_socket.getLocalAddress().port);
        return {.endpoints = {{address, nx::network::TransportProtocol::udp}}};
    }

    /** Answers the requests of the relay until it has its allocation and the permission. */
    bool allocate()
    {
        while (const auto request = receive())
        {
            auto response = successResponse(*request);
            if (request->header.method == stun::MethodType::allocateMethod)
            {
                response.newAttribute<stun::attrs::XorMappedAddress>(m_client);
                response.newAttribute<stun::attrs::XorRelayedAddress>(
                    nx::network::SocketAddress("192.0.2.1:60000"));
                response.newAttribute<stun::attrs::Lifetime>(600);
            }
            send(serialize(response, /*addFingerprint*/ false));
            if (request->header.method == stun::MethodType::createPermissionMethod)
                return true;
        }
        return false;
    }

    /** Sends data to the relay as a datagram of the browser. */
    void sendFromPeer(const nx::Buffer& data)
    {
        stun::Message indication(
            stun::Header(stun::MessageClass::indication, stun::MethodType::dataMethod));
        indication.newAttribute<stun::attrs::XorPeerAddress>(kPeerAddress);
        indication.newAttribute<stun::attrs::Data>(data);
        send(serialize(indication, /*addFingerprint*/ false));
    }

    /** The next STUN message of messageClass that the relay sends to the browser. */
    std::optional<stun::Message> receiveAtPeer(stun::MessageClass messageClass)
    {
        while (const auto indication = receive())
        {
            const auto data = indication->getAttribute<stun::attrs::Data>();
            if (!data)
                continue;
            auto message = parse(data->getBuffer());
            if (message && message->header.messageClass == messageClass)
                return message;
        }
        return std::nullopt;
    }

private:
    std::optional<stun::Message> receive()
    {
        std::array<char, 2048> buffer;
        const int size = m_socket.recvFrom(buffer.data(), buffer.size(), &m_client);
        if (size <= 0)
            return std::nullopt;
        return parse(nx::Buffer(buffer.data(), size));
    }

    void send(const nx::Buffer& datagram)
    {
        EXPECT_TRUE(m_socket.sendTo(datagram.data(), datagram.size(), m_client));
    }

private:
    nx::network::UDPSocket m_socket{AF_INET};
    nx::network::SocketAddress m_client;
};

class TestIceRelay: public IceRelay
{
public:
    using IceRelay::IceRelay;

    std::optional<milliseconds> roundTripTime()
    {
        std::promise<std::optional<milliseconds>> result;
        m_pollable.dispatch(
            [this, &result]()
            {
                result.set_value(m_roundTripTime);
            });
        return result.get_future().get();
    }
};

} // namespace

class WebRtcIceRelay: public ::testing::Test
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
        m_timerManager = std::make_unique<nx::utils::TimerManager>("webrtc_ice_relay_ut");
        m_pool = std::make_unique<SessionPool>(
            /*realm*/ "occurra",
            /*cloudHost*/ "dev.occurra.com",
            m_systemContext.get(),
            m_timerManager.get(),
            QnFfmpegVideoTranscoder::TranscodePolicy{},
            /*defaultStunServers*/ std::vector<nx::network::SocketAddress>{});
        m_session = m_pool->create(
            /*providerFactory*/ nullptr,
            Purpose::data,
            nx::network::SocketAddress(nx::network::HostAddress::localhost, 7010),
            SessionConfig{},
            {nx::network::SocketAddress(nx::network::HostAddress::localhost, 0)});
        ASSERT_TRUE(m_session);
        m_session->constructSdp();
        m_session->processSdpAnswer(answerSdp());

        m_turnServer = std::make_unique<TurnServer>();
        m_relay = std::make_unique<TestIceRelay>(
            m_pool.get(),
            SessionConfig{},
            m_session->id(),
            [](const IceCandidate& /*candidate*/) {},
            m_session->aioThread());
        m_relay->addRemotePeer({.address = kPeerAddress, .type = IceCandidate::Type::Srflx});
        m_relay->startRelay(m_turnServer->info());
        ASSERT_TRUE(m_turnServer->allocate());
    }

    virtual void TearDown() override
    {
        m_relay.reset();
        m_turnServer.reset();
        m_session.reset();
        m_pool.reset();
        m_timerManager.reset();
        m_systemContext.reset();
        m_socketGlobals.reset();
    }

    static std::string answerSdp()
    {
        std::string fingerprint = "00";
        for (int i = 1; i < 32; ++i)
            fingerprint += ":00";
        const auto mid = std::to_string(kDataChannelMid);
        return "v=0\n"
               "a=group:BUNDLE "
            + mid
            + "\n"
              "a=ice-ufrag:"
            + kPeerUfrag
            + "\n"
              "a=ice-pwd:"
            + kPeerPwd
            + "\n"
              "a=fingerprint:sha-256 "
            + fingerprint
            + "\n"
              "m=application 9 UDP/DTLS/SCTP webrtc-datachannel\n"
              "a=mid:"
            + mid + "\n";
    }

    void sendPeerCheck()
    {
        m_turnServer->sendFromPeer(buildControlledBindingRequest(
            /*remoteUfrag*/ m_session->id(),
            /*localUfrag*/ kPeerUfrag,
            /*remotePwd*/ m_session->localPwd(),
            /*priority*/ 1,
            /*tieBreaker*/ 42));
    }

private:
    std::unique_ptr<nx::network::SocketGlobalsHolder> m_socketGlobals;
    std::unique_ptr<nx::vms::common::SystemContext> m_systemContext;
    std::unique_ptr<nx::utils::TimerManager> m_timerManager;
    std::unique_ptr<SessionPool> m_pool;

protected:
    std::shared_ptr<Session> m_session;
    std::unique_ptr<TurnServer> m_turnServer;
    std::unique_ptr<TestIceRelay> m_relay;
};

TEST_F(WebRtcIceRelay, MeasuresTheRoundTripTimeWithACheckOfItsOwn)
{
    nx::utils::test::ScopedSyntheticMonotonicTime time;

    sendPeerCheck();
    const auto check = m_turnServer->receiveAtPeer(stun::MessageClass::request);
    ASSERT_TRUE(check);
    EXPECT_TRUE(check->verifyIntegrity(kPeerUfrag + (":" + m_session->id()), kPeerPwd));
    EXPECT_EQ(m_relay->roundTripTime(), std::nullopt);

    time.applyRelativeShift(120ms);
    m_turnServer->sendFromPeer(serialize(successResponse(*check), /*addFingerprint*/ true));

    // The relay handles its datagrams in order, so the answer to this check comes after the
    // response above is processed.
    sendPeerCheck();
    ASSERT_TRUE(m_turnServer->receiveAtPeer(stun::MessageClass::successResponse)); //< First check.
    ASSERT_TRUE(m_turnServer->receiveAtPeer(stun::MessageClass::successResponse));

    const auto roundTripTime = m_relay->roundTripTime();
    ASSERT_TRUE(roundTripTime);
    EXPECT_GE(*roundTripTime, 120ms);
}

} // namespace nx::webrtc::test
