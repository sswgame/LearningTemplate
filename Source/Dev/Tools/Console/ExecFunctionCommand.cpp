#include "pch.h"

#include "Dev/Tools/Console/ExecFunctionCommand.h"

#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistry.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/PropertyEditorMetadata.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectionInvoke.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        /** @brief 형식 @p type 에서 이름이 @p name 인 `FUNCTION( DevCommand )` 입니다. 없으면 nullptr 입니다. */
        const FunctionInfo* findDevCommand( const TypeInfo& type, const hashed_string& name )
        {
            const FunctionInfo* const pFunction = type.findMethod( name );
            return pFunction != nullptr && pFunction->_metadata->getEditor()._devCommand.has_value() ? pFunction : nullptr;
        }

        /** @brief `exec <object> <function> [argument...]` */
        DevCommandResult runExecCommand( const vector<string>& listArgument )
        {
            const expected<GameObject*> found = AutomationTarget::findInActiveScene( listArgument[0] );
            if ( found.has_value() == false )
                return DevCommandFailure::make( found.error() );
            return ExecFunctionCommand::run( **found, listArgument[1], listArgument, 2 );
        }
    } // namespace

    DevCommandResult ExecFunctionCommand::run( GameObject& object, string_view functionName, const vector<string>& listArgument, size_t firstArgument )
    {
        const hashed_string                      name( functionName );
        StringBuilder<constant::buffer::kMax256> reply;
        vector<const TypeInfo*>                  listExtensionType;
        for ( Component* pComponent : object.getComponents() )
        {
            if ( pComponent == nullptr || pComponent->isPendingDestroy() )
                continue;
            const TypeInfo* const pType = pComponent->getCachedTypeInfo();
            if ( pType == nullptr )
                continue;
            const TypeInfo*     pDeclaringType = pType;
            const FunctionInfo* pFunction      = findDevCommand( *pType, name );
            if ( pFunction == nullptr )
            {
                DevEntryExtensionRegistration::collectExtensionTypes( *pType, listExtensionType );
                for ( size_t index = 0; index < listExtensionType.size() && pFunction == nullptr; ++index )
                {
                    pDeclaringType = listExtensionType[index];
                    pFunction      = findDevCommand( *pDeclaringType, name );
                }
            }
            if ( pFunction == nullptr )
                continue;
            ReflectedValue          returned;
            const ReflectCallResult result = DevEntryExtensionRegistration::callWithText( *pDeclaringType, *pFunction, pComponent, listArgument, &returned, firstArgument );
            if ( result != ReflectCallResult::Ok )
                return DevCommandFailure::makeFormat( "%#.%# takes %# argument(s): %#", pType->_name.c_str(), functionName, pFunction->getParameterCount(), EnumNameCache::getEnumName( result ) );
            reply.appendFormat( "%#.%#", pType->_name.c_str(), functionName );
            return DevCommandReply::fromReflectedReturn( reply.view(), returned );
        }
        return DevCommandFailure::makeFormat( "no component of '%#' has a FUNCTION( DevCommand ) named '%#'", object.getName().c_str(), functionName );
    }

    SW_DEV_COMMAND( ExecFunction, "exec", "exec <object> <function> [argument...]", "Call a FUNCTION( DevCommand ) method of a named object's component in the active scene", &runExecCommand );
} // namespace sw
