#include "pch.h"

#include "Dev/Tools/Console/SetPropertyCommand.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistry.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Engine/Data/Serialization/Serializer/ContainerVisitor.h"
#include "Engine/Data/Serialization/Serializer/PropertyConstraints.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        /** @brief `object.set <object> <component> <property> <value>` */
        DevCommandResult runSetPropertyCommand( const vector<string>& listArgument )
        {
            const expected<GameObject*> found = AutomationTarget::findInActiveScene( listArgument[0] );
            if ( found.has_value() == false )
                return DevCommandFailure::make( found.error() );
            return SetPropertyCommand::run( **found, listArgument[1], listArgument[2], listArgument[3] );
        }
    } // namespace

    DevCommandResult SetPropertyCommand::run( GameObject& object, string_view componentName, string_view propertyName, string_view text )
    {
        Component* const      pComponent = object.findComponentByTypeName( hashed_string( componentName ) );
        const TypeInfo* const pType      = pComponent != nullptr ? pComponent->getTypeInfo() : nullptr;
        if ( pType == nullptr )
            return DevCommandFailure::makeFormat( "'%#' has no component '%#'", object.getName().c_str(), componentName );
        const PropertyInfo* const pProperty = pType->findProperty( hashed_string( propertyName ) );
        if ( pProperty == nullptr )
            return DevCommandFailure::makeFormat( "%# has no property '%#' - object.dump lists them", pType->_name.c_str(), propertyName );
        if ( pProperty->_metadata->hasFlag( PropertyMetadataFlag::ReadOnly ) )
            return DevCommandFailure::makeFormat( "%#.%# is read only", pType->_name.c_str(), propertyName );

        // 이전 값은 글이 아니라 바이트로 담는다 — 빈 optional 은 글이 없어 되읽지 못한다.
        const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
        vector<uint8>           previousBytes;
        const bool              bPreviousKept = PropertySerializer::writePropertyBinary( *pProperty, ObjectAddress{ pComponent }, previousBytes, context );
        if ( PropertySerializer::applyPropertyText( *pProperty, MutableObjectAddress{ pComponent }, text, context ) == false )
            return DevCommandFailure::makeFormat( "%#.%# does not take '%#'", pType->_name.c_str(), propertyName, text );
        // 글 하나 쓰기는 선언한 범위를 보지 않는다(인스펙터는 칸이, 파일은 읽기 끝이 막는다) — 여기서 막지 않으면 범위 밖 값이 실행 중인 서버에 들어간다.
        vector<string> listRangeError;
        PropertyConstraints::collectPropertyRangeErrors( *pProperty, ObjectAddress{ pComponent }, string(), listRangeError );
        if ( listRangeError.empty() == false )
        {
            const bool bRestored = bPreviousKept && PropertySerializer::applyPropertyBinary( *pProperty, MutableObjectAddress{ pComponent }, previousBytes.data(), previousBytes.size(), context ) == FieldReadResult::Read;
            return DevCommandFailure::makeFormat( "%#%#", listRangeError.front(), bRestored ? "" : " - the old value could not be restored" );
        }
        pComponent->onPropertyChanged( pProperty->getPropertyName() );
        // 세터가 값을 맞출 수 있어 쓴 글이 아니라 다시 읽은 값을 답한다.
        return DevCommandReply::okFormat( "%#.%# = %#", pType->_name.c_str(), propertyName, PropertySerializer::formatPropertyText( *pProperty, ObjectAddress{ pComponent }, context ) );
    }

    SW_DEV_COMMAND( SetProperty, "object.set", "object.set <object> <component> <property> <value>", "Set a property of a named object's component in the active scene (quote a value with spaces)",
                    &runSetPropertyCommand );
} // namespace sw
