#include "pch.h"

#include "Editor/Common/Commands/Asset/EditorToolAssetCommands.h"
#include "Editor/Common/EditorSelfTestCase.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/EditorWorkspaceSubsystem.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

namespace sw::editor
{
    SW_TEST_FILE_BEGIN( PrefabSelfTests )

    namespace
    {
        struct PrefabSelfTestsInternal
        {
            // ------------------------------------------------------------------------------
            // prefab.ignoresOtherFocusedAssets: 프리팹이 아닌 오브젝트의 오버라이드를 모을 때 포커스된 머티리얼을 프리팹으로 읽지 않는다.
            // 프리팹으로 읽으면 Prefab Editor 가 `Missing <Prefab> root` 와 `Prefab source could not be loaded` 두 [Error] 를 남긴다.
            // ------------------------------------------------------------------------------
            static test::TestStep runPrefabIgnoresOtherFocusedAssets( test::TestStepContext& context )
            {
                constexpr const utf8* kFocusedMaterialPath = "engine/materials/defaultmaterial.material";
                constexpr const utf8* kFocusedPrefabPath   = "game/testbed/prefabs/testprop.prefab.xml";

                GameObjectManager* pManager = editor::getActiveObjectManager();
                if ( context.expect( pManager != nullptr, "no active scene" ) == false )
                    return test::TestStep::Done;
                GameObject* pObject = pManager->createGameObject( hashed_string( "EditorSelfTestNotAPrefab" ) );
                if ( context.expect( pObject != nullptr, "could not create the probe object" ) == false )
                    return test::TestStep::Done;

                EditorWorkspaceSubsystem& workspace  = editor::getSubsystem<EditorWorkspaceSubsystem>();
                const string              savedFocus = workspace.getFocusedAssetPath();
                workspace.setFocusedAssetPath( kFocusedMaterialPath );

                string                     prefabPath;
                string                     instanceName;
                vector<PrefabOverrideItem> listOverride;
                vector<string>             listNestedPrefab;
                EditorToolAssetCommands::collectPrefabOverrides( pObject, {}, prefabPath, instanceName, listOverride, listNestedPrefab );
                (void)context.expect( prefabPath.empty(), "a focused material was taken as the prefab of a non-prefab object" );
                (void)context.expect( listOverride.empty(), "a non-prefab object has prefab overrides" );
                // 프리팹에 포커스가 있어도 그 프리팹의 인스턴스가 아닌 오브젝트는 비교하지 않는다 — 비교하면 "모두 적용" 이 이 오브젝트로 프리팹 파일을 덮었다.
                EditorToolAssetCommands::collectPrefabOverrides( pObject, kFocusedPrefabPath, prefabPath, instanceName, listOverride, listNestedPrefab );
                (void)context.expect( prefabPath == kFocusedPrefabPath, "a focused prefab is not shown" );
                (void)context.expect( instanceName.empty() && listOverride.empty(), "a non-prefab object was compared with the focused prefab" );
                (void)context.expect( EditorToolAssetCommands::applyPrefabOverridesToTemplate( pObject ) == false, "a non-prefab object was applied to a prefab" );

                workspace.setFocusedAssetPath( savedFocus.c_str() );
                pManager->destroyGameObject( pObject );
                return test::TestStep::Done;
            }
        };
    } // namespace

    SW_TEST_FILE_END()
} // namespace sw::editor

namespace sw::editor
{
    SW_TEST_FILE_BEGIN( PrefabSelfTests )

    SW_EDITOR_SELF_TEST( prefab, ignoresOtherFocusedAssets, &PrefabSelfTestsInternal::runPrefabIgnoresOtherFocusedAssets )

    SW_TEST_FILE_END()
} // namespace sw::editor
