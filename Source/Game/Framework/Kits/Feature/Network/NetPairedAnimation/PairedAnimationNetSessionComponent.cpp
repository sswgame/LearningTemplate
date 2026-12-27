#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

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

        explicit PairedAnimationNetSessionComponent( GameObject& owner );
        ~PairedAnimationNetSessionComponent() override = default;

        const PairedAnimationReplicationServer& getServer() const { return _server; }
        const PairedAnimationReplicationClient& getClient() const { return _client; }

        FUNCTION( Watch = "PairedAnimationNet.Restored", Tooltip = "Server session states this client restored (a late join and a correction count too)" )
        uint32 getRestoredCount() const { return _client.getStats()._appliedCount; }
        FUNCTION( Watch = "PairedAnimationNet.Rejected", Tooltip = "Server session states this client could not restore (asset, role count or participant mismatch)" )
        uint32 getRejectedCount() const { return _client.getStats()._rejectedCount; }

    protected:
        void onNetSessionBegin( const SceneNetContext& link, GameObjectManager& manager, const SceneIterationKey& key ) override;
        void updateNetSession( GameObjectManager& manager ) override;

    private:
        /** @brief 누적 셈을 `paired_animation` 줄로 올립니다(`reportReplicaStats`, Profiler 탭의 `replicas=` 표). */
        void reportPairedAnimationStats();

    private:
        PROPERTY( Transient )
        PairedAnimationReplicationServer _server;
        PROPERTY( Transient )
        PairedAnimationReplicationClient _client;
    };

    PairedAnimationNetSessionComponent::PairedAnimationNetSessionComponent( GameObject& owner )
        : NetSessionComponent{ owner }
        , _server{}
        , _client{}
    {
    }

    void PairedAnimationNetSessionComponent::onNetSessionBegin( const SceneNetContext& link, GameObjectManager& manager, const SceneIterationKey& key )
    {
        startReplicationSession( link, link._pPeers, manager, key, _server, _client, "Paired animation" );
    }

    void PairedAnimationNetSessionComponent::reportPairedAnimationStats()
    {
        // 이 키트는 바이트를 세지 않는다(0) — 갱신 수만 오른다. 서버는 보낸 상태 · 끝 메시지, 클라이언트는 복원 · 끝으로 중단한 수이다.
        const PairedAnimationReplicationStats& stats       = isServer() ? _server.getStats() : _client.getStats();
        const uint64                           updateCount = isServer() ? static_cast<uint64>( stats._stateSentCount ) + stats._endSentCount
                                                                        : static_cast<uint64>( stats._appliedCount ) + stats._endAppliedCount;
        reportReplicaStats( "paired_animation", updateCount, 0 );
    }

    void PairedAnimationNetSessionComponent::updateNetSession( GameObjectManager& /*manager*/ )
    {
        // 보내기는 연결에 쓰고 복제 표는 전역 세션에 쓴다 — 틱 뒤 게임 스레드 일이다.
        if ( isServer() )
            _server.update();
        reportPairedAnimationStats();
    }
} // namespace sw

#include "PairedAnimationNetSessionComponent.cpp.gen.inl"
