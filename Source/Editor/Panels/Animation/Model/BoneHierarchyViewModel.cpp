#include "pch.h"

#include "Editor/Panels/Animation/Model/BoneHierarchyViewModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/EditorWorkspaceSubsystem.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"

namespace sw::editor
{
    void BoneHierarchyViewModel::gather( BoneHierarchyViewState& outState )
    {
        EditorWorkspaceSubsystem& workspace       = editor::getSubsystem<EditorWorkspaceSubsystem>();
        outState._selectedName                    = workspace.getSelectedObjectName();
        const uint64             selectedObjectID = workspace.getSelectedObjectID();
        GameObjectManager* const pManager         = editor::getActiveObjectManager();
        const GameObject* const  pSelected        = pManager != nullptr && selectedObjectID != 0 ? pManager->findGameObjectByID( selectedObjectID ) : nullptr;
        // 줄은 고른 오브젝트와 구조 세대가 같으면 그대로다 — 팝업이 열린 동안 프레임마다 하위 전체를 다시 펴지 않는다.
        const uint64 generation = pManager != nullptr ? pManager->getStructureGeneration() : 0;
        const bool   bUnchanged = outState._content == BoneHierarchyContent::Tree && pSelected != nullptr && _gatheredObjectID == selectedObjectID && _gatheredGeneration == generation;
        if ( bUnchanged )
            return;
        outState._listRow.clear();
        _gatheredObjectID   = 0;
        _gatheredGeneration = 0;
        if ( outState._selectedName.empty() || selectedObjectID == 0 )
        {
            outState._content = BoneHierarchyContent::NothingSelected;
            return;
        }
        if ( pManager == nullptr )
        {
            outState._content = BoneHierarchyContent::NoActiveScene;
            return;
        }
        if ( pSelected == nullptr )
        {
            outState._content = BoneHierarchyContent::ObjectNotFound;
            return;
        }
        collectObjectRows( *pSelected, 0, outState._listRow );
        outState._content   = BoneHierarchyContent::Tree;
        _gatheredObjectID   = selectedObjectID;
        _gatheredGeneration = generation;
    }

    void BoneHierarchyViewModel::setExpanded( uint64 objectID, bool bExpanded )
    {
        if ( bExpanded )
            VectorUtil::removeValue( _listCollapsedObjectID, objectID );
        else if ( VectorUtil::contains( _listCollapsedObjectID, objectID ) == false )
            _listCollapsedObjectID.push_back( objectID );
        _gatheredObjectID = 0; // 줄을 다시 편다
    }

    void BoneHierarchyViewModel::collectObjectRows( const GameObject& object, uint32 depth, vector<BoneHierarchyRow>& outListRow ) const
    {
        const utf8* pObjectName = object.getName().c_str();
        if ( StringUtil::isNullOrEmpty( pObjectName ) )
            pObjectName = "GameObject";

        vector<GameObject*> listChildren;
        object.getChildren( listChildren );
        const SceneComponent* pRootComp = object.getPrimarySceneComponent();

        BoneHierarchyRow row{};
        row._name             = pObjectName;
        row._id               = object.getObjectID();
        row._depth            = depth;
        row._bHasChildren     = ( listChildren.empty() == false || pRootComp != nullptr ) ? SW_TRUE : SW_FALSE;
        row._bExpanded        = VectorUtil::contains( _listCollapsedObjectID, object.getObjectID() ) ? SW_FALSE : SW_TRUE;
        const bool bCollapsed = row._bExpanded == SW_FALSE;
        outListRow.push_back( std::move( row ) );
        if ( bCollapsed )
            return;

        if ( pRootComp != nullptr )
            collectComponentRows( *pRootComp, depth + 1, outListRow );
        for ( const GameObject* pChild : listChildren )
        {
            if ( pChild != nullptr )
                collectObjectRows( *pChild, depth + 1, outListRow );
        }
    }

    void BoneHierarchyViewModel::collectComponentRows( const SceneComponent& component, uint32 depth, vector<BoneHierarchyRow>& outListRow )
    {
        const utf8*       pCompName = "SceneComponent";
        const GameObject* pOwner    = component.getOwner();
        if ( pOwner != nullptr && StringUtil::isNullOrEmpty( pOwner->getName().c_str() ) == false )
            pCompName = pOwner->getName().c_str();

        BoneHierarchyRow row{};
        row._name       = pCompName;
        row._id         = static_cast<uint64>( component.getComponentID() );
        row._depth      = depth;
        row._bComponent = SW_TRUE;
        outListRow.push_back( std::move( row ) );

        // 컴포넌트 계층은 한 단(잎 줄)으로 편다 — 예전 그리기도 NoTreePushOnOpen 이라 들여쓰지 않았다.
        for ( const SceneComponent* pChild : component.getChildren() )
        {
            if ( pChild != nullptr )
                collectComponentRows( *pChild, depth, outListRow );
        }
    }
} // namespace sw::editor
