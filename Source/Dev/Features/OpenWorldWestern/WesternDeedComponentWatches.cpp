/**
 * @file WesternDeedComponentWatches.cpp
 * @brief `WesternDeedComponent` 의 자동화 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Automation/AutomationWatchRegistry.h"

#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternDeedComponent.h"
#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionView.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct WesternDeedComponentWatchesInternal
        {
            static const WesternOutlaw* findTargetOutlaw( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const GameObject*               pTarget   = query.findTargetObject();
                const WesternGameModeComponent* pGameMode = pTarget != nullptr ? pTarget->getComponent<WesternGameModeComponent>() : nullptr;
                const WesternOutlaw*            pOutlaw   = pGameMode != nullptr ? pGameMode->findOutlaw() : nullptr;
                if ( pOutlaw == nullptr )
                    outValue.setText( query.describeMissing( "opened western game mode" ) );
                return pOutlaw;
            }

            /** @brief 디렉터의 값 하나를 수로 읽습니다. */
            template <typename TRead>
            [[nodiscard]] static bool tryGetNumber( const AutomationWatchQuery& query, AutomationWatchValue& outValue, TRead read )
            {
                const WesternOutlaw* pOutlaw = findTargetOutlaw( query, outValue );
                if ( pOutlaw == nullptr )
                    return false;
                outValue.setNumber( static_cast<float64>( read( *pOutlaw ) ) );
                return true;
            }

            [[nodiscard]] static bool tryGetHonor( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                return tryGetNumber( query, outValue, []( const WesternOutlaw& outlaw )
                { return outlaw.getHonorValue(); } );
            }

            [[nodiscard]] static bool tryGetBounty( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                return tryGetNumber( query, outValue, []( const WesternOutlaw& outlaw )
                { return outlaw.getBounty(); } );
            }

            [[nodiscard]] static bool tryGetWanted( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                return tryGetNumber( query, outValue, []( const WesternOutlaw& outlaw )
                { return outlaw.getWantedLevel(); } );
            }

            [[nodiscard]] static bool tryGetPendingReports( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                return tryGetNumber( query, outValue, []( const WesternOutlaw& outlaw )
                { return outlaw.countPendingReports(); } );
            }

            [[nodiscard]] static bool tryGetMoney( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                return tryGetNumber( query, outValue, []( const WesternOutlaw& outlaw )
                { return outlaw.getMoney(); } );
            }

            [[nodiscard]] static bool tryGetCarcasses( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                return tryGetNumber( query, outValue, []( const WesternOutlaw& outlaw )
                { return outlaw.getCarcassCount(); } );
            }

            [[nodiscard]] static bool tryGetPelts( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                return tryGetNumber( query, outValue, []( const WesternOutlaw& outlaw )
                { return outlaw.getPeltCount(); } );
            }

            [[nodiscard]] static bool tryGetStaminaCore( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                return tryGetNumber( query, outValue, []( const WesternOutlaw& outlaw )
                { return outlaw.getSurvival().getCore( WesternCore::Stamina ); } );
            }

            [[nodiscard]] static bool tryGetWarmth( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                return tryGetNumber( query, outValue, []( const WesternOutlaw& outlaw )
                { return outlaw.getSurvival().computeWarmth(); } );
            }
        };
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( westernHonor, "Western.Honor", "Honor of the western game mode on target", &WesternDeedComponentWatchesInternal::tryGetHonor, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( westernBounty, "Western.Bounty", "Bounty in the region of the western game mode on target", &WesternDeedComponentWatchesInternal::tryGetBounty, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( westernWanted, "Western.Wanted", "Wanted level in the region of the western game mode on target", &WesternDeedComponentWatchesInternal::tryGetWanted, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( westernPendingReports, "Western.PendingReports", "Witnesses waiting to report on the western game mode on target", &WesternDeedComponentWatchesInternal::tryGetPendingReports, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( westernMoney, "Western.Money", "Money in the catalog currency of the western game mode on target", &WesternDeedComponentWatchesInternal::tryGetMoney, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( westernCarcasses, "Western.Carcasses", "Carcasses held by the western game mode on target", &WesternDeedComponentWatchesInternal::tryGetCarcasses, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( westernPelts, "Western.Pelts", "Pelts held by the western game mode on target", &WesternDeedComponentWatchesInternal::tryGetPelts, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( westernStaminaCore, "Western.StaminaCore", "Stamina core (0..100) of the western game mode on target", &WesternDeedComponentWatchesInternal::tryGetStaminaCore, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( westernWarmth, "Western.Warmth", "Warmth of the clothes worn on the western game mode on target", &WesternDeedComponentWatchesInternal::tryGetWarmth, true, false, Simulation );
} // namespace sw
