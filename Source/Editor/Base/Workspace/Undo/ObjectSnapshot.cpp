#include "pch.h"

#include "Editor/Base/Workspace/Undo/ObjectSnapshot.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Base/Workspace/Scene/EditorObjectRemoval.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabInstanceRegistrySubsystem.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw
{
    /** @brief 스냅샷을 되돌리기 단계 인자로 씁니다(상태 XML + 런타임 id 들). */
    template <>
    void editor::UndoStep::writeUndoArgument( Archive& archive, const ObjectSnapshot& snapshot )
    {
        archive.writeString( snapshot._xml );
        archive << snapshot._identity._objectID << snapshot._prefabSourceHash;
        archive.writeString( snapshot._prefabOverrideXML );
        archive << static_cast<uint32>( snapshot._identity._listComponent.size() );
        for ( const ObjectIdentity::ComponentEntry& entry : snapshot._identity._listComponent )
        {
            archive.writeString( entry._typeFullyQualifiedName.c_str() );
            archive << entry._componentID;
            archive.writeString( entry._stableKey );
        }
    }

    template <>
    bool editor::UndoStep::readUndoArgument( Archive& archive, ObjectSnapshot& outSnapshot )
    {
        uint32 componentCount{ 0 };
        string loadedXML = archive.readString();
        if ( archive.isError() )
            return false;
        outSnapshot._xml = std::move( loadedXML );
        archive >> outSnapshot._identity._objectID >> outSnapshot._prefabSourceHash;
        outSnapshot._prefabOverrideXML = archive.readString();
        // 항목 하나는 적어도 이름 길이 · id · 키 길이다.
        componentCount = archive.readCount( sizeof( uint32 ) + sizeof( uint64 ) + sizeof( uint32 ) );
        if ( archive.isError() )
            return false;
        outSnapshot._identity._listComponent.resize( componentCount );
        for ( ObjectIdentity::ComponentEntry& entry : outSnapshot._identity._listComponent )
        {
            string typeFullyQualifiedName;
            typeFullyQualifiedName = archive.readString();
            if ( archive.isError() )
                return false;
            entry._typeFullyQualifiedName = hashed_string( typeFullyQualifiedName.c_str() );
            archive >> entry._componentID;
            string loadedStableKey = archive.readString();
            if ( archive.isError() )
                return false;
            entry._stableKey = std::move( loadedStableKey );
        }
        return archive.isOk();
    }

    /** @brief 중첩 프리팹 부품 표시를 되돌리기 단계 인자로 씁니다. 프리팹 경로는 적지 않는다(정체성으로 따로 든다, `editor::UndoAssetRef`). */
    template <>
    void editor::UndoStep::writeUndoArgument( Archive& archive, const PrefabNestedPart& part )
    {
        archive << part._ownerObjectID << part._registrationOrder << part._sourceHash;
        archive.writeString( part._partKey );
    }

    template <>
    bool editor::UndoStep::readUndoArgument( Archive& archive, PrefabNestedPart& outPart )
    {
        archive >> outPart._ownerObjectID >> outPart._registrationOrder >> outPart._sourceHash;
        string loadedPartKey = archive.readString();
        if ( archive.isError() )
            return false;
        outPart._partKey = std::move( loadedPartKey );
        return true;
    }

    namespace
    {
        struct ObjectSnapshotInternal
        {
            /** @brief @p object 가 사는 씬의 열쇠입니다. 활성 씬 · 미리보기 씬이 아니면 없음이고 경고를 남긴다(부르는 쪽은 빈 명령을 돌려준다 — 되돌리기가 다른 씬에서 같은 id 를 찾지 않게). */
            static optional<SceneKey> computeSceneKey( const SceneSubsystem& sceneManager, const GameObject& object )
            {
                const optional<SceneKey> sceneKey = sceneManager.findSceneKeyOf( object.getMutableManager() );
                if ( sceneKey.has_value() == false )
                    SW_LOG_WARNING_ID( "ObjectSnapshot.NoSceneKey", "'%#' is not in the active or a preview scene - the edit is not recorded for undo", object.getName().c_str() );
                return sceneKey;
            }

            /** @brief 스냅샷을 오브젝트에 다시 읽습니다. 부모는 스냅샷의 런타임 id 로 찾습니다(같은 실행의 스냅샷이다). 읽지 못하면 알리고 false 이며 오브젝트는 그대로입니다. */
            static bool loadSnapshot( GameObject* pTarget, const ObjectSnapshot& snapshot )
            {
                ObjectLoadContext context{ SerializePurpose::Authoring };
                context._pIdentity = &snapshot._identity;
                // 편집 중 상태라 복원 길이다(막 더해 필수 칸이 빈 컴포넌트도 되돌린다). 실패하면 로드가 읽기 전 상태로 되돌리고, 되돌리기 하나가 빠졌다고 알린다.
                if ( ObjectStateSerializer::restore( pTarget, snapshot._xml, SerializeFormat::XML, context ) )
                    return true;
                SW_LOG_WARNING_ID( "ObjectSnapshot.UndoRedoCouldNot", "Undo/redo could not restore '%#' - it is left as it was", pTarget->getName().c_str() );
                return false;
            }

            /** @brief 이 단계를 실행하는 스택에 알립니다. */
            static void notify( editor::UndoStepContext& context, uint64 objectID, ObjectEditType type )
            {
                context._stack.notifyObjectEdit( CommandStack::ObjectEditEvent{ objectID, type } );
            }

            /**
             * @brief 기록한 씬에서 @p objectID 를 찾아 @p snapshot 을 다시 읽습니다. 없으면 아무것도 하지 않습니다(데이터 단계, 언리얼 트랜잭션과 같다).
             * @details 대상은 id 로만 찾는다(`editor::EditorSceneUtil::findObjectInScene`). 지운 것을 되살리는 단계는 원래 id 로 만들므로 id 가 이어진다.
             * @param bPrefabVersionChanged 이 편집이 인스턴스를 프리팹의 다른 판에 맞췄다(프리팹으로 되돌리기 · 적용 뒤 퍼뜨리기). 그때만 판도 돌려놓는다 — 보통 편집의 되돌리기가
             *                              그 뒤에 적용하며 오른 판을 옛 값으로 내리면 다음 적용이 까닭 없이 거절된다.
             */
            static void restore( editor::UndoStepContext& context, SceneKey sceneKey, uint64 objectID, const ObjectSnapshot& snapshot, bool bPrefabVersionChanged )
            {
                GameObject* pTarget = editor::EditorSceneUtil::findObjectInScene( editor::EditorSceneUtil::findSceneByKey( sceneKey ), objectID );
                if ( pTarget == nullptr )
                    return;
                if ( loadSnapshot( pTarget, snapshot ) && bPrefabVersionChanged )
                    editor::EditorWorkspaceSubsystem::setPrefabSourceHash( *pTarget, snapshot._prefabSourceHash );
                notify( context, pTarget->getObjectID(), ObjectEditType::Modified );
            }

            /** @brief 기록한 씬에서 @p objectID 의 형제 순서 키를 @p key 로 정합니다. 없으면 아무것도 하지 않습니다(데이터 단계). */
            static void applySiblingOrder( editor::UndoStepContext& context, SceneKey sceneKey, uint64 objectID, uint32 key )
            {
                GameObject* pTarget = editor::EditorSceneUtil::findObjectInScene( editor::EditorSceneUtil::findSceneByKey( sceneKey ), objectID );
                if ( pTarget == nullptr )
                    return;
                pTarget->setSiblingOrder( key );
                notify( context, pTarget->getObjectID(), ObjectEditType::Modified );
            }

            /** @brief 기록한 씬에서 @p objectID 를 없앱니다(자식까지). 알림은 없애기 전 — 받는 쪽이 아직 오브젝트를 찾을 수 있다(데이터 단계). */
            static void destroy( editor::UndoStepContext& context, SceneKey sceneKey, uint64 objectID )
            {
                const Scene* pScene  = editor::EditorSceneUtil::findSceneByKey( sceneKey );
                GameObject*  pTarget = editor::EditorSceneUtil::findObjectInScene( pScene, objectID );
                if ( pTarget == nullptr )
                    return;
                notify( context, pTarget->getObjectID(), ObjectEditType::Destroyed );
                editor::EditorObjectRemoval::remove( *pScene->getObjectManager(), pTarget );
            }

            /** @brief 스냅샷으로 오브젝트를 원래 id 로 복원합니다. 그래야 그 오브젝트 · 컴포넌트를 가리키던 핸들이 이어진다(데이터 단계). */
            static void recreate( editor::UndoStepContext& context, SceneKey sceneKey, const string& name, const ObjectSnapshot& snapshot, const editor::UndoAssetRef& prefab, bool bNestedPart,
                                  PrefabNestedPart nestedPart, const editor::UndoAssetRef& nestedPrefab )
            {
                Scene*             pScene   = editor::EditorSceneUtil::findSceneByKey( sceneKey );
                GameObjectManager* pManager = Scene::findObjectManager( pScene );
                if ( pManager == nullptr )
                    return;
                const uint64 objectID = snapshot._identity._objectID;
                // 같은 프레임에 지운 오브젝트는 지연 파괴가 끝날 때까지 그 id 로 등록돼 있다 — 그대로 만들면 스토어가 새 id 를 주어 자식 · 핸들이 원래 부모를 못 찾았다
                // (부모 · 자식을 지운 뒤 되돌리면 자식이 루트로 돌아왔다). 되돌리기는 프레임 사이에 돌므로 지연 파괴를 먼저 끝낸다.
                editor::EditorObjectDestruction::finishPendingDestruction( *pManager );
                GameObject* pCreated = pManager->createGameObjectWithID( hashed_string( name.c_str() ), objectID );
                if ( pCreated == nullptr )
                {
                    SW_LOG_WARNING_ID( "ObjectSnapshot.UndoRedoCouldNot2", "Undo/redo could not recreate '%#' with its id %#", name.c_str(), objectID );
                    return;
                }
                (void)loadSnapshot( pCreated, snapshot ); // 못 읽으면 알렸다 — 빈 오브젝트라도 id 가 이어진다
                // 프리팹은 정체성으로 들었다가 지금 경로로 푼다. 기록 뒤에 옮긴 프리팹도 연결이 이어지고, 지운 프리팹이면 연결 없이 되살린다(풀기가 경고).
                const optional<string> prefabPath = prefab.resolve();
                if ( prefabPath.has_value() )
                    pScene->setGameObjectPrefab( pCreated->getObjectID(), Scene::PlacedPrefab{ *prefabPath, snapshot._prefabSourceHash, snapshot._prefabOverrideXML } );
                // 중첩 프리팹 부품이었으면 표시도 같은 id 로 복원한다 — 레지스트리는 놓인 오브젝트의 표시를 거두므로 명령이 값으로 들고 있다.
                const optional<string> nestedPrefabPath = bNestedPart ? nestedPrefab.resolve() : nullopt;
                if ( nestedPrefabPath.has_value() )
                {
                    nestedPart._prefabPath = *nestedPrefabPath;
                    pManager->getSubsystem<PrefabInstanceRegistrySubsystem>().restoreNestedPart( pCreated->getObjectID(), nestedPart );
                }
                notify( context, pCreated->getObjectID(), ObjectEditType::Recreated );
            }
        };
    } // namespace

    expected<ObjectSnapshot> ObjectSnapshot::captureSnapshot( const GameObject* pObject )
    {
        if ( pObject == nullptr )
            return unexpected( Error{ Error::Type::InvalidArgument, "no object to snapshot" } );
        const expected<string> state = ObjectStateSerializer::save( pObject, SerializeFormat::XML, ObjectSaveParams{ SerializePurpose::Authoring } );
        if ( state.has_value() == false )
        {
            // 되돌리기가 이 스냅샷으로 복원하면 읽기가 거절한다(빈 상태) — 왜 되돌릴 수 없는지 여기서 남긴다.
            SW_LOG_ERROR_ID( "ObjectSnapshot.StateNotSaved", "Undo snapshot of '%#' could not be saved: %#", pObject->getName().c_str(), state.error() );
            return unexpected( state.error() );
        }
        expected<ObjectSnapshot> snapshot{ std::in_place };
        snapshot->_xml                           = *state;
        snapshot->_identity                      = ObjectStateSerializer::captureIdentity( pObject );
        snapshot->_prefabSourceHash              = editor::EditorWorkspaceSubsystem::findPrefabSourceHash( *pObject );
        const Scene*                     pScene  = editor::EditorSceneUtil::findSceneOf( pObject->getMutableManager() );
        const Scene::PlacedPrefab* const pPlaced = pScene != nullptr ? pScene->findGameObjectPrefab( pObject->getObjectID() ) : nullptr;
        if ( pPlaced != nullptr )
            snapshot->_prefabOverrideXML = pPlaced->_loadedOverrideXML;
        return snapshot;
    }

    CommandStack::Command ObjectSnapshot::makeModify( SceneSubsystem& sceneManager, const GameObject& object, const ObjectSnapshot& before, const ObjectSnapshot& after,
                                                      string_view label )
    {
        const optional<SceneKey> sceneKey = ObjectSnapshotInternal::computeSceneKey( sceneManager, object );
        const uint64             objectID = object.getObjectID();
        CommandStack::Command    cmd{};
        if ( sceneKey.has_value() == false )
            return cmd;
        const bool bPrefabVersionChanged = before._prefabSourceHash != after._prefabSourceHash;
        cmd._label                       = string{ label };
        cmd._undo                        = SW_UNDO_STEP( ObjectSnapshotInternal::restore, *sceneKey, objectID, before, bPrefabVersionChanged );
        cmd._redo                        = SW_UNDO_STEP( ObjectSnapshotInternal::restore, *sceneKey, objectID, after, bPrefabVersionChanged );
        return cmd;
    }

    CommandStack::Command ObjectSnapshot::makeSiblingOrder( SceneSubsystem& sceneManager, const GameObject& object, uint32 beforeKey, uint32 afterKey, string_view label )
    {
        const optional<SceneKey> sceneKey = ObjectSnapshotInternal::computeSceneKey( sceneManager, object );
        const uint64             objectID = object.getObjectID();
        CommandStack::Command    cmd{};
        if ( sceneKey.has_value() == false )
            return cmd;
        cmd._label = string{ label };
        cmd._undo  = SW_UNDO_STEP( ObjectSnapshotInternal::applySiblingOrder, *sceneKey, objectID, beforeKey );
        cmd._redo  = SW_UNDO_STEP( ObjectSnapshotInternal::applySiblingOrder, *sceneKey, objectID, afterKey );
        return cmd;
    }

    CommandStack::Command ObjectSnapshot::makeLifetime( SceneSubsystem& sceneManager, const GameObject* pObject, ObjectLifetimeEdit edit, string_view label )
    {
        CommandStack::Command cmd{};
        if ( pObject == nullptr )
            return cmd;

        const optional<SceneKey> foundSceneKey = ObjectSnapshotInternal::computeSceneKey( sceneManager, *pObject );
        if ( foundSceneKey.has_value() == false )
            return cmd;
        const SceneKey sceneKey = *foundSceneKey;
        const uint64   objectID = pObject->getObjectID();
        const string   name{ pObject->getName().c_str() };
        // 상태를 못 찍었으면 단계를 만들지 않는다(빈 글로 되살리는 단계는 읽기가 거절한다). 기록하는 쪽이 미저장으로 표시한다.
        const expected<ObjectSnapshot> captured = captureSnapshot( pObject );
        if ( captured.has_value() == false )
            return cmd;
        const ObjectSnapshot&      snapshot = *captured;
        const Scene*               pScene   = editor::EditorSceneUtil::findSceneByKey( sceneKey );
        const editor::UndoAssetRef prefab   = editor::UndoAssetRef::capture( ( pScene != nullptr ) ? pScene->getGameObjectPrefabPath( objectID ) : string_view{} );
        // 중첩 프리팹 부품 표시는 값으로 든다 — 레지스트리는 놓인 오브젝트의 표시를 거둔다.
        const PrefabNestedPart*    pFoundPart   = ( pObject->getMutableManager() != nullptr ) ? pObject->getMutableManager()->getSubsystem<PrefabInstanceRegistrySubsystem>().findNestedPart( objectID ) : nullptr;
        const bool                 bNestedPart  = pFoundPart != nullptr;
        const PrefabNestedPart     nestedPart   = bNestedPart ? *pFoundPart : PrefabNestedPart{};
        const editor::UndoAssetRef nestedPrefab = editor::UndoAssetRef::capture( nestedPart._prefabPath );

        const editor::UndoStep destroyStep  = SW_UNDO_STEP( ObjectSnapshotInternal::destroy, sceneKey, objectID );
        const editor::UndoStep recreateStep = SW_UNDO_STEP( ObjectSnapshotInternal::recreate, sceneKey, name, snapshot, prefab, bNestedPart, nestedPart, nestedPrefab );

        // 생성과 삭제는 같은 두 절차를 반대 순서로 잇는 것이다.
        const bool bUndoRecreatesTheObject = ( edit == ObjectLifetimeEdit::Destroyed );
        cmd._label                         = string{ label };
        cmd._undo                          = bUndoRecreatesTheObject ? recreateStep : destroyStep;
        cmd._redo                          = bUndoRecreatesTheObject ? destroyStep : recreateStep;
        return cmd;
    }
} // namespace sw
