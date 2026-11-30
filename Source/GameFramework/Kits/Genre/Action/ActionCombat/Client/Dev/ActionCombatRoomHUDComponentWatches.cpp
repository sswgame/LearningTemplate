/**
 * @file ActionCombatRoomHUDComponentWatches.cpp
 * @brief `ActionCombatRoomHUDComponent` 의 자동화 감시 값입니다. `Dev/` 라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Event/EventDispatcherSubsystem.h"

#include "Engine/Automation/Watch/AutomationComponentWatch.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/Object/GameObject/Registry/CameraShakeChannel.h"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Object/GameObject/Tick/TickContext.h"

#include "GameFramework/Kits/Genre/Action/ActionCombat/ActionCombatRoom.h"
#include "GameFramework/Kits/Genre/Action/ActionCombat/Client/ActionCombatRoomHUDComponent.h"
#include "GameFramework/Kits/Genre/Action/ActionCombat/Client/ActionCombatRoomHUDViewModel.h"
#include "GameFramework/Runtime/Character/Combat/Damage/DamageAppliedEvent.h"
#include "GameFramework/Runtime/Foundation/Event/GameEventUtil.h"
#include "GameFramework/Runtime/Foundation/Presentation/IHUDViewModelBinder.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"

namespace sw
{
    SW_AUTOMATION_GETTER_WATCH( actionRoomHUDNotification, "ActionCombat.HUDNotification", "ActionCombatRoomNotification name of the room notification on the HUD", ActionCombatRoomHUDComponent, &ActionCombatRoomHUDComponent::getNotification, Simulation );
    SW_AUTOMATION_GETTER_WATCH( actionRoomHUDGate, "ActionCombat.HUDGateLocked", "1 while the HUD shows the locked clear gate", ActionCombatRoomHUDComponent, &ActionCombatRoomHUDComponent::getGateLockedValue, Simulation );
} // namespace sw
