/**
 * @file PairedAnimationNetSessionComponent.h
 * @brief 씬 하나의 페어드 애니메이션 복제를 월드의 넷 링크(`SceneNetContextSubsystem`)에 잇는 컴포넌트입니다. 복제 계약은 `PairedAnimationReplicationServer.h` 를 보세요.
 */
#pragma once
#include "Core/Base/Macros.h"

#include "Game/Framework/Kits/Feature/Network/NetPairedAnimation/PairedAnimationReplicationClient.h"
#include "Game/Framework/Kits/Feature/Network/NetPairedAnimation/PairedAnimationReplicationServer.h"
#include "Game/Framework/Runtime/Base/Network/NetSessionComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class PairedAnimationNetSessionComponent
     * @brief 서버면 세션 상태를 보내고 클라이언트면 받아 복원합니다. 링크가 없으면 아무것도 하지 않습니다.
     */
    REFLECT( Category = "Network", DisplayName = "Paired Animation Net Session", Tooltip = "Replicates this scene's paired animation sessions over the game's network session" )
    class SW_KIT_API PairedAnimationNetSessionComponent : public NetSessionComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate; ///< 세션 갱신(프레임 시스템 단계) 뒤에 보낸다 — 마지막 그룹에서 돈다.

        explicit PairedAnimationNetSessionComponent( GameObject& owner );
        ~PairedAnimationNetSessionComponent() override = default;

    protected:
        void onNetSessionBegin( const SceneNetContext& link, GameObjectManager& manager, const SceneIterationKey& key ) override;
        void updateNetSession( GameObjectManager& manager ) override;

    private:
        /** @brief 누적 셈을 `paired_animation` 줄로 올립니다(`reportReplicaStats`, Profiler 탭의 `replicas=` 표). */
        void reportPairedAnimationStats();

    private:
        PROPERTY( NoSave )
        PairedAnimationReplicationServer _server;
        PROPERTY( NoSave )
        PairedAnimationReplicationClient _client;
    };
} // namespace sw
