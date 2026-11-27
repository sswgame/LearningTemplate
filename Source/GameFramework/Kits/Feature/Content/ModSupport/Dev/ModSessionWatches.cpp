/**
 * @file ModSessionWatches.cpp
 * @brief `ModSession` 의 자동화 감시 값입니다. `Dev/` 라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Engine/Automation/Watch/AutomationWatch.h"

#include "GameFramework/Kits/Feature/Content/ModSupport/ModSession.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct ModSessionWatchesInternal
        {
            [[nodiscard]] static bool readActiveCount( const GameObjectManager* pManager, float64& outValue )
            {
                (void)pManager;
                const ModSession* const pSession = game::findSubsystem<ModSession>();
                if ( pSession == nullptr )
                    return false;
                outValue = static_cast<float64>( pSession->getDigest()._listEntry.size() );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_WATCH( modActiveCount, "Mods.ActiveCount", "Mods mounted for this game session", &ModSessionWatchesInternal::readActiveCount );
} // namespace sw
