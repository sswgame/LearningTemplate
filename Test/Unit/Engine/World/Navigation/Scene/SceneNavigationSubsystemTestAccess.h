/**
 * @file SceneNavigationSubsystemTestAccess.h
 * @brief 테스트가 `SceneNavigationSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Concurrency/DevCounter.h"

#include "Engine/World/Navigation/INavMesh.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"

#if defined( SW_SHIPPING )
    #error "SceneNavigationSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct SceneNavigationSubsystemTestAccess @brief `SceneNavigationSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SceneNavigationSubsystemTestAccess
    {
        static INavCrowd*        findCrowd( const SceneNavigationSubsystem& self, const hashed_string& agentType ) { return self.findCrowd( agentType ); }
        static bool              isLoadedFromCooked( const SceneNavigationSubsystem& self, const hashed_string& agentType ) { return self.isLoadedFromCooked( agentType ); }
        static uint32            getPendingTileCount( const SceneNavigationSubsystem& self ) { return self.getPendingTileCount(); }
        static const DevCounter& getRebakedTileCount( const SceneNavigationSubsystem& self ) { return self._tileRebaker.getRebakedTileCount(); }
        static void              setSourcePath( SceneNavigationSubsystem& self, string_view path ) { self.setSourcePath( path ); }
        static const INavMesh*   ensureNavMesh( SceneNavigationSubsystem& self, const hashed_string& agentType ) { return self.ensureNavMesh( agentType ); }
    };
} // namespace sw
