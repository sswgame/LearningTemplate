/**
 * @file RTSUnitViewComponentWatches.cpp
 * @brief `RTSUnitViewComponent` 의 감시 값입니다. 씬의 모든 뷰를 읽어 짝 클래스(`DevEntryExtension`, 대상 하나)가 아니라 여기에 있다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Client/RTSUnitViewComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"

namespace sw
{
    namespace
    {
        /** @brief 모든 유닛 뷰의 `measureViewLag` 가운데 가장 큰 것입니다. 잰 뷰가 하나도 없으면(뷰가 없거나 모두 비교 불가) 값이 없어 시나리오가 빈 측정으로 통과하지 못합니다. */
        bool tryGetViewLagMax( const GameObjectManager* pManager, float64& outValue )
        {
            if ( pManager == nullptr )
                return false;
            float32 lagMax    = 0.0f;
            bool    bMeasured = false;
            for ( const RTSUnitViewComponent* pView : pManager->getComponentRegistry().getAll<RTSUnitViewComponent>() )
            {
                const float32 lag = ReflectedMethod<float32()>::call( *pView, "measureViewLag" );
                if ( lag < 0.0f )
                    continue;
                lagMax    = MathUtil::max( lagMax, lag );
                bMeasured = true;
            }
            outValue = static_cast<float64>( lagMax );
            return bMeasured;
        }
    } // namespace

    SW_AUTOMATION_WATCH( skirmishViewLagMax, "Skirmish.ViewLagMax", "Largest distance between a unit view mesh and the game mode's unit position", &tryGetViewLagMax, Simulation );
} // namespace sw
