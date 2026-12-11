/**
 * @file FractureWatches.cpp
 * @brief 파괴 컴포넌트의 자동화 감시 값입니다. `Fracture.Fractured`(부서졌는가) · `Fracture.DynamicBodies`(날아가는 조각 바디 수) · `Fracture.StaticBodies`(붙어 선 조각 바디 수).
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Automation/AutomationWatchComponent.h"
#include "Dev/Engine/Automation/AutomationWatchRegistry.h"

#include "Engine/Destruction/Fracture/FractureBaseComponent.h"
#include "Engine/Object/GameObject/GameObject.h"

namespace sw
{
    namespace
    {
        struct FractureWatchesInternal
        {
            /** @brief 질의 대상의 파괴 컴포넌트입니다. 없으면 까닭을 적고 nullptr 입니다. */
            static const FractureBaseComponent* findTargetFracture( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                return query.findTargetComponent<FractureBaseComponent>( "Fracture", outValue );
            }

            [[nodiscard]] static bool tryGetFractured( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const FractureBaseComponent* pFracture = findTargetFracture( query, outValue );
                if ( pFracture == nullptr )
                    return false;
                outValue.setNumber( pFracture->isFractured() ? 1.0 : 0.0 );
                return true;
            }

            [[nodiscard]] static bool tryGetDynamicBodies( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const FractureBaseComponent* pFracture = findTargetFracture( query, outValue );
                if ( pFracture == nullptr )
                    return false;
                outValue.setNumber( static_cast<float64>( pFracture->getDynamicBodyCount() ) );
                return true;
            }

            [[nodiscard]] static bool tryGetStaticBodies( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const FractureBaseComponent* pFracture = findTargetFracture( query, outValue );
                if ( pFracture == nullptr )
                    return false;
                outValue.setNumber( static_cast<float64>( pFracture->getStaticBodyCount() ) );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( fractureFractured, "Fracture.Fractured", "1 once the fracture component on target has broken", &FractureWatchesInternal::tryGetFractured, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( fractureDynamicBodies, "Fracture.DynamicBodies", "Flying piece bodies of the fracture component on target", &FractureWatchesInternal::tryGetDynamicBodies, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( fractureStaticBodies, "Fracture.StaticBodies", "Static bodies of the pieces still anchored on the fracture component on target", &FractureWatchesInternal::tryGetStaticBodies, true, false, Simulation );
} // namespace sw
