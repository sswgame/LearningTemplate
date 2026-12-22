#include "pch.h"

#include "Engine/Navigation/Component/NavMeshModifierComponent.h"

#include "Engine/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"

namespace sw
{
    void NavMeshModifierComponent::onPropertyChanged( hashed_string propertyName )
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
        vector<GameObject*>       listPending{ getOwner() };
        vector<GameObject*>       listChild;
        while ( listPending.empty() == false )
        {
            const GameObject* pObject = listPending.back();
            listPending.pop_back();
            AABB box{};
            if ( pObject->getWorldBox( box ) )
                navigation.invalidateArea( box, true );
            pObject->getChildren( listChild );
            listPending.insert( listPending.end(), listChild.begin(), listChild.end() );
        }
    }
} // namespace sw
