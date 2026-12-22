#include "pch.h"

#include "Editor/Panels/Inspector/Model/InspectorMultiSelection.h"

#include "Editor/Common/Commands/Scene/EditorMultiEditGroup.h"
#include "Editor/Common/Commands/Scene/EditorSceneCommands.h"
#include "Editor/Common/Workspace/Undo/EditorTransaction.h"

#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    InspectorMultiSelection::ActiveState InspectorMultiSelection::computeActiveState( const vector<GameObject*>& listObject )
    {
        ActiveState state{};
        if ( listObject.empty() )
            return state;
        state._bActive = listObject[0]->isActiveSelf();
        for ( const GameObject* pObject : listObject )
        {
            state._bMixed = state._bMixed || pObject->isActiveSelf() != state._bActive;
        }
        return state;
    }

    void InspectorMultiSelection::applyActive( const vector<GameObject*>& listObject, bool bActive )
    {
        EditorTransaction transaction{ "Set Active (multiple)" }; // 씬을 바꾸는 기록은 거래 구간 안에서만 한다(`EditorTransaction` 의 기록 함수는 인스턴스 멤버다)
        for ( GameObject* pObject : listObject )
        {
            EditorSceneCommands::setActive( transaction, pObject, bActive );
        }
    }

    size_t InspectorMultiSelection::countUnsharedComponents( const GameObject& primary, const vector<EditorMultiEditGroup>& listCommon )
    {
        size_t unsharedCount{ 0 };
        for ( const Component* pComponent : primary.getComponents() )
        {
            if ( pComponent == nullptr || pComponent->getTypeInfo() == nullptr )
                continue;
            bool bShared = false;
            for ( const EditorMultiEditGroup& common : listCommon )
            {
                bShared = bShared || common._pType == pComponent->getTypeInfo();
            }
            unsharedCount += bShared ? 0u : 1u;
        }
        return unsharedCount;
    }

    bool InspectorMultiSelection::hasMixedValues( const PropertyInfo& prop, const vector<Component*>& listComponent )
    {
        const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
        if ( listComponent.size() < 2 || PropertySerializer::canCarryProperty( prop, context ) == false )
            return false;
        for ( size_t index = 1; index < listComponent.size(); ++index )
        {
            if ( PropertySerializer::isPropertyValueEqual( prop, ObjectAddress{ listComponent[0] }, ObjectAddress{ listComponent[index] }, context ) == false )
                return true;
        }
        return false;
    }
} // namespace sw::editor
