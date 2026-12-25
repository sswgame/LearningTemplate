#include "pch.h"

#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

namespace sw
{
    bool GameplayAuthorityInfo::hasAuthority( GameplayAuthority authority, const GameObjectManager& manager )
    {
        if ( authority == GameplayAuthority::Local )
            return true;
        // 서버 판정 — 클라이언트 월드도 같은 계약으로 진입을 내지만 일하지 않는다(서버가 낸 결과를 복제로 받는다).
        return manager.getSubsystem<SceneNetContextSubsystem>().hasAuthority();
    }
} // namespace sw
