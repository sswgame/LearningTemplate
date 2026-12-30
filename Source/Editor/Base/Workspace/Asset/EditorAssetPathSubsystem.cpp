#include "pch.h"

#include "Editor/Base/Workspace/Asset/EditorAssetPathSubsystem.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/span.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/World/Interface/DevSceneIterationAccess.h"

#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Scene/EditorSceneSessionSubsystem.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/ComponentAssetPathUtil.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/Prefab/PrefabInstanceRegistrySubsystem.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    span<const utf8* const> EditorAssetPathSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { EditorSelectionSubsystem::kSubsystemName, EditorSceneSessionSubsystem::kSubsystemName };
        return kArrDependency;
    }

    EditorAssetPathSubsystem::EditorAssetPathSubsystem( EditorSelectionSubsystem& selection, EditorSceneSessionSubsystem& sceneSession )
        : _selection{ selection }
        , _sceneSession{ sceneSession }
        , _focusedAssetPath{}
        , _assetsMoved{}
    {
    }

    void EditorAssetPathSubsystem::setFocusedAssetPath( const utf8* pPath )
    {
        _focusedAssetPath = ( pPath != nullptr ) ? pPath : "";
        if ( StringUtil::isNullOrEmpty( pPath ) == false )
            _selection.selectAsset( pPath, SelectionMode::Replace );
    }

    void EditorAssetPathSubsystem::notifyAssetsMoved( const EditorAssetMoveEvent& event )
    {
        // 옛 id → 새 id 를 한 번 색인하고 받는 쪽마다 찾기만 한다(옮긴 수 × 받는 쪽 칸 수로 훑지 않는다 — 언리얼 리다이렉터 고치기도 옛 경로 → 새 경로 맵이다).
        unordered_map<string, string> mapOldToNew;
        mapOldToNew.reserve( event._listMove.size() );
        for ( const EditorAssetMoveEvent::IDMove& move : event._listMove )
        {
            mapOldToNew.insert_or_assign( move._oldID, move._newID );
        }

        const auto itFocused = mapOldToNew.find( _focusedAssetPath );
        if ( itFocused != mapOldToNew.end() )
            _focusedAssetPath = itFocused->second;
        Scene* const pScene = editor::EditorSceneUtil::getActiveScene();
        if ( pScene != nullptr )
        {
            const auto itScene = mapOldToNew.find( pScene->getSourcePath() );
            if ( itScene != mapOldToNew.end() )
                pScene->setSourcePath( itScene->second ); // 다음 저장(Ctrl+S)이 새 자리에 쓴다 — 옛 자리에 파일을 다시 만들지 않는다
            // 씬이 든 참조(컴포넌트 칸 · 씬 오브젝트 프리팹 · 중첩 부품)를 새 id 로 바꿔 끼운다 — 다시 읽지 않아 되돌리기 · 선택이 그대로이고, 디스크 글은 이미 고쳤으니 dirty 로 만들지 않는다.
            (void)remapSceneAssetPaths( *pScene, mapOldToNew );
            // 옮긴 씬 파일 · 글을 고친 참조 씬의 디스크는 편집기가 바꾼 것이다(미저장 참조 씬은 계획이 거절했다).
            if ( itScene != mapOldToNew.end() || VectorUtil::contains( event._listRewrittenID, pScene->getSourcePath() ) )
                _sceneSession.captureWrittenScene();
        }
        // 미리보기 씬(프리팹 · 캐릭터 창)도 같은 참조를 든다 — 옛 경로로 남으면 그 창의 다음 저장이 정체성을 찾지 못해 없는 경로를 적는다.
        SceneSubsystem* const pSceneManager = editor::EditorSubsystem::findSubsystem<SceneSubsystem>();
        if ( pSceneManager != nullptr )
        {
            for ( const SceneSubsystem::PreviewEntry& preview : pSceneManager->getPreviewScenes() )
            {
                (void)remapSceneAssetPaths( *preview._scene, mapOldToNew );
            }
        }
        _selection.remapAssets( mapOldToNew ); // 고른 에셋 경로도 글이다 — 옛 id 로 남으면 인스펙터 · 명령이 없는 파일을 가리킨다
        for ( EditorSelectionSubsystem* const pPreviewSelection : editor::EditorFocusUtil::getPreviewSelections() )
        {
            pPreviewSelection->remapAssets( mapOldToNew ); // 미리보기 창의 선택도 같은 글이다(창마다 선택이 따로다)
        }
        _assetsMoved.broadcast( event );
    }

    uint32 EditorAssetPathSubsystem::remapComponentAssetPaths( Component& component, const unordered_map<string, string>& mapOldToNew, vector<hashed_string>& outListChanged )
    {
        if ( mapOldToNew.empty() )
            return 0;
        uint32 changedCount{ 0 };
        // 순회는 핫 리로드 · 프리로드와 같은 도우미 하나다 — 상속 칸 · 시퀀스 원소 · 중첩 구조체 안의 경로까지 내려간다.
        ComponentAssetPathUtil::forEachAssetPath( component, SW_DELEGATE_LAMBDA( ComponentAssetPathUtil::Visitor, [&mapOldToNew, &outListChanged, &changedCount]( const ComponentAssetPathUtil::Value& value )
        {
            const string_view path = value.getPath();
            const auto        it   = path.empty() ? mapOldToNew.end() : ContainerUtil::find( mapOldToNew, path );
            if ( it == mapOldToNew.end() || value.assign( it->second ) == false )
                return;
            ++changedCount;
            VectorUtil::addUnique( outListChanged, value._pTopProperty->_name ); // 알림은 맨 위 칸 하나에 한 번
        } ) );
        return changedCount;
    }

    uint32 EditorAssetPathSubsystem::remapSceneAssetPaths( Scene& scene, const unordered_map<string, string>& mapOldToNew )
    {
        GameObjectManager* const pObjects = scene.getObjectManager();
        if ( pObjects == nullptr || mapOldToNew.empty() )
            return 0;
        PrefabInstanceRegistrySubsystem& prefabs      = pObjects->getSubsystem<PrefabInstanceRegistrySubsystem>();
        uint32                           changedCount = scene.remapAssetPaths( mapOldToNew ); // 조립 기록(부모 씬 · 인스턴스 씬 · 씬 오브젝트 프리팹) — 다음 저장이 새 id 를 쓴다
        pObjects->forEachGameObject( DevSceneIterationAccess::getKey(), [&mapOldToNew, &prefabs, &changedCount]( GameObject* pObject )
        {
            const uint64                  objectID = pObject->getObjectID();
            const PrefabNestedPart* const pPart    = prefabs.findNestedPart( objectID );
            const auto                    itPart   = pPart != nullptr ? mapOldToNew.find( pPart->_prefabPath ) : mapOldToNew.end();
            if ( pPart != nullptr && itPart != mapOldToNew.end() )
            {
                PrefabNestedPart part = *pPart;
                part._prefabPath      = itPart->second;
                prefabs.restoreNestedPart( objectID, part ); // 기록 순서를 지킨다(새로 등록하면 부품 순서가 바뀐다)
                ++changedCount;
            }
            for ( Component* pComponent : pObject->getComponents() )
            {
                if ( pComponent == nullptr || pComponent->isPendingDestroy() )
                    continue;
                vector<hashed_string> listChanged;
                changedCount += remapComponentAssetPaths( *pComponent, mapOldToNew, listChanged );
                for ( const hashed_string& propertyName : listChanged )
                {
                    pComponent->onPropertyChanged( PropertyName::fromData( propertyName ) ); // 자원을 새 id 로 다시 잡는다(인스펙터 편집과 같은 알림)
                }
            }
        } );
        return changedCount;
    }

    SW_EDITOR_SUBSYSTEM( EditorAssetPathSubsystem, []( SubsystemCollection& scope )
    {
        EditorSelectionSubsystem&    selection    = EditorSubsystemRegistration::getOrCreate<EditorSelectionSubsystem>( scope );
        EditorSceneSessionSubsystem& sceneSession = EditorSubsystemRegistration::getOrCreate<EditorSceneSessionSubsystem>( scope );
        scope.emplaceSubsystem<EditorAssetPathSubsystem>( selection, sceneSession );
    } );
} // namespace sw::editor
