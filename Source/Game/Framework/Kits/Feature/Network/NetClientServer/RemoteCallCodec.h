/**
 * @file RemoteCallCodec.h
 * @brief 원격 호출 메시지 본문의 인자 꼴 · 함수 찾기 · 대상 번호입니다. 서버(`RemoteCallServer.cpp`)와 클라이언트(`RemoteCallClient.cpp`)가 같은 꼴을 읽고 쓴다 — 모듈 안에서만 쓴다(내보내지 않는다).
 */
#pragma once
#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/ReadResult.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Network/Session/NetSessionSubsystem.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/RemoteCallServer.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/NetMessageRouter.h"
#include "Foundation/Network/NetConnectionState.h"
#include "Foundation/Reflection/EnumInfo.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionInvoke.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeLookupCache.h"
#include "Foundation/Reflection/TypeRegistry.h"

#include <limits>

namespace sw
{
    /** @brief 호출 본문(`RemoteCallBody`)의 인자 목록을 채우고 꺼내는 규칙과 함수 찾기입니다. */
    struct RemoteCallCodec
    {
        /** @brief 대상 id · 연결 번호 @p id 의 구독 번호입니다 — id 0 이 있어 하나 민다(구독 번호 0 은 빈 구독이다). */
        static uint64 toRegistrationID( uint32 id ) { return static_cast<uint64>( id ) + 1; }
        /** @brief `toRegistrationID` 의 역입니다. */
        static uint32 fromRegistrationID( uint64 registrationID ) { return static_cast<uint32>( registrationID - 1 ); }

        /** @brief 호출 쓰기의 결과입니다. */
        ENUM()
        enum class WriteResult : uint8
        {
            Ok,
            BadArgument, ///< 인자가 함수보다 많거나, 그 타입으로 바뀌지 않거나, 글이 상한을 넘거나, 실수가 유한하지 않다
            TooLarge,    ///< 메시지가 그 채널의 상한을 넘는다
        };

        /** @brief 본문의 인자 목록마다 다음에 꺼낼 자리입니다. */
        struct ArgumentCursor
        {
            size_t _integer{ 0 };
            size_t _unsigned{ 0 };
            size_t _number{ 0 };
            size_t _text{ 0 };
        };

        /** @brief 인자 꼴 하나의 넣기 · 꺼내기입니다. 꼴마다 줄 하나(`k…Argument`)이고 줄의 주소가 그 꼴이다(`findArgumentOps`). */
        struct ArgumentOps
        {
            bool ( *_pAdd )( RemoteCallBody& inoutBody, const FunctionParameterInfo& parameter, TaskValue& value ); ///< 그 타입으로 바꾼 @p value 를 목록에 넣는다
            bool ( *_pTake )( const RemoteCallBody& body, ArgumentCursor& inoutCursor, ReflectedValue& outValue );
        };

        static bool addBool( RemoteCallBody& inoutBody, const FunctionParameterInfo& /*parameter*/, TaskValue& value )
        {
            inoutBody._listInteger.push_back( *value.getPointer<bool>() ? 1 : 0 );
            return true;
        }

        static bool addInteger( RemoteCallBody& inoutBody, const FunctionParameterInfo& parameter, TaskValue& value )
        {
            int64 integer = 0;
            if ( ReflectBuiltinInfo::readInteger( parameter._pType->_builtinIndex, value.getRawPointer(), integer ) == false )
                return false;
            inoutBody._listInteger.push_back( integer );
            return true;
        }

        static bool addUnsigned( RemoteCallBody& inoutBody, const FunctionParameterInfo& /*parameter*/, TaskValue& value )
        {
            inoutBody._listUnsigned.push_back( *value.getPointer<uint64>() );
            return true;
        }

        static bool addFloat32( RemoteCallBody& inoutBody, const FunctionParameterInfo& parameter, TaskValue& value )
        {
            float64 number = 0.0;
            if ( ReflectBuiltinInfo::readNumber( parameter._pType->_builtinIndex, value.getRawPointer(), number ) == false || MathUtil::isFinite( number ) == false )
                return false;
            inoutBody._listNumber.push_back( number );
            return true;
        }

        static bool addFloat64( RemoteCallBody& inoutBody, const FunctionParameterInfo& /*parameter*/, TaskValue& value )
        {
            const float64 number = *value.getPointer<float64>();
            if ( MathUtil::isFinite( number ) == false )
                return false;
            inoutBody._listNumber.push_back( number );
            return true;
        }

        static bool addText( RemoteCallBody& inoutBody, const FunctionParameterInfo& parameter, TaskValue& value )
        {
            RemoteCallText text;
            text._text       = ReflectBuiltinInfo::formatBuiltin( parameter._pType->_builtinIndex, value.getRawPointer() );
            const bool bFits = text._text.size() <= static_cast<size_t>( getLimits()._maxCallTextBytes );
            // 받는 쪽 스키마가 거절할 글(깨진 UTF-8 · NUL)은 보내지 않는다 — 보내면 이쪽 연결이 깨진 메시지를 보낸 것으로 세인다.
            const bool bCleanText = StringUtil::isValidUTF8( text._text ) && text._text.find( '\0' ) == string::npos;
            if ( bFits == false || bCleanText == false )
                return false;
            inoutBody._listText.push_back( std::move( text ) );
            return true;
        }

        static bool addEnum( RemoteCallBody& inoutBody, const FunctionParameterInfo& parameter, TaskValue& value )
        {
            const EnumInfo* pEnumInfo = GameInstanceSubsystem::getSubsystem<TypeRegistry>().findEnum( parameter._pType->_pGetTypeName() );
            if ( pEnumInfo == nullptr )
                return false;
            inoutBody._listInteger.push_back( pEnumInfo->readValueFromMemory( value.getRawPointer() ) ); // 넣기 전의 변환이 이미 이 열거형의 값으로 담았다
            return true;
        }

        static bool takeBool( const RemoteCallBody& body, ArgumentCursor& inoutCursor, ReflectedValue& outValue )
        {
            if ( inoutCursor._integer >= body._listInteger.size() )
                return false;
            const int64 flag = body._listInteger[inoutCursor._integer++];
            outValue         = ReflectedValue::make( flag != 0 );
            return flag == 0 || flag == 1;
        }

        static bool takeInteger( const RemoteCallBody& body, ArgumentCursor& inoutCursor, ReflectedValue& outValue )
        {
            if ( inoutCursor._integer >= body._listInteger.size() )
                return false;
            outValue = ReflectedValue::make( body._listInteger[inoutCursor._integer++] );
            return true;
        }

        static bool takeUnsigned( const RemoteCallBody& body, ArgumentCursor& inoutCursor, ReflectedValue& outValue )
        {
            if ( inoutCursor._unsigned >= body._listUnsigned.size() )
                return false;
            outValue = ReflectedValue::make( body._listUnsigned[inoutCursor._unsigned++] );
            return true;
        }

        static bool takeFloat32( const RemoteCallBody& body, ArgumentCursor& inoutCursor, ReflectedValue& outValue )
        {
            if ( inoutCursor._number >= body._listNumber.size() )
                return false;
            const float64 number = body._listNumber[inoutCursor._number++];
            // 이 범위 밖의 float64 는 float32 로 바꾸는 것이 정의되지 않는다 — 보내는 쪽은 float32 값만 넣는다.
            if ( MathUtil::abs( number ) > static_cast<float64>( std::numeric_limits<float32>::max() ) )
                return false;
            outValue = ReflectedValue::make( static_cast<float32>( number ) );
            return true;
        }

        static bool takeFloat64( const RemoteCallBody& body, ArgumentCursor& inoutCursor, ReflectedValue& outValue )
        {
            if ( inoutCursor._number >= body._listNumber.size() )
                return false;
            outValue = ReflectedValue::make( body._listNumber[inoutCursor._number++] );
            return true;
        }

        static bool takeText( const RemoteCallBody& body, ArgumentCursor& inoutCursor, ReflectedValue& outValue )
        {
            if ( inoutCursor._text >= body._listText.size() )
                return false;
            outValue = ReflectedValue::makeText( body._listText[inoutCursor._text++]._text );
            return true;
        }

        static constexpr ArgumentOps kBoolArgument{ &addBool, &takeBool };             ///< 정수 목록의 0 · 1
        static constexpr ArgumentOps kIntegerArgument{ &addInteger, &takeInteger };    ///< 정수 목록(uint64 밖의 정수)
        static constexpr ArgumentOps kUnsignedArgument{ &addUnsigned, &takeUnsigned }; ///< 부호 없는 목록(uint64)
        static constexpr ArgumentOps kFloat32Argument{ &addFloat32, &takeFloat32 };    ///< 실수 목록(유한만) — float32 · 성분이 하나인 압축 타입
        static constexpr ArgumentOps kFloat64Argument{ &addFloat64, &takeFloat64 };    ///< 실수 목록(유한만)
        static constexpr ArgumentOps kTextArgument{ &addText, &takeText };             ///< 글 목록(string · hashed_string)
        static constexpr ArgumentOps kEnumArgument{ &addEnum, &takeInteger };          ///< 정수 목록 — 부를 때 인자 변환이 등록된 열거자만 받는다

        /**
         * @brief 인자 타입의 꼴입니다. 실을 수 없는 타입(구조체 · 벡터 · 핸들)이면 nullptr 이고 등록이 거절한다.
         * @details 부를 때마다 인자마다 불리므로 컴파일 때 정해진 갈래(`ReflectTypeOps`)만 본다 — 열거형이 등록됐는지는 계약(`validateRemoteCallContract`)이 본다.
         */
        static const ArgumentOps* findArgumentOps( const FunctionParameterInfo& parameter )
        {
            if ( parameter._pType == nullptr )
                return nullptr;
            const ReflectBuiltinIndex builtinIndex = parameter._pType->_builtinIndex;
            if ( builtinIndex == ReflectBuiltinIndex::kNone )
                return parameter._pType->_bEnum == SW_TRUE ? &kEnumArgument : nullptr;
            const ReflectBuiltinType builtinType = ReflectBuiltinInfo::getBuiltinType( builtinIndex );
            if ( builtinType == ReflectBuiltinType::Bool )
                return &kBoolArgument;
            if ( builtinType == ReflectBuiltinType::Text )
                return &kTextArgument;
            if ( builtinType != ReflectBuiltinType::Number )
                return nullptr; // 그 밖의 갈래는 인자로 싣지 않는다
            if ( builtinIndex == ReflectBuiltinIndex::kuint64 )
                return &kUnsignedArgument;
            if ( ReflectBuiltinInfo::isBuiltinInteger( builtinIndex ) )
                return &kIntegerArgument;
            return builtinIndex == ReflectBuiltinIndex::kfloat64 ? &kFloat64Argument : &kFloat32Argument;
        }

        /** @brief 받는 쪽이 이 역할의 함수를 받는지 봅니다 — 서버는 `Server`, 클라이언트는 `Client` · `Multicast` 다. */
        static bool isRoleReceivedBy( FunctionNetRole role, NetPeerRole receiver )
        {
            if ( receiver == NetPeerRole::Server )
                return role == FunctionNetRole::Server;
            return role == FunctionNetRole::Client || role == FunctionNetRole::Multicast;
        }

        /** @brief 받은 이름으로 함수를 찾습니다. 이름을 전역 표에 넣지 않습니다(남이 보낸 글이다). */
        static const FunctionInfo* findFunction( const TypeInfo& type, string_view functionName )
        {
            const hashed_string name = hashed_string::findInterned( functionName );
            return name.empty() ? nullptr : type.findMethod( name );
        }

        /** @brief @p function 의 검증 짝(`validate<이름>`)을 @p type 의 계층에서 찾습니다. 없으면 nullptr 입니다. */
        static const FunctionInfo* findValidator( const TypeInfo& type, const FunctionInfo& function )
        {
            if ( function._name.empty() )
                return nullptr;
            StringBuilder<constant::buffer::kMax128> validatorName;
            validatorName.appendFormat( "validate%#%#", CharUtil::toUpper( function._name[0] ), function._name.c_str() + 1 );
            return findFunction( type, validatorName.view() );
        }

        /** @brief 호출 메시지 하나를 씁니다. 함수의 `Reliable` 로 채널을 고르고, 비신뢰가 한 조각(1 KB)을 넘으면 `TooLarge` 입니다. */
        [[nodiscard]] static WriteResult writeCall( NetMessageWriter& messageWriter, uint32 sequence, uint32 targetID, uint8 worldGeneration, const FunctionInfo& function, const vector<ReflectedValue>& listArgument,
                                                    NetChannelType& outChannel )
        {
            if ( listArgument.size() > function._listParameter.size() || listArgument.size() > static_cast<size_t>( getLimits()._maxCallArguments ) )
                return WriteResult::BadArgument;
            outChannel = function._metadata->hasFlag( FunctionMetadataFlag::Reliable ) ? NetChannelType::ReliableOrdered : NetChannelType::Unreliable;
            RemoteCallBody body;
            body._sequence        = sequence;
            body._targetID        = targetID;
            body._functionID      = RemoteCallTargets::getFunctionID( function );
            body._worldGeneration = worldGeneration;
            for ( size_t index = 0; index < listArgument.size(); ++index )
            {
                if ( addArgument( body, function._listParameter[index], listArgument[index] ) == false )
                    return WriteResult::BadArgument;
            }
            if ( messageWriter.writeMessage<NetRemoteCallMessage::Table, NetRemoteCallInvokeMessage>( body, outChannel ) == false )
                return WriteResult::BadArgument;
            const int32 maxBytes = outChannel == NetChannelType::ReliableOrdered ? NetConnection::kMaxReliableMessageSize : NetConnection::kMaxSingleMessageSize;
            return messageWriter.getByteCount() <= maxBytes ? WriteResult::Ok : WriteResult::TooLarge;
        }

        /** @brief 지금 월드의 세대입니다. */
        static uint8 getWorldGeneration( const NetMessageRouter& router ) { return router.getWorldGeneration(); }

        /** @brief 월드 대상의 세대가 @p worldGeneration 과 다르면 true 입니다 — 앞 씬의 늦은 호출은 같은 번호의 다른 대상에 닿지 않는다. 세션 대상은 연결의 것이라 씬이 바뀌어도 같다. */
        static bool isFromOtherWorld( const RemoteCallBody& call, uint8 worldGeneration ) { return call._targetID != RemoteCallTargets::kSessionTargetID && call._worldGeneration != worldGeneration; }

        /** @brief 호출이 @p function 의 인자보다 많은 인자를 실었으면 true 입니다. 서버는 꺼내기 전에 보고 깨진 호출이 아니라 인자 불일치로 거절한다. */
        static bool hasExtraArguments( const RemoteCallBody& call, const FunctionInfo& function ) { return call.getArgumentCount() > function._listParameter.size(); }

        /** @brief 이 세션의 방어용 상한입니다(서버 설정, 접속한 클라이언트는 서버가 알린 값). */
        static const NetLimitSettings& getLimits() { return GameInstanceSubsystem::getSubsystem<NetSessionSubsystem>().getLimits(); }

        /** @brief 인자 수나 글 하나의 길이가 이 세션의 상한(`getLimits`)을 넘으면 true 입니다. 보내는 쪽은 `writeCall` 이 같은 상한으로 막으므로 넘은 것은 깨진 호출이다. */
        static bool isOverLimit( const RemoteCallBody& call )
        {
            const NetLimitSettings& limits = getLimits();
            if ( call.getArgumentCount() > static_cast<size_t>( limits._maxCallArguments ) )
                return true;
            return ContainerUtil::containsIf( call._listText, [&limits]( const RemoteCallText& text )
            { return text._text.size() > static_cast<size_t>( limits._maxCallTextBytes ); } );
        }

        /**
         * @brief @p function 의 인자 차례대로 목록에서 하나씩 꺼냅니다. 꺼낸 수가 실린 수와 같으므로 모두 꺼냈으면 남는 인자도 없다.
         * @return 상한을 넘거나(`isOverLimit`), 인자가 함수보다 많거나(`hasExtraArguments`), 그 종류의 목록이 모자라거나, 범위 밖이면 `Invalid` 입니다.
         */
        [[nodiscard]] static ReadResult readArguments( const RemoteCallBody& call, const FunctionInfo& function, vector<ReflectedValue>& outListArgument )
        {
            outListArgument.clear();
            if ( isOverLimit( call ) || hasExtraArguments( call, function ) )
                return ReadResult::Invalid;
            outListArgument.resize( call.getArgumentCount() );
            ArgumentCursor cursor;
            for ( size_t index = 0; index < outListArgument.size(); ++index )
            {
                if ( takeArgument( call, cursor, function._listParameter[index], outListArgument[index] ) == false )
                    return ReadResult::Invalid;
            }
            return ReadResult::Read;
        }

    private:
        /** @brief 인자 하나를 그 타입으로 바꿔 본문 목록에 넣습니다. 바꿀 수 없거나 실을 수 없는 값이면 false 입니다. */
        [[nodiscard]] static bool addArgument( RemoteCallBody& inoutBody, const FunctionParameterInfo& parameter, const ReflectedValue& argument )
        {
            const ArgumentOps* pOps = findArgumentOps( parameter );
            TaskValue          value;
            if ( pOps == nullptr || parameter._pType->_pConvert( argument, value ) == false )
                return false;
            return pOps->_pAdd( inoutBody, parameter, value );
        }

        /** @brief 인자 하나를 그 종류의 목록에서 꺼냅니다. 목록이 비었거나 실을 수 없는 값이면 false 입니다. 타입 안의 범위(int32 · 등록된 열거자)는 부를 때 인자 변환이 봅니다. */
        [[nodiscard]] static bool takeArgument( const RemoteCallBody& body, ArgumentCursor& inoutCursor, const FunctionParameterInfo& parameter, ReflectedValue& outValue )
        {
            const ArgumentOps* pOps = findArgumentOps( parameter );
            return pOps != nullptr && pOps->_pTake( body, inoutCursor, outValue );
        }
    };
} // namespace sw
