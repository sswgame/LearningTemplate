/**
 * @file RemoteCallWire.h
 * @brief 원격 호출 메시지 본문의 인자 꼴 · 함수 찾기 · 대상 번호입니다. 서버(`RemoteCallServer.cpp`)와 클라이언트(`RemoteCallClient.cpp`)가 같은 꼴을 읽고 쓴다 — 모듈 안에서만 쓴다(내보내지 않는다).
 */
#pragma once
#include "Core/Base/ReadResult.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/RemoteCallServer.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/NetMessageRouter.h"
#include "Foundation/Network/NetConnectionState.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectionInvoke.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeLookupCache.h"
#include "Foundation/Reflection/TypeRegistry.h"

#include <cmath>
#include <limits>

namespace sw
{
    /** @brief 메시지 본문의 인자 꼴과 함수 찾기입니다. */
    struct RemoteCallWire
    {
        /** @brief 대상 id · 연결 번호 @p id 의 구독 번호입니다 — id 0 이 있어 하나 민다(구독 번호 0 은 빈 구독이다). */
        static uint64 toRegistrationID( uint32 id ) { return static_cast<uint64>( id ) + 1; }
        /** @brief `toRegistrationID` 의 역입니다. */
        static uint32 fromRegistrationID( uint64 registrationID ) { return static_cast<uint32>( registrationID - 1 ); }

        /** @brief 인자 하나의 이진 꼴입니다. 함수의 인자 타입이 정합니다(`findArgumentKind`). */
        enum class ArgumentKind : uint8
        {
            None,     ///< 실을 수 없다(구조체 · 벡터 · 핸들) — 등록이 거절한다
            Bool,     ///< 1 비트
            Integer,  ///< 가변 길이 부호 있는 정수(uint64 밖의 정수)
            Unsigned, ///< 가변 길이 부호 없는 정수(uint64)
            Float32,  ///< float32 비트(유한만) — float32 · 성분이 하나인 압축 타입
            Float64,  ///< float64 비트(유한만)
            Text,     ///< 길이 + 바이트(string · hashed_string)
            Enum,     ///< 가변 길이 정수 — 받는 쪽이 등록된 열거자만 받는다
        };

        /** @brief 호출 쓰기의 결과입니다. */
        enum class WriteResult : uint8
        {
            Ok,
            BadArgument, ///< 인자가 함수보다 많거나, 그 타입으로 바뀌지 않거나, 글이 상한을 넘거나, 실수가 유한하지 않다
            TooLarge     ///< 메시지가 그 채널의 상한을 넘는다
        };

        /** @brief 인자 타입의 꼴입니다. 부를 때마다 인자마다 불리므로 컴파일 때 정해진 갈래(`ReflectTypeOps`)만 본다 — 열거형이 등록됐는지는 계약(`validateRemoteCallContract`)이 본다. */
        static ArgumentKind findArgumentKind( const FunctionParameterInfo& parameter )
        {
            if ( parameter._pType == nullptr )
                return ArgumentKind::None;
            const ReflectBuiltinIndex builtinIndex = parameter._pType->_builtinIndex;
            if ( builtinIndex == ReflectBuiltinIndex::kNone )
                return parameter._pType->_bEnum == SW_TRUE ? ArgumentKind::Enum : ArgumentKind::None;
            switch ( ReflectBuiltinInfo::getBuiltinClass( builtinIndex ) )
            {
                case ReflectBuiltinClass::Bool:
                {
                    return ArgumentKind::Bool;
                }
                case ReflectBuiltinClass::Text:
                {
                    return ArgumentKind::Text;
                }
                case ReflectBuiltinClass::Number:
                {
                    if ( builtinIndex == ReflectBuiltinIndex::kuint64 )
                        return ArgumentKind::Unsigned;
                    if ( ReflectBuiltinInfo::isBuiltinInteger( builtinIndex ) )
                        return ArgumentKind::Integer;
                    return builtinIndex == ReflectBuiltinIndex::kfloat64 ? ArgumentKind::Float64 : ArgumentKind::Float32;
                }
                case ReflectBuiltinClass::None:
                case ReflectBuiltinClass::Other:
                case ReflectBuiltinClass::Count:
                {
                    break;
                }
            }
            return ArgumentKind::None;
        }

        /** @brief 인자 하나를 그 타입으로 바꿔 씁니다. 바꿀 수 없거나 실을 수 없는 값이면 false 입니다. */
        [[nodiscard]] static bool writeArgument( BitWriter& writer, const FunctionParameterInfo& parameter, const ReflectedValue& argument )
        {
            const ArgumentKind kind = findArgumentKind( parameter );
            TaskValue          value;
            if ( kind == ArgumentKind::None || parameter._pType->_pConvert( argument, value ) == false )
                return false;
            const ReflectBuiltinIndex builtinIndex = parameter._pType->_builtinIndex;
            switch ( kind )
            {
                case ArgumentKind::Bool:
                {
                    writer.writeBool( *value.getPointer<bool>() );
                    return true;
                }
                case ArgumentKind::Integer:
                {
                    int64 integer = 0;
                    if ( ReflectBuiltinInfo::readInteger( builtinIndex, value.getRawPointer(), integer ) == false )
                        return false;
                    writer.writeVarInt( integer );
                    return true;
                }
                case ArgumentKind::Unsigned:
                {
                    writer.writeVarUint( *value.getPointer<uint64>() );
                    return true;
                }
                case ArgumentKind::Float32:
                {
                    float64 number = 0.0;
                    if ( ReflectBuiltinInfo::readNumber( builtinIndex, value.getRawPointer(), number ) == false || std::isfinite( number ) == false )
                        return false;
                    writer.writeFloat( static_cast<float32>( number ) );
                    return true;
                }
                case ArgumentKind::Float64:
                {
                    const float64 number = *value.getPointer<float64>();
                    if ( std::isfinite( number ) == false )
                        return false;
                    uint64 bits = 0;
                    Memory::copy( &bits, &number, sizeof( bits ) );
                    writer.writeUint32( static_cast<uint32>( bits ) );
                    writer.writeUint32( static_cast<uint32>( bits >> 32 ) );
                    return true;
                }
                case ArgumentKind::Text:
                {
                    const string text = ReflectBuiltinInfo::formatBuiltin( builtinIndex, value.getRawPointer() );
                    if ( text.size() > static_cast<size_t>( NetRemoteCallMessage::kMaxArgumentBytes ) )
                        return false;
                    writer.writeBlob( reinterpret_cast<const uint8*>( text.data() ), static_cast<int32>( text.size() ) );
                    return true;
                }
                case ArgumentKind::Enum:
                {
                    const EnumInfo* pEnumInfo = game::getSubsystem<TypeRegistry>().findEnum( parameter._pType->_pGetTypeName() );
                    if ( pEnumInfo == nullptr )
                        return false;
                    writer.writeVarInt( pEnumInfo->readValueFromMemory( value.getRawPointer() ) ); // 위의 변환이 이미 이 열거형의 값으로 담았다
                    return true;
                }
                case ArgumentKind::None:
                {
                    break;
                }
            }
            return false;
        }

        /** @brief 인자 하나를 읽습니다. 잘렸거나 실을 수 없는 값이면 false 입니다. 타입 안의 범위(int32 · 등록된 열거자)는 부를 때 인자 변환이 봅니다. */
        [[nodiscard]] static bool readArgument( BitReader& reader, const FunctionParameterInfo& parameter, ReflectedValue& outValue )
        {
            switch ( findArgumentKind( parameter ) )
            {
                case ArgumentKind::Bool:
                {
                    outValue = ReflectedValue::make( reader.readBool() );
                    return reader.hasFailed() == false;
                }
                case ArgumentKind::Integer:
                case ArgumentKind::Enum:
                {
                    outValue = ReflectedValue::make( reader.readVarInt() );
                    return reader.hasFailed() == false;
                }
                case ArgumentKind::Unsigned:
                {
                    outValue = ReflectedValue::make( reader.readVarUint() );
                    return reader.hasFailed() == false;
                }
                case ArgumentKind::Float32:
                {
                    outValue = ReflectedValue::make( reader.readFiniteFloat() );
                    return reader.hasFailed() == false;
                }
                case ArgumentKind::Float64:
                {
                    const uint64 low    = reader.readUint32();
                    const uint64 bits   = low | ( static_cast<uint64>( reader.readUint32() ) << 32 );
                    float64      number = 0.0;
                    Memory::copy( &number, &bits, sizeof( number ) );
                    outValue = ReflectedValue::make( number );
                    return reader.hasFailed() == false && std::isfinite( number );
                }
                case ArgumentKind::Text:
                {
                    vector<uint8> bytes;
                    if ( reader.readBlob( bytes, NetRemoteCallMessage::kMaxArgumentBytes ) == false )
                        return false;
                    outValue = ReflectedValue::makeText( string_view( reinterpret_cast<const utf8*>( bytes.data() ), bytes.size() ) );
                    return true;
                }
                case ArgumentKind::None:
                {
                    break;
                }
            }
            return false;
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
            return name.empty() ? nullptr : type.findMethodInHierarchy( name );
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
                                                    NetChannelKind& outChannel )
        {
            if ( listArgument.size() > function._listParameter.size() || listArgument.size() > static_cast<size_t>( NetRemoteCallMessage::kMaxArgumentCount ) )
                return WriteResult::BadArgument;
            outChannel        = function._metadata->hasFlag( FunctionMetadataFlag::kReliable ) ? NetChannelKind::ReliableOrdered : NetChannelKind::Unreliable;
            BitWriter& writer = messageWriter.beginMessage<NetRemoteCallMessage::Table, NetRemoteCallMessage::Call>( outChannel );
            writer.writeVarUint( sequence );
            writer.writeVarUint( targetID );
            if ( targetID != RemoteCallTargets::kSessionTargetID )
                writer.writeBits( worldGeneration, 8 ); // 세션 대상은 연결의 것이라 씬이 바뀌어도 같다
            writer.writeUint32( RemoteCallTargets::getFunctionID( function ) );
            writer.writeVarUint( listArgument.size() );
            for ( size_t index = 0; index < listArgument.size(); ++index )
            {
                if ( writeArgument( writer, function._listParameter[index], listArgument[index] ) == false )
                    return WriteResult::BadArgument;
            }
            const int32 maxBytes = outChannel == NetChannelKind::ReliableOrdered ? NetConnection::kMaxReliableMessageSize : NetConnection::kMaxSingleMessageSize;
            return messageWriter.getByteCount() <= maxBytes ? WriteResult::Ok : WriteResult::TooLarge;
        }

        /** @brief 지금 월드의 세대입니다. 라우터가 없으면 0 입니다. */
        static uint8 getWorldGeneration( const NetMessageRouter* pRouter ) { return pRouter != nullptr ? pRouter->getWorldGeneration() : uint8{ 0 }; }

        /** @brief 받은 호출 하나의 머리입니다. 인자는 함수를 찾은 뒤에 읽습니다(`readArguments`). */
        struct CallHead
        {
            uint32 _sequence{ 0 };
            uint32 _targetID{ 0 };
            uint8  _worldGeneration{ 0 }; ///< 세션 대상이면 싣지 않는다(0)
            uint32 _functionID{ 0 };
            uint32 _argumentCount{ 0 };

            /** @brief 월드 대상의 세대가 @p worldGeneration 과 다르면 true 입니다 — 앞 씬의 늦은 호출은 같은 번호의 다른 대상에 닿지 않는다. */
            bool isFromOtherWorld( uint8 worldGeneration ) const { return _targetID != RemoteCallTargets::kSessionTargetID && _worldGeneration != worldGeneration; }
        };

        /** @brief 호출 머리에서 대상 번호만 읽습니다. 깨졌으면 0 입니다(처리기가 깨진 호출로 거른다). */
        static uint64 readTargetID( BitReader& body )
        {
            (void)body.readVarUint<uint32>(); // 순번
            return body.readVarUint<uint32>();
        }

        /** @brief 호출의 머리를 읽습니다. 상한을 넘거나 깨졌으면 false 입니다. 인자가 없다면 여기가 본문의 끝이다. */
        [[nodiscard]] static bool readHead( BitReader& body, CallHead& outHead )
        {
            outHead._sequence = body.readVarUint<uint32>();
            outHead._targetID = body.readVarUint<uint32>();
            if ( outHead._targetID != RemoteCallTargets::kSessionTargetID )
                outHead._worldGeneration = static_cast<uint8>( body.readBits( 8 ) );
            outHead._functionID    = body.readUint32();
            outHead._argumentCount = body.readCount( static_cast<uint32>( NetRemoteCallMessage::kMaxArgumentCount ) );
            if ( body.hasFailed() )
                return false;
            return outHead._argumentCount > 0 || body.readEnd();
        }

        /** @brief 호출이 @p function 의 인자보다 많은 인자를 실었으면 true 입니다. 서버는 읽기 전에 보고 깨진 호출이 아니라 인자 불일치로 거절한다. */
        static bool hasExtraArguments( const CallHead& head, const FunctionInfo& function ) { return head._argumentCount > function._listParameter.size(); }

        /**
         * @brief @p function 의 인자 타입대로 인자를 읽습니다.
         * @return 인자가 함수보다 많거나(`hasExtraArguments`), 잘렸거나, 범위 밖이거나, 인자 뒤에 남는 바이트가 있으면 `Invalid` 입니다.
         */
        [[nodiscard]] static ReadResult readArguments( BitReader& body, const CallHead& head, const FunctionInfo& function, vector<ReflectedValue>& outListArgument )
        {
            outListArgument.clear();
            if ( hasExtraArguments( head, function ) )
                return ReadResult::Invalid;
            outListArgument.resize( head._argumentCount );
            for ( uint32 index = 0; index < head._argumentCount; ++index )
            {
                if ( readArgument( body, function._listParameter[index], outListArgument[index] ) == false )
                    return ReadResult::Invalid;
            }
            return head._argumentCount == 0 || body.readEnd() ? ReadResult::Read : ReadResult::Invalid;
        }
    };
} // namespace sw
