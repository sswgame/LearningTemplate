/**
 * @file SocketPartPoolWatches.cpp
 * @brief 소켓 부품 풀의 자동화 감시 값(`SocketPartPoolSubsystem.TakeHits` · `TakeMisses` · `Stored`)입니다.
 * @details 시나리오만 읽는 감시 값이라 풀 TU 가 아니라 이 파일에 둔다. 풀의 공개 진단 읽기(`getTakeHitCount` …)를 활성 씬에서 읽는다(`tryGetSceneSubsystemValue`).
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Character/Socket/SocketPartPoolSubsystem.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"

namespace sw
{
    SW_AUTOMATION_WATCH( socketPartPoolTakeHits, "SocketPartPoolSubsystem.TakeHits", "Appearance parts the socket part pool handed out from rest (cumulative)",
                         &tryGetSceneSubsystemValue<&SocketPartPoolSubsystem::getTakeHitCount>, Simulation );
    SW_AUTOMATION_WATCH( socketPartPoolTakeMisses, "SocketPartPoolSubsystem.TakeMisses", "Appearance part requests the socket part pool could not serve (the part was spawned new, cumulative)",
                         &tryGetSceneSubsystemValue<&SocketPartPoolSubsystem::getTakeMissCount>, Simulation );
    SW_AUTOMATION_WATCH( socketPartPoolStored, "SocketPartPoolSubsystem.Stored", "Appearance parts the socket part pool took in to rest (cumulative)", &tryGetSceneSubsystemValue<&SocketPartPoolSubsystem::getStoredCount>, Simulation );
} // namespace sw
