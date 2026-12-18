#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Server/ServerDirectoryService.h"

#include "Core/Serialization/BitWriter.h"

#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ServerDirectoryProtocol.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Server/ServerDirectoryLogic.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBusTopic.h"

namespace sw
{
    ServerDirectoryService::ServerDirectoryService()
        : _pService{ nullptr }
        , _pHost{ nullptr }
        , _busSubscription{}
    {
        setReady( false );
    }

    void ServerDirectoryService::initialize( ServerDirectoryLogic* pService, MetricRegistry& metricRegistry )
    {
        _pService = pService;
        initializeCalls( metricRegistry, "server_directory" );
        setReady( pService != nullptr );
    }

    void ServerDirectoryService::shutdown()
    {
        _busSubscription.reset();
        _calls.clear();
        _pHost    = nullptr;
        _pService = nullptr;
        setReady( false );
    }

    void ServerDirectoryService::onHostShutdown( OnlineServiceHost& host )
    {
        (void)host;
        _busSubscription.reset();
        _pHost = nullptr;
    }

    void ServerDirectoryService::handleCall( OnlineServerCall<ServerDirectoryMethod::GetStatus> call, const OnlineCallContext& context, const OnlineNoBody& request )
    {
        (void)request;
        (void)respond( call, _pService->makeStatus( context._now ) );
    }

    void ServerDirectoryService::handleCall( OnlineServerCall<ServerDirectoryMethod::AssignServer> call, const OnlineCallContext& context, const ServerAssignmentRequest& request )
    {
        ServerAssignment assignment;
        (void)finish( call, _pService->assignServer( context._accountID, request, context._now, assignment ), assignment );
    }

    void ServerDirectoryService::handleCall( OnlineServerCall<ServerDirectoryMethod::ListServers> call, const OnlineCallContext& context, const ServerListRequest& request )
    {
        ServerListReply listReply;
        (void)finish( call, _pService->listServers( request._kind, context._now, listReply._listEntry ), listReply );
    }

    void ServerDirectoryService::onServiceTick( OnlineServiceHost& host, UnixMilliseconds now )
    {
        if ( _pHost == nullptr )
            attachHost( host );
        if ( _pService == nullptr )
            return;
        _pService->update( now );
        if ( _pService->takeStatusChange() == false )
            return;
        BitWriter body;
        if ( ServerDirectoryProtocol::MessageTypes::write( body, _pService->makeStatus( now ) ) )
            (void)host.sendPushToAll( ServerDirectoryMethod::Status::kKind, body );
    }

    void ServerDirectoryService::onServerBusMessage( OnlineServiceHost& host, const ServerBus& bus, const ServerBusMessage& message )
    {
        (void)host;
        ServerDirectoryChanged changed;
        if ( _pService != nullptr && ServerDirectoryBus::kChangedTopic.readFromPeer( bus, message, changed ) )
            _pService->notifyChanged(); // 이 서버가 낸 것은 쓰기 완료 때 이미 다시 읽기를 걸었다
    }

    void ServerDirectoryService::attachHost( OnlineServiceHost& host )
    {
        _pHost = &host;
        if ( host.getServerBus() != nullptr ) // 서버가 한 대면 들을 버스가 없다
            _busSubscription = host.subscribeServerBus( ServerDirectoryBus::kChangedTopic.getName(), this );
    }
} // namespace sw
