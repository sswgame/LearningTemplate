#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Subsystem/SceneNetLinkSubsystem.h"

#include "Game/Framework/Kits/Feature/Network/NetPairedAnimation/PairedAnimationReplicationClient.h"
#include "Game/Framework/Kits/Feature/Network/NetPairedAnimation/PairedAnimationReplicationServer.h"
#include "Game/Framework/Runtime/Base/Network/NetSessionComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class NetMessageRouter;

    /**
     * @class PairedAnimationNetSessionComponent
     * @brief 씬 하나의 페어드 애니메이션 복제를 게임 네트워크 세션에 잇습니다. 자세한 계약은 파일 머리말을 보세요.
     */
    REFLECT( Category = "Network", DisplayName = "Paired Animation Net Session", Tooltip = "Replicates this scene's paired animation sessions over the game's network session" )
    class PairedAnimationNetSessionComponent : public NetSessionComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate; ///< 세션 갱신(프레임 시스템 단계) 뒤에 보낸다 — 마지막 그룹에서 돈다.

        PairedAnimationNetSessionComponent();
        ~PairedAnimationNetSessionComponent() override = default;

        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        const PairedAnimationReplicationServer& getServer() const { return _server; }
        const PairedAnimationReplicationClient& getClient() const { return _client; }

    protected:
        void onNetSessionBegin( const NetLinkValue& link, GameObjectManager& manager, const SceneIterationKey& key ) override;

    private:
        /** @brief 누적 셈을 `paired_animation` 줄로 올립니다(`reportReplicaStats`, Profiler 탭의 `replicas=` 표). */
        void reportPairedAnimationStats();

    private:
        PROPERTY( Transient )
        PairedAnimationReplicationServer _server;
        PROPERTY( Transient )
        PairedAnimationReplicationClient _client;
        Subscription                     _routerSubscription; ///< 세션 라우터에 단 처리기의 등록. 없으면 시작하지 않았다(처리기보다 뒤에 선언 — 먼저 풀린다)
        PROPERTY( Transient )
        uint8 _bServer; ///< 서버로 시작했다
    };

    PairedAnimationNetSessionComponent::PairedAnimationNetSessionComponent()
        : _server{}
        , _client{}
        , _routerSubscription{}
        , _bServer{ SW_FALSE }
    {
        setCanEverTick( true );
    }

    void PairedAnimationNetSessionComponent::onNetSessionBegin( const NetLinkValue& link, GameObjectManager& manager, const SceneIterationKey& key )
    {
        _bServer = link._role == NetPeerRole::Server ? SW_TRUE : SW_FALSE;
        if ( _bServer == SW_TRUE )
            _server.initialize( link._pPeers, &manager, key );
        else
            _client.initialize( &manager, key );
        INetMessageHandler& handler = _bServer == SW_TRUE ? static_cast<INetMessageHandler&>( _server ) : static_cast<INetMessageHandler&>( _client );
        _routerSubscription         = registerSessionHandler( link, handler, "Paired animation" );
    }

    void PairedAnimationNetSessionComponent::onEndPlay()
    {
        _routerSubscription.reset();
        Component::onEndPlay();
    }

    void PairedAnimationNetSessionComponent::reportPairedAnimationStats()
    {
        // 이 키트는 바이트를 세지 않는다(0) — 갱신 수만 오른다. 서버는 보낸 상태 · 끝 메시지, 클라이언트는 복원 · 끝으로 중단한 수이다.
        const PairedAnimationReplicationStats& stats       = _bServer == SW_TRUE ? _server.getStats() : _client.getStats();
        const uint64                           updateCount = _bServer == SW_TRUE ? static_cast<uint64>( stats._stateSentCount ) + stats._endSentCount
                                                                                 : static_cast<uint64>( stats._appliedCount ) + stats._endAppliedCount;
        reportReplicaStats( "paired_animation", updateCount, 0 );
    }

    void PairedAnimationNetSessionComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _routerSubscription.isActive() == false )
            return;
        // 보내기는 연결에 쓰고 복제 표는 전역 세션에 쓴다 — 틱은 자기 오브젝트만 쓰므로 틱 뒤 게임 스레드에서 한다(형제 세션 컴포넌트와 같다).
        context.deferPostTickOnComponent( *this, []( PairedAnimationNetSessionComponent& component, GameObjectManager& manager )
        {
            (void)manager;
            if ( component._routerSubscription.isActive() == false )
                return; // 틱과 틱 뒤 사이에 세션이 닫혔다
            if ( component._bServer == SW_TRUE )
                component._server.update();
            component.reportPairedAnimationStats();
        } );
    }
} // namespace sw

#include "PairedAnimationNetSessionComponent.cpp.gen.inl"
