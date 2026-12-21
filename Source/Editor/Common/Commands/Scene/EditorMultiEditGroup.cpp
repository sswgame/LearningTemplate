#include "pch.h"

#include "Editor/Common/Commands/Scene/EditorMultiEditGroup.h"

#include "Engine/Object/Component/Component.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Serialization/Serializer/PropertySerializer.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    void EditorMultiEditGroup::collectCommonComponents( const vector<GameObject*>& listObject, vector<EditorMultiEditGroup>& outListCommon )
    {
        outListCommon.clear();
        if ( listObject.empty() || listObject[0] == nullptr )
            return;
        for ( Component* pPrimary : listObject[0]->getComponents() )
        {
            if ( pPrimary == nullptr || pPrimary->getTypeInfo() == nullptr )
                continue;
            const TypeInfo* pType          = pPrimary->getTypeInfo();
            bool            bDuplicateType = false;
            for ( const EditorMultiEditGroup& common : outListCommon )
            {
                if ( common._pType == pType )
                {
                    bDuplicateType = true;
                    break;
                }
            }
            if ( bDuplicateType )
                continue; // 같은 타입이 둘이면 첫 것만 — 짝을 고를 근거가 없다
            EditorMultiEditGroup common{};
            common._pType = pType;
            for ( GameObject* pObject : listObject )
            {
                Component* pMatch = nullptr;
                if ( pObject != nullptr )
                {
                    for ( Component* pComponent : pObject->getComponents() )
                    {
                        if ( pComponent != nullptr && pComponent->getTypeInfo() == pType )
                        {
                            pMatch = pComponent;
                            break; // 같은 타입이 둘이면 첫 것만
                        }
                    }
                }
                if ( pMatch == nullptr )
                    break;
                common._listComponent.push_back( pMatch );
            }
            if ( common._listComponent.size() == listObject.size() )
                outListCommon.push_back( std::move( common ) );
        }
    }

    bool EditorMultiEditGroup::hasMixedValues( const PropertyInfo& prop, const vector<ObjectAddress>& listInstance )
    {
        const SerializeContext& context     = SerializeContext::getDefault( SerializePurpose::Authoring );
        const bool              bComparable = listInstance.size() >= 2 && PropertySerializer::canCarryProperty( prop, context );
        if ( bComparable == false )
            return false;
        for ( size_t index = 1; index < listInstance.size(); ++index )
        {
            if ( PropertySerializer::isPropertyValueEqual( prop, listInstance[0], listInstance[index], context ) == false )
                return true;
        }
        return false;
    }
} // namespace sw::editor
