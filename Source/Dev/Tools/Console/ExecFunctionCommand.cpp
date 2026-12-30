#include "pch.h"

#include "Dev/Tools/Console/ExecFunctionCommand.h"

#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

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
        for ( Component* pComponent : object.getComponents() )
        {
            if ( pComponent == nullptr || pComponent->isPendingDestroy() )
                continue;
            const TypeInfo*     pType     = pComponent->getCachedTypeInfo();
            const FunctionInfo* pFunction = pType != nullptr ? pType->findMethod( name ) : nullptr;
            if ( pFunction == nullptr || pFunction->_metadata->getEditor()._devCommand.has_value() == false )
                continue;
            ReflectedValue          returned;
            const ReflectCallResult result = ReflectionInvoke::callWithText( *pFunction, pComponent, listArgument, &returned, firstArgument );
            if ( result != ReflectCallResult::Ok )
                return DevCommandFailure::makeFormat( "%#.%# takes %# argument(s): %#", pType->_name.c_str(), functionName, pFunction->getParameterCount(), EnumNameCache::getEnumName( result ) );
            reply.appendFormat( "%#.%#", pType->_name.c_str(), functionName );
            return DevCommandReply::fromReflectedReturn( reply.view(), returned );
        }
        return DevCommandFailure::makeFormat( "no component of '%#' has a FUNCTION( DevCommand ) named '%#'", object.getName().c_str(), functionName );
    }

    SW_DEV_COMMAND( ExecFunction, "exec", "exec <object> <function> [argument...]", "Call a FUNCTION( DevCommand ) method of a named object's component in the active scene", &runExecCommand );
} // namespace sw
