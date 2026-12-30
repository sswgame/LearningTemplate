#include "pch.h"

#include "Editor/Base/Commands/Asset/EditorAssetCommands.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Commands/Scene/EditorSceneCommands.h"
#include "Editor/Base/Workspace/Asset/EditorAssetPathSubsystem.h"
#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Base/Workspace/Asset/EditorPlacementPose.h"
#include "Editor/Base/Workspace/Asset/IEditorAssetTypeActions.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Layout/EditorPanelRequestSubsystem.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Rendering/Visual/2D/SpriteComponent.h"
#include "Engine/Rendering/Visual/2D/SpriteRenderUtil.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

namespace sw::editor
{
    namespace
    {
        struct EditorAssetCommandsInternal
        {
            /** @brief 프리팹을 만들고 부모 · 자세를 입힌 뒤 씬에 프리팹 경로를 적습니다. 되돌리기 · 선택은 부른 쪽(`spawnPrefab`)이 정한다. */
            static GameObject* spawnPrefabObject( GameObjectManager* pManager, const utf8* pPath, const EditorAssetCommands::PrefabSpawnDesc& desc )
            {
                if ( pManager == nullptr || StringUtil::isNullOrEmpty( pPath ) )
                    return nullptr;

                if ( EditorAssetTypeRegistry::matches( EditorAssetType{ PrefabAsset::kAssetType }, pPath ) == false )
                {
                    SW_LOG_TRACE_ID( "EditorAssetCommands.NotPrefabPath", "Not a prefab path: %#", pPath );
                    return nullptr;
                }

                PrefabCache& prefabCache = editor::EditorSubsystem::getSubsystem<AssetManager>().getAssetCache<PrefabCache>();
                GameObject*  pSpawned    = prefabCache.spawn( pManager, pPath, SpawnLifetime::Persistent );
                if ( pSpawned == nullptr )
                {
                    SW_LOG_WARNING_ID( "EditorAssetCommands.FailedSpawnPrefab", "Failed to spawn prefab: %#", pPath );
                    return nullptr;
                }

                if ( desc._pParent != nullptr && pSpawned->attachToParent( desc._pParent ) == false )
                    SW_LOG_WARNING_ID( "EditorAssetCommands.SpawnedPrefabCouldNot", "Spawned prefab could not be put under '%#' - it stays at the root", desc._pParent->getName().c_str() );

                const shared_ptr<const PrefabAsset> pPrefab = prefabCache.loadPrefab( pPath ); // 방금 스폰한 캐시의 판이다
                editor::EditorSceneUtil::setPlacedPrefabPath( *pSpawned, pPath, pPrefab != nullptr ? pPrefab->getSourceHash() : 0 );

                SceneComponent* pSceneComponent = desc._pPose != nullptr ? pSpawned->getPrimarySceneComponent() : nullptr;
                if ( pSceneComponent != nullptr )
                {
                    pSceneComponent->setLocalPosition( desc._pPose->_position );
                    pSceneComponent->setLocalRotation( pSceneComponent->getLocalRotation() + desc._pPose->makeRotationOffset() ); // 프리팹의 회전에 더한다
                }

                SW_LOG_TRACE_ID( "EditorAssetCommands.SpawnedPrefab", "Spawned prefab from %#", pPath );
                return pSpawned;
            }

            /**
             * @brief 에셋 하나를 새 오브젝트로 놓는 공통 길입니다(편집 허용 · 에셋 id · 만들기 · 기록 · 선택). @p build( 오브젝트, 에셋 id ) 가 종류의 컴포넌트를 붙인다.
             * @details 에셋은 에셋 id 로 적는다(씬 파일이 다른 PC 에서도 읽힌다). 드롭한 것은 콘텐츠 브라우저의 에셋 id 라 프로젝트 루트 기준으로 다시 `makeRelativePath` 하면 깨진다.
             *          id 가 비면(콘텐츠 트리 밖) 어느 종류도 만들지 않는다. 종류마다 몸통을 따로 두었을 때 스프라이트만 텍스처 없는 오브젝트를 만들었다.
             */
            template <typename TBuild>
            static GameObject* spawnAssetObject( GameObjectManager* pManager, const utf8* pPath, const utf8* pAction, const utf8* pUndoLabel, TBuild&& build )
            {
                return spawnRecorded( pAction, pUndoLabel, [&]() -> GameObject*
                {
                    if ( pManager == nullptr || StringUtil::isNullOrEmpty( pPath ) )
                        return nullptr;
                    const string assetID = AssetPaths::normalizeAssetID( pPath );
                    if ( assetID.empty() )
                    {
                        SW_LOG_WARNING_ID( "EditorAssetCommands.DropNotInside", "%#: '%#' is not inside the content tree - nothing was placed", pAction, pPath );
                        return nullptr;
                    }
                    const string name{ PathUtil::removeExtension( PathUtil::getFileNamePart( pPath ) ) };
                    GameObject*  pSpawned = pManager->createGameObject( hashed_string( name.c_str() ) );
                    if ( pSpawned != nullptr )
                        build( *pSpawned, assetID );
                    return pSpawned;
                } );
            }

            /** @brief 편집 허용을 묻고 @p create 로 만든 오브젝트를 되돌리기 하나(@p pUndoLabel)로 기록한 뒤 고릅니다. 만들지 못하면 nullptr 입니다. */
            template <typename TCreate>
            static GameObject* spawnRecorded( const utf8* pAction, const utf8* pUndoLabel, TCreate&& create )
            {
                EditorTransaction transaction;
                if ( EditorPlaySessionSubsystem::validateSceneEdit( pAction ) == false )
                    return nullptr;
                GameObject* pSpawned = create();
                if ( pSpawned == nullptr )
                    return nullptr;
                transaction.recordCreation( pSpawned, pUndoLabel );
                EditorSceneCommands::select( pSpawned, SelectionMode::Replace );
                return pSpawned;
            }
        };
    } // namespace

    bool EditorAssetCommands::openPath( string_view relativePath )
    {

        // 전용 도구 패널을 먼저 찾는다(종류 등록에 패널 제목이 있는 종류). 패널이 없는 종류는 그 종류의 동작이 연다(씬).
        const EditorAssetType panelType = EditorAssetTypeRegistry::findPanelTypeForPath( relativePath );
        if ( panelType.isUnknown() == false )
        {
            editor::EditorSubsystem::getSubsystem<EditorAssetPathSubsystem>().setFocusedAssetPath( string{ relativePath }.c_str() );
            editor::EditorSubsystem::getSubsystem<EditorPanelRequestSubsystem>().requestOpenDocumentPanel( panelType );
            return true;
        }

        // 동작이 열지 않으면(썸네일만 둔 오디오 — `IEditorAssetTypeActions::open` 기본) 문서 패널이 포커스 경로로 열도록 아래로 진행한다.
        const IEditorAssetTypeActions* pActions = EditorAssetTypeRegistry::findActionsForPath( relativePath );
        if ( pActions != nullptr && pActions->open( relativePath ) )
            return true;
        // 전용 패널도 여는 동작도 없는 종류(Data 의 `*.vfx.xml` 등)는 문서 패널이 포커스 경로로 연다(`EditorDocumentPanel::getMatchingFocusedPath`).
        // 이 층(명령)은 패널 관리자를 볼 수 없다. 아는 종류면 포커스를 세우고 그 경로를 받는 패널을 열라고 셸에 청한다(받는 패널이 없으면 선택만 남는다).
        // 포커스만 세우면 그 창이 이미 열려 있을 때만 문서가 열려, 콘텐츠 브라우저에서 두 번 눌러도 아무 일이 없었다.
        if ( EditorAssetTypeRegistry::findType( relativePath ).isUnknown() )
            return false;
        editor::EditorSubsystem::getSubsystem<EditorAssetPathSubsystem>().setFocusedAssetPath( string{ relativePath }.c_str() );
        editor::EditorSubsystem::getSubsystem<EditorPanelRequestSubsystem>().requestOpenPanelForDocument( relativePath );
        return true;
    }

    void EditorAssetCommands::focusPath( string_view relativePath )
    {
        editor::EditorSubsystem::getSubsystem<EditorAssetPathSubsystem>().setFocusedAssetPath( string{ relativePath }.c_str() );
    }

    GameObject* EditorAssetCommands::spawnPrefab( GameObjectManager* pManager, const utf8* pPath, const PrefabSpawnDesc& desc )
    {
        if ( desc._undo == EditorSpawnUndo::Skip )
            return EditorAssetCommandsInternal::spawnPrefabObject( pManager, pPath, desc );

        return EditorAssetCommandsInternal::spawnRecorded( "Spawn prefab", desc._pPose != nullptr ? "Spawn Prefab in Viewport" : "Spawn Prefab", [&]
        { return EditorAssetCommandsInternal::spawnPrefabObject( pManager, pPath, desc ); } );
    }

    GameObject* EditorAssetCommands::spawnSprite( GameObjectManager* pManager, const utf8* pPath, const EditorPlacementPose& pose )
    {
        return EditorAssetCommandsInternal::spawnAssetObject( pManager, pPath, "Spawn sprite", "Spawn Sprite in Viewport", [&pose]( GameObject& spawned, const string& textureID )
        {
            SceneComponent* pSc = spawned.addComponent<SceneComponent>();
            if ( pSc != nullptr )
            {
                pSc->setLocalPosition( pose._position );
                pSc->setLocalRotation( pSc->getLocalRotation() + pose.makeRotationOffset() ); // 놓기 전에 고른 회전 — 기록보다 먼저 입혀 다시 실행도 같은 자세다
            }
            SpriteComponent* pSprite = spawned.addComponent<SpriteComponent>();
            if ( pSprite == nullptr )
                return;
            pSprite->setTextureName( textureID );
            // 스프라이트 머티리얼은 필수 칸이다. 유니티가 새 SpriteRenderer 에 Sprites-Default 를 적어 두듯 엔진 스프라이트 머티리얼을 적어 저장되게 한다.
            pSprite->setMaterialPath( SpriteRenderUtil::getSpriteMaterialPath().view() );
            // 편집 모드에서는 시작(onBeginPlay)이 없다. 드롭한 위치에서 바로 그려지도록 렌더 에셋을 해석한다.
            pSprite->resolveRenderAssets();
        } );
    }

    GameObject* EditorAssetCommands::spawnMesh( GameObjectManager* pManager, const utf8* pPath, const EditorPlacementPose& pose )
    {
        return EditorAssetCommandsInternal::spawnAssetObject( pManager, pPath, "Spawn mesh", "Spawn Mesh in Viewport", [&pose]( GameObject& spawned, const string& meshID )
        {
            MeshComponent* pMesh = spawned.addComponent<MeshComponent>();
            if ( pMesh == nullptr )
                return;
            pMesh->setLocalPosition( pose._position );
            pMesh->setLocalRotation( pMesh->getLocalRotation() + pose.makeRotationOffset() );
            pMesh->setMeshID( meshID );
        } );
    }

    bool EditorAssetCommands::canPlaceInViewport( string_view relativePath )
    {
        const IEditorAssetTypeActions* pActions = EditorAssetTypeRegistry::findActionsForPath( relativePath );
        return pActions != nullptr && pActions->canPlaceInViewport();
    }

    void EditorAssetCommands::placeInViewport( GameObjectManager* pManager, const utf8* pPath, const EditorPlacementPose& pose )
    {
        if ( pManager == nullptr || StringUtil::isNullOrEmpty( pPath ) )
            return;
        // 만드는 일은 종류의 동작(프리팹 · 메시 · 텍스처)이 한다. 놓을 수 없는 종류를 여기로 보내는 것은 부른 쪽의 잘못이다(그 종류는 연다).
        const IEditorAssetTypeActions* pActions = EditorAssetTypeRegistry::findActionsForPath( pPath );
        if ( pActions == nullptr || pActions->canPlaceInViewport() == false )
        {
            SW_LOG_ERROR_ID( "EditorAssetCommands.NotPlaceable", "'%#' cannot be placed in the viewport (its type opens instead) - nothing was placed", pPath );
            return;
        }
        pActions->placeInViewport( pManager, pPath, pose );
    }
} // namespace sw::editor
