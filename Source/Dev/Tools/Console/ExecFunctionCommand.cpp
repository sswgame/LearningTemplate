#include "pch.h"

#include "Dev/Tools/Console/ExecFunctionCommand.h"

#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Object/Component/Component.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Scene/SceneSubsystem.h"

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
            if ( listArgument.size() < 2 )
                return DevCommandFailure::invalidArguments();
            GameObject* pObject = engine::findActiveObject( hashed_string( listArgument[0] ) );
            if ( pObject == nullptr )
            {
                StringBuilder<constant::buffer::kMax256> reply;
                reply.appendFormat( "no object named '%#' in the active scene", listArgument[0] );
                return DevCommandFailure::make( reply.view() );
            }
            return ExecFunctionCommand::run( *pObject, listArgument[1], vector<string>( listArgument.begin() + 2, listArgument.end() ) );
        }
    } // namespace

    DevCommandResult ExecFunctionCommand::run( GameObject& object, string_view functionName, const vector<string>& listArgument )
    {
        const hashed_string                      name( functionName );
        StringBuilder<constant::buffer::kMax256> reply;
        for ( Component* pComponent : object.getComponents() )
        {
            if ( pComponent == nullptr || pComponent->isPendingDestroy() )
                continue;
            const TypeInfo*     pType     = pComponent->findCachedTypeInfo();
            const FunctionInfo* pFunction = pType != nullptr ? pType->findMethodInHierarchy( name ) : nullptr;
            if ( pFunction == nullptr || pFunction->_metadata->getEditor()._bExec == SW_FALSE )
                continue;
            ReflectedValue          returned;
            const ReflectCallResult result     = ReflectionInvoke::callWithText( *pFunction, pComponent, listArgument, &returned );
            const bool* const       pbReturned = returned.findValue<bool>(); // bool 을 돌려주는 메서드의 false 는 하지 못했다는 답이다 — 명령도 실패다
            if ( result != ReflectCallResult::Ok )
            {
                reply.appendFormat( "%#.%# takes %# argument(s): %#", pType->_name.c_str(), functionName, pFunction->getParameterCount(), getEnumName( result ) );
                return DevCommandFailure::make( reply.view() );
            }
            reply.appendFormat( "%#.%# %#", pType->_name.c_str(), functionName, returned.toText() );
            if ( pbReturned != nullptr && *pbReturned == false )
                return DevCommandFailure::make( reply.view() );
            return DevCommandReply::ok( string( reply.view() ) );
        }
        reply.appendFormat( "no component of '%#' has a FUNCTION( Exec ) named '%#'", object.getName().c_str(), functionName );
        return DevCommandFailure::make( reply.view() );
    }

    SW_DEV_COMMAND( ExecFunction, "exec", "exec <object> <function> [argument...]", "Call a FUNCTION( Exec ) method of a named object's component in the active scene", &runExecCommand );
} // namespace sw
