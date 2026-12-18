#include "pch.h"

#include "Core/Base/Duration.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Container/SlotHandle.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Log/Logger.h"
#include "Core/Math/Color.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/PackedValues.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/TagID.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Serialization/Format/FormatUpgradeStep.h"
#include "Engine/Serialization/Layout/LayoutSerializer.h"
#include "Engine/Serialization/Serializer/PropertyConstraints.h"
#include "Engine/Serialization/Serializer/SerializePostReadEntry.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Foundation/Object/ComponentHandle.h"
#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/EnumInfo.h"
#include "Foundation/Reflection/ReflectPropertyVisitor.h"
#include "Foundation/Reflection/ReflectValueBinding.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeRegistry.h"

// `StateIO::reflected` — 리플렉션 상태 칸을 선언에서 싣는다. 바이트 약속은 `StateIO` 의 칸 함수 그대로라 손 본문과 섞여도 같은 아카이브다.
namespace sw
{
    namespace
    {
        struct StateIOReflectedInternal
        {
            /** @brief 칸 배치 해시의 규칙 판입니다. 잎 인코딩(열거를 int64 로, 시퀀스 개수를 uint32 로, 잇닿은 비트필드를 한 바이트로 …)을 바꾸면 올려 모든 배치 해시를 바꾼다. */
            static constexpr uint32 kLayoutRuleVersion = 0;

            /**
             * @brief 잎 칸의 종류입니다. 칸마다 한 번 가른다.
             * @details 내장 타입은 `ReflectBuiltins.xxx` 의 State 역할 · Layout 이 정한다 — num 은 그 타입 그대로(`StateIO::value`), f32 · i32 는 성분마다,
             *          none 은 아래 손 처리기(bool · string · hashed_string)다. 바이트는 옛 이름 표 때와 같다(float 벡터 · int2 는 성분 순서 그대로).
             *          오브젝트 핸들은 싣지 않는다 — 이 바이트는 세이브에도 실리는데(`ComponentStateCodec`) 핸들은 런타임 id 라 다른 실행에서 남의 오브젝트를 가리킨다. 컴포넌트의
             *          핸들 PROPERTY 는 씬 오브젝트 스냅샷이 파일 id 로 옮기고(`ObjectStateBatch`), 상태 바이트에 들 참조는 `SceneObjectReference`(씬 GUID + 파일 id)로 적는다.
             */
            enum class LeafKind : uint8
            {
                Unsupported,
                Bool,
                Number,   ///< num Layout — `kArrValueNumber` 의 그 타입 칸
                Float32s, ///< f32 Layout — float32 를 성분 수만큼
                Int32s,   ///< i32 Layout — int32 를 성분 수만큼
                String,
                Name,
                Duration, ///< 시간 길이 — int64 나노초
                Tag,      ///< 태그 — 표 철자(`StateIO::declaredName`)
                Enum,
                Struct,
                Codec, ///< 값 형식이 낸 상태 코덱(`PropertyInfo::_pStateValue`)
            };

            using ValueNumberFn = void ( * )( StateIO& io, void* pValue );

            template <typename T>
            static void valueNumber( StateIO& io, void* pValue )
            {
                io.value( *static_cast<T*>( pValue ) );
            }

            /** @brief State 역할인 num 줄이면 그 타입의 칸 함수, 아니면 nullptr 입니다. 산술이 아닌 타입은 `valueNumber<T>` 를 인스턴스화하지 않는다. */
            template <typename T, bool bNumber>
            static constexpr ValueNumberFn pickValueNumber()
            {
                if constexpr ( bNumber )
                    return &valueNumber<T>;
                else
                    return nullptr;
            }

            /** @brief num 줄마다 칸 함수입니다. 순서는 `ReflectBuiltinIndex` 입니다. */
            static ValueNumberFn findValueNumber( const ReflectBuiltinIndex builtinIndex )
            {
                static constexpr ValueNumberFn kArrValueNumber[] = {
#define SW_REFLECT_BUILTIN_TYPE( Canon, CppType, ... ) pickValueNumber<CppType, ReflectBuiltinTraitTable::get( ReflectBuiltinIndex::k##Canon ).isStateNumber()>(),
#include "Foundation/Reflection/ReflectBuiltins.xxx"
#undef SW_REFLECT_BUILTIN_TYPE
                };
                return builtinIndex < ReflectBuiltinIndex::kCount ? kArrValueNumber[static_cast<size_t>( builtinIndex )] : nullptr;
            }

            static LeafKind classifyBuiltin( const ReflectBuiltinIndex builtinIndex )
            {
                const ReflectBuiltinTraits traits = ReflectBuiltinTraitTable::get( builtinIndex );
                if ( traits.hasRole( ReflectBuiltinRole::State ) == false )
                    return LeafKind::Unsupported;
                switch ( traits._layout )
                {
                    case ReflectBuiltinLayout::Number:
                        return LeafKind::Number;
                    case ReflectBuiltinLayout::Float32:
                        return LeafKind::Float32s;
                    case ReflectBuiltinLayout::Int32:
                        return LeafKind::Int32s;
                    case ReflectBuiltinLayout::Angle: // State 가 아니다(`ReflectBuiltinTraitTable::isStateCarried`)
                    case ReflectBuiltinLayout::Ticks:
                        return LeafKind::Unsupported;
                    case ReflectBuiltinLayout::None:
                        break;
                }
                switch ( builtinIndex ) // 손 처리기 — `ReflectBuiltinTraitTable::hasStateHandHandler` 의 줄에서 오브젝트 핸들만 뺀다(상태 해시는 싣는다)
                {
                    case ReflectBuiltinIndex::kbool:
                        return LeafKind::Bool;
                    case ReflectBuiltinIndex::kstring:
                        return LeafKind::String;
                    case ReflectBuiltinIndex::khashed_string:
                        return LeafKind::Name;
                    case ReflectBuiltinIndex::kDuration:
                        return LeafKind::Duration;
                    case ReflectBuiltinIndex::kTagID:
                        return LeafKind::Tag;
                    default:
                        return LeafKind::Unsupported;
                }
            }

            static LeafKind classify( const ReflectValueFacts& facts )
            {
                if ( facts._builtinIndex != ReflectBuiltinIndex::kNone )
                    return classifyBuiltin( facts._builtinIndex );
                if ( facts._pEnum != nullptr )
                    return LeafKind::Enum;
                return facts.findStructType() != nullptr ? LeafKind::Struct : LeafKind::Unsupported;
            }

            /** @brief 칸 @p prop 의 잎 종류입니다. 표 · 열거 · 반사 구조체가 아니면 값 형식의 코덱을 본다. */
            static LeafKind classifyField( const PropertyInfo& prop, const ReflectValueFacts& facts )
            {
                const LeafKind kind = classify( facts );
                return kind == LeafKind::Unsupported && prop._pStateValue != nullptr ? LeafKind::Codec : kind;
            }

            /** @brief 칸의 잎(값, 시퀀스면 원소) 형식의 사실입니다. 프로퍼티의 묶음에서 읽는다 — 롤백 · 스냅샷마다 칸과 원소 수만큼 이름을 찾지 않는다. */
            static ReflectValueFacts resolveLeafFacts( const TypeRegistry& registry, const PropertyInfo& prop, const bool bSequence )
            {
                return bSequence ? prop.resolveElementFacts( registry ) : prop.resolveValueFacts( registry );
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
                reportFatalError( "state field '%#::%#' (%#) cannot be carried by StateIO::reflected - use a builtin with the State role (ReflectBuiltins.xxx), an enum, a reflected struct, "
                                  "a value type with its own state codec (StateIO::findStateValue) or a sequence of those, or take the field out of RuntimeState and carry it with io.value in serializeState; an object reference is a SceneObjectReference, "
                                  "not a runtime handle",
                                  owner._fullyQualifiedName.c_str(), prop._name.c_str(), prop._typeName.c_str() );
            }

            /** @brief 이 깊이에서 싣는 칸인지 봅니다. 최상위는 상태 역할 칸만, 안쪽 구조체는 Transient 가 아닌 칸 전부입니다. */
            static bool isCarried( const PropertyInfo& prop, const bool bStateRoleOnly )
            {
                if ( bStateRoleOnly )
                    return prop._metadata->_bRuntimeState == SW_TRUE;
                return prop._metadata->_bTransient == SW_FALSE;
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
                        reportFatalError( "state type '%#' nests reflected structs deeper than %# - a struct contains itself", type._fullyQualifiedName.c_str(), constant::reflection::kValueLimits._maxDepth );
                    pContext->addError( "StateIO.StateTypeTooDeep", "%# (%#)", type._fullyQualifiedName.c_str(), constant::reflection::kValueLimits._maxDepth );
                    return;
                }
                for ( const PropertyInfo& prop : type.getPropertiesWithBase() )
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
                    const hashed_string& leafType = pSequence != nullptr ? prop._elementTypeName : prop._typeName;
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

            static void appendLeafCanonical( const TypeRegistry& registry, const TypeInfo& owner, const PropertyInfo& prop, const ReflectValueFacts& facts, const hashed_string& leafType,
                                             const uint32 depth, string& inoutCanonical, ValidationContext* pContext )
            {
                const LeafKind kind = classifyField( prop, facts );
                if ( kind == LeafKind::Unsupported )
                    reportUnsupportedField( owner, prop, pContext );
                inoutCanonical += leafType.c_str();
                if ( kind == LeafKind::Struct )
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
                if ( io.isReading() && io.check( info.isDeclaredValue( stored ) ) ) // 열거자 밖 값은 거절한다(표식만 보는 isValidValue 로는 지나갔다)
                    info.writeValueToMemory( pValue, stored );
            }
        };
    } // namespace

    // 내장 표 줄은 표의 역할 · Layout 으로만 실린다(`classifyBuiltin`). 생성 코드는 내장 줄 잎에 값 코덱을 묶지 않고(`CodeGenerator::needsStateValue`),
    // 파서는 State 역할 없는 줄을 상태 칸으로 받지 않는다. 그래서 내장 줄 형식에 단 상태 코덱은 어느 길로도 닿지 않는다.
    // 시뮬레이션이 내주는 번호처럼 상태에 실을 값은 표 밖의 종류별 형식에 코덱을 둔다(RTS 키트 `RTSUnitID`). `sizeof` 는 형식이 완전한지 본다(불완전하면 코덱 판정이 늘 거짓이다).
#define SW_REFLECT_BUILTIN_TYPE( Canon, CppType, ... )                                     \
    static_assert( sizeof( CppType ) > 0 && StateIO::findStateValue<CppType>() == nullptr, \
                   "ReflectBuiltins.xxx 의 내장 줄 '" #Canon "' 형식에 상태 코덱이 있다 - 생성 코드가 묶지 않으니 표 밖의 종류별 형식으로 감싸 그 형식에 코덱을 둔다" );
#include "Foundation/Reflection/ReflectBuiltins.xxx"
#undef SW_REFLECT_BUILTIN_TYPE

    const TypeInfo& StateIO::requireReflectedType( const hashed_string& fqn )
    {
        // 레지스트리를 이름으로 바로 찾는다 — `StaticType()` 은 DLL 밖으로 내보내지 않은 키트 타입에서 링크가 깨진다(`LayoutSerializer::findSchema` 과 같은 까닭).
        const TypeInfo* pType = TypeLookupCache{}.find( fqn );
        if ( pType == nullptr )
            reportFatalError( "StateIO::reflected: '%#' is not a registered reflected type - add REFLECT() and REFLECT_BODY() or check the reflection generation", fqn.c_str() );
        return *pType;
    }

    uint64 StateIO::computeReflectedLayoutHash( const TypeInfo& type )
    {
        string canonical;
        StateIOReflectedInternal::appendCanonical( engine::getSubsystem<TypeRegistry>(), type, true, 0, canonical, nullptr );
        return LayoutSerializer::computeSchemaHash( StateIOReflectedInternal::kLayoutRuleVersion, canonical, {} );
    }

    void StateIO::validateStateLayout( const TypeInfo& type, ValidationContext& context )
    {
        (void)describeReflectedLayout( type, true, context );
    }

    string StateIO::describeReflectedLayout( const TypeInfo& type, const bool bStateRoleOnly, ValidationContext& context )
    {
        string canonical;
        StateIOReflectedInternal::appendCanonical( engine::getSubsystem<TypeRegistry>(), type, bStateRoleOnly, 0, canonical, &context );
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

    void StateIO::writeReflectedHeader( const TypeInfo& type, Archive& outArchive )
    {
        outArchive << type._metadata->getVersion();
        outArchive << findReflectedLayoutHash( type );
    }

    void StateIO::reflectedObject( const TypeInfo& type, void* pObject, const uint64 layoutHash )
    {
        const uint32 version = type._metadata->getVersion();
        if ( isWriting() )
        {
            *_pArchive << version;
            *_pArchive << layoutHash; // 머리 모양은 writeReflectedHeader 와 같다(해시는 부른 쪽이 캐시에서 넘겼다)
            reflectedProperties( type, pObject, true, 0 );
            return;
        }
        uint32 readVersion    = 0;
        uint64 readLayoutHash = 0;
        *_pArchive >> readVersion;
        *_pArchive >> readLayoutHash;
        if ( check( _pArchive->isOk() ) == false )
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
            FormatUpgradePayload payload = FormatUpgradePayload::forReflectedType( bytes );
            if ( check( FormatUpgradeStep::upgrade( type._fullyQualifiedName.c_str(), readVersion, version, payload ) ) == false )
                return;
            unique_ptr<Archive> pUpgraded = make_unique<Archive>();
            pUpgraded->writeBytes( bytes.data(), bytes.size() );
            pUpgraded->setReadModeAndResetPosition( true );
            _pUpgradedArchive = std::move( pUpgraded );
            _pArchive         = _pUpgradedArchive.get();
        }
        reflectedProperties( type, pObject, true, 0 );
        if ( isOk() )
        {
            SerializePostReadEntry::apply( type._fullyQualifiedName.view(), pObject );
            check( PropertyConstraints::isEveryReadValueAccepted( type, ObjectAddress{ pObject } ) ); // 범위와 읽기 검사 — 손 io.check 처럼 로그 없이 거절한다
        }
    }

    void StateIO::reflectedDerived( const TypeInfo& dynamicType, const hashed_string& staticFqn, void* pObject )
    {
        if ( dynamicType.isDerivedFrom( staticFqn ) == false )
        {
            reportFatalError( "StateIO::reflectedAs: '%#' is not '%#' or derived from it - the fields would be read at another type's offsets", dynamicType._fullyQualifiedName.c_str(),
                              staticFqn.c_str() );
        }
        reflectedObject( dynamicType, pObject, findReflectedLayoutHash( dynamicType ) );
    }

    void StateIO::reflectedProperties( const TypeInfo& type, void* pObject, const bool bStateRoleOnly, const uint32 depth )
    {
        using Internal               = StateIOReflectedInternal;
        using LeafKind               = Internal::LeafKind;
        const TypeRegistry& registry = engine::getSubsystem<TypeRegistry>();
        if ( constant::reflection::kValueLimits.allowsDepth( depth ) == false )
        {
            fail();
            return;
        }

        // 잎 하나(칸 값 또는 시퀀스 원소)를 싣는다. 형식의 사실(@p facts)과 종류(@p kind)는 칸마다 한 번 푼다 — 시퀀스 원소마다 이름을 다시 맞추지 않는다.
        auto valueLeaf = [&]( const PropertyInfo& prop, const ReflectValueFacts& facts, const LeafKind kind, void* pValue )
        {
            switch ( kind )
            {
                case LeafKind::Bool:
                {
                    uint8 stored = *static_cast<bool*>( pValue ) ? SW_TRUE : SW_FALSE;
                    flag( stored );
                    *static_cast<bool*>( pValue ) = stored == SW_TRUE;
                    return;
                }
                case LeafKind::Number:
                {
                    Internal::findValueNumber( facts._builtinIndex )( *this, pValue );
                    return;
                }
                case LeafKind::Float32s:
                {
                    Internal::valueComponents<float32>( *this, facts._builtinIndex, pValue );
                    return;
                }
                case LeafKind::Int32s:
                {
                    Internal::valueComponents<int32>( *this, facts._builtinIndex, pValue );
                    return;
                }
                case LeafKind::String:
                {
                    value( *static_cast<string*>( pValue ) );
                    return;
                }
                case LeafKind::Name:
                {
                    value( *static_cast<hashed_string*>( pValue ) );
                    return;
                }
                case LeafKind::Duration:
                {
                    value( *static_cast<Duration*>( pValue ) );
                    return;
                }
                case LeafKind::Tag:
                {
                    value( *static_cast<TagID*>( pValue ) );
                    return;
                }
                case LeafKind::Enum:
                {
                    Internal::valueEnum( *this, *facts._pEnum, pValue );
                    return;
                }
                case LeafKind::Struct:
                {
                    reflectedProperties( *facts._pType, pValue, false, depth + 1 );
                    if ( isReading() && isOk() )
                        SerializePostReadEntry::apply( facts._pType->_fullyQualifiedName.view(), pValue ); // 반사 직렬화기의 읽기 끝과 같은 불변식(태그 목록 정렬)
                    return;
                }
                case LeafKind::Codec:
                {
                    prop._pStateValue( *this, pValue );
                    return;
                }
                case LeafKind::Unsupported:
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
        auto                flushBitRun = [&]()
        {
            if ( bitRunCount == 0 )
                return;
            uint8 packed = 0;
            for ( uint8 bitIndex = 0; isWriting() && bitIndex < bitRunCount; ++bitIndex )
            {
                packed = static_cast<uint8>( packed | ( arrBitRun[bitIndex]->getValue<bool>( pObject ) ? 1u << bitIndex : 0u ) );
            }
            value( packed );
            if ( isReading() && check( ( packed >> bitRunCount ) == 0 ) ) // 칸이 없는 높은 비트가 선 바이트는 다른 배치다
            {
                for ( uint8 bitIndex = 0; bitIndex < bitRunCount; ++bitIndex )
                {
                    arrBitRun[bitIndex]->setValue<bool>( pObject, ( ( packed >> bitIndex ) & 1u ) != 0 );
                }
            }
            bitRunCount = 0;
        };

        for ( const PropertyInfo& prop : type.getPropertiesWithBase() )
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
                    count( 1, elementCount );
                    if ( isOk() && isReading() )
                        pSequence->clear( pContainer );
                }
                const ReflectValueFacts elementFacts = Internal::resolveLeafFacts( registry, prop, true );
                const LeafKind          elementKind  = Internal::classifyField( prop, elementFacts );
                // 원소는 읽는 만큼만 만든다 — 개수를 먼저 믿고 다 만들면 망가진 개수 하나가 남은 바이트 × 원소 크기만큼 메모리를 잡는다(원소의 최소 바이트를 손으로 적던 자리).
                const bool bGrowWhileReading = isReading() && pSequence->isFixedSize() == false;
                for ( uint32 index = 0; index < elementCount && isOk(); ++index )
                {
                    if ( bGrowWhileReading )
                    {
                        pSequence->addElementDefault( pContainer );
                        if ( check( index < pSequence->getSize( pContainer ) ) == false ) // optional 은 둘째 원소를 담을 곳이 없다(getElement 가 nullptr)
                            break;
                    }
                    valueLeaf( prop, elementFacts, elementKind, pSequence->getElement( pContainer, index ) );
                }
            }
            else
            {
                const ReflectValueFacts valueFacts = Internal::resolveLeafFacts( registry, prop, false );
                valueLeaf( prop, valueFacts, Internal::classifyField( prop, valueFacts ), prop.getRawPointer( pObject ) );
            }
            if ( isOk() == false )
                return;
        }
        flushBitRun();
    }

} // namespace sw
