#include "pch.h"

#include "Engine/World/Navigation/Component/NavMeshModifierComponent.h"

#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

namespace sw
{
    void NavMeshModifierComponent::onPropertyChanged( PropertyName propertyName )
    {
        Component::onPropertyChanged( propertyName );
        invalidateHierarchyArea();
    }

    void NavMeshModifierComponent::setIgnoreFromBuild( bool bIgnore )
    {
        _bIgnoreFromBuild = bIgnore;
        invalidateHierarchyArea();
    }

    void NavMeshModifierComponent::setAreaName( const hashed_string& areaName )
    {
        _areaName = areaName;
        invalidateHierarchyArea();
    }

    void NavMeshModifierComponent::invalidateHierarchyArea()
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        SceneNavigationSubsystem& navigation = pManager->getSubsystem<SceneNavigationSubsystem>();
        // shortcut: 그릴 상자가 없는(콜라이더만 있는) 오브젝트는 알리지 않는다, 그런 기하에 런타임 수정자를 쓰게 되면 콜라이더 상자를 더한다.
        vector<GameObject*> listPending{ &getOwner() };
        vector<GameObject*> listChild;
        while ( listPending.empty() == false )
        {
            const GameObject* pObject = listPending.back();
            listPending.pop_back();
            AABB box{};
            if ( pObject->tryGetWorldBox( box ) )
                navigation.invalidateArea( box, true );
            pObject->getChildren( listChild );
            listPending.insert( listPending.end(), listChild.begin(), listChild.end() );
        }
    }
} // namespace sw
