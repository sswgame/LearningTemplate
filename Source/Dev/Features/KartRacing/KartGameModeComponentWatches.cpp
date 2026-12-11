/**
 * @file KartGameModeComponentWatches.cpp
 * @brief `KartGameModeComponent` 의 자동화 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Casual/KartRacing/Component/KartGameModeComponent.h"

namespace sw
{
    SW_AUTOMATION_GETTER_WATCH( kartRacingPhase, "KartRacing.Phase", "MatchPhase name of the race (Warmup is the countdown)", KartGameModeComponent, &KartGameModeComponent::getPhase, Simulation );
    SW_AUTOMATION_GETTER_WATCH( kartRacingFinishPlace, "KartRacing.PlayerFinishPlace", "Final place of the player kart (0 = not decided)", KartGameModeComponent,
                                &KartGameModeComponent::getPlayerFinishPlace, Simulation );
    SW_AUTOMATION_GETTER_WATCH( kartRacingSpeed, "KartRacing.PlayerSpeed", "Forward speed of the player kart (m/s)", KartGameModeComponent, &KartGameModeComponent::getPlayerSpeed, Simulation );
    SW_AUTOMATION_GETTER_WATCH( kartRacingFinished, "KartRacing.FinishedCount", "Karts with a final place", KartGameModeComponent, &KartGameModeComponent::getFinishedCount, Simulation );
} // namespace sw
