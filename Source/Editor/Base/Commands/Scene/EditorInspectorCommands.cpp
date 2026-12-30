#include "pch.h"

#include "Editor/Base/Commands/Scene/EditorInspectorCommands.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/World/Interface/DevSceneIterationAccess.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/ContentHash.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"
#include "Engine/World/Object/Prefab/PrefabInstanceRegistrySubsystem.h"
#include "Engine/World/Object/Prefab/Serialization/PrefabOverrides.h"
#include "Engine/World/Scene/GameObjectReference.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/Reflection/ReflectPropertyVisitor.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw::editor
{
    namespace
    {
        struct EditorInspectorCommandsInternal
        {
            /** @brief 프리팹 파일 글을 쓰고 캐시를 다시 읽습니다(되돌리기 데이터 단계 — "Write Prefab"). */
            static void writePrefabFile( const UndoAssetRef& prefab, const string& expectedText, const string& text )
            {
                // 프리팹은 정체성으로 들었다 — 기록 뒤에 옮겼으면 새 자리에 쓰고, 지웠으면 쓰지 않는다(옛 자리에 되살리면 GUID 가 두 벌이다).
                const optional<string>   prefabPath = prefab.resolve();
                const optional<DiskPath> filePath   = prefabPath.has_value() ? editor::EditorSubsystem::getSubsystem<AssetPaths>().toDiskPath( *prefabPath ) : nullopt;
                if ( filePath.has_value() == false )
                    return; // 풀기 · 경로 풀기가 이유를 남겼다
                const AssetWriteResult written = AssetWriter::replaceText( *filePath, AssetWriter::FileExpectation::existingText( expectedText ), text );
                if ( written == AssetWriteResult::Failed ) // 거절은 문이 이미 알렸다
                    SW_LOG_ERROR_ID( "EditorInspectorCommands.CouldNotWriteBack", "Could not write '%#' back", filePath->c_str() );
                // 이 단계는 에셋 관리자가 있을 때만 기록된다(`applyToPrefab`) - 여기서는 필수다.
                (void)editor::EditorSubsystem::getSubsystem<AssetManager>().getAssetCache<PrefabCache>().reload( AssetID{ *prefabPath } ); // 못 읽으면 캐시가 오류를 남기고 이전 판을 지킨다
            }

            /**
             * @brief 올라와 있는 모든 씬(로드된 씬 + 미리보기 씬)의 컴포넌트 가운데 @p targetScene 의 오브젝트 @p objectID 를 가리키는 `GameObjectReference` 칸(컨테이너 원소 · 구조체 안의 칸 포함)이 있는지 봅니다.
             *        있으면 첫 하나를 @p outHolder 에 적습니다("씬/오브젝트.컴포넌트.프로퍼티").
             * @details 오브젝트를 씬 파일 밖으로 옮기기(다시 스폰되는 쪽으로 넘기기) 전에 부른다 — 옮기면 그 파일 id 가 다음 로드에 사라져 참조가 끊긴다.
             *          파일 id 를 준 적 없는 오브젝트는 참조가 있을 수 없어 false 이고, 이 함수는 파일 id 를 새로 주지 않는다.
             */
            [[nodiscard]] static bool tryGetReferenceTo( const SceneSubsystem& sceneManager, const TypeRegistry& typeRegistry, const Scene& targetScene, uint64 objectID, string& outHolder )
            {
                outHolder.clear();
                const uint64 fileID = targetScene.findFileID( objectID );
                if ( fileID == 0 || targetScene.getSourcePath().empty() )
                    return false;
                // 구조체 값 · 컨테이너 원소 · 맵 값 안까지 읽기 전용으로 걷는다. 맵 키로는 내려가지 않는데, 참조는 해시가 없어 맵 키가 될 수 없다.
                ReflectVisitParams params;
                params._bIntoValues     = SW_TRUE;
                params._bIntoContainers = SW_TRUE;
                const ReflectPropertyVisitor visitor{ typeRegistry, params };
                vector<Scene*>               listScene;
                sceneManager.collectAllScenes( listScene );
                for ( const Scene* pScene : listScene )
                {
                    if ( pScene->getObjectManager() == nullptr )
                        continue;
                    pScene->getObjectManager()->forEachGameObject( DevSceneIterationAccess::getKey(), [&]( GameObject* pObject )
                    {
                        for ( const Component* pComponent : pObject->getComponents() )
                        {
                            const TypeInfo* pType = pComponent != nullptr && pComponent->isPendingDestroy() == false ? pComponent->getTypeInfo() : nullptr;
                            if ( pType == nullptr || outHolder.empty() == false )
                                continue;
                            const PropertyInfo* pTopProperty = nullptr; // 찾으면 이 최상위 칸의 이름을 적는다
                            (void)visitor.visitProperties( *pType, static_cast<const void*>( pComponent ), [&]( const ReflectVisitConstField& field )
                            {
                                if ( field._depth == 0 )
                                    pTopProperty = &field._property;
                                const GameObjectReference* pValue = nullptr;
                                if ( field._property._bIsContainer == SW_FALSE && GameObjectReference::isReferenceTypeName( field._property._typeName ) )
                                    pValue = static_cast<const GameObjectReference*>( field._pValue );
                                else if ( GameObjectReference::isReferenceTypeName( field._owner._name ) )
                                    pValue = static_cast<const GameObjectReference*>( field._pObject ); // 컨테이너 원소인 참조는 걷기가 그 안의 칸으로 알린다
                                if ( pValue == nullptr )
                                    return ReflectVisitFlow::Continue;
                                if ( pValue->_fileID != fileID || pValue->isTargetScene( targetScene ) == false )
                                    return ReflectVisitFlow::SkipChildren;
                                StringBuilder<constant::buffer::kMax512> holder;
                                holder.appendFormat( "%#/%#.%#.%#", pScene->getName(), pObject->getName().c_str(), pType->_name.c_str(), pTopProperty->_name.c_str() );
                                outHolder = holder.toString();
                                return ReflectVisitFlow::Stop;
                            } );
                        }
                    } );
                    if ( outHolder.empty() == false )
                        return true;
                }
                return false;
            }

            /** @brief 적용한 인스턴스 @p objectID 의 프리팹 판을 @p sourceHash 로 둡니다("Write Prefab" 의 인스턴스 쪽 단계). 그사이 없어졌으면 할 일이 없습니다. */
            static void restorePrefabSourceHash( SceneKey sceneKey, uint64 objectID, uint64 sourceHash )
            {
                GameObject* const pApplied = editor::EditorSceneUtil::findObjectInScene( editor::EditorSceneUtil::findSceneByKey( sceneKey ), objectID );
                if ( pApplied != nullptr )
                    EditorWorkspaceSubsystem::setPrefabSourceHash( *pApplied, sourceHash );
            }

            /**
             * @brief 인스턴스를 프리팹 상태로 되돌립니다. 인스턴스의 위치 정보(부모, 이름, 루트의 위치와 회전)는 유지합니다(유니티 `PrefabUtility.RevertPrefabInstance` 규칙 —
             *        루트의 위치와 회전은 인스턴스의 것이고 스케일은 되돌린다).
             */
            [[nodiscard]] static bool revertInstance( PrefabCache& prefabCache, GameObject* pInstance, string_view assetRelativePath )
            {
                if ( pInstance == nullptr )
                    return false;
                const shared_ptr<const PrefabAsset> pAsset = prefabCache.loadPrefab( assetRelativePath );
                if ( pAsset == nullptr || pAsset->isValid() == false )
                    return false;

                // 인스턴스의 자리를 적어 둔다. 상태를 읽으면 컴포넌트가 모두 새로 만들어지고 이름 · 부착 · 트랜스폼이 프리팹의 것이 된다.
                // 부모는 오브젝트가 아니라 붙어 있던 컴포넌트(소켓일 수 있다)를 핸들로 적는다 — 부모 오브젝트의 primary 에 다시 붙이면
                // 소켓에 달린 무기가 튄다. 컴포넌트 id 도 복원한다 — 이 인스턴스의 컴포넌트를 가리키던 핸들(활성 카메라 · 게임 코드)이 이어지게.
                const hashed_string   name         = pInstance->getName();
                const SceneComponent* pOldRoot     = pInstance->getPrimarySceneComponent();
                const bool            bHadRoot     = pOldRoot != nullptr;
                const ComponentHandle parentHandle = ( bHadRoot && pOldRoot->getParent() != nullptr ) ? pOldRoot->getParent()->getHandle() : ComponentHandle{};
                const float3          position     = bHadRoot ? pOldRoot->getLocalPosition() : float3{};
                const float3          rotation     = bHadRoot ? pOldRoot->getLocalRotation() : float3{};
                const ObjectIdentity  identity     = ObjectStateSerializer::captureIdentity( pInstance );

                if ( pAsset->applyStateTo( pInstance, &identity ) == false )
                    return false;

                pInstance->setName( name );
                SceneComponent* pNewRoot = pInstance->getPrimarySceneComponent();
                if ( pNewRoot != nullptr )
                {
                    GameObjectManager* pManager        = pInstance->getMutableManager();
                    Component*         pParent         = ( pManager != nullptr && parentHandle.isValid() ) ? pManager->resolveComponent( parentHandle ) : nullptr;
                    const bool         bReattachNeeded = pParent != nullptr && pParent->isSceneComponent() && pNewRoot->getParent() != pParent &&
                                                         pNewRoot->attachToComponent( static_cast<SceneComponent*>( pParent ) ) == false;
                    if ( bReattachNeeded )
                        SW_LOG_WARNING_ID( "EditorInspectorCommands.RevertCouldNotRe", "Revert of '%#' could not re-attach it to its parent - it stays at the root", name.c_str() );
                    if ( bHadRoot )
                    {
                        pNewRoot->setLocalPosition( position );
                        pNewRoot->setLocalRotation( rotation );
                    }
                }
                EditorWorkspaceSubsystem::setPrefabSourceHash( *pInstance, pAsset->getSourceHash() ); // 이제 이 판에서 나온 내용이다
                return true;
            }

            /**
             * @brief 프리팹을 고친 뒤 놓인 인스턴스 하나를 새 원형에 맞춥니다. 인스턴스가 옛 원형 위에 덮어쓴 것(`PrefabOverrides`)은 남깁니다
             *        (유니티 Apply 뒤 인스턴스 갱신 · 언리얼 블루프린트 컴파일 뒤 인스턴스 갱신). 캐시는 이미 새 내용이어야 한다(`reload` 뒤).
             */
            [[nodiscard]] static bool updateInstance( PrefabCache& prefabCache, GameObject* pInstance, string_view oldBaseStateXML, string_view assetRelativePath )
            {
                if ( pInstance == nullptr || oldBaseStateXML.empty() )
                    return false;
                const shared_ptr<const PrefabAsset> pAsset = prefabCache.loadPrefab( assetRelativePath );
                string                              newBaseState;
                const bool                          bNoNewBase = pAsset == nullptr || pAsset->isValid() == false || pAsset->tryMakeBaseState( newBaseState ) == false;
                if ( bNoNewBase )
                    return false;
                // 덮어쓴 것은 옛 원형과 비교해 뽑는다. 새 원형과 비교하면 프리팹에서 바뀐 칸이 모두 "인스턴스가 덮어쓴 값" 으로 보여 퍼지지 않는다.
                const expected<string> instanceState = ObjectStateSerializer::save( pInstance, SerializeFormat::XML, ObjectSaveParams{ SerializePurpose::Authoring } );
                string                 overrideXML;
                string                 newInstanceState;
                const expected<void>   overrides = instanceState.has_value() ? PrefabOverrides::computeOverrides( *instanceState, oldBaseStateXML, overrideXML ) : expected<void>{ unexpected( instanceState.error() ) };
                if ( overrides.has_value() == false )
                {
                    SW_LOG_WARNING_ID( "EditorInspectorCommands.PrefabInstanceCouldNot", "Prefab instance '%#' could not be refreshed: %#", pInstance->getName().c_str(), overrides.error() );
                    return false;
                }
                if ( PrefabOverrides::tryMakeInstanceState( newBaseState, overrideXML, pInstance->getName().c_str(), newInstanceState ) == false )
                    return false;
                const ObjectIdentity identity = ObjectStateSerializer::captureIdentity( pInstance );
                ObjectLoadContext    context{ SerializePurpose::Authoring };
                context._pIdentity = &identity;
                // 인스턴스가 편집 중에 더한 컴포넌트(override)의 필수 칸은 비어 있을 수 있다 — 갱신은 떠 둔 상태의 복원 길이다.
                return ObjectStateSerializer::restore( pInstance, newInstanceState, SerializeFormat::XML, context );
            }
        };
    } // namespace

    bool EditorInspectorCommands::applyToPrefab( GameObject* pObject, const AssetID& assetID )
    {
        if ( EditorPlaySessionSubsystem::validateSceneEdit( "Apply to prefab" ) == false )
            return false;
        const bool bNothingToApply = pObject == nullptr || assetID.view().empty();
        if ( bNothingToApply )
            return false;
        EditorWorkspaceSubsystem* const pWorkspace = editor::EditorSubsystem::findSubsystem<EditorWorkspaceSubsystem>();
        if ( pWorkspace == nullptr )
        {
            AssetWriter writer{ AssetWriteBaseline::None }; // 인스턴스 기록이 없는 도구다 — 파일만 쓴다
            return applyToPrefab( writer, pObject, assetID );
        }
        const optional<DiskPath> filePath = editor::EditorSubsystem::getSubsystem<AssetPaths>().toDiskPath( assetID.view() );
        if ( filePath.has_value() == false )
            return false; // 이유는 toDiskPath 가 남겼다
        // 연 문서가 없으므로 기준은 인스턴스가 나온 판이다. 지금 디스크를 기준으로 뜨면 밖에서 바뀐 내용을 옛 인스턴스가 말없이 덮는다.
        const bool   bInstanceOfPrefab = PathUtil::isSameAssetID( pWorkspace->findPrefabPath( pObject ), assetID.view() );
        const uint64 sourceHash        = bInstanceOfPrefab ? EditorWorkspaceSubsystem::findPrefabSourceHash( *pObject ) : 0;
        if ( sourceHash == 0 && AssetWriter::validateCreate( *filePath ) == false )
            return false; // 판을 모르는 채 이미 있는 프리팹을 덮지 않는다(이유는 문이 알렸다)
        pWorkspace->getPrefabApplyWriter().captureLoaded( *filePath, sourceHash );
        return applyToPrefab( pWorkspace->getPrefabApplyWriter(), pObject, assetID );
    }

    bool EditorInspectorCommands::applyToPrefab( AssetWriter& writer, GameObject* pObject, const AssetID& assetID )
    {
        EditorTransaction transaction;
        const string_view prefabPath = assetID.view();
        if ( EditorPlaySessionSubsystem::validateSceneEdit( "Apply to prefab" ) == false )
            return false;
        if ( pObject == nullptr || prefabPath.empty() )
            return false;

        // 도구나 테스트처럼 에셋 관리자와 에디터 범위가 없으면 파일만 쓴다. 캐시도 다른 인스턴스도 없기 때문이다.
        EditorWorkspaceSubsystem* const pWorkspace   = editor::EditorSubsystem::findSubsystem<EditorWorkspaceSubsystem>();
        PrefabCache*                    pPrefabCache = AssetManager::findAssetCache<PrefabCache>( editor::EditorSubsystem::findSubsystem<AssetManager>() );

        // 고치기 전의 원형과 파일 내용이다. 다른 인스턴스의 덮어쓴 값을 옛 원형과 비교해 뽑고, 되돌리기가 이것으로 파일을 되돌린다.
        const optional<DiskPath> filePath = editor::EditorSubsystem::getSubsystem<AssetPaths>().toDiskPath( prefabPath );
        if ( filePath.has_value() == false )
            return false; // 이유는 toDiskPath 가 남겼다
        // 바이트 그대로 든다(BOM 포함). 되돌린 파일이 원래 바이트여야 인스턴스가 든 옛 판과 디스크가 맞는다.
        vector<uint8> oldFileBytes;
        string        oldBaseState;
        const bool    bHadFile = FileUtil::exists( *filePath );
        if ( bHadFile && FileUtil::readFile( *filePath, oldFileBytes ).has_value() == false )
        {
            // 있는데 못 읽은 파일을 없는 것으로 보면 변형의 `_base` 와 되돌리기 단계를 잃은 채 덮는다.
            SW_LOG_ERROR_ID( "EditorInspectorCommands.ApplyPrefabUnreadable", "Apply to prefab refused: could not read the existing '%#'", string{ prefabPath }.c_str() );
            return false;
        }
        const string                        oldFileText{ StringUtil::viewBytes( oldFileBytes ) };
        const shared_ptr<const PrefabAsset> pOldPrefab = ( bHadFile && pPrefabCache != nullptr ) ? pPrefabCache->loadPrefab( prefabPath ) : nullptr;
        if ( pOldPrefab == nullptr || pOldPrefab->tryMakeBaseState( oldBaseState ) == false )
            oldBaseState.clear();

        // 프리팹 원본 경로(`.prefab.xml`)가 아니면 쓰지 않는다.
        PrefabAsset asset;
        asset.setFromGameObject( pObject );
        // 변형은 변형으로 남는다 — 전체 상태로 쓰면 부모와의 연결이 끊긴다(유니티 Apply 도 Variant 를 Variant 로 저장한다).
        if ( bHadFile )
            asset.setBasePath( DataInheritance::findBasePath( StringUtil::skipUTF8Bom( oldFileText ) ) );
        const AssetWriteResult written = writer.saveAsset( *filePath, asset );
        if ( written == AssetWriteResult::Refused )
            return false; // 문이 이미 알렸다
        if ( written == AssetWriteResult::Failed )
        {
            SW_LOG_ERROR_ID( "EditorInspectorCommands.ApplyPrefabRefusedCould", "Apply to prefab refused: could not write '%#'", string{ prefabPath }.c_str() );
            return false;
        }
        const uint64 oldSourceHash = pOldPrefab != nullptr ? pOldPrefab->getSourceHash() : 0;
        // 다시 실행이 쓸 글이다. 방금 쓴 파일을 못 읽으면 파일 단계를 기록하지 않는다 — 빈 글로 기록하면 다시 실행이 프리팹 파일을 비운다.
        string     newFileText;
        const bool bCanRedo = FileUtil::readTextFile( *filePath, newFileText ).has_value() && newFileText.empty() == false;

        SW_LOG_INFO_ID( "Prefab.Saved", "Saved prefab changes to %#", string{ prefabPath }.c_str() );
        if ( pPrefabCache == nullptr || pWorkspace == nullptr )
            return true;
        // 캐시된 옛 내용으로 스폰하지 않게 다음 로드가 파일을 다시 읽도록 한다.
        PrefabCache& prefabCache = *pPrefabCache;
        (void)prefabCache.reload( assetID ); // 방금 쓴 파일이다 — 못 읽으면 캐시가 오류를 남기고 이전 판을 지킨다

        // 같은 프리팹의 다른 인스턴스에 퍼뜨린다(덮어쓴 값은 남긴다). 파일 쓰기와 인스턴스 갱신을 되돌리기 하나로 묶는다.
        // 인스턴스는 두 종류다. 씬에 놓은 인스턴스(에디터 작업 공간이 경로를 기록)와 다른 프리팹 인스턴스가 스폰한 중첩 부품이다.
        // (`PrefabInstanceRegistrySubsystem`). 부품은 씬에 저장되지 않고 바깥 프리팹이 다시 스폰하므로 지금 보이는 부품만 고치면 된다(언리얼 차일드 액터).
        EditorWorkspaceSubsystem& workspace = *pWorkspace;
        GameObjectManager*        pManager  = pObject->getMutableManager();
        // 적용한 인스턴스는 이제 쓴 판과 같은 내용이다. 쓴 글을 다시 읽지 못했으면 옛 판으로 남아 다음 적용이 거절하고 묻는다.
        const bool   bInstanceOfPrefab = PathUtil::isSameAssetID( workspace.findPrefabPath( pObject ), prefabPath );
        const uint64 appliedSourceHash = EditorWorkspaceSubsystem::findPrefabSourceHash( *pObject );
        const uint64 newSourceHash     = bCanRedo ? ContentHash::computeBytesHash( { reinterpret_cast<const uint8*>( newFileText.data() ), newFileText.size() } ) : 0;
        const bool   bAdvanceApplied   = bInstanceOfPrefab && bCanRedo;
        if ( bAdvanceApplied )
            EditorWorkspaceSubsystem::setPrefabSourceHash( *pObject, newSourceHash );
        vector<GameObject*> listInstance;
        if ( pManager != nullptr && oldBaseState.empty() == false )
        {
            pManager->forEachGameObject( DevSceneIterationAccess::getKey(), [&]( GameObject* pOther )
            {
                const bool bNotOtherLiveObject = pOther == nullptr || pOther == pObject || pOther->isPendingDestroy();
                if ( bNotOtherLiveObject )
                    return;
                const string_view otherPrefab = workspace.findPrefabPath( pOther );
                if ( otherPrefab.empty() == false && PathUtil::isSameAssetID( otherPrefab, prefabPath ) ) // 프리팹 경로는 에셋 id 다
                    listInstance.push_back( pOther );
            } );
        }
        uint32 updatedCount = 0;
        {
            const EditorTransaction group( "Apply Prefab Overrides" );
            if ( bHadFile && bCanRedo )
            {
                const UndoAssetRef savedPrefab = UndoAssetRef::capture( prefabPath );
                transaction.pushAssetText<&EditorInspectorCommandsInternal::writePrefabFile>( savedPrefab, oldFileText, newFileText, "Write Prefab" );
                // 적용은 인스턴스의 상태를 바꾸지 않아 오브젝트 단계가 없다. 파일과 함께 인스턴스의 판도 되돌린다. 파일 쓰기가 거절되면 판이 디스크와 달라 다음 적용이 묻는다.
                const SceneSubsystem* const pSceneManager = editor::EditorSubsystem::findSubsystem<SceneSubsystem>();
                const optional<SceneKey>    sceneKey      = bInstanceOfPrefab && pSceneManager != nullptr ? pSceneManager->findSceneKeyOf( pManager ) : nullopt;
                if ( sceneKey.has_value() )
                {
                    transaction.pushSceneStep( SW_UNDO_STEP( EditorInspectorCommandsInternal::restorePrefabSourceHash, *sceneKey, pObject->getObjectID(), appliedSourceHash ),
                                               SW_UNDO_STEP( EditorInspectorCommandsInternal::restorePrefabSourceHash, *sceneKey, pObject->getObjectID(), newSourceHash ), "Write Prefab" );
                }
            }
            for ( GameObject* pInstance : listInstance )
            {
                if ( transaction.modify( pInstance, "Update Prefab Instance", [&]
                {
                    // 고치기 전 판에서 나온 인스턴스만 새 판이 된다. 더 옛 판의 인스턴스는 그 사이 바뀐 칸이 덮어쓴 값으로 남으므로, 새 판으로 적으면 그 적용이 바깥 변경을 말없이 되돌린다.
                    const bool bFromOldVersion = oldSourceHash != 0 && EditorWorkspaceSubsystem::findPrefabSourceHash( *pInstance ) == oldSourceHash;
                    if ( EditorInspectorCommandsInternal::updateInstance( prefabCache, pInstance, oldBaseState, prefabPath ) == false )
                        return false;
                    if ( bFromOldVersion && bCanRedo )
                        EditorWorkspaceSubsystem::setPrefabSourceHash( *pInstance, newSourceHash );
                    return true;
                } ) == false )
                {
                    SW_LOG_WARNING_ID( "EditorInspectorCommands.PrefabInstanceCouldNot2", "Prefab instance '%#' could not take the new prefab state", pInstance->getName().c_str() );
                    continue;
                }
                ++updatedCount;
            }
        }
        if ( updatedCount > 0 )
            SW_LOG_INFO_ID( "Prefab.InstancesUpdated", "Updated %# other instance(s) of %#", updatedCount, string{ prefabPath }.c_str() );
        return true;
    }

    bool EditorInspectorCommands::revertToPrefab( GameObject* pObject, string_view prefabPath )
    {
        EditorTransaction transaction;
        if ( EditorPlaySessionSubsystem::validateSceneEdit( "Revert to prefab" ) == false )
            return false;
        if ( pObject == nullptr || prefabPath.empty() )
            return false;

        AssetManager* pAssetManager = editor::EditorSubsystem::findSubsystem<AssetManager>();
        if ( pAssetManager == nullptr )
        {
            SW_LOG_ERROR_ID( "EditorInspectorCommands.RevertPrefabRefusedNo", "Revert to prefab refused: no AssetManager (prefab cache) for '%#'", string{ prefabPath }.c_str() );
            return false;
        }

        return transaction.modify( pObject, "Revert to Prefab", [pAssetManager, pObject, prefabPath]
        { return EditorInspectorCommandsInternal::revertInstance( pAssetManager->getAssetCache<PrefabCache>(), pObject, prefabPath ); } );
    }

    bool EditorInspectorCommands::unlinkPrefab( GameObject* pObject )
    {
        if ( EditorPlaySessionSubsystem::validateSceneEdit( "Unlink prefab" ) == false )
            return false;
        if ( pObject == nullptr )
            return false;

        EditorWorkspaceSubsystem& workspace = editor::EditorSubsystem::getSubsystem<EditorWorkspaceSubsystem>(); // 필수 - 에디터 명령이다
        // 부품은 바깥 프리팹 인스턴스가 다시 스폰한다. 부품만 연결을 끊으면 다음 로드에 같은 부품이 하나 더 생긴다. 유니티도 중첩 자식만 따로 풀지 못한다.
        // 그래서 맨 바깥에 놓인 인스턴스를 한 단계 푼다(유니티 Unpack Prefab). 그 바로 아래 부품은 씬이 자기 프리팹의 인스턴스로 기록한다.
        GameObject* pTarget = pObject;
        while ( workspace.isNestedPrefabPart( pTarget ) )
        {
            pTarget = findOuterInstance( pTarget );
        }
        if ( pTarget == nullptr || workspace.getPlacedPrefabPath( *pTarget ).empty() )
        {
            SW_LOG_WARNING_ID( "EditorInspectorCommands.NoPlacedPrefabInstance", "'%#' has no placed prefab instance to unlink", pObject->getName().c_str() );
            return false;
        }
        if ( pTarget != pObject )
            SW_LOG_INFO_ID( "EditorInspectorCommands.NestedPrefabPartOutermost", "'%#' is a nested prefab part - its outermost instance '%#' is unpacked one level", pObject->getName().c_str(), pTarget->getName().c_str() );
        workspace.setPlacedPrefabPath( *pTarget, "", 0 );
        workspace.markSceneUnsaved();
        return true;
    }

    GameObject* EditorInspectorCommands::findOuterInstance( const GameObject* pPart )
    {
        GameObjectManager* pManager = pPart != nullptr ? pPart->getMutableManager() : nullptr;
        if ( pManager == nullptr )
            return nullptr;
        const PrefabInstanceRegistrySubsystem& registry = pManager->getSubsystem<PrefabInstanceRegistrySubsystem>();
        if ( registry.isAttachedNestedPart( pPart ) == false )
            return nullptr;
        return pManager->findGameObjectByID( registry.findNestedPart( pPart->getObjectID() )->_ownerObjectID ); // 붙은 부품이면 기록이 있다
    }

    bool EditorInspectorCommands::applyToOuterPrefab( GameObject* pPart )
    {
        GameObject* pOuter = findOuterInstance( pPart );
        if ( pOuter == nullptr )
        {
            SW_LOG_WARNING_ID( "EditorInspectorCommands.ApplyOuterPrefabRefused", "Apply to outer prefab refused: '%#' has no attached outer instance", pPart != nullptr ? pPart->getName().c_str() : "(null)" );
            return false;
        }
        const string outerPath{ editor::EditorSubsystem::getSubsystem<EditorWorkspaceSubsystem>().findPrefabPath( pOuter ) };
        if ( outerPath.empty() )
        {
            SW_LOG_WARNING_ID( "EditorInspectorCommands.OuterInstanceNoPrefab", "The outer instance '%#' of '%#' has no prefab - nothing to apply to", pOuter->getName().c_str(), pPart->getName().c_str() );
            return false;
        }
        return applyToPrefab( pOuter, AssetID{ outerPath } );
    }

    EditorInspectorCommands::AttachResult EditorInspectorCommands::attachChildPrefabInstances( GameObject* pRoot )
    {
        // 참조 검사에 필요한 것을 얻지 못하면 검사를 건너뛰고 옮기지 않는다 — 거절 사유와 오류 로그로 멈춘다.
        GameObjectManager* pManager = pRoot != nullptr ? pRoot->getMutableManager() : nullptr;
        const Scene*       pScene   = pManager != nullptr ? editor::EditorSceneUtil::findSceneOf( pManager ) : nullptr;
        if ( pManager == nullptr || pScene == nullptr )
        {
            AttachResult rejected;
            rejected._rejectReason = "cannot check scene object references: the object or its scene is missing";
            SW_LOG_WARNING_ID( "EditorInspectorCommands.PrefabCreationRefused", "Prefab creation refused: %#", rejected._rejectReason.c_str() );
            return rejected;
        }
        EditorWorkspaceSubsystem&        workspace    = editor::EditorSubsystem::getSubsystem<EditorWorkspaceSubsystem>(); // 필수 서비스 - 없으면 버그라 멈춘다(대상 확인 뒤에 조회: 대상 없는 호출은 위에서 거절)
        SceneSubsystem&                  sceneManager = editor::EditorSubsystem::getSubsystem<SceneSubsystem>();
        PrefabInstanceRegistrySubsystem& registry     = pManager->getSubsystem<PrefabInstanceRegistrySubsystem>();

        // 부모를 먼저 기록한다. 프리팹 쓰기는 기록 순서(스폰 순서)로 돌며 부모 노드가 자식 노드보다 앞에 있다고 가정한다.
        // 먼저 옮길 오브젝트를 모두 모으고(아직 아무것도 바꾸지 않는다), 씬 파일을 넘는 참조가 가리키는 것이 있으면 거절한다.
        vector<GameObject*> listAttach;
        vector<GameObject*> listPending{ pRoot };
        vector<GameObject*> listChild;
        while ( listPending.empty() == false )
        {
            GameObject* pParent = listPending.back();
            listPending.pop_back();
            pParent->getChildren( listChild );
            for ( GameObject* pChild : listChild )
            {
                if ( pChild == nullptr || pChild->isPendingDestroy() )
                    continue;
                if ( workspace.getPlacedPrefabPath( *pChild ).empty() )
                    continue; // 프리팹 인스턴스가 아니므로 프리팹 본문에 들어가지 않는다
                listAttach.push_back( pChild );
                listPending.push_back( pChild );
            }
        }

        AttachResult result;
        for ( const GameObject* pChild : listAttach )
        {
            string holder;
            if ( EditorInspectorCommandsInternal::tryGetReferenceTo( sceneManager, editor::EditorSubsystem::getSubsystem<TypeRegistry>(), *pScene, pChild->getObjectID(), holder ) == false )
                continue;
            StringBuilder<constant::buffer::kMax512> reasonBuilder;
            reasonBuilder.appendFormat( "'%#' is referenced by %# - a scene object reference cannot follow an object the prefab respawns; clear the reference first", pChild->getName().c_str(), holder );
            result._rejectReason = reasonBuilder.toString();
            SW_LOG_WARNING_ID( "EditorInspectorCommands.PrefabCreationRefused2", "Prefab creation from '%#' refused: %#", pRoot->getName().c_str(), result._rejectReason.c_str() );
            return result;
        }

        for ( GameObject* pChild : listAttach )
        {
            const string childPrefab{ workspace.getPlacedPrefabPath( *pChild ) };
            registry.registerNestedPart( pChild->getObjectID(), pRoot->getObjectID(), childPrefab, {}, EditorWorkspaceSubsystem::findPrefabSourceHash( *pChild ) ); // 노드는 프리팹을 쓸 때 생기므로 키는 다음 로드에서 얻는다
            workspace.setPlacedPrefabPath( *pChild, "", 0 );
        }
        result._attachedCount = static_cast<uint32>( listAttach.size() );
        if ( result._attachedCount > 0 )
            SW_LOG_INFO_ID( "Prefab.NestedAttached", "'%#' took %# child prefab instance(s) as nested prefabs", pRoot->getName().c_str(), result._attachedCount );
        return result;
    }
} // namespace sw::editor
