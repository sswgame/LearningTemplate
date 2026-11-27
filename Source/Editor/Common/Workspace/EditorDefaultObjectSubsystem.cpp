#include "pch.h"

#include "Editor/Common/Workspace/EditorDefaultObjectSubsystem.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Object/Component/Component.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Reflection/ReflectionMetadata.h"
#include "Engine/Reflection/TypeInfo.h"
#include "Engine/Serialization/Serializer/PropertySerializer.h"

namespace sw::editor
{
    EditorDefaultObjectSubsystem::EditorDefaultObjectSubsystem()
        : _pManager{}
        , _listType{}
        , _listDefault{}
    {
    }

    EditorDefaultObjectSubsystem::~EditorDefaultObjectSubsystem()
    {
        clear();
    }

    const Component* EditorDefaultObjectSubsystem::findDefault( const TypeInfo& type )
    {
        for ( size_t index = 0; index < _listType.size(); ++index )
        {
            if ( _listType[index] == &type )
                return _listDefault[index];
        }
        if ( type._addComponent == nullptr )
            return nullptr;
        if ( _pManager == nullptr )
            _pManager = make_unique<GameObjectManager>();
        GameObject* pOwner     = _pManager->createGameObject( type._name ); // 타입마다 하나라 타입 이름이 겹치지 않는 이름이다
        Component*  pComponent = pOwner != nullptr ? static_cast<Component*>( type._addComponent( pOwner ) ) : nullptr;
        _listType.push_back( &type );
        _listDefault.push_back( pComponent );
        return pComponent;
    }

    void EditorDefaultObjectSubsystem::clear()
    {
        _listType.clear();
        _listDefault.clear();
        _pManager.reset();
    }

    bool EditorDefaultObjectSubsystem::isDefaultValue( const PropertyInfo& prop, const ObjectAddress instance, const ObjectAddress defaultInstance )
    {
        const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
        if ( defaultInstance.get() != nullptr )
            return PropertySerializer::canCarryProperty( prop, context ) == false || PropertySerializer::arePropertyValuesEqual( prop, instance, defaultInstance, context );
        if ( prop._metadata->_defaultValue.empty() )
            return true;
        const string current = PropertySerializer::formatPropertyText( prop, instance, context );
        // 메타 글은 사람이 쓴 꼴이라("1.0" 과 "1") 숫자는 값으로 비교한다.
        float64 currentNumber{ 0.0 };
        float64 defaultNumber{ 0.0 };
        if ( StringUtil::parseDouble( string_view{ current }, currentNumber ) && StringUtil::parseDouble( string_view{ prop._metadata->_defaultValue }, defaultNumber ) )
        {
            const float64 scale = MathUtil::max( MathUtil::abs( defaultNumber ), 1.0 );
            return MathUtil::abs( currentNumber - defaultNumber ) <= 1e-6 * scale;
        }
        return StringUtil::equals( string_view{ current }, string_view{ prop._metadata->_defaultValue }, true );
    }
} // namespace sw::editor
