#include "pch.h"

#include "Editor/Panels/Level/Inspector/Model/InspectorMultiSelection.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Editor/Base/Commands/Scene/EditorMultiEditGroup.h"
#include "Editor/Base/Commands/Scene/EditorSceneCommands.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridObjectEdit.h"

#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    void InspectorMultiSelection::applyActive( const vector<GameObject*>& listObject, bool bActive )
    {
        EditorTransaction transaction{ "Set Active (multiple)" };
        for ( GameObject* pObject : listObject )
        {
            EditorSceneCommands::setActive( transaction, pObject, bActive );
        }
    }

    void InspectorMultiSelection::collectTags( const vector<GameObject*>& listObject, vector<TagRow>& outListRow )
    {
        outListRow.clear();
        for ( const GameObject* pObject : listObject )
        {
            for ( const TagID& tag : pObject->getTags().getTags() )
            {
                TagRow* pRow = VectorUtil::findBy<&TagRow::_tag>( outListRow, tag );
                if ( pRow == nullptr )
                    outListRow.push_back( TagRow{ tag, 1 } );
                else
                    ++pRow->_objectCount;
            }
        }
        // `TagID` 의 `<` 는 ID 순이라 화면 순서는 이름으로 세운다.
        VectorUtil::sort( outListRow, []( const TagRow& lhs, const TagRow& rhs )
        { return string_view( lhs._tag.c_str() ) < string_view( rhs._tag.c_str() ); } );
    }

    void InspectorMultiSelection::applyTag( const vector<GameObject*>& listObject, TagID tag, bool bAdd )
    {
        const utf8* const pLabel = bAdd ? "Add Tag (multiple)" : "Remove Tag (multiple)";
        EditorTransaction transaction{ pLabel };
        for ( GameObject* pObject : listObject )
        {
            if ( pObject->getTags().hasTag( tag, TagMatch::Exact ) == bAdd )
                continue;
            PropertyGridObjectEdit::applyObjectEdit( transaction, pObject, pLabel, [pObject, tag, bAdd]
            {
                if ( bAdd )
                    pObject->addTag( tag );
                else
                    pObject->removeTag( tag );
            } );
        }
    }

    size_t InspectorMultiSelection::countUnsharedComponents( const GameObject& primary, const vector<EditorMultiEditGroup>& listCommon )
    {
        size_t unsharedCount{ 0 };
        for ( const Component* pComponent : primary.getComponents() )
        {
            if ( pComponent == nullptr || pComponent->getTypeInfo() == nullptr )
                continue;
            if ( VectorUtil::findBy<&EditorMultiEditGroup::_pType>( listCommon, pComponent->getTypeInfo() ) == nullptr )
                ++unsharedCount;
        }
        return unsharedCount;
    }

    uint32 InspectorMixedScan::computeValuesPerStep( uint32 stepCount )
    {
        return MathUtil::max( kMinValuesPerStep, kValuesPerFrame / MathUtil::max( stepCount, 1u ) );
    }

    InspectorMultiSelection::ActiveState InspectorMixedScan::updateActiveState( const vector<GameObject*>& listObject )
    {
        InspectorMultiSelection::ActiveState state{};
        if ( listObject.empty() )
            return state;
        state._bActive       = listObject[0]->isActiveSelf();
        const uint32 count   = static_cast<uint32>( listObject.size() );
        uint32       scanAll = count; // 비트 하나를 읽는 비교라 첫 바퀴를 나누지 않는다
        state._bMixed        = step( count, computeValuesPerStep( 1 ), scanAll, [&]( uint32 index )
        { return listObject[index]->isActiveSelf() != state._bActive; } );
        return state;
    }

    bool InspectorMixedScan::updateMixedValues( const PropertyInfo& prop, const vector<Component*>& listComponent, uint32 valuesPerStep, uint32& inoutFirstScanLeft )
    {
        const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
        if ( listComponent.size() < 2 || PropertySerializer::canCarryProperty( prop, context ) == false )
            return false;
        const PropertyValueComparer comparer( prop, context ); // 처리기 · 형식 조회는 대상 수와 상관없이 한 번
        return step( static_cast<uint32>( listComponent.size() ), valuesPerStep, inoutFirstScanLeft, [&]( uint32 index )
        { return comparer.isEqual( ObjectAddress{ listComponent[0] }, ObjectAddress{ listComponent[index] } ) == false; } );
    }
} // namespace sw::editor
