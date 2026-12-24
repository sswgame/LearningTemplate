#include "pch.h"

#include "Editor/Panels/Inspector/Model/InspectorMultiSelection.h"

#include "Editor/Common/Commands/Scene/EditorMultiEditGroup.h"
#include "Editor/Common/Commands/Scene/EditorSceneCommands.h"
#include "Editor/Common/Workspace/Undo/EditorTransaction.h"

#include "Engine/Base/FrameTimeBudget.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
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

    uint32 InspectorMixedScan::computeValuesPerStep( uint32 stepCount )
    {
        const FrameCountLimit limit = FrameCountLimit::fromCount( kValuesPerFrame );
        if ( limit.isUnlimited() )
            return limit.getMaxCount();
        return MathUtil::max( kMinValuesPerStep, limit.getMaxCount() / MathUtil::max( stepCount, 1u ) );
    }

    InspectorMultiSelection::ActiveState InspectorMixedScan::updateActiveState( const vector<GameObject*>& listObject )
    {
        InspectorMultiSelection::ActiveState state{};
        if ( listObject.empty() )
            return state;
        state._bActive = listObject[0]->isActiveSelf();
        state._bMixed  = step( static_cast<uint32>( listObject.size() ), computeValuesPerStep( 1 ), [&]( uint32 index )
         { return listObject[index]->isActiveSelf() != state._bActive; } );
        return state;
    }

    bool InspectorMixedScan::updateMixedValues( const PropertyInfo& prop, const vector<Component*>& listComponent, uint32 valuesPerStep )
    {
        const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
        if ( listComponent.size() < 2 || PropertySerializer::canCarryProperty( prop, context ) == false )
            return false;
        const PropertyValueComparer comparer( prop, context ); // 처리기 · 형식 조회는 대상 수와 상관없이 한 번
        return step( static_cast<uint32>( listComponent.size() ), valuesPerStep, [&]( uint32 index )
        { return comparer.isEqual( ObjectAddress{ listComponent[0] }, ObjectAddress{ listComponent[index] } ) == false; } );
    }
} // namespace sw::editor
