/**
 * @file CardBattleViewComponentWatches.cpp
 * @brief `CardBattleViewComponent` 의 자동화 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Input/Map/GameInputView.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Casual/CardGame/Client/CardBattleHUDViewModel.h"
#include "Game/Framework/Kits/Genre/Casual/CardGame/Client/CardBattleViewComponent.h"
#include "Game/Framework/Kits/Genre/Casual/CardGame/Component/CardBattleGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Presentation/IHUDViewModelBinder.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    SW_AUTOMATION_GETTER_WATCH( cardBattleSelected, "CardBattle.SelectedCard", "Picked hand slot (0 = leftmost)", CardBattleViewComponent, &CardBattleViewComponent::getSelectedCard, Simulation );
} // namespace sw
