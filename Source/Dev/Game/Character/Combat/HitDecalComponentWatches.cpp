/**
 * @file HitDecalComponentWatches.cpp
 * @brief `HitDecalComponent` 의 자동화 감시 값입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"

#include "Engine/World/Character/Hit/CharacterHitResult.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Game/Framework/Runtime/Character/Combat/HitDecalComponent.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        struct HitDecalComponentWatchesInternal
        {
            /** @brief 감시 값 `Hit.DecalCount` 입니다. 대상이 지금까지 세운 맞음 데칼 수입니다. */
            [[nodiscard]] static bool tryGetDecalCount( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const HitDecalComponent* pDecals = query.findTargetComponent<HitDecalComponent>( outValue );
                if ( pDecals == nullptr )
                    return false;
                // 질의 대상을 고르는 감시 값이라 칸의 `PROPERTY( Watch )`(첫 컴포넌트)로 옮기지 않는다. 수는 개발 구성 반사 칸으로 읽는다.
                const uint32 spawnedCount = HitDecalComponent::StaticType()->requireCodeProperty( hashed_string( "_spawnedCount" ) ).getValue<uint32>( pDecals );
                outValue.setNumber( spawnedCount );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( hitDecalCount, "Hit.DecalCount", "Hit decals the target spawned so far", &HitDecalComponentWatchesInternal::tryGetDecalCount, true, false, Render );
} // namespace sw
