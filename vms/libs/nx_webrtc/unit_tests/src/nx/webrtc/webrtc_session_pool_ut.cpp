// Copyright 2018-present Network Optix, Inc. Licensed under MPL 2.0: www.mozilla.org/MPL/2.0/

#include <any>
#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include <nx/network/socket_common.h>
#include <nx/network/socket_global.h>
#include <nx/network/ssl/certificate.h>
#include <nx/network/ssl/context.h>
#include <nx/utils/timer_manager.h>
#include <nx/utils/uuid.h>
#include <nx/vms/common/system_context.h>
#include <nx/webrtc/webrtc_session.h>
#include <nx/webrtc/webrtc_session_pool.h>

namespace nx::webrtc::test {

using namespace std::chrono;

class WebRtcSessionPool: public ::testing::Test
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
        m_timerManager = std::make_unique<nx::utils::TimerManager>("webrtc_session_pool_ut");
        m_pool = std::make_unique<SessionPool>(
            /*realm*/ "occurra",
            /*cloudHost*/ "dev.occurra.com",
            m_systemContext.get(),
            m_timerManager.get(),
            QnFfmpegVideoTranscoder::TranscodePolicy{},
            /*defaultStunServers*/ std::vector<nx::network::SocketAddress>{});
    }

    virtual void TearDown() override
    {
        m_pool.reset();
        m_timerManager.reset();
        m_systemContext.reset();
        m_socketGlobals.reset();
    }

    /** A session whose user data tells the access check whether to keep it. */
    std::string createSession(bool keepsAccess)
    {
        const auto session = m_pool->create(
            /*providerFactory*/ nullptr,
            Purpose::data,
            nx::network::SocketAddress(nx::network::HostAddress::localhost, 7010),
            SessionConfig{},
            {nx::network::SocketAddress(nx::network::HostAddress::localhost, 0)});
        EXPECT_TRUE(session);
        session->setUserData(keepsAccess);
        return session->id();
    }

    bool isOpen(const std::string& id) { return !m_pool->getSession(id).expired(); }

private:
    std::unique_ptr<nx::network::SocketGlobalsHolder> m_socketGlobals;
    std::unique_ptr<nx::vms::common::SystemContext> m_systemContext;
    std::unique_ptr<nx::utils::TimerManager> m_timerManager;

protected:
    std::unique_ptr<SessionPool> m_pool;
};

// The timer drops a session that the access check refuses, and keeps the others.
TEST_F(WebRtcSessionPool, DropsASessionThatTheAccessCheckRefuses)
{
    const auto kept = createSession(/*keepsAccess*/ true);
    const auto refused = createSession(/*keepsAccess*/ false);

    // Set after the user data: std::any_cast of an empty std::any throws in the timer thread.
    std::atomic<int> checkCount = 0;
    m_pool->setAccessCheck(
        [&checkCount](const Session& session)
        {
            ++checkCount;
            return std::any_cast<bool>(session.userData());
        },
        /*interval*/ 0ms);

    // One tick of the timer is a quarter of the session timeout, far below the timeout itself.
    const auto deadline = steady_clock::now() + 30s;
    while (isOpen(refused) && steady_clock::now() < deadline)
        std::this_thread::sleep_for(50ms);

    EXPECT_FALSE(isOpen(refused));
    EXPECT_TRUE(isOpen(kept));
    EXPECT_GE(checkCount, 2);
}

} // namespace nx::webrtc::test
