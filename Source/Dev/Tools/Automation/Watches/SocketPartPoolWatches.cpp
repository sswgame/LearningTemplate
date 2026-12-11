/**
 * @file SocketPartPoolWatches.cpp
 * @brief 소켓 부품 풀의 자동화 감시 값(`SocketPartPoolSubsystem.TakeHits` · `TakeMisses` · `Stored`)입니다.
 * @details 시나리오만 읽는 감시 값이라 풀 TU 가 아니라 이 파일에 둔다. 풀의 공개 진단 읽기(`getTakeHitCount` …)만 쓴다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Character/Socket/SocketPartPoolSubsystem.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"

namespace sw
{
    namespace
    {
        struct SocketPartPoolWatchesInternal
        {
            /** @brief 첫 씬이 아니라 지금 활성 씬의 풀을 읽는다 — 시나리오 감시 값이 부릅니다. */
            [[nodiscard]] static bool tryGetTakeHitCount( const GameObjectManager* pManager, float64& outValue )
            {
                if ( pManager == nullptr )
                    return false;
                outValue = static_cast<float64>( pManager->getSubsystem<SocketPartPoolSubsystem>().getTakeHitCount().get() );
                return true;
            }
            [[nodiscard]] static bool tryGetTakeMissCount( const GameObjectManager* pManager, float64& outValue )
            {
                if ( pManager == nullptr )
                    return false;
                outValue = static_cast<float64>( pManager->getSubsystem<SocketPartPoolSubsystem>().getTakeMissCount().get() );
                return true;
            }
            [[nodiscard]] static bool tryGetStoredCount( const GameObjectManager* pManager, float64& outValue )
            {
                if ( pManager == nullptr )
                    return false;
                outValue = static_cast<float64>( pManager->getSubsystem<SocketPartPoolSubsystem>().getStoredCount().get() );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_WATCH( socketPartPoolTakeHits, "SocketPartPoolSubsystem.TakeHits", "Appearance parts the socket part pool handed out from rest (cumulative)",
                         &SocketPartPoolWatchesInternal::tryGetTakeHitCount, Simulation );
    SW_AUTOMATION_WATCH( socketPartPoolTakeMisses, "SocketPartPoolSubsystem.TakeMisses", "Appearance part requests the socket part pool could not serve (the part was spawned new, cumulative)",
                         &SocketPartPoolWatchesInternal::tryGetTakeMissCount, Simulation );
    SW_AUTOMATION_WATCH( socketPartPoolStored, "SocketPartPoolSubsystem.Stored", "Appearance parts the socket part pool took in to rest (cumulative)", &SocketPartPoolWatchesInternal::tryGetStoredCount, Simulation );
} // namespace sw
