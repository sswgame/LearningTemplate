#include "pch.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Core/Base/atomic.h"
#include "Core/Container/SlotHandle.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Log/Logger.h"
#include "Core/Math/Color.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/PackedValues.h"
#include "Core/Math/Radians.h"
#include "Core/Math/VectorMath.h"
#include "Core/Serialization/ReadLimits.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"
#include "Core/Time/FixedStepTimer.h"
#include "Core/Time/RateAccumulator.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Format/FormatUpgradeStep.h"
#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"
#include "Engine/Data/Serialization/Serializer/ObjectIDRemap.h"
#include "Engine/Data/Serialization/Serializer/PropertyConstraints.h"
#include "Engine/Data/Serialization/Serializer/SerializePostReadEntry.h"
#include "Engine/Gameplay/Behavior/FlagRegistry.h"

#include "Foundation/Base/ComponentHandle.h"
#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/EnumInfo.h"
#include "Foundation/Reflection/ReflectPropertyVisitor.h"
#include "Foundation/Reflection/ReflectValueBinding.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct StateIOInternal
        {
            /** @brief 칸 배치 해시의 규칙 판입니다. 잎 인코딩(열거를 int64 로, 시퀀스 개수를 uint32 로, 잇닿은 비트필드를 한 바이트로 …)을 바꾸면 올려 모든 배치 해시를 바꾼다. */
            static constexpr uint32 kLayoutRuleVersion = 0;

            /**
             * @brief 잎 칸의 종류입니다. 칸마다 한 번 가른다.
             * @details 내장 타입은 `ReflectBuiltins.xxx` 의 State 역할 · Layout 이 정한다 — num 은 그 타입 그대로(`StateIO::value`), f32 · i32 · angle 은 성분마다,
             *          none 은 아래 손 처리기(bool · string · hashed_string)다. 바이트는 옛 이름 표 때와 같다(float 벡터 · int2 는 성분 순서 그대로).
             *          오브젝트 핸들은 싣지 않는다 — 이 바이트는 세이브에도 실리는데(`ComponentStateCodec`) 핸들은 런타임 id 라 다른 실행에서 남의 오브젝트를 가리킨다. 컴포넌트의
             *          핸들 PROPERTY 는 씬 오브젝트 스냅샷이 파일 id 로 옮기고(`ObjectStateBatch`), 상태 바이트에 들 참조는 `GameObjectReference`(씬 GUID + 파일 id)로 적는다.
             */
            ENUM()
            enum class LeafType : uint8
            {
                Unsupported,
                Bool,
                Number,   ///< num Layout — `kArrValueNumber` 의 그 타입 칸
                Float32s, ///< f32 · angle Layout — float32 를 성분 수만큼
                Int32s,   ///< i32 Layout — int32 를 성분 수만큼
                String,
                Name,
                Duration, ///< 시간 길이 — int64 나노초
                Tag,      ///< 태그 — 표 철자(`StateIO::declaredName`)
                Enum,
                Struct,
                Codec, ///< 값 형식이 낸 상태 코덱(`PropertyInfo::_pStateValue`)
            };

            using ValueNumberFunction = void ( * )( StateIO& io, void* pValue );

            template <typename T>
            static void valueNumber( StateIO& io, void* pValue )
            {
                io.value( *static_cast<T*>( pValue ) );
            }

            /** @brief State 역할인 num 줄이면 그 타입의 칸 함수, 아니면 nullptr 입니다. 산술이 아닌 타입은 `valueNumber<T>` 를 인스턴스화하지 않는다. */
            template <typename T, bool bNumber>
            static constexpr ValueNumberFunction pickValueNumber()
            {
                if constexpr ( bNumber )
                    return &valueNumber<T>;
                else
                    return nullptr;
            }

            /** @brief num 줄마다 칸 함수입니다. 순서는 `ReflectBuiltinIndex` 입니다. */
            static ValueNumberFunction findValueNumber( const ReflectBuiltinIndex builtinIndex )
            {
                static constexpr ValueNumberFunction kArrValueNumber[] = {
#define SW_REFLECT_BUILTIN_TYPE( CanonicalName, CppType, ... ) pickValueNumber<CppType, ReflectBuiltinTraitTable::get( ReflectBuiltinIndex::k##CanonicalName ).isStateNumber()>(),
#include "Core/ReflectionSchema/ReflectBuiltins.xxx"
#undef SW_REFLECT_BUILTIN_TYPE
                };
                return builtinIndex < ReflectBuiltinIndex::kCount ? kArrValueNumber[static_cast<size_t>( builtinIndex )] : nullptr;
            }

            static LeafType classifyBuiltin( const ReflectBuiltinIndex builtinIndex )
            {
                const ReflectBuiltinTraits traits = ReflectBuiltinTraitTable::get( builtinIndex );
                if ( traits.hasRole( ReflectBuiltinRole::State ) == false )
                    return LeafType::Unsupported;
                switch ( traits.getStateForm() ) // 모양마다의 길은 목록(`SW_REFLECT_BUILTIN_LAYOUT_LIST`)이 정한다
                {
                    case ReflectBuiltinStateForm::Number:
                        return LeafType::Number;
                    case ReflectBuiltinStateForm::Float32s:
                        return LeafType::Float32s;
                    case ReflectBuiltinStateForm::Int32s:
                        return LeafType::Int32s;
                    case ReflectBuiltinStateForm::NotCarried: // State 가 될 수 없는 모양이다(`ReflectBuiltinTraitTable::isStateCarried`)
                        return LeafType::Unsupported;
                    case ReflectBuiltinStateForm::Hand:
                        break;
                }
                switch ( builtinIndex ) // 손 처리기 — `ReflectBuiltinTraitTable::hasStateHandHandler` 의 줄에서 오브젝트 핸들만 뺀다(상태 해시는 싣는다)
                {
                    case ReflectBuiltinIndex::kbool:
                        return LeafType::Bool;
                    case ReflectBuiltinIndex::kstring:
                        return LeafType::String;
                    case ReflectBuiltinIndex::khashed_string:
                        return LeafType::Name;
                    case ReflectBuiltinIndex::kDuration:
                        return LeafType::Duration;
                    case ReflectBuiltinIndex::kTagID:
                        return LeafType::Tag;
                    default:
                        return LeafType::Unsupported;
                }
            }

            static LeafType classify( const ReflectValueTypeInfo& facts )
            {
                if ( facts._builtinIndex != ReflectBuiltinIndex::kNone )
                    return classifyBuiltin( facts._builtinIndex );
                if ( facts._pEnum != nullptr )
                    return LeafType::Enum;
                return facts.findStructType() != nullptr ? LeafType::Struct : LeafType::Unsupported;
            }

            /** @brief 칸 @p prop 의 잎 종류입니다. 표 · 열거 · 반사 구조체가 아니면 값 형식의 코덱을 본다. */
            static LeafType classifyField( const PropertyInfo& prop, const ReflectValueTypeInfo& facts )
            {
                const LeafType type = classify( facts );
                return type == LeafType::Unsupported && prop._pStateValue != nullptr ? LeafType::Codec : type;
            }

            /** @brief 칸의 잎(값, 시퀀스면 원소) 형식의 사실입니다. 프로퍼티의 묶음에서 읽는다 — 롤백 · 스냅샷마다 칸과 원소 수만큼 이름을 찾지 않는다. */
            static ReflectValueTypeInfo resolveLeafFacts( const TypeRegistry& registry, const PropertyInfo& prop, const bool bSequence )
            {
                return bSequence ? prop.resolveElementTypes( registry ) : prop.resolveValueTypes( registry );
            }

            /** @brief 칸이 싣는 시퀀스 래퍼입니다. 컨테이너가 아니면 nullptr, State 역할 밖(맵 · 집합 · 중첩)은 실을 수 없어 멈춘다(`PropertyInfo::findStateSequence`). */
            static const ISequenceContainerWrapper* findSequence( const TypeInfo& owner, const PropertyInfo& prop )
            {
                if ( prop._bIsContainer == SW_FALSE )
                    return nullptr;
                const ISequenceContainerWrapper* pSequence = prop.findStateSequence();
                if ( pSequence == nullptr )
                    stopForUnsupportedField( owner, prop );
                return pSequence;
            }

            [[noreturn]] static void stopForUnsupportedField( const TypeInfo& owner, const PropertyInfo& prop )
            {
                FatalFormat::reportFatalError( "state field '%#::%#' (%#) cannot be carried by StateIO::reflected - use a builtin with the State role (ReflectBuiltins.xxx), an enum, a reflected struct, "
                                               "a value type with its own state codec (StateIO::findStateValue) or a sequence of those, or take the field out of RuntimeState and carry it with io.value in serializeState; an object reference is a GameObjectReference, "
                                               "not a runtime handle",
                                               owner._fullyQualifiedName.c_str(), prop._name.c_str(), prop._typeName.c_str() );
            }

            /** @brief 이 깊이에서 싣는 칸인지 봅니다. 최상위는 상태 역할 칸만, 안쪽 구조체는 NoSave 가 아닌 칸 전부입니다. */
            static bool isCarried( const PropertyInfo& prop, const bool bStateRoleOnly )
            {
                if ( bStateRoleOnly )
                    return prop._metadata->hasFlag( PropertyMetadataFlag::RuntimeState );
                return prop._metadata->hasFlag( PropertyMetadataFlag::NoSave ) == false;
            }

            /** @brief 실을 수 없는 칸 하나입니다. @p pContext 가 있으면 오류로 적고(검증기 `validateStateLayout`), 없으면 멈춥니다(실제 저장 · 읽기). */
            static void reportUnsupportedField( const TypeInfo& owner, const PropertyInfo& prop, ValidationContext* pContext )
            {
                if ( pContext == nullptr )
                    stopForUnsupportedField( owner, prop );
                pContext->addError( "StateIO.UnsupportedStateField", "%#::%# (%#)", owner._fullyQualifiedName.c_str(), prop._name.c_str(), prop._typeName.c_str() );
            }

            /**
             * @brief 배치 해시의 정규 글을 씁니다. 칸마다 `이름:형식;`, 시퀀스는 `[원소]`, 구조체는 `{안쪽}` 입니다. 열거는 늘 int64 로 실려 기반 폭이 배치에 들지 않는다.
             * @details 칸 판정은 여기 하나다. 검증기(`validateStateLayout`)도 이 걷기를 @p pContext 와 함께 부르므로 판정이 두 벌로 갈라지지 않는다.
             */
            static void appendCanonical( const TypeRegistry& registry, const TypeInfo& type, const bool bStateRoleOnly, const uint32 depth, string& inoutCanonical,
                                         ValidationContext* pContext )
            {
                if ( constant::reflection::kValueLimits.allowsDepth( depth ) == false )
                {
                    if ( pContext == nullptr )
                        FatalFormat::reportFatalError( "state type '%#' nests reflected structs deeper than %# - a struct contains itself", type._fullyQualifiedName.c_str(), constant::reflection::kValueLimits._maxDepth );
                    pContext->addError( "StateIO.StateTypeTooDeep", "%# (%#)", type._fullyQualifiedName.c_str(), constant::reflection::kValueLimits._maxDepth );
                    return;
                }
                for ( const PropertyInfo& prop : type.getProperties() )
                {
                    if ( isCarried( prop, bStateRoleOnly ) == false )
                        continue;
                    inoutCanonical += prop._name.c_str();
                    inoutCanonical += ':';
                    const ISequenceContainerWrapper* pSequence = prop._bIsContainer == SW_TRUE ? prop.findStateSequence() : nullptr;
                    if ( prop._bIsContainer == SW_TRUE && pSequence == nullptr )
                    {
                        reportUnsupportedField( type, prop, pContext );
                        inoutCanonical += prop._typeName.c_str();
                        inoutCanonical += ';';
                        continue;
                    }
                    const hashed_string& leafType = pSequence != nullptr ? prop._container._elementTypeName : prop._typeName;
                    if ( pSequence != nullptr )
                        inoutCanonical += pSequence->isFixedSize() ? "[fixed " : "[";
                    if ( prop._bIsBitField == SW_TRUE )
                        inoutCanonical += "bit";
                    else
                        appendLeafCanonical( registry, type, prop, resolveLeafFacts( registry, prop, pSequence != nullptr ), leafType, depth, inoutCanonical, pContext );
                    if ( pSequence != nullptr )
                        inoutCanonical += ']';
                    inoutCanonical += ';';
                }
            }

            static void appendLeafCanonical( const TypeRegistry& registry, const TypeInfo& owner, const PropertyInfo& prop, const ReflectValueTypeInfo& facts, const hashed_string& leafType,
                                             const uint32 depth, string& inoutCanonical, ValidationContext* pContext )
            {
                const LeafType type = classifyField( prop, facts );
                if ( type == LeafType::Unsupported )
                    reportUnsupportedField( owner, prop, pContext );
                inoutCanonical += leafType.c_str();
                if ( type == LeafType::Struct )
                {
                    inoutCanonical += '{';
                    appendCanonical( registry, *facts._pType, false, depth + 1, inoutCanonical, pContext );
                    inoutCanonical += '}';
                }
            }

            /** @brief f32 · i32 Layout 값 하나를 성분마다 싣습니다. 성분 수는 Layout 의 멤버 수다(`ReflectBuiltinInfo::getBuiltinComponentCount`). */
            template <typename TElement>
            static void valueComponents( StateIO& io, const ReflectBuiltinIndex builtinIndex, void* pValue )
            {
                const uint8 count      = ReflectBuiltinInfo::getBuiltinComponentCount( builtinIndex );
                TElement*   pComponent = static_cast<TElement*>( pValue );
                for ( uint8 index = 0; index < count; ++index )
                {
                    io.value( pComponent[index] );
                }
            }

            static void valueEnum( StateIO& io, const EnumInfo& info, void* pValue )
            {
                int64 stored = info.readValueFromMemory( pValue );
                io.value( stored );
                if ( io.isReading() && io.validate( info.isDeclaredValue( stored ) ) ) // 열거자 밖 값은 거절한다(표식만 보는 isValidValue 로는 지나갔다)
                    info.writeValueToMemory( pValue, stored );
            }

            static void readInt2( Archive& archive, int2& outValue )
            {
                archive >> outValue._x;
                archive >> outValue._y;
            }

            static bool readRandom( Archive& archive, DeterministicRandom32& outRandom )
            {
                uint32 state = 0;
                archive >> state;
                if ( archive.isError() || state == 0 )
                    return false;
                outRandom.setSeed( state ); // 상태는 0 이 아니다 — 씨앗으로 다시 두면 같은 수열이 이어진다
                return true;
            }

            static bool readCountdown( Archive& archive, Countdown& outCountdown )
            {
                float32 remaining = 0.0f;
                archive >> remaining; // 유한하지 않은 값은 읽기가 오류로 남긴다(`readFiniteFloats`)
                if ( archive.isError() )
                    return false;
                outCountdown._remaining = remaining;
                return true;
            }
        };
    } // namespace

    void StateIO::objectID( uint64& inoutObjectID )
    {
        value( inoutObjectID );
        remapObjectID( inoutObjectID );
    }

    void StateIO::remapObjectID( uint64& inoutObjectID ) const
    {
        if ( inoutObjectID == 0 )
            return;
        // 판을 올려 읽으면 `_pArchive` 는 올린 바이트다 — 표와 기록은 원래 아카이브에 있다.
        if ( isReading() )
        {
            const ObjectIDRemap* const pRemap = _pSourceArchive->getObjectIDRemap();
            if ( pRemap != nullptr )
                inoutObjectID = pRemap->translate( inoutObjectID );
            return;
        }
        vector<uint64>* const pRecord = _pSourceArchive->getObjectIDRecord();
        if ( pRecord != nullptr )
            pRecord->push_back( inoutObjectID );
    }

    void StateIO::value( hashed_string& inoutName )
    {
        if ( isReading() )
        {
            (void)readName( *_pArchive, inoutName ); // 실패는 아카이브 오류에 남는다
            return;
        }
        writeName( *_pArchive, inoutName );
    }

    void StateIO::value( TagID& inoutTag )
    {
        declaredName( inoutTag );
    }

    void StateIO::value( FlagName& inoutFlag )
    {
        declaredName( inoutFlag );
    }

    void StateIO::rejectUndeclaredName( const hashed_string& name )
    {
        SW_LOG_ERROR_ID( "StateIO.UndeclaredName", "state names '%#', which no declaration table (*.tags.xml, *.flags.xml) declares - the state is not read", name.c_str() );
        fail();
    }

    void StateIO::value( string& inoutText )
    {
        if ( isReading() )
        {
            *_pArchive >> inoutText;
            return;
        }
        *_pArchive << string_view( inoutText );
    }

    void StateIO::value( int2& inoutValue )
    {
        if ( isReading() )
        {
            StateIOInternal::readInt2( *_pArchive, inoutValue );
            return;
        }
        writeInt2( *_pArchive, inoutValue );
    }

    void StateIO::value( Radians& inoutValue )
    {
        float32 radians = inoutValue.radians();
        value( radians );
        if ( isReading() )
            inoutValue = Radians::fromRadians( radians );
    }

    void StateIO::value( Duration& inoutValue )
    {
        int64 nanoseconds = inoutValue.toNanoseconds();
        value( nanoseconds );
        if ( isReading() )
            inoutValue = Duration::fromNanoseconds( nanoseconds );
    }

    void StateIO::value( Countdown& inoutCountdown )
    {
        if ( isReading() )
        {
            validate( StateIOInternal::readCountdown( *_pArchive, inoutCountdown ) );
            return;
        }
        writeCountdown( *_pArchive, inoutCountdown );
    }

    void StateIO::value( FixedStepTimer& inoutTimer )
    {
        if ( isReading() )
        {
            validate( readStepTimer( *_pArchive, inoutTimer ) );
            return;
        }
        writeStepTimer( *_pArchive, inoutTimer );
    }

    void StateIO::value( RateAccumulator& inoutAccumulator )
    {
        if ( isReading() )
        {
            validate( readRateAccumulator( *_pArchive, inoutAccumulator ) );
            return;
        }
        writeRateAccumulator( *_pArchive, inoutAccumulator );
    }

    void StateIO::valueRandom( DeterministicRandom32& inoutRandom )
    {
        if ( isReading() )
        {
            validate( StateIOInternal::readRandom( *_pArchive, inoutRandom ) );
            return;
        }
        writeRandom( *_pArchive, inoutRandom );
    }

    void StateIO::writeStateValue( const StateValueFunction pStateValue, const void* pValue, vector<uint8>& outBytes )
    {
        Archive bytes;
        {
            StateIO io( bytes );
            pStateValue( io, const_cast<void*>( pValue ) );
        }
        outBytes.insert( outBytes.end(), bytes.getData(), bytes.getData() + bytes.getSize() );
    }

    bool StateIO::readStateValue( const StateValueFunction pStateValue, void* pValue, const uint8* pData, const size_t size )
    {
        Archive bytes( pData, static_cast<uint64>( size ) );
        bool    bRead = false;
        {
            StateIO io( bytes );
            pStateValue( io, pValue );
            bRead = io.isOk();
        } // 판을 올려 읽었으면 남은 바이트가 이때 돌아온다
        return bRead && bytes.isOk() && bytes.getRemainingBytes() == 0;
    }

    StateIO::~StateIO()
    {
        if ( _pUpgradedArchive == nullptr )
            return;
        if ( _pUpgradedArchive->isError() )
        {
            _pSourceArchive->setError();
            return;
        }
        // 단계는 머리 뒤 남은 꼬리를 그대로 옮긴다 — 읽지 않고 남은 바이트는 원래 아카이브의 같은 꼬리다.
        (void)_pSourceArchive->setOffset( _pSourceArchive->getSize() - _pUpgradedArchive->getRemainingBytes() );
    }

    void StateIO::reportNotReverted( const utf8* pTypeName )
    {
        SW_LOG_ERROR_ID( "StateIO.StateNotReverted", "%#: a refused state was read halfway and the state before it cannot be read back", pTypeName );
    }

    void StateIO::header( const StateFormatDesc& format )
    {
        if ( isWriting() )
        {
            _pArchive->writeFormatHeader( format );
            return;
        }
        const expected<uint32> readVersion = _pArchive->readFormatVersion( format );
        if ( readVersion.has_value() == false )
        {
            if ( _pArchive->isOk() ) // 잘린 바이트는 다른 읽기처럼 말없이 거절한다
                SW_LOG_WARNING_ID( "StateIO.HeaderTagMismatch", "상태 머리의 표가 다른 형식이라 판을 알 수 없어 거절한다(올리지 않는다): %#", readVersion.error() );
            fail();
            return;
        }
        if ( *readVersion == format._version )
            return;
        // 옛 판 — 머리 뒤 바이트를 사슬로 올리고 그 바이트에서 이어 읽는다. 한 입구에서 두 번 올리는 일은 없다(안쪽 형식의 머리는 올린 바이트 안에서 다시 올린다).
        vector<uint8> bytes;
        readRemainingBytes( *_pArchive, bytes );
        if ( validate( FormatUpgradeStep::upgrade( format, *readVersion, bytes ) ) == false )
            return;
        continueFromBytes( bytes ); // 안쪽 형식이 올린 바이트 안에서 또 올렸으면 앞 버퍼는 이미 다 옮겼다
    }

    Archive StateIO::makeOwnedReadArchive( const vector<uint8>& bytes )
    {
        Archive archive;
        archive.writeBytes( bytes.data(), bytes.size() );
        archive.setReadModeAndResetPosition( true );
        return archive;
    }

    void StateIO::continueFromBytes( const vector<uint8>& bytes )
    {
        _pUpgradedArchive = make_unique<Archive>( makeOwnedReadArchive( bytes ) );
        _pArchive         = _pUpgradedArchive.get();
    }

    void StateIO::remainingBytes( vector<uint8>& inoutBytes )
    {
        if ( isReading() )
        {
            readRemainingBytes( *_pArchive, inoutBytes );
            return;
        }
        _pArchive->writeBytes( inoutBytes.data(), inoutBytes.size() );
    }

    void StateIO::readRemainingBytes( Archive& archive, vector<uint8>& outBytes )
    {
        const uint64 remaining = archive.getRemainingBytes();
        outBytes.clear();
        if ( remaining == 0 )
            return;
        const uint8* pBytes = archive.readBytesView( remaining );
        if ( pBytes != nullptr )
            outBytes.assign( pBytes, pBytes + remaining );
    }

    bool StateIO::upgradeSectionBody( const StateFormatDesc& format, uint32 fromVersion, Archive& inoutBody )
    {
        if ( fromVersion == format._version )
            return true;
        vector<uint8> bytes;
        Archive       body = inoutBody.makeReadView(); // 실패하면 받은 본문을 그대로 둔다
        readRemainingBytes( body, bytes );
        if ( FormatUpgradeStep::upgrade( format, fromVersion, bytes ) == false )
            return false;
        inoutBody = makeOwnedReadArchive( bytes );
        return true;
    }

    void StateIO::serializeCount( uint32 minBytesPerElement, uint32& inoutCount )
    {
        const uint32 count = listCount( minBytesPerElement, inoutCount );
        if ( isReading() && _pArchive->isOk() )
            inoutCount = count; // 실패는 아카이브 오류에 남고 칸은 건드리지 않는다
    }

    uint32 StateIO::listCount( uint32 minBytesPerElement, size_t writtenCount )
    {
        if ( isReading() )
        {
            const uint32 count = _pArchive->readCount( minBytesPerElement ); // 개수 거르기는 `ReadLimits::canHoldCount` 한 곳이다
            return _pArchive->isOk() ? count : 0u;
        }
        // 목록 크기를 잘라 쓰면 개수와 뒤에 쓴 원소가 어긋나 읽는 쪽이 원소를 개수로 읽는다.
        const optional<uint32> count = WriteLimits::narrowLength<uint32>( writtenCount );
        if ( count.has_value() == false )
        {
            _pArchive->setError();
            return 0;
        }
        *_pArchive << *count;
        return *count;
    }

    void StateIO::writeSection( Archive& outArchive, const StateFormatDesc& format, const Archive& body )
    {
        outArchive.writeFormatHeader( format );
        outArchive.writeSection( body.getData(), body.getSize() );
    }

    optional<StateIO::Section> StateIO::readSection( Archive& archive )
    {
        Section section;
        uint32  bodySize = 0;
        archive >> section._tag;
        archive >> section._version;
        archive >> bodySize;
        if ( archive.isError() || archive.hasBytesAvailable( bodySize ) == false )
        {
            archive.setError();
            return nullopt;
        }
        section._body = archive.readSubArchive( bodySize );
        if ( section._body.isOk() == false )
            return nullopt;
        return section;
    }

    bool StateIO::readExpectedSection( Archive& archive, const StateFormatDesc& format, Archive& outBody )
    {
        optional<Section> section = readSection( archive );
        if ( section.has_value() == false || section->_tag != format._tag )
            return false;
        outBody = std::move( section->_body );
        return upgradeSectionBody( format, section->_version, outBody );
    }

    void StateIO::writeName( Archive& outArchive, const hashed_string& name )
    {
        // 빈 이름은 빈 글로 쓴다(`view()` 는 빈 이름이면 빈 글이다 — "None" 을 쓰면 읽을 때 "None" 이라는 이름으로 볼 쪽이 생긴다).
        outArchive << name.view();
    }

    bool StateIO::readName( Archive& archive, hashed_string& outName )
    {
        string text;
        archive >> text;
        if ( archive.isError() )
            return false;
        outName = text.empty() ? hashed_string{} : hashed_string( text );
        return true;
    }

    void StateIO::writeInt2( Archive& outArchive, const int2& value )
    {
        outArchive << value._x;
        outArchive << value._y;
    }

    void StateIO::writeRandom( Archive& outArchive, const DeterministicRandom32& random )
    {
        outArchive << random.getState();
    }

    void StateIO::writeStepTimer( Archive& outArchive, const FixedStepTimer& timer )
    {
        outArchive << timer.getAccumulator();
    }

    bool StateIO::readStepTimer( Archive& archive, FixedStepTimer& inoutTimer )
    {
        float32 accumulator = 0.0f;
        archive >> accumulator;
        return archive.isError() == false && inoutTimer.restoreAccumulator( accumulator );
    }

    void StateIO::writeCountdown( Archive& outArchive, const Countdown& countdown )
    {
        outArchive << countdown._remaining;
    }

    void StateIO::writeRateAccumulator( Archive& outArchive, const RateAccumulator& accumulator )
    {
        outArchive << accumulator._fraction;
    }

    bool StateIO::readRateAccumulator( Archive& archive, RateAccumulator& outAccumulator )
    {
        float32 fraction = 0.0f;
        archive >> fraction;
        // 정수가 된 몫은 그때그때 빼 간다. 터무니없는 값은 `takeOne` 고리가 끝나지 않는다(1e30 - 1 == 1e30). NaN 은 비교가 모두 거짓이라 범위 안쪽 비교로 거른다.
        const bool bUnitFraction = 0.0f <= fraction && fraction < 1.0f;
        if ( archive.isError() || bUnitFraction == false )
            return false;
        outAccumulator._fraction = fraction;
        return true;
    }

    // 내장 표 줄은 표의 역할 · Layout 으로만 실린다(`classifyBuiltin`). 생성 코드는 내장 줄 잎에 값 코덱을 묶지 않고(`CodeGenerator::needsStateValue`),
    // 파서는 State 역할 없는 줄을 상태 칸으로 받지 않는다. 그래서 내장 줄 형식에 단 상태 코덱은 어느 길로도 닿지 않는다.
    // 시뮬레이션이 내주는 번호처럼 상태에 실을 값은 표 밖의 종류별 형식에 코덱을 둔다(RTS 키트 `RTSUnitID`). `sizeof` 는 형식이 완전한지 본다(불완전하면 코덱 판정이 늘 거짓이다).
#define SW_REFLECT_BUILTIN_TYPE( CanonicalName, CppType, ... )                             \
    static_assert( sizeof( CppType ) > 0 && StateIO::findStateValue<CppType>() == nullptr, \
                   "ReflectBuiltins.xxx 의 내장 줄 '" #CanonicalName "' 형식에 상태 코덱이 있다 - 생성 코드가 묶지 않으니 표 밖의 종류별 형식으로 감싸 그 형식에 코덱을 둔다" );
#include "Core/ReflectionSchema/ReflectBuiltins.xxx"
#undef SW_REFLECT_BUILTIN_TYPE

    const TypeInfo& StateIO::requireReflectedType( const hashed_string& fullyQualifiedName )
    {
        // 레지스트리를 이름으로 바로 찾는다 — `StaticType()` 은 DLL 밖으로 내보내지 않은 키트 타입에서 링크가 깨진다(`LayoutSerializer::findSchema` 과 같은 까닭).
        const TypeInfo* pType = TypeLookupCache{}.find( fullyQualifiedName );
        if ( pType == nullptr )
            FatalFormat::reportFatalError( "StateIO::reflected: '%#' is not a registered reflected type - add REFLECT() and REFLECT_BODY() or check the reflection generation", fullyQualifiedName.c_str() );
        return *pType;
    }

    uint64 StateIO::computeReflectedLayoutHash( const TypeInfo& type )
    {
        string canonical;
        StateIOInternal::appendCanonical( engine::EngineScopeUtil::getSubsystem<TypeRegistry>(), type, true, 0, canonical, nullptr );
        return LayoutSerializer::computeSchemaHash( StateIOInternal::kLayoutRuleVersion, canonical, {} );
    }

    void StateIO::validateStateLayout( const TypeInfo& type, ValidationContext& context )
    {
        (void)describeReflectedLayout( type, true, context );
    }

    string StateIO::describeReflectedLayout( const TypeInfo& type, const bool bStateRoleOnly, ValidationContext& context )
    {
        string canonical;
        StateIOInternal::appendCanonical( engine::EngineScopeUtil::getSubsystem<TypeRegistry>(), type, bStateRoleOnly, 0, canonical, &context );
        return canonical;
    }

    uint64 StateIO::findReflectedLayoutHash( const TypeInfo& type )
    {
        struct LayoutSlot
        {
            uint32 _generation{ 0 };
            uint64 _layoutHash{ 0 };
        };
        thread_local unordered_map<const TypeInfo*, LayoutSlot> t_mapLayoutSlot;
        const uint32                                            generation = TypeRegistry::getGeneration();
        LayoutSlot&                                             slot       = t_mapLayoutSlot[&type];
        if ( slot._generation != generation || generation == 0 )
        {
            slot._generation = generation;
            slot._layoutHash = computeReflectedLayoutHash( type );
        }
        return slot._layoutHash;
    }

    void StateIO::writeReflectedHeader( const TypeInfo& type, const uint64 layoutHash, Archive& outArchive )
    {
        outArchive << type._metadata->getVersion();
        outArchive << layoutHash;
    }

    void StateIO::reflectedObject( const TypeInfo& type, void* pObject, const uint64 layoutHash )
    {
        const uint32 version = type._metadata->getVersion();
        if ( isWriting() )
        {
            writeReflectedHeader( type, layoutHash, *_pArchive );
            reflectedProperties( type, pObject, true, 0 );
            return;
        }
        uint32 readVersion    = 0;
        uint64 readLayoutHash = 0;
        *_pArchive >> readVersion;
        *_pArchive >> readLayoutHash;
        if ( validate( _pArchive->isOk() ) == false )
            return;
        if ( readVersion == version && readLayoutHash != layoutHash )
        {
            SW_LOG_ERROR_ID( "StateIO.ReflectedLayoutChanged",
                             "state of %# (version %#) was written with another field layout - a RuntimeState field was added, removed, renamed, retyped or moved without "
                             "raising REFLECT( Version ); refused instead of read wrong",
                             type._fullyQualifiedName.c_str(), version );
            fail();
            return;
        }
        if ( readVersion != version )
        {
            // 옛 판 — 머리 뒤 바이트를 그 타입의 패치 사슬로 올리고 거기서 이어 읽는다(`header` 와 같은 길).
            vector<uint8> bytes;
            readRemainingBytes( *_pArchive, bytes );
            FormatUpgradeStep::Payload payload = FormatUpgradeStep::Payload::forReflectedType( bytes );
            if ( validate( FormatUpgradeStep::upgrade( type._fullyQualifiedName.c_str(), readVersion, version, payload ) ) == false )
                return;
            continueFromBytes( bytes );
        }
        reflectedProperties( type, pObject, true, 0 );
        if ( isOk() )
        {
            SerializePostReadEntry::apply( type._fullyQualifiedName.view(), pObject );
            validate( PropertyConstraints::isEveryReadValueAccepted( type, ObjectAddress{ pObject } ) ); // 범위와 읽기 검사 — 손 io.check 처럼 로그 없이 거절한다
        }
    }

    void StateIO::reflectedDerived( const TypeInfo& dynamicType, const hashed_string& staticFullyQualifiedName, void* pObject )
    {
        if ( dynamicType.isDerivedFrom( staticFullyQualifiedName ) == false )
        {
            FatalFormat::reportFatalError( "StateIO::reflectedAs: '%#' is not '%#' or derived from it - the fields would be read at another type's offsets", dynamicType._fullyQualifiedName.c_str(),
                                           staticFullyQualifiedName.c_str() );
        }
        reflectedObject( dynamicType, pObject, findReflectedLayoutHash( dynamicType ) );
    }

    void StateIO::reflectedProperties( const TypeInfo& type, void* pObject, const bool bStateRoleOnly, const uint32 depth )
    {
        using Internal               = StateIOInternal;
        using LeafType               = Internal::LeafType;
        const TypeRegistry& registry = engine::EngineScopeUtil::getSubsystem<TypeRegistry>();
        if ( constant::reflection::kValueLimits.allowsDepth( depth ) == false )
        {
            fail();
            return;
        }

        // 잎 하나(칸 값 또는 시퀀스 원소)를 싣는다. 형식의 사실(@p facts)과 종류(@p type)는 칸마다 한 번 푼다 — 시퀀스 원소마다 이름을 다시 맞추지 않는다.
        auto valueLeaf = [&]( const PropertyInfo& prop, const ReflectValueTypeInfo& facts, const LeafType leafType, void* pValue )
        {
            switch ( leafType )
            {
                case LeafType::Bool:
                {
                    uint8 stored = *static_cast<bool*>( pValue ) ? SW_TRUE : SW_FALSE;
                    flag( stored );
                    *static_cast<bool*>( pValue ) = stored == SW_TRUE;
                    return;
                }
                case LeafType::Number:
                {
                    Internal::findValueNumber( facts._builtinIndex )( *this, pValue );
                    return;
                }
                case LeafType::Float32s:
                {
                    Internal::valueComponents<float32>( *this, facts._builtinIndex, pValue );
                    return;
                }
                case LeafType::Int32s:
                {
                    Internal::valueComponents<int32>( *this, facts._builtinIndex, pValue );
                    return;
                }
                case LeafType::String:
                {
                    value( *static_cast<string*>( pValue ) );
                    return;
                }
                case LeafType::Name:
                {
                    value( *static_cast<hashed_string*>( pValue ) );
                    return;
                }
                case LeafType::Duration:
                {
                    value( *static_cast<Duration*>( pValue ) );
                    return;
                }
                case LeafType::Tag:
                {
                    value( *static_cast<TagID*>( pValue ) );
                    return;
                }
                case LeafType::Enum:
                {
                    Internal::valueEnum( *this, *facts._pEnum, pValue );
                    return;
                }
                case LeafType::Struct:
                {
                    reflectedProperties( *facts._pType, pValue, false, depth + 1 );
                    if ( isReading() && isOk() )
                        SerializePostReadEntry::apply( facts._pType->_fullyQualifiedName.view(), pValue ); // 반사 직렬화기의 읽기 끝과 같은 불변식(태그 목록 정렬)
                    return;
                }
                case LeafType::Codec:
                {
                    prop._pStateValue( *this, pValue );
                    return;
                }
                case LeafType::Unsupported:
                {
                    break;
                }
            }
            Internal::stopForUnsupportedField( type, prop );
        };

        // 잇닿은 비트필드 깃발은 8 개까지 한 바이트에 선언 순서대로(낮은 비트부터) 싣는다 — 언리얼 bitfield bool UPROPERTY 와 같은 자리이고 손 본문이 깃발을 한 바이트로 묶던 모양이다.
        constexpr uint8     kBitsPerByte = 8;
        const PropertyInfo* arrBitRun[kBitsPerByte]{};
        uint8               bitRunCount = 0;
        auto                flushBitRun = [&]
        {
            if ( bitRunCount == 0 )
                return;
            uint8 packed = 0;
            for ( uint8 bitIndex = 0; isWriting() && bitIndex < bitRunCount; ++bitIndex )
            {
                packed = static_cast<uint8>( packed | ( arrBitRun[bitIndex]->getValue<bool>( pObject ) ? 1u << bitIndex : 0u ) );
            }
            value( packed );
            if ( isReading() && validate( ( packed >> bitRunCount ) == 0 ) ) // 칸이 없는 높은 비트가 선 바이트는 다른 배치다
            {
                for ( uint8 bitIndex = 0; bitIndex < bitRunCount; ++bitIndex )
                {
                    arrBitRun[bitIndex]->setValue<bool>( pObject, ( ( packed >> bitIndex ) & 1u ) != 0 );
                }
            }
            bitRunCount = 0;
        };

        for ( const PropertyInfo& prop : type.getProperties() )
        {
            if ( Internal::isCarried( prop, bStateRoleOnly ) == false )
                continue;
            if ( prop._bIsBitField == SW_TRUE )
            {
                arrBitRun[bitRunCount++] = &prop;
                if ( bitRunCount == kBitsPerByte )
                    flushBitRun();
                if ( isOk() == false )
                    return;
                continue;
            }
            flushBitRun();
            if ( isOk() == false )
                return;
            if ( const ISequenceContainerWrapper* pSequence = Internal::findSequence( type, prop ) )
            {
                void*  pContainer   = prop.getRawPointer( pObject );
                uint32 elementCount = static_cast<uint32>( pSequence->getSize( pContainer ) );
                if ( pSequence->isFixedSize() )
                {
                    expect( elementCount ); // 고정 배열은 자라지 않는다 — 다른 길이는 다른 배치다
                }
                else
                {
                    serializeCount( 1, elementCount );
                    if ( isOk() && isReading() )
                        pSequence->clear( pContainer );
                }
                const ReflectValueTypeInfo elementFacts = Internal::resolveLeafFacts( registry, prop, true );
                const LeafType             elementType  = Internal::classifyField( prop, elementFacts );
                // 원소는 읽는 만큼만 만든다 — 개수를 먼저 믿고 다 만들면 망가진 개수 하나가 남은 바이트 × 원소 크기만큼 메모리를 잡는다(원소의 최소 바이트를 손으로 적던 자리).
                const bool bGrowWhileReading = isReading() && pSequence->isFixedSize() == false;
                for ( uint32 index = 0; index < elementCount && isOk(); ++index )
                {
                    if ( bGrowWhileReading )
                    {
                        pSequence->addDefaultElement( pContainer );
                        if ( validate( index < pSequence->getSize( pContainer ) ) == false ) // optional 은 둘째 원소를 담을 곳이 없다(getElement 가 nullptr)
                            break;
                    }
                    valueLeaf( prop, elementFacts, elementType, pSequence->getElement( pContainer, index ) );
                }
            }
            else
            {
                const ReflectValueTypeInfo valueFacts = Internal::resolveLeafFacts( registry, prop, false );
                valueLeaf( prop, valueFacts, Internal::classifyField( prop, valueFacts ), prop.getRawPointer( pObject ) );
            }
            if ( isOk() == false )
                return;
        }
        flushBitRun();
    }
} // namespace sw

#include "StateIO.cpp.gen.inl"
