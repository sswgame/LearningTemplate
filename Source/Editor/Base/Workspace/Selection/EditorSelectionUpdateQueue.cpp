#include "pch.h"

#include "Editor/Base/Workspace/Selection/EditorSelectionUpdateQueue.h"

#include "Core/Container/unordered_map.h"

#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"

namespace sw::editor
{
    void EditorSelectionUpdateQueue::push( const CommandStack::ObjectEditEvent& event )
    {
        if ( event._kind == ObjectEditKind::Destroyed || event._kind == ObjectEditKind::Recreated )
            _pendingList.push_back( event );
    }

    void EditorSelectionUpdateQueue::applyTo( EditorSelectionSubsystem& selection )
    {
        if ( _pendingList.empty() )
            return;
        Scene* const             pScene   = selection.getScene();
        GameObjectManager* const pManager = Scene::findObjectManager( pScene );
        // 한 오브젝트의 알림은 마지막 것만 뜻이 있다(지웠다 되살렸으면 고른다). 오브젝트 수천 개를 되돌려도 선택은 빼기 한 번 · 고르기 한 번으로 바뀐다
        // (알림마다 고르면 제곱 비용 · 알림 수만큼의 선택 변경이고, 되살린 것 가운데 마지막 하나만 남았다).
        unordered_map<uint64, size_t> lastIndexByObject;
        lastIndexByObject.reserve( _pendingList.size() );
        for ( size_t eventIndex = 0; eventIndex < _pendingList.size(); ++eventIndex )
        {
            lastIndexByObject[_pendingList[eventIndex]._objectID] = eventIndex;
        }
        vector<GameObject*> removedList;
        vector<GameObject*> recreatedList;
        bool                bPrune = false;
        for ( size_t eventIndex = 0; eventIndex < _pendingList.size(); ++eventIndex )
        {
            const CommandStack::ObjectEditEvent& event = _pendingList[eventIndex];
            if ( lastIndexByObject[event._objectID] != eventIndex )
                continue;
            GameObject* pTarget = pManager != nullptr ? pManager->findGameObjectByID( event._objectID ) : nullptr;
            if ( event._kind == ObjectEditKind::Destroyed )
            {
                if ( pTarget == nullptr )
                    bPrune = true; // 그 사이 파괴가 끝났다 — 남은 핸들을 걷는다
                else
                    removedList.push_back( pTarget );
            }
            else if ( pTarget != nullptr )
            {
                recreatedList.push_back( pTarget );
            }
        }
        _pendingList.clear();
        if ( bPrune )
            selection.pruneInvalid();
        if ( removedList.empty() == false )
            selection.selectObjects( removedList, SelectionMode::Remove ); // 고르지 않은 것은 빼기가 건너뛴다
        if ( recreatedList.empty() == false )
            selection.selectObjects( recreatedList, SelectionMode::Replace );
    }
} // namespace sw::editor
