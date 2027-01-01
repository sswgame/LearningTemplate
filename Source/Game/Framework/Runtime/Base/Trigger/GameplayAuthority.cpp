#include "pch.h"

#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"

#include "Core/Serialization/ByteOrderCodec.h"

#include "Engine/Gameplay/Behavior/GameActionCall.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

namespace sw
{
    namespace
    {
        /** @brief 동작의 대상 칸입니다. 다른 파일이 칸을 바로 읽지 못하게 여기 둔다(`setActionTarget` · `findActionTarget`). */
        struct ActionTargetContextKey
        {
            using Type                      = GameObject;
            static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "ATGT" );
        };
    } // namespace

    bool GameplayAuthorityInfo::hasAuthority( GameplayAuthority authority, const GameObjectManager& manager )
    {
        if ( authority == GameplayAuthority::Local )
            return true;
        // 서버 판정 — 클라이언트 월드도 같은 계약으로 진입을 내지만 일하지 않는다(서버가 낸 결과를 복제로 받는다).
        return manager.getSubsystem<SceneNetContextSubsystem>().hasAuthority();
    }

    void GameplayAuthorityInfo::setActionTarget( GameplayContext& context, GameObject* pTarget )
    {
        context.set<ActionTargetContextKey>( pTarget );
    }

    GameObject* GameplayAuthorityInfo::findActionTarget( const ActionContext& context, GameplayAuthority authority )
    {
        GameObject* const              pTarget  = context._world.find<ActionTargetContextKey>();
        const GameObjectManager* const pManager = pTarget != nullptr ? pTarget->getManager() : nullptr;
        return pManager != nullptr && hasAuthority( authority, *pManager ) ? pTarget : nullptr;
    }

    GameObjectManager* GameplayAuthorityInfo::findServerWorld( const ActionContext& context )
    {
        const GameObject* const pTarget = findActionTarget( context, GameplayAuthority::Server );
        return pTarget != nullptr ? pTarget->getMutableManager() : nullptr;
    }
} // namespace sw
