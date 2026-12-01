#include "pch.h"

#include "DevTools/Console/ExecFunctionCommand.h"

#include "Core/String/StringBuilder.h"

#include "Engine/Console/DevCommandRegistrySubsystem.h"
#include "Engine/Object/Component/Component.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Reflection/EnumNameCache.h"
#include "Engine/Reflection/PropertyEditorMetadata.h"
#include "Engine/Reflection/PropertyMetadata.h"
#include "Engine/Reflection/ReflectionInvoke.h"
#include "Engine/Reflection/TypeInfo.h"
#include "Engine/Scene/SceneSubsystem.h"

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
            string reply;
            if ( ExecFunctionCommand::run( *pObject, listArgument[1], vector<string>( listArgument.begin() + 2, listArgument.end() ), reply ) == false )
                return DevCommandFailure::make( reply );
            return reply;
        }
    } // namespace

    bool ExecFunctionCommand::run( GameObject& object, string_view functionName, const vector<string>& listArgument, string& outReply )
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
            const bool              bCalled    = result == ReflectCallResult::Ok;
            if ( bCalled )
                reply.appendFormat( "%#.%# %#", pType->_name.c_str(), functionName, returned.toText() );
            else
                reply.appendFormat( "%#.%# takes %# argument(s): %#", pType->_name.c_str(), functionName, pFunction->getParameterCount(), getEnumName( result ) );
            outReply.assign( reply.view() );
            return bCalled && ( pbReturned == nullptr || *pbReturned );
        }
        reply.appendFormat( "no component of '%#' has a FUNCTION( Exec ) named '%#'", object.getName().c_str(), functionName );
        outReply.assign( reply.view() );
        return false;
    }

    SW_DEV_COMMAND( ExecFunction, "exec", "exec <object> <function> [argument...]", "Call a FUNCTION( Exec ) method of a named object's component in the active scene", &runExecCommand );
} // namespace sw
