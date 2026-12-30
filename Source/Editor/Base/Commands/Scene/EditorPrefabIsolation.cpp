#include "pch.h"

#include "Editor/Base/Commands/Scene/EditorPrefabIsolation.h"

#include "Core/File/FileUtil.h"

#include "Dev/Tools/World/Interface/DevSceneIterationAccess.h"

#include "Editor/Base/Workspace/EditorWorkspaceSubsystem.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

namespace sw::editor
{
    namespace
    {
        struct EditorPrefabIsolationInternal
        {
            static bool matchesPrefabPath( const EditorWorkspaceSubsystem& workspace, const GameObject* pObject, string_view prefabPath )
            {
                if ( pObject == nullptr || prefabPath.empty() )
                    return false;
                const string_view mapped = workspace.findPrefabPath( pObject );
                return mapped.empty() == false && PathUtil::isSameAssetID( mapped, prefabPath ); // 프리팹 경로는 에셋 id 다
            }

            /** @brief @p pScopeRoot 아래에서 @p pRoot 의 줄기(자손 · 조상)가 아닌 오브젝트를 숨깁니다. */
            static void hideObjectsOutsideIsolation( GameObjectManager& manager, const GameObject* pScopeRoot, const GameObject* pRoot,
                                                     vector<EditorPrefabIsolation::Frame::HiddenObject>& outListHidden )
            {
                outListHidden.clear();
                if ( pScopeRoot == nullptr )
                    return;

                vector<GameObject*> listObject;
                manager.getAllGameObjects( DevSceneIterationAccess::getKey(), listObject );
                for ( GameObject* pObject : listObject )
                {
                    if ( pObject == nullptr || pObject->isPendingDestroy() )
                        continue;
                    if ( pObject->isDescendantOf( pScopeRoot ) == false )
                        continue; // 문서 루트 밖(미리보기 환경)은 건드리지 않는다
                    if ( pObject->isDescendantOf( pRoot ) || pRoot->isDescendantOf( pObject ) )
                        continue;

                    EditorPrefabIsolation::Frame::HiddenObject entry{};
                    entry._objectID   = pObject->getObjectID();
                    entry._bWasActive = pObject->isActiveSelf() ? SW_TRUE : SW_FALSE;
                    outListHidden.push_back( entry );
                    pObject->setActive( false );
                }
            }

            static void restoreIsolationHidden( GameObjectManager& manager, const vector<EditorPrefabIsolation::Frame::HiddenObject>& listHidden )
            {
                for ( const EditorPrefabIsolation::Frame::HiddenObject& entry : listHidden )
                {
                    GameObject* pObject = manager.findGameObjectByID( entry._objectID );
                    if ( pObject == nullptr )
                        continue;
                    pObject->setActive( entry._bWasActive == SW_TRUE );
                }
            }
        };
    } // namespace

    GameObject* EditorPrefabIsolation::findInstance( GameObjectManager& manager, const EditorWorkspaceSubsystem& workspace, string_view prefabPath, GameObject* pPreferred,
                                                     GameObject* pUnderRoot )
    {
        const bool bPreferredMatches = pPreferred != nullptr && EditorPrefabIsolationInternal::matchesPrefabPath( workspace, pPreferred, prefabPath );
        const bool bPreferredInRoot  = bPreferredMatches && ( pUnderRoot == nullptr || pPreferred->isDescendantOf( pUnderRoot ) );
        if ( bPreferredInRoot )
            return pPreferred;

        GameObject*         pFirst = nullptr;
        vector<GameObject*> listObject;
        manager.getAllGameObjects( DevSceneIterationAccess::getKey(), listObject );
        for ( GameObject* pObject : listObject )
        {
            if ( pObject == nullptr || pObject->isPendingDestroy() )
                continue;
            if ( EditorPrefabIsolationInternal::matchesPrefabPath( workspace, pObject, prefabPath ) == false )
                continue;
            if ( pUnderRoot != nullptr && pObject->isDescendantOf( pUnderRoot ) == false )
                continue;
            if ( pUnderRoot != nullptr )
                return pObject;
            if ( pFirst == nullptr )
                pFirst = pObject;
        }
        return pFirst;
    }

    void EditorPrefabIsolation::push( GameObjectManager& manager, string_view prefabPath, GameObject& root, bool bSpawnedRoot )
    {
        Frame frame{};
        frame._prefabPath               = string{ prefabPath };
        frame._rootObjectID             = root.getObjectID();
        frame._bSpawnedRoot             = bSpawnedRoot ? SW_TRUE : SW_FALSE;
        const GameObject* pDocumentRoot = isActive() ? manager.findGameObjectByID( getDocumentRootObjectID() ) : nullptr;
        EditorPrefabIsolationInternal::hideObjectsOutsideIsolation( manager, pDocumentRoot, &root, frame._listHidden );
        _listFrame.push_back( std::move( frame ) );
    }

    void EditorPrefabIsolation::remapPath( string_view oldPath, string_view newPath )
    {
        for ( Frame& frame : _listFrame )
        {
            if ( string_view{ frame._prefabPath } == oldPath )
                frame._prefabPath = string{ newPath };
        }
    }

    bool EditorPrefabIsolation::pop( GameObjectManager* pManager, Frame& outFrame )
    {
        if ( _listFrame.empty() )
            return false;
        outFrame = std::move( _listFrame.back() );
        _listFrame.pop_back();
        if ( pManager != nullptr )
            EditorPrefabIsolationInternal::restoreIsolationHidden( *pManager, outFrame._listHidden );
        return true;
    }
} // namespace sw::editor
