#include "pch.h"

#include "Game/Framework/Runtime/Base/Network/NetSessionComponent.h"

#include "Core/Delegate/Subscription.h"
#include "Core/Log/Logger.h"

#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/GameFrameworkSceneIterationAccess.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Network/Message/NetMessageRouter.h"

namespace sw
{
    void NetSessionComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        // 넷 링크는 이 컴포넌트의 월드(오브젝트 매니저)에 올라 있다. 전역 세션을 찾지 않는다(가상 서버 하니스는 한 프로세스에 월드가 여럿이다).
        GameObjectManager*     pManager = findMutableManager();
        const SceneNetContext* pLink    = SceneNetContextSubsystem::findBoundFor( *this );
        if ( pManager == nullptr || pLink == nullptr )
            return; // 혼자 하는 게임 - 복제할 상대가 없다
        _bServer = pLink->_role == NetPeerRole::Server ? SW_TRUE : SW_FALSE;
        onNetSessionBegin( *pLink, *pManager, GameFrameworkSceneIterationAccess::getKey() );
    }

    void NetSessionComponent::onEndPlay()
    {
        _routerSubscription.reset();
        Component::onEndPlay();
    }

    void NetSessionComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( isNetSessionActive() == false )
            return;
        context.deferPostTickOnComponent( *this, []( NetSessionComponent& session, GameObjectManager& manager )
        {
            if ( session.isNetSessionActive() == false )
                return; // 틱과 틱 뒤 사이에 세션이 닫혔다
            session.updateNetSession( manager );
        } );
    }

    void NetSessionComponent::startSession( const SceneNetContext& link, INetMessageHandler& handler, const utf8* pSessionName )
    {
        _routerSubscription = link._pRouter->registerHandler( &handler );
        if ( _routerSubscription.isActive() == false )
        {
            SW_LOG_ERROR_ID( "NetSessionComponent.RangeTaken", "%# net session not started: another handler owns its message range", pSessionName );
            return;
        }
        SW_LOG_INFO_ID( "NetSessionComponent.Started", "%# net session started as %#", pSessionName, link._role == NetPeerRole::Server ? "server" : "client" );
    }

    void NetSessionComponent::reportReplicaStats( string_view name, uint64 updateCount, uint64 byteCount ) const
    {
        NetSessionSubsystem* pNetSession = GameInstanceSubsystem::findSubsystem<NetSessionSubsystem>();
        if ( pNetSession != nullptr )
            (void)pNetSession->setWorldReplicaStats( *this, name, updateCount, byteCount ); // 다른 월드(하니스 · 에디터의 가상 서버)면 올리지 않는다
    }
} // namespace sw
