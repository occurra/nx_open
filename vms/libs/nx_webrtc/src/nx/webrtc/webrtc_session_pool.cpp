// Copyright 2018-present Network Optix, Inc. Licensed under MPL 2.0: www.mozilla.org/MPL/2.0/

#include "webrtc_session_pool.h"

#include <future>

#include <nx/network/socket_global.h>
#include <nx/vms/common/system_context.h>
#include <nx/vms/common/system_settings.h>

#include "webrtc_ice_tcp.h"
#include "webrtc_session.h"
#include "webrtc_udp_mux.h"

namespace nx::webrtc {

namespace {

// Skip addresses that can never form a useful ICE host candidate for a remote peer: link-local
// (169.254/16, fe80::/10). Loopback stays: a caller offers it to a peer on the same machine.
bool isUsableIceHostAddress(const nx::network::SocketAddress& a)
{
    return !a.address.isIpv4LinkLocalNetwork() && !a.address.isIpv6LinkLocalNetwork();
}

// An IceTcp can move to its session's thread after its thread is read here. Destroyed on the old
// thread, it would wait for a stop call posted to the new one, which its own stopUnsafe() there
// cancels, so the task follows it.
void destroyOnOwnAioThread(std::unique_ptr<IceTcp> ice, std::promise<void> done)
{
    auto* const aioThread = ice->getAioThread();
    aioThread->post(
        nullptr,
        [aioThread, ice = std::move(ice), done = std::move(done)]() mutable
        {
            if (ice->getAioThread() != aioThread)
            {
                destroyOnOwnAioThread(std::move(ice), std::move(done));
                return;
            }
            ice.reset();
            done.set_value();
        });
}

} // namespace

SessionPool::SessionPool(
    const std::string realm,
    const std::string cloudHost,
    nx::vms::common::SystemContext* context,
    nx::utils::TimerManager* timerManager,
    QnFfmpegVideoTranscoder::TranscodePolicy transcodePolicy,
    const std::vector<nx::network::SocketAddress>& defaultStunServers):
    nx::vms::common::SystemContextAware(context),
    m_timerManager(timerManager),
    m_turnInfoFetcher(std::make_unique<TurnInfoFetcher>(realm, cloudHost)),
    m_transcodePolicy(transcodePolicy),
    m_defaultStunServers(defaultStunServers)
{
    static const std::chrono::milliseconds kMinTimeout(100);
    using namespace std::chrono;
    m_keepAliveTimeout = systemSettings()->webrtcSessionTimeout();
    const milliseconds timeout =
        std::max(kMinTimeout, milliseconds(m_keepAliveTimeout.count() / 4));
    using namespace std::placeholders;
    m_timerId = m_timerManager->addNonStopTimer(
        std::bind(&SessionPool::onTimer, this, _1),
        timeout,
        timeout);
}

SessionPool::~SessionPool()
{
    stop();
}

void SessionPool::stop()
{
    // Each session and ice dies on its own aio thread, as one dropped at runtime does. A
    // destructor run here would wait for a call posted to that thread, which an ice's own
    // stopUnsafe(), racing it there on a peer loss, cancels along with every call of the ice.
    NX_ASSERT(!nx::network::SocketGlobals::aioService().isInAnyAioThread());
    m_timerManager->joinAndDeleteTimer(m_timerId);

    // The ices go first: they point at their sessions.
    if (m_udpMux)
        m_udpMux->stop();

    decltype(m_sessionById) sessionById;
    decltype(m_tcpIces) icesTcp;
    {
        NX_MUTEX_LOCKER lk(&m_mutex);
        std::swap(icesTcp, m_tcpIces);
        std::swap(sessionById, m_sessionById);
    }

    std::vector<std::future<void>> stopped;
    for (auto& ice: icesTcp)
    {
        std::promise<void> done;
        stopped.push_back(done.get_future());
        destroyOnOwnAioThread(std::move(ice), std::move(done));
    }

    for (auto& [id, session]: sessionById)
    {
        if (!session)
            continue; //< A ufrag that emitUfrag() reserved for a session not created yet.

        std::promise<void> done;
        stopped.push_back(done.get_future());
        Session::stop(
            std::move(session),
            [done = std::move(done)]() mutable
            {
                done.set_value();
            });
    }

    for (auto& future: stopped)
        future.wait();
}

std::vector<nx::network::SocketAddress> SessionPool::getStunServers()
{
    return stunServers(m_turnInfoFetcher->turnServerInfo(), m_defaultStunServers);
}

TurnInfoFetcher* SessionPool::turnInfoFetcher() const
{
    return m_turnInfoFetcher.get();
}

void SessionPool::setTurnCredentialProvider(TurnInfoFetcher::CredentialProvider provider)
{
    m_turnInfoFetcher->setCredentialProvider(std::move(provider));
}

std::string SessionPool::emitUfrag()
{
    NX_MUTEX_LOCKER lk(&m_mutex);

    std::string localUfrag;
    do
    {
        localUfrag = Session::generateLocalUfrag();
    } while (m_sessionById.count(localUfrag) > 0);

    m_sessionById[localUfrag] = nullptr;
    return localUfrag;
}

std::shared_ptr<Session> SessionPool::createInternal(
    createDataProviderFactory providerFactory,
    Purpose purpose,
    const nx::network::SocketAddress& address,
    const std::string& localUfrag,
    const SessionConfig& config,
    const QList<nx::network::SocketAddress>& hostAddresses,
    nx::network::aio::AbstractAioThread* aioThread)
{
    const auto stunServers = getStunServers();
    std::shared_ptr<Session> session;
    {
        NX_MUTEX_LOCKER lk(&m_mutex);
        const auto sessionIter = m_sessionById.find(localUfrag);
        if (!NX_ASSERT(
                sessionIter != m_sessionById.end() && !sessionIter->second,
                "Session ufrag should be taken before by takeUfrag() of emitUfrag()"))
        {
            return nullptr;
        }

        session = std::make_shared<Session>(
            systemContext(),
            this,
            std::move(providerFactory),
            localUfrag,
            address,
            config,
            stunServers,
            purpose,
            aioThread);

        m_sessionById[session->id()] = session;
    }

    // Compose the built-in filter (skip link-local) with the
    // optional caller-supplied filter (typically a per-server admin allow/deny
    // list). The factory is snapshotted under the mutex, then invoked once
    // *outside* the mutex to build a session-scoped filter.
    HostAddressFilterFactory factory;
    {
        NX_MUTEX_LOCKER lk(&m_mutex);
        factory = m_hostAddressExtraFilterFactory;
    }
    HostAddressFilter extraFilter;
    if (factory)
        extraFilter = factory();
    auto composed = [extraFilter =
                         std::move(extraFilter)](const nx::network::SocketAddress& a) -> bool
    {
        if (!isUsableIceHostAddress(a))
            return false;
        if (extraFilter && !extraFilter(a))
            return false;
        return true;
    };

    NX_DEBUG(this, "Started session %1", localUfrag);
    QList<nx::network::SocketAddress> addresses;
    for (const auto& hostAddress: hostAddresses)
    {
        if (composed(hostAddress))
            addresses.push_back(hostAddress);
    }
    session->start(addresses);
    return session;
}

void SessionPool::setHostAddressExtraFilterFactory(HostAddressFilterFactory factory)
{
    NX_MUTEX_LOCKER lk(&m_mutex);
    m_hostAddressExtraFilterFactory = std::move(factory);
}

std::shared_ptr<Session> SessionPool::create(
    createDataProviderFactory providerFactory,
    Purpose purpose,
    const nx::network::SocketAddress& address,
    const SessionConfig& config,
    const QList<nx::network::SocketAddress>& hostAddresses,
    nx::network::aio::AbstractAioThread* aioThread)
{
    const auto localUfrag = emitUfrag();
    return createInternal(
        std::move(providerFactory),
        purpose,
        address,
        localUfrag,
        config,
        hostAddresses,
        aioThread);
}

std::weak_ptr<Session> SessionPool::getSession(const std::string& id)
{
    // TODO: Maybe it is better to cleanup now unused Ices here...
    NX_MUTEX_LOCKER lk(&m_mutex);
    auto session = m_sessionById.find(id);
    if (session == m_sessionById.end() || !session->second)
        return std::weak_ptr<Session>();

    return session->second;
}

void SessionPool::onTimer(const quint64& /*timerId*/)
{
    std::vector<SessionPtr> sessionsToRemove;
    decltype(m_tcpIces) tcpIcesToRemove;
    {
        NX_MUTEX_LOCKER lk(&m_mutex);
        for (auto it = m_sessionById.begin(); it != m_sessionById.end();)
        {
            auto& ctx = it->second;
            if (ctx && ctx->hasExpired(m_keepAliveTimeout))
            {
                if (ctx->isStreaming())
                {
                    // A streaming session whose peer went silent (a hung browser
                    // tab, or a relay path dropped without consent checks) is
                    // being collected - distinct from an ordinary idle removal
                    // so a wedge is identifiable when debug logging is on.
                    NX_DEBUG(
                        this,
                        "Reaping streaming session %1: no inbound from peer for "
                        "%2 - peer likely gone (hung tab or dropped relay)",
                        ctx,
                        m_keepAliveTimeout);
                }
                else
                {
                    NX_DEBUG(this, "Remove idle session on timer: %1", ctx);
                }
                sessionsToRemove.push_back(std::move(it->second));
                it = m_sessionById.erase(it);
            }
            else
            {
                ++it;
            }
        }

        for (auto it = m_tcpIces.begin(); it != m_tcpIces.end();)
        {
            if ((*it)->isStopped())
            {
                tcpIcesToRemove.push_back(std::move(*it));
                it = m_tcpIces.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    for (auto& session: sessionsToRemove)
        Session::stop(std::move(session)); //< Sequences the safe destruction; see Session::stop().

    if (m_udpMux)
        m_udpMux->removeStoppedIces();

    dropRefusedSessions();
}

void SessionPool::setAccessCheck(AccessCheck check, std::chrono::milliseconds interval)
{
    NX_MUTEX_LOCKER lk(&m_mutex);
    m_accessCheck = std::move(check);
    m_accessCheckInterval = interval;
    m_sinceAccessCheck.invalidate();
}

void SessionPool::dropRefusedSessions()
{
    AccessCheck check;
    std::vector<SessionPtr> sessions;
    {
        NX_MUTEX_LOCKER lk(&m_mutex);
        if (!m_accessCheck || !m_sinceAccessCheck.hasExpired(m_accessCheckInterval))
            return;
        m_sinceAccessCheck.restart();
        check = m_accessCheck;
        for (const auto& [id, session]: m_sessionById)
        {
            if (session)
                sessions.push_back(session);
        }
    }

    // The check runs outside the lock: it asks the owner of the pool, which can take its own.
    for (const auto& session: sessions)
    {
        if (check(*session))
            continue;
        NX_DEBUG(this, "Dropping session %1: its access check refused it", session);
        drop(session->id());
    }
}

void SessionPool::drop(const std::string& id)
{
    SessionPtr toRemove;
    {
        NX_MUTEX_LOCKER lk(&m_mutex);
        auto sessionIter = m_sessionById.find(id);
        if (sessionIter == m_sessionById.end())
            return; //< Already dropped by some way.
        NX_CRITICAL(sessionIter->second);
        toRemove = std::move(sessionIter->second);
        m_sessionById.erase(sessionIter);
        NX_DEBUG(this, "Dropped session %1", id);
    }
    Session::stop(std::move(toRemove)); //< Sequences the safe destruction; see Session::stop().
}

void SessionPool::gotIceTcp(std::unique_ptr<IceTcp>&& iceTcp)
{
    iceTcp->start();

    NX_MUTEX_LOCKER lk(&m_mutex);
    m_tcpIces.push_back(std::move(iceTcp));
}

void SessionPool::onTcpConnection(
    std::unique_ptr<nx::network::AbstractStreamSocket> socket,
    const QByteArray& readBuffer)
{
    gotIceTcp(std::make_unique<IceTcp>(std::move(socket), this, SessionConfig(), readBuffer));
}

bool SessionPool::startSharedUdpPort(
    uint16_t port,
    bool upnpEnabled,
    const QString& mappingDescription)
{
    NX_ASSERT(!m_udpMux, "The shared UDP port starts once");
    auto mux = std::make_unique<UdpMux>(this, m_timerManager);
    if (!mux->start(port, upnpEnabled, mappingDescription))
        return false;
    m_udpMux = std::move(mux);
    return true;
}

uint16_t SessionPool::sharedUdpPort() const
{
    return m_udpMux ? m_udpMux->port() : 0;
}

std::optional<nx::network::SocketAddress> SessionPool::mappedUdpAddress() const
{
    return m_udpMux ? m_udpMux->mappedAddress() : std::nullopt;
}

QnFfmpegVideoTranscoder::TranscodePolicy SessionPool::transcodePolicy() const
{
    return m_transcodePolicy;
}

SessionPool::Stats SessionPool::stats() const
{
    std::vector<SessionPtr> sessions;
    {
        NX_MUTEX_LOCKER lk(&m_mutex);
        for (const auto& [id, session]: m_sessionById)
        {
            if (session && session->purpose() != Purpose::data)
                sessions.push_back(session);
        }
    }

    // Each session locks itself, so the cameras are counted with the pool unlocked.
    Stats result;
    result.sessions = (int) sessions.size();
    for (const auto& session: sessions)
        result.cameras += (int) session->allProviders().size();
    return result;
}

} // namespace nx::webrtc
