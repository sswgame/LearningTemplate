/**
 * @file SceneNavigationSubsystemTestAccess.h
 * @brief 테스트가 `SceneNavigationSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Concurrency/DevCounter.h"

#include "Engine/World/Navigation/INavMesh.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "SceneNavigationSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct SceneNavigationSubsystemTestAccess @brief `SceneNavigationSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SceneNavigationSubsystemTestAccess
    {
        static constexpr const utf8* kFindCrowd = "findCrowd";
        static constexpr const utf8* kIsLoadedFromCooked = "isLoadedFromCooked";
        static constexpr const utf8* kGetPendingTileCount = "getPendingTileCount";
        static constexpr const utf8* kRebakedTileCountField = "_rebakedTileCount";
        static constexpr const utf8* kStateTableField = "_stateTable";
        static constexpr const utf8* kSetSourcePath = "setSourcePath";
        static constexpr const utf8* kEnsureNavMesh = "ensureNavMesh";

        static INavCrowd*        findCrowd( const SceneNavigationSubsystem& self, const hashed_string& agentType ) { return test::ReflectedMethod<INavCrowd*( const hashed_string& )>::call( self, kFindCrowd, agentType ); }
        static bool              isLoadedFromCooked( const SceneNavigationSubsystem& self, const hashed_string& agentType ) { return test::ReflectedMethod<bool( const hashed_string& )>::call( self, kIsLoadedFromCooked, agentType ); }
        static uint32            getPendingTileCount( const SceneNavigationSubsystem& self ) { return test::ReflectedMethod<uint32()>::call( self, kGetPendingTileCount ); }
        static const DevCounter& getRebakedTileCount( const SceneNavigationSubsystem& self ) { return test::ReflectedFieldRead::readReference<DevCounter>( self, kRebakedTileCountField ); }
        static const NavMeshStateTable& getStateTable( const SceneNavigationSubsystem& self ) { return test::ReflectedFieldRead::readReference<NavMeshStateTable>( self, kStateTableField ); }
        static void              setSourcePath( SceneNavigationSubsystem& self, string_view path ) { test::ReflectedMethod<void( string_view )>::call( self, kSetSourcePath, path ); }
        static const INavMesh*   ensureNavMesh( SceneNavigationSubsystem& self, const hashed_string& agentType ) { return test::ReflectedMethod<const INavMesh*( const hashed_string& )>::call( self, kEnsureNavMesh, agentType ); }
    };
} // namespace sw
