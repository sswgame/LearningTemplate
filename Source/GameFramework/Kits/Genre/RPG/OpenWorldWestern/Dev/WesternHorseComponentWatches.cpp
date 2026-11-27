/**
 * @file WesternHorseComponentWatches.cpp
 * @brief `WesternHorseComponent` 의 자동화 감시 값입니다. `Dev/` 라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Engine/Automation/Watch/AutomationWatch.h"
#include "Engine/Object/GameObject/GameObject.h"

#include "GameFramework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternHorseComponent.h"

namespace sw
{
    namespace
    {
        struct WesternHorseComponentWatchesInternal
        {
            /** @brief 감시 값 `Western.Stamina` 입니다. 대상 말의 스태미나 비율(0..1)이고, 말을 열지 않았으면 값이 없습니다. */
            [[nodiscard]] static bool readStamina( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const WesternHorseComponent* pHorseComponent = query.findTargetObject() != nullptr ? query.findTargetObject()->getComponent<WesternHorseComponent>() : nullptr;
                const WesternHorse*          pHorse          = pHorseComponent != nullptr ? pHorseComponent->findHorse() : nullptr;
                if ( pHorse == nullptr )
                {
                    outValue.setText( query.describeMissing( "opened Western Horse" ) );
                    return false;
                }
                outValue.setNumber( static_cast<float64>( pHorse->getStamina().getRatio() ) );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( westernStamina, "Western.Stamina", "Stamina ratio (0..1) of the western horse on target", &WesternHorseComponentWatchesInternal::readStamina, true,
                               false );
} // namespace sw
