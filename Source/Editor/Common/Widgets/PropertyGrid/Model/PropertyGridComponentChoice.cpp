#include "pch.h"

#include "Editor/Common/Widgets/PropertyGrid/Model/PropertyGridComponentChoice.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/String/fixed_string.h"

#include "Editor/Common/EditorSceneIterationAccess.h"

#include "Engine/Object/Component/Component.h"
#include "Engine/Object/Component/ComponentStableKey.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"

#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw::editor
{
    const TypeInfo* PropertyGridComponentChoice::findTargetType( const TypeRegistry& registry, const PropertyInfo& prop )
    {
        return findTargetType( registry, prop._handleTargetTypeName );
    }

    const TypeInfo* PropertyGridComponentChoice::findTargetType( const TypeRegistry& registry, const hashed_string& targetTypeName )
    {
        if ( targetTypeName.empty() )
            return nullptr;
        return registry.findType( targetTypeName );
    }

    string PropertyGridComponentChoice::makeLabel( const Component& component )
    {
        const GameObject* pOwner = component.getOwner();
        string            label  = pOwner != nullptr ? string( pOwner->getName().c_str() ) : string();
        label += " / ";
        // 표시 글이다 — 사람이 읽는 "이름#순번"(유니티 "이름 (타입)"). 정체는 핸들이 맡고, 고정 지역 id 키(`#16진`)는 읽을 수 없다.
        const string_view baseName   = ComponentStableKey::getBaseName( &component );
        int32             occurrence = 0;
        bool              bFound     = false;
        if ( pOwner != nullptr )
        {
            pOwner->forEachComponent( [&]( const Component* pOther )
            {
                const bool bSameBase = pOther != nullptr && ComponentStableKey::getBaseName( pOther ) == baseName;
                if ( bFound || bSameBase == false )
                    return;
                if ( pOther == &component )
                    bFound = true;
                else
                    ++occurrence;
            } );
        }
        label.append( baseName.data(), baseName.size() );
        label += '#';
        label += to_string( occurrence );
        return label;
    }

    void PropertyGridComponentChoice::collectChoices( const GameObjectManager& manager, const TypeInfo& targetType, vector<PropertyGridComponentChoice>& outListChoice )
    {
        outListChoice.clear();
        // 콜백은 공유 잠금 안이라 구조를 바꾸지 않는다. 핸들과 라벨만 모은다.
        manager.forEachComponentOfType( editor::EditorSceneIterationAccess::getKey(), &targetType, [&outListChoice]( const Component* pComp )
        { outListChoice.push_back( PropertyGridComponentChoice{ pComp->getHandle(), makeLabel( *pComp ) } ); } );
        // 방문 순서는 약속되지 않는다.
        VectorUtil::sort( outListChoice, []( const PropertyGridComponentChoice& lhs, const PropertyGridComponentChoice& rhs )
        { return lhs._label < rhs._label; } );
    }

    PropertyGridHandleState PropertyGridComponentChoice::computeHandleState( const GameObjectManager& manager, const TypeInfo& targetType, ComponentHandle handle )
    {
        if ( handle.isValid() == false )
            return PropertyGridHandleState::Empty;
        // 타입 핸들 버전은 타입이 틀리면 단언하므로 쓰지 않는다. 타입 없는 버전은 삭제 대기 컴포넌트도 돌려주므로(`GameObjectRegistry::resolveComponent` 가
        // 삭제 대기를 포함해 찾는다) 표시를 따로 본다. 순회(`collectChoices`)가 건너뛰는 대상과 같은 기준이다.
        const Component* pComp = manager.resolveComponent( handle );
        if ( pComp == nullptr || pComp->isPendingDestroy() )
            return PropertyGridHandleState::Missing;
        const TypeInfo* pType = pComp->findCachedTypeInfo();
        if ( pType == nullptr || pType->isDerivedFrom( &targetType ) == false )
            return PropertyGridHandleState::WrongType;
        return PropertyGridHandleState::Valid;
    }

    string PropertyGridComponentChoice::makePreview( const GameObjectManager& manager, ComponentHandle value, PropertyGridHandleState state )
    {
        fixed_string<constant::buffer::kMax512> preview;
        switch ( state )
        {
            case PropertyGridHandleState::Empty:
            {
                return string( "(none)" );
            }
            case PropertyGridHandleState::Missing:
            {
                preview.assignFormat( "(missing) object %# / component %#", value.objectID(), value.componentID() );
                return string( preview.c_str() );
            }
            case PropertyGridHandleState::Valid:
            case PropertyGridHandleState::WrongType:
            {
                break;
            }
        }
        const Component* pComp = manager.resolveComponent( value );
        const string     label = pComp != nullptr ? makeLabel( *pComp ) : string();
        preview.assignFormatTruncated( "%#%#", state == PropertyGridHandleState::WrongType ? "(wrong type) " : "", label );
        return string( preview.c_str() );
    }
} // namespace sw::editor
