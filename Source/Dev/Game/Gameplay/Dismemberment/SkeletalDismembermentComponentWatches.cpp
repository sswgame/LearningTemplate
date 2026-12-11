/**
 * @file SkeletalDismembermentComponentWatches.cpp
 * @brief `SkeletalDismembermentComponent` 의 자동화 감시 값입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 * @details 키(영역 이름)를 받는 `RegionSurfaceValue` 만 남았다. 반사 감시 값(`FUNCTION( Watch )`)은 키를 넘기지 않는다. `SeveredCount` · `MeshLODCount` 는 컴포넌트의 FUNCTION( Watch ) 다.
 */
#include "pch.h"

#include "Dev/Engine/Automation/AutomationWatchComponent.h"
#include "Dev/Engine/Automation/AutomationWatchRegistry.h"

#include "Engine/Character/Fit/CharacterSurfaceState.h"

#include "Game/Framework/Runtime/Gameplay/Dismemberment/SkeletalDismembermentComponent.h"

namespace sw
{
    namespace
    {
        struct SkeletalDismembermentComponentDevInternal
        {
            /** @brief 감시 값 `SkeletalDismemberment.RegionSurfaceValue` 입니다. 영역 `key` 의 표면 상태에 오른 잘린 면 채널(_severedSurfaceChannel) 값입니다. 표에 없는 영역이면 값이 없습니다. */
            [[nodiscard]] static bool tryGetRegionSurfaceValue( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const SkeletalDismembermentComponent* pFound = query.findTargetComponent<SkeletalDismembermentComponent>( "SkeletalDismembermentComponent", outValue );
                if ( pFound == nullptr )
                    return false;
                const optional<uint32> regionIndex = pFound->findRegionIndex( hashed_string{ query._key } );
                if ( regionIndex.has_value() == false )
                {
                    outValue.setText( "no such body region" );
                    return false;
                }
                const CharacterSurfaceState* pSurface = pFound->findSurfaceState();
                if ( pSurface == nullptr )
                {
                    outValue.setText( "no appearance surface state" );
                    return false;
                }
                outValue.setNumber( static_cast<float64>( pSurface->getRegionValue( *regionIndex, pFound->getSeveredSurfaceChannel() ) ) );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( dismembermentRegionSurfaceValue, "SkeletalDismemberment.RegionSurfaceValue", "Severed surface channel value of the target's body region named key", &SkeletalDismembermentComponentDevInternal::tryGetRegionSurfaceValue, true, true, Simulation );
} // namespace sw
