/**
 * @file EditorWorkspaceSubsystemTestAccess.h
 * @brief 테스트가 `EditorWorkspaceSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Editor/Base/Workspace/EditorWorkspaceSubsystem.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Scene/Scene.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "EditorWorkspaceSubsystemTestAccess.h is test-only"
#endif

namespace sw::editor
{
    /** @struct EditorWorkspaceSubsystemTestAccess @brief `EditorWorkspaceSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorWorkspaceSubsystemTestAccess
    {
        static constexpr const utf8* kSetGizmoLocalSpace = "setGizmoLocalSpace";
        static constexpr const utf8* kRemapComponentAssetPaths = "remapComponentAssetPaths";
        static constexpr const utf8* kRemapSceneAssetPaths = "remapSceneAssetPaths";

        static void   setGizmoLocalSpace( EditorWorkspaceSubsystem& self, bool bLocal ) { test::ReflectedMethod<void( bool )>::call( self, kSetGizmoLocalSpace, bLocal ); }
        static uint32 remapComponentAssetPaths( Component& component, const unordered_map<string, string>& oldToNew, vector<hashed_string>& outListChanged ) { return test::ReflectedMethod<uint32( Component&, const unordered_map<string, string>&, vector<hashed_string>& )>::callStatic<EditorWorkspaceSubsystem>( kRemapComponentAssetPaths, component, oldToNew, outListChanged ); }
        static uint32 remapSceneAssetPaths( Scene& scene, const unordered_map<string, string>& oldToNew ) { return test::ReflectedMethod<uint32( Scene&, const unordered_map<string, string>& )>::callStatic<EditorWorkspaceSubsystem>( kRemapSceneAssetPaths, scene, oldToNew ); }
    };
} // namespace sw::editor
