#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetPairedAnimation/PairedAnimationNetSessionComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

namespace sw
{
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
