/**
 * @file EditorAssetPathSubsystemTestAccess.h
 * @brief 테스트가 `EditorAssetPathSubsystem` 의 비공개 함수을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Editor/Base/Workspace/Asset/EditorAssetPathSubsystem.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Scene/Scene.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "EditorAssetPathSubsystemTestAccess.h is test-only"
#endif

namespace sw::editor
{
    /** @struct EditorAssetPathSubsystemTestAccess @brief `EditorAssetPathSubsystem` 의 비공개 함수을 테스트에 엽니다. */
    struct EditorAssetPathSubsystemTestAccess
    {
        static constexpr const utf8* kRemapComponentAssetPaths = "remapComponentAssetPaths";
        static constexpr const utf8* kRemapSceneAssetPaths     = "remapSceneAssetPaths";

        static uint32 remapComponentAssetPaths( Component& component, const unordered_map<string, string>& oldToNew, vector<hashed_string>& outListChanged ) { return test::ReflectedMethod<uint32( Component&, const unordered_map<string, string>&, vector<hashed_string>& )>::callStatic<EditorAssetPathSubsystem>( kRemapComponentAssetPaths, component, oldToNew, outListChanged ); }
        static uint32 remapSceneAssetPaths( Scene& scene, const unordered_map<string, string>& oldToNew ) { return test::ReflectedMethod<uint32( Scene&, const unordered_map<string, string>& )>::callStatic<EditorAssetPathSubsystem>( kRemapSceneAssetPaths, scene, oldToNew ); }
    };
} // namespace sw::editor
