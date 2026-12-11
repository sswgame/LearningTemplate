/**
 * @file GameFeatureComponentSubsystemWatches.cpp
 * @brief `GameFeatureComponentSubsystem` 의 자동화 감시 값입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureComponentSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureReceiverComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct GameFeatureComponentSubsystemDevInternal
        {
            [[nodiscard]] static bool tryGetAddedComponents( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const GameFeatureComponentSubsystem* const pComponents = game::findSubsystem<GameFeatureComponentSubsystem>();
                if ( pComponents == nullptr )
                    return false;
                outValue = static_cast<float64>( pComponents->countAddedComponents() );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_WATCH( gameFeatureAddedComponents, "GameFeature.AddedComponents", "Components the active game features added to their receivers", &GameFeatureComponentSubsystemDevInternal::tryGetAddedComponents, Simulation );
} // namespace sw
