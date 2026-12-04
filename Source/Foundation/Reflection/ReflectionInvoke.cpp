#include "pch.h"

#include "Foundation/Reflection/ReflectionInvoke.h"

#include "Core/Log/Logger.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct ReflectionInvokeInternal
        {
            /** @brief 숫자 · bool 로 서로 바꿀 수 있는 내장 타입인지 봅니다. */
            static bool isNumericBuiltin( const ReflectBuiltinIndex builtinIndex ) noexcept
            {
                switch ( builtinIndex )
                {
                    case ReflectBuiltinIndex::kint8:
                    case ReflectBuiltinIndex::kint16:
                    case ReflectBuiltinIndex::kint32:
                    case ReflectBuiltinIndex::kint64:
                    case ReflectBuiltinIndex::kuint8:
                    case ReflectBuiltinIndex::kuint16:
                    case ReflectBuiltinIndex::kuint32:
                    case ReflectBuiltinIndex::kuint64:
                    case ReflectBuiltinIndex::kfloat32:
                    case ReflectBuiltinIndex::kfloat64:
                    case ReflectBuiltinIndex::kbool:
                    case ReflectBuiltinIndex::katomic_bool:
                        return true;
                    default:
                        return false;
                }
            }

            /** @brief 인자 하나를 넘길 수 있는지 — 이름이 같거나, 둘 다 숫자 · bool 이거나, 받는 쪽이 글입니다. */
            static bool canPassArgument( const FunctionParameterInfo& from, const FunctionParameterInfo& to )
            {
                if ( from._pType == nullptr || to._pType == nullptr )
                    return false;
                if ( from._pType->_pGetTypeName() == to._pType->_pGetTypeName() )
                    return true;
                const ReflectBuiltinIndex fromBuiltin = from._pType->_builtinIndex;
                const ReflectBuiltinIndex toBuiltin   = to._pType->_builtinIndex;
                if ( fromBuiltin == ReflectBuiltinIndex::kNone || toBuiltin == ReflectBuiltinIndex::kNone )
                    return false; // 이름이 다른 열거형 · 구조체끼리는 넘기지 않는다
                if ( toBuiltin == ReflectBuiltinIndex::kstring )
                    return true;
                return isNumericBuiltin( fromBuiltin ) && isNumericBuiltin( toBuiltin );
            }

            /** @brief 빠진 인자를 기본 인자로 채웁니다. 기본 인자가 없거나 읽지 못하면 false 입니다. */
            static ReflectCallResult convertDefault( const FunctionParameterInfo& parameter, TaskValue& outValue )
            {
                if ( parameter.hasDefaultValue() == false )
                    return ReflectCallResult::MissingArgument;
                bool                 bDefaultConstruct = false;
                const string         text              = ReflectedValue::normalizeDefaultLiteral( parameter._defaultValue, bDefaultConstruct );
                const ReflectedValue source            = bDefaultConstruct ? ReflectedValue{} : ReflectedValue::makeText( text );
                return parameter._pType->_pConvert( source, outValue ) ? ReflectCallResult::Ok : ReflectCallResult::ArgumentMismatch;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    void EventInfo::setOps( const ReflectEventOps* pOps )
    {
        _pOps = pOps;
        if ( pOps == nullptr )
            return;
        // 선언에서 이름을 못 읽은 인자도 자리는 있어야 한다 — 부르기 · 묶기는 템플릿 인자 수를 따른다.
        if ( _listParameter.size() < pOps->_parameterCount )
            _listParameter.resize( pOps->_parameterCount );
        for ( uint32 paramIndex = 0; paramIndex < pOps->_parameterCount; ++paramIndex )
        {
            FunctionParameterInfo& parameter = _listParameter[paramIndex];
            parameter._pType                 = pOps->_ppParameterType[paramIndex];
            if ( parameter._typeName.empty() && parameter._pType != nullptr )
                parameter._typeName = string( parameter._pType->_pGetTypeName().c_str() );
        }
    }

    ReflectCallResult ReflectionInvoke::makeArguments( const FunctionInfo& function, const vector<ReflectedValue>& listArgument, TaskArgs& outArgs )
    {
        const vector<FunctionParameterInfo>& listParameter = function._listParameter;
        if ( listArgument.size() > listParameter.size() )
            return ReflectCallResult::TooManyArguments;

        for ( size_t paramIndex = 0; paramIndex < listParameter.size(); ++paramIndex )
        {
            const FunctionParameterInfo& parameter = listParameter[paramIndex];
            if ( parameter._pType == nullptr )
                return ReflectCallResult::NotBound;
            TaskValue value;
            if ( paramIndex < listArgument.size() )
            {
                if ( parameter._pType->_pConvert( listArgument[paramIndex], value ) == false )
                    return ReflectCallResult::ArgumentMismatch;
            }
            else
            {
                const ReflectCallResult defaultResult = ReflectionInvokeInternal::convertDefault( parameter, value );
                if ( defaultResult != ReflectCallResult::Ok )
                    return defaultResult;
            }
            outArgs.add( std::move( value ) );
        }
        return ReflectCallResult::Ok;
    }

    ReflectCallResult ReflectionInvoke::call( const FunctionInfo& function, void* pInstance, const vector<ReflectedValue>& listArgument, ReflectedValue* pOutResult )
    {
        if ( pOutResult != nullptr )
            *pOutResult = ReflectedValue{};
        if ( function._invoker.isBound() == false )
            return ReflectCallResult::NotBound;
        if ( pInstance == nullptr && function._metadata->_bStatic == SW_FALSE )
            return ReflectCallResult::NullInstance;

        TaskArgs                args;
        const ReflectCallResult argumentResult = makeArguments( function, listArgument, args );
        if ( argumentResult != ReflectCallResult::Ok )
            return argumentResult;

        TaskValue result = function._invoker( pInstance, args );
        if ( pOutResult != nullptr && function._pReturnType != nullptr )
            *pOutResult = ReflectedValue( function._pReturnType->_pGetTypeName(), std::move( result ) );
        return ReflectCallResult::Ok;
    }

    ReflectCallResult ReflectionInvoke::callWithText( const FunctionInfo& function, void* pInstance, const vector<string>& listArgumentText, ReflectedValue* pOutResult )
    {
        vector<ReflectedValue> listArgument;
        listArgument.reserve( listArgumentText.size() );
        for ( const string& text : listArgumentText )
        {
            listArgument.push_back( ReflectedValue::makeText( text ) );
        }
        return call( function, pInstance, listArgument, pOutResult );
    }

    ReflectCallResult ReflectionInvoke::callByName( const TypeInfo& type, void* pInstance, const hashed_string& functionName, const vector<ReflectedValue>& listArgument,
                                                    ReflectedValue* pOutResult )
    {
        const FunctionInfo* pFunction = type.findMethodInHierarchy( functionName );
        if ( pFunction == nullptr )
            return ReflectCallResult::NotBound;
        return call( *pFunction, pInstance, listArgument, pOutResult );
    }

    Subscription ReflectionInvoke::registerEventHandler( const EventInfo& event, void* pInstance, const ReflectEventHandler& handler )
    {
        if ( event._pOps == nullptr || pInstance == nullptr )
            return Subscription{};
        return event._pOps->_pBind( event.getEventPointer( pInstance ), handler );
    }

    ReflectCallResult ReflectionInvoke::broadcastEvent( const EventInfo& event, void* pInstance, const vector<ReflectedValue>& listArgument )
    {
        if ( event._pOps == nullptr )
            return ReflectCallResult::NotBound;
        if ( pInstance == nullptr )
            return ReflectCallResult::NullInstance;
        return event._pOps->_pBroadcast( event.getEventPointer( pInstance ), listArgument );
    }

    bool ReflectionInvoke::isEventBound( const EventInfo& event, const void* pInstance )
    {
        return event._pOps != nullptr && pInstance != nullptr && event._pOps->_pIsBound( event.getEventPointer( pInstance ) );
    }

    bool ReflectionInvoke::canBindEventToFunction( const EventInfo& event, const FunctionInfo& function )
    {
        for ( size_t paramIndex = 0; paramIndex < function._listParameter.size(); ++paramIndex )
        {
            const FunctionParameterInfo& parameter = function._listParameter[paramIndex];
            if ( paramIndex >= event._listParameter.size() )
            {
                if ( parameter.hasDefaultValue() == false )
                    return false;
                continue;
            }
            if ( ReflectionInvokeInternal::canPassArgument( event._listParameter[paramIndex], parameter ) == false )
                return false;
        }
        return true;
    }

    Subscription ReflectionInvoke::registerEventFunction( const EventInfo& event, void* pSource, const TypeInfo& targetType, const hashed_string& functionName,
                                                          void* pTarget )
    {
        const FunctionInfo* pFunction = targetType.findMethodInHierarchy( functionName );
        if ( pFunction == nullptr || canBindEventToFunction( event, *pFunction ) == false )
        {
            SW_LOG_ERROR_ID( "Reflection.EventBindRejected", "Event '%#' cannot call '%#::%#' - no such function or its parameters do not take the event arguments", event._name.c_str(),
                             targetType._fullyQualifiedName.c_str(), functionName.c_str() );
            return Subscription{};
        }

        // 타입 정보는 주소가 고정이다(묘비). 함수는 부를 때마다 이름으로 찾는다 — 모듈을 다시 올리면 함수 목록이 새로 채워진다.
        const TypeInfo* pTargetType   = &targetType;
        const uint32    functionCount = pFunction->getParameterCount();
        const auto      forward       = [pTargetType, functionName, pTarget, functionCount]( const vector<ReflectedValue>& listArgument )
        {
            const FunctionInfo* pCurrent = pTargetType->findMethodInHierarchy( functionName );
            if ( pCurrent == nullptr )
                return;
            const size_t                 passCount = listArgument.size() < functionCount ? listArgument.size() : functionCount;
            const vector<ReflectedValue> listPass( listArgument.begin(), listArgument.begin() + static_cast<ptrdiff_t>( passCount ) );
            const ReflectCallResult      result = call( *pCurrent, pTarget, listPass, nullptr );
            if ( result != ReflectCallResult::Ok )
                SW_LOG_WARNING_ID( "ReflectionInvoke.EventBoundCallFailed", "Event-bound call '%#::%#' failed: %#", pTargetType->_fullyQualifiedName.c_str(), functionName.c_str(), getEnumName( result ) );
        };
        return registerEventHandler( event, pSource, SW_DELEGATE_LAMBDA( ReflectEventHandler, forward ) );
    }
} // namespace sw
