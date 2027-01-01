#include "pch.h"

#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/DynamicBitset.h"
#include "Core/Container/EnumArray.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Math/BitUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/ReflectionSchema/ReflectionConstants.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Serialization/ReadLimits.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Layout/LayoutFieldCodec.h"
#include "Engine/Data/Serialization/Layout/LayoutFieldDesc.h"
#include "Engine/Data/Serialization/Layout/LayoutSchemaMigration.h"
#include "Engine/Data/Serialization/Serializer/SerializePostReadEntry.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct LayoutSerializerInternal
        {
            /** @brief 의존 확인이 따라 내려가는 깊이 상한입니다. 서로를 담는 타입이 끝없이 돌지 않게 합니다. */
            static constexpr ReadLimits kDependencyLimits = ReadLimits::depthOnly( 32 );

            /** @brief 스키마 해시 @p hash 에 정수를 낮은 바이트부터 이어 접습니다. 호스트 바이트 순서와 무관합니다. */
            static uint64 hashCombineInteger( const uint64 hash, const uint64 value ) noexcept { return Hasher{ hash }.add( value ).finish(); }

            /**
             * @brief 의존 스키마가 모두 적격인지 따라 내려가 봅니다. 아니면 그 이유(대상은 `필드 (타입): 깊은 쪽 까닭` 경로)입니다.
             * @param listVisited 지금 확인 중인 스키마들입니다. 서로를 담는 타입이 다시 나오면 이미 확인 중이므로 통과합니다.
             */
            static expected<void> validateDependencies( const LayoutSchema& schema, vector<const LayoutSchema*>& listVisited )
            {
                if ( schema._dependencyState.load( std::memory_order_acquire ) == LayoutSchemaDependencyState::Valid )
                    return {};
                if ( VectorUtil::contains( listVisited, &schema ) )
                    return {};
                if ( listVisited.size() >= kDependencyLimits._maxDepth )
                    return unexpected( Error{ Error::Type::Unsupported, "layout schema dependencies nest too deeply" } );
                listVisited.push_back( &schema );

                TypeRegistry& registry = engine::EngineScopeUtil::getSubsystem<TypeRegistry>();
                for ( uint32 index = 0; index < schema._dependencyCount; ++index )
                {
                    const LayoutSchema::Dependency& dependency = schema._pDependency[index];
                    const TypeInfo*                 pType      = registry.findType( dependency._fullyQualifiedName );
                    const LayoutSchema*             pNested    = pType != nullptr ? static_cast<const LayoutSchema*>( pType->_pLayoutSchema ) : nullptr;
                    string_view                     nestedReason;
                    expected<void>                  nested{};
                    if ( pType == nullptr )
                    {
                        nestedReason = "type is not registered";
                    }
                    else if ( pNested == nullptr )
                    {
                        nestedReason = "type has no generated layout schema";
                    }
                    else if ( pNested->isEligible() == false )
                    {
                        nestedReason = pNested->_pIneligibleReason;
                    }
                    else
                    {
                        nested = validateDependencies( *pNested, listVisited );
                        if ( nested.has_value() )
                            continue;
                    }

                    listVisited.pop_back();
                    Error error{ Error::Type::Unsupported, "a field's type is not layout schema eligible", dependency._pFieldName };
                    error.appendDetail( " (" ).appendDetail( dependency._fullyQualifiedName.c_str() ).appendDetail( "): " );
                    if ( nested.has_value() )
                        error.appendDetail( nestedReason );
                    else
                        error.appendDetail( nested.error().detail() );
                    return unexpected( error );
                }
                listVisited.pop_back();
                return {};
            }

            static bool isQuantizedRangeValid( const float32 minValue, const float32 maxValue, const float32 step ) noexcept
            {
                const bool bFiniteRange = MathUtil::isFinite( minValue ) && MathUtil::isFinite( maxValue );
                return bFiniteRange && minValue < maxValue && step > 0.0f;
            }

            /** @brief 유한한 @p value 가 실리는 칸 번호입니다(범위 밖은 경계 칸). 쓰기와 `findSteppedValue` 가 이 식 하나를 쓴다. */
            static uint32 computeQuantizedIndex( const float32 value, const float32 minValue, const float32 maxValue, const float32 step, const uint32 indexCount ) noexcept
            {
                const float32 clamped = MathUtil::clamp( value, minValue, maxValue );
                return MathUtil::min( indexCount, MathUtil::roundToInt<uint32>( ( clamped - minValue ) / step ) );
            }

            /** @brief 칸 번호 @p index 의 값입니다. 마지막 칸은 간격의 반올림 오차로 최댓값을 넘을 수 있어 최댓값으로 자른다(쓰기가 경계로 자른 값과 같은 칸이다). 읽기와 `findSteppedValue` 가 이 식 하나를 쓴다. */
            static float32 computeQuantizedValue( const uint32 index, const float32 minValue, const float32 maxValue, const float32 step ) noexcept
            {
                return MathUtil::min( maxValue, minValue + static_cast<float32>( index ) * step );
            }

            static StringBuilder<constant::buffer::kMax256> makeName( const utf8* pTypeFullyQualifiedName, uint64 fromSchemaHash )
            {
                StringBuilder<constant::buffer::kMax256> name;
                name.appendFormat( "%#:%#", pTypeFullyQualifiedName != nullptr ? pTypeFullyQualifiedName : "", fromSchemaHash );
                return name;
            }
        };

        /**
         * @brief 범위 이름이 볼 수 있는 객체 하나입니다. 최상위가 깊이 0 이고, 펼친 중첩 타입(`Inline`)마다 하나씩 쌓입니다. 호출 스택에만 삽니다.
         * @details `_objectDepth` 는 다른 스키마(`Dependency`)로 내려온 횟수다. 범위 깊이는 스키마마다 0 에서 다시 시작하므로 따로 센다.
         */
        struct ScopedLayout
        {
            const void*         _pObject;
            const ScopedLayout* _pParent;
            uint32              _depth;
            uint32              _objectDepth;
        };

        template <typename T>
        struct LayoutScalarTag
        {
            using Type = T;
        };

        /**
         * @brief 서술자 표(`LayoutFieldDesc`)를 해석해 쓰고 · 읽고 · 비교합니다. 예전에 생성기가 타입마다 낸 직선 코드와 같은 차례 · 같은 `LayoutFieldCodec` 호출이다 —
         *        같은 객체는 같은 바이트, 같은 바이트는 같은 판정(경계 · 개수 · 열거자 · 글자)이다(`LayoutSerializerTest` 의 손 인코딩 대조).
         */
        struct LayoutInterpreter
        {
            /** @brief 정수 꼴마다 @p visitor 를 그 타입 꼬리표로 부릅니다. 실수 꼴은 생성기가 정수 자리에 내지 않으므로 멈춥니다. */
            template <typename Visitor>
            static auto dispatchInteger( const LayoutScalarType type, Visitor&& visitor )
            {
                switch ( type )
                {
                    case LayoutScalarType::Int8:
                        return visitor( LayoutScalarTag<int8>{} );
                    case LayoutScalarType::Int16:
                        return visitor( LayoutScalarTag<int16>{} );
                    case LayoutScalarType::Int32:
                        return visitor( LayoutScalarTag<int32>{} );
                    case LayoutScalarType::Int64:
                        return visitor( LayoutScalarTag<int64>{} );
                    case LayoutScalarType::UInt8:
                        return visitor( LayoutScalarTag<uint8>{} );
                    case LayoutScalarType::UInt16:
                        return visitor( LayoutScalarTag<uint16>{} );
                    case LayoutScalarType::UInt32:
                        return visitor( LayoutScalarTag<uint32>{} );
                    case LayoutScalarType::UInt64:
                        return visitor( LayoutScalarTag<uint64>{} );
                    case LayoutScalarType::Float32:
                    case LayoutScalarType::Float64:
                        break;
                }
                FatalFormat::reportFatalError( "layout field descriptor has a floating-point type in an integer slot (%#)", static_cast<int32>( type ) );
            }

            template <typename Target, typename T>
            static Target loadSigned( const void* const pField, const bool bNegate )
            {
                const T value = *static_cast<const T*>( pField );
                if ( bNegate )
                    return static_cast<Target>( -value );
                return static_cast<Target>( value );
            }

            /**
             * @brief 범위 한쪽 끝을 @p Target 으로 읽습니다. 필드 이름이면 그 필드 타입의 값에 부호를 바꾸고(C++ 단항 `-` 승격 그대로) @p Target 으로 바로 바꿉니다 —
             *        예전 생성 식 `static_cast<Target>( ( -object._x ) )` 와 같은 값이다(float32 자리를 float64 를 거쳐 바꾸면 두 번 반올림된다).
             */
            template <typename Target>
            static Target loadBound( const LayoutFieldDesc::Bound& bound, const ScopedLayout& scope, const Target missing )
            {
                if ( bound._type == LayoutFieldDesc::Bound::Type::None )
                    return missing;
                if ( bound._type == LayoutFieldDesc::Bound::Type::Literal )
                {
                    if constexpr ( std::is_same_v<Target, int64> )
                        return bound._integer;
                    else
                        return static_cast<Target>( bound._float );
                }
                const ScopedLayout* pScope = &scope;
                while ( pScope->_depth != bound._scopeDepth )
                {
                    pScope = pScope->_pParent;
                    if ( pScope == nullptr )
                        FatalFormat::reportFatalError( "layout bound names scope depth %# that does not enclose the field", static_cast<int32>( bound._scopeDepth ) );
                }
                const void* const pField = static_cast<const uint8*>( pScope->_pObject ) + bound._fieldOffset;
                if ( bound._fieldType == LayoutScalarType::Float32 )
                    return loadSigned<Target, float32>( pField, bound._bNegate );
                if ( bound._fieldType == LayoutScalarType::Float64 )
                    return loadSigned<Target, float64>( pField, bound._bNegate );
                return dispatchInteger( bound._fieldType, [&]( auto tag ) -> Target
                { return loadSigned<Target, typename decltype( tag )::Type>( pField, bound._bNegate ); } );
            }

            static bool isEnumValue( const LayoutFieldDesc& desc, const int64 value ) noexcept
            {
                for ( uint32 index = 0; index < desc._enumValueCount; ++index )
                {
                    if ( desc._pEnumValue[index] == value )
                        return true;
                }
                return false;
            }

            /** @brief 의존 스키마입니다. 진입점이 `findSchema` 로 확인했으므로 늘 있다 — 없으면(확인한 뒤 모듈이 내려감) 대신 쓸 스키마 없이 멈춘다. */
            static const LayoutSchema& requireDependency( const LayoutSchema& schema, const uint32 dependencyIndex )
            {
                if ( dependencyIndex == LayoutFieldDesc::kSelfDependency )
                    return schema;
                const LayoutSchema::Dependency& dependency = schema._pDependency[dependencyIndex];
                const TypeInfo*                 pType      = dependency._cache.find( dependency._fullyQualifiedName );
                const LayoutSchema*             pNested    = pType != nullptr ? static_cast<const LayoutSchema*>( pType->_pLayoutSchema ) : nullptr;
                if ( pNested == nullptr || pNested->isEligible() == false )
                    FatalFormat::reportFatalError( "'%#' has no layout schema: nested schema is missing although its owner was checked (module unloaded?)", dependency._fullyQualifiedName.c_str() );
                return *pNested;
            }
            static const LayoutSchema& requireDependency( LayoutSchema&& schema, uint32 dependencyIndex ) = delete; ///< 임시 값을 받으면 돌려준 참조가 끊긴다

            // ------------------------------------------------------------------------------
            // 1) 쓰기
            // ------------------------------------------------------------------------------
            /** @brief 읽기와 같은 깊이 상한(`constant::reflection::kValueLimits`)을 넘는 객체는 쓰지 않는다 — 쓴 스트림은 늘 읽힌다. */
            static bool writeObject( const LayoutSchema& schema, BitWriter& writer, const void* pObject, const uint32 objectDepth )
            {
                if ( constant::reflection::kValueLimits.allowsDepth( objectDepth ) == false )
                    return false;
                if ( schema._pBaseCast != nullptr && writeObject( requireDependency( schema, 0 ), writer, schema._pBaseCast( pObject ), objectDepth ) == false )
                    return false;
                const ScopedLayout scope{ pObject, nullptr, 0, objectDepth };
                return writeChildren( schema, 0, schema._fieldCount, writer, pObject, scope );
            }

            static bool writeChildren( const LayoutSchema& schema, const uint32 first, const uint32 count, BitWriter& writer, const void* pBase, const ScopedLayout& scope )
            {
                for ( uint32 index = first; index < first + count; ++index )
                {
                    if ( writeField( schema, schema._pField[index], writer, pBase, scope ) == false )
                        return false;
                }
                return true;
            }

            /**
             * @brief 원소가 8 비트 그대로 실리는 바이트(`uint8`, `Min = 0, Max = 255`)이고 이어진 저장인지입니다. 그러면 원소마다 해석하지 않고 덩어리로 옮긴다.
             * @details 비트는 원소마다 쓴 것과 같다 — 8 비트를 낮은 쪽부터 잇는다. 넷 본문의 바이트 덩어리(복제 상태 · 음성)가 틱마다 이 길을 탄다.
             */
            static bool isByteBlock( const LayoutSequenceOps& ops, const LayoutFieldDesc& element ) noexcept
            {
                const bool bByte      = element._type == LayoutFieldType::Integer && element._numberType == LayoutScalarType::UInt8;
                const bool bFullRange = isLiteralRange( element ) && element._min._integer == 0 && element._max._integer == std::numeric_limits<uint8>::max();
                return bByte && bFullRange && ops._pData != nullptr;
            }

            static bool writeElements( const LayoutSchema& schema, const LayoutFieldDesc& desc, BitWriter& writer, const void* pSequence, const ScopedLayout& scope )
            {
                const LayoutSequenceOps& ops     = *desc._pSequenceOps;
                const size_t             count   = ops._pSize( pSequence );
                const uint8* const       pData   = ops.getData( pSequence );
                const LayoutFieldDesc&   element = schema._pField[desc._firstChild];
                if ( isByteBlock( ops, element ) )
                {
                    if ( count > 0 )
                        writer.writeBytes( pData, static_cast<int32>( count ) );
                    return writer.hasFailed() == false;
                }
                for ( size_t index = 0; index < count; ++index )
                {
                    if ( writeField( schema, element, writer, ops.getElement( pSequence, pData, index ), scope ) == false )
                        return false;
                }
                return true;
            }

            static bool writeField( const LayoutSchema& schema, const LayoutFieldDesc& desc, BitWriter& writer, const void* pBase, const ScopedLayout& scope )
            {
                const void* const pValue = static_cast<const uint8*>( pBase ) + desc._offset;
                return getFieldOps( desc._type )._pWrite( schema, desc, writer, pBase, pValue, scope );
            }

            // ------------------------------------------------------------------------------
            // 2) 읽기 — 읽는 바이트는 네트워크 · 세이브에서 온다. 경계 · 개수 · 열거자 · 글자 검사는 `LayoutFieldCodec` 이 하고 여기서 하나도 건너뛰지 않는다.
            // ------------------------------------------------------------------------------
            /** @brief 자기를 담는 타입(나무)은 받은 바이트가 깊이를 정하므로, 상한을 넘으면 호출 스택을 다 쓰기 전에 `OutOfRange` 로 거절한다. */
            static LayoutReadResult readObject( const LayoutSchema& schema, BitReader& reader, void* pObject, const uint32 objectDepth )
            {
                if ( constant::reflection::kValueLimits.allowsDepth( objectDepth ) == false )
                    return LayoutReadResult::OutOfRange;
                LayoutReadResult result = LayoutReadResult::Ok;
                if ( schema._pBaseCast != nullptr )
                {
                    result = readObject( requireDependency( schema, 0 ), reader, const_cast<void*>( schema._pBaseCast( pObject ) ), objectDepth );
                    if ( result != LayoutReadResult::Ok )
                        return result;
                }
                const ScopedLayout scope{ pObject, nullptr, 0, objectDepth };
                result = readChildren( schema, 0, schema._fieldCount, reader, pObject, scope );
                if ( result != LayoutReadResult::Ok )
                    return result;
                return runReadValidate( schema, pObject );
            }

            /** @brief @p schema 자신의 `ReadValidate` 를 부릅니다. 기반 쪽은 부르지 않는다(`readObject` 가 기반을 먼저 읽고 검사한다). */
            static LayoutReadResult runReadValidate( const LayoutSchema& schema, void* pObject )
            {
                if ( schema._pReadValidate == nullptr )
                    return LayoutReadResult::Ok;
                ValidationContext context;
                schema._pReadValidate( pObject, context );
                return context.hasError() ? LayoutReadResult::ValidateFailed : LayoutReadResult::Ok;
            }

            /** @brief 필드를 `readObject` 밖에서 채운 객체(마이그레이션)를 기반부터 `readObject` 와 같은 차례로 검사합니다. */
            static LayoutReadResult validateObject( const LayoutSchema& schema, void* pObject )
            {
                if ( schema._pBaseCast != nullptr )
                {
                    const LayoutReadResult result = validateObject( requireDependency( schema, 0 ), const_cast<void*>( schema._pBaseCast( pObject ) ) );
                    if ( result != LayoutReadResult::Ok )
                        return result;
                }
                return runReadValidate( schema, pObject );
            }

            /** @brief 몸통을 다 읽었는지 봅니다. 남은 비트는 마지막 바이트를 채운 0 비트만 받는다. */
            static LayoutReadResult validateBodyEnd( BitReader& reader )
            {
                const int32 bitsRemaining = reader.getBitsRemaining();
                if ( bitsRemaining >= 8 )
                    return LayoutReadResult::TrailingData;
                if ( bitsRemaining > 0 && reader.readBits( bitsRemaining ) != 0 )
                    return LayoutReadResult::TrailingData;
                return LayoutReadResult::Ok;
            }

            static LayoutReadResult readChildren( const LayoutSchema& schema, const uint32 first, const uint32 count, BitReader& reader, void* pBase, const ScopedLayout& scope )
            {
                for ( uint32 index = first; index < first + count; ++index )
                {
                    const LayoutReadResult result = readField( schema, schema._pField[index], reader, pBase, scope );
                    if ( result != LayoutReadResult::Ok )
                        return result;
                }
                return LayoutReadResult::Ok;
            }

            static LayoutReadResult readElements( const LayoutSchema& schema, const LayoutFieldDesc& desc, BitReader& reader, void* pSequence, const ScopedLayout& scope )
            {
                const LayoutSequenceOps& ops     = *desc._pSequenceOps;
                const size_t             count   = ops._pSize( pSequence );
                uint8* const             pData   = ops.getWritableData( pSequence );
                const LayoutFieldDesc&   element = schema._pField[desc._firstChild];
                if ( isByteBlock( ops, element ) )
                    return count == 0 || reader.readBytes( pData, static_cast<int32>( count ) ) ? LayoutReadResult::Ok : LayoutReadResult::Truncated;
                for ( size_t index = 0; index < count; ++index )
                {
                    const LayoutReadResult result = readField( schema, element, reader, ops.getWritableElement( pSequence, pData, index ), scope );
                    if ( result != LayoutReadResult::Ok )
                        return result;
                }
                return LayoutReadResult::Ok;
            }

            static LayoutReadResult readField( const LayoutSchema& schema, const LayoutFieldDesc& desc, BitReader& reader, void* pBase, const ScopedLayout& scope )
            {
                void* const pValue = static_cast<uint8*>( pBase ) + desc._offset;
                return getFieldOps( desc._type )._pRead( schema, desc, reader, pBase, pValue, scope );
            }

            // ------------------------------------------------------------------------------
            // 3) 비교 — 스키마와 같은 필드 집합을 선언 순서로. 실수는 비트 패턴이다.
            // ------------------------------------------------------------------------------
            static bool equalsObject( const LayoutSchema& schema, const void* pA, const void* pB )
            {
                if ( schema._pBaseCast != nullptr && equalsObject( requireDependency( schema, 0 ), schema._pBaseCast( pA ), schema._pBaseCast( pB ) ) == false )
                    return false;
                return equalsChildren( schema, 0, schema._fieldCount, pA, pB );
            }

            static bool equalsChildren( const LayoutSchema& schema, const uint32 first, const uint32 count, const void* pBaseA, const void* pBaseB )
            {
                for ( uint32 index = first; index < first + count; ++index )
                {
                    if ( equalsField( schema, schema._pField[index], pBaseA, pBaseB ) == false )
                        return false;
                }
                return true;
            }

            static bool equalsElements( const LayoutSchema& schema, const LayoutFieldDesc& desc, const void* pSequenceA, const void* pSequenceB )
            {
                const LayoutSequenceOps& ops     = *desc._pSequenceOps;
                const size_t             count   = ops._pSize( pSequenceA );
                const uint8* const       pDataA  = ops.getData( pSequenceA );
                const uint8* const       pDataB  = ops.getData( pSequenceB );
                const LayoutFieldDesc&   element = schema._pField[desc._firstChild];
                for ( size_t index = 0; index < count; ++index )
                {
                    if ( equalsField( schema, element, ops.getElement( pSequenceA, pDataA, index ), ops.getElement( pSequenceB, pDataB, index ) ) == false )
                        return false;
                }
                return true;
            }

            static bool equalsField( const LayoutSchema& schema, const LayoutFieldDesc& desc, const void* pBaseA, const void* pBaseB )
            {
                const void* const pA = static_cast<const uint8*>( pBaseA ) + desc._offset;
                const void* const pB = static_cast<const uint8*>( pBaseB ) + desc._offset;
                return getFieldOps( desc._type )._pEquals( schema, desc, pBaseA, pBaseB, pA, pB );
            }

            /** @brief 값 @p T 를 `==` 로 견줍니다(실수는 비트 패턴이라 따로다). */
            template <typename T>
            static bool equalsValueField( const LayoutSchema& /*schema*/, const LayoutFieldDesc& /*desc*/, const void* /*pBaseA*/, const void* /*pBaseB*/, const void* pA,
                                          const void* pB )
            {
                return *static_cast<const T*>( pA ) == *static_cast<const T*>( pB );
            }

            template <typename T>
            static bool equalsBitsField( const LayoutSchema& /*schema*/, const LayoutFieldDesc& /*desc*/, const void* /*pBaseA*/, const void* /*pBaseB*/, const void* pA,
                                         const void* pB )
            {
                return LayoutFieldCodec::isBitEqual( *static_cast<const T*>( pA ), *static_cast<const T*>( pB ) );
            }

            /** @brief 정수 · 열거 · 비트 플래그는 기반 정수 타입으로 견줍니다. */
            static bool equalsIntegerField( const LayoutSchema& /*schema*/, const LayoutFieldDesc& desc, const void* /*pBaseA*/, const void* /*pBaseB*/, const void* pA,
                                            const void* pB )
            {
                return dispatchInteger( desc._numberType, [&]( auto tag ) -> bool
                {
                    using T = typename decltype( tag )::Type;
                    return *static_cast<const T*>( pA ) == *static_cast<const T*>( pB );
                } );
            }

            /** @brief 수학 타입 · 펼친 중첩 타입은 자식 칸을 차례로 견줍니다. */
            static bool equalsNestedField( const LayoutSchema& schema, const LayoutFieldDesc& desc, const void* /*pBaseA*/, const void* /*pBaseB*/, const void* pA,
                                           const void* pB )
            {
                return equalsChildren( schema, desc._firstChild, desc._childCount, pA, pB );
            }

            // ------------------------------------------------------------------------------
            // 4) 종류마다의 구현 — 종류를 더하면 열거자와 `FieldOf` 특수화 하나입니다.
            // ------------------------------------------------------------------------------

            /** @brief 서술자 종류 하나의 쓰기 · 읽기 · 비교 · 최소 비트입니다. 특수화가 없는 종류는 컴파일되지 않는다. */
            template <LayoutFieldType kType>
            struct FieldOf;

            /** @brief 서술자 종류 하나를 쓰고 · 읽고 · 비교하는 법입니다. */
            struct FieldOps
            {
                bool ( *_pWrite )( const LayoutSchema& schema, const LayoutFieldDesc& desc, BitWriter& writer, const void* pBase, const void* pValue, const ScopedLayout& scope );
                LayoutReadResult ( *_pRead )( const LayoutSchema& schema, const LayoutFieldDesc& desc, BitReader& reader, void* pBase, void* pValue, const ScopedLayout& scope );
                bool ( *_pEquals )( const LayoutSchema& schema, const LayoutFieldDesc& desc, const void* pBaseA, const void* pBaseB, const void* pA, const void* pB );
                /** @brief 가변 배열의 원소일 때 스트림에서 적어도 차지하는 비트입니다. 크게 잡으면 맞는 스트림을 거절하고, 작게 잡으면 위조된 개수가 그만큼 큰 자리를 잡는다. */
                uint32 ( *_pComputeMinBits )( const LayoutSchema& schema, const LayoutFieldDesc& desc );
            };

            static const FieldOps& getFieldOps( LayoutFieldType type ) noexcept;

            /** @brief 칸 하나의 최소 비트입니다. 가변 배열은 개수 비트까지만 세고 원소로 내려가지 않아, 자기를 담는 타입에서도 끝난다. */
            static uint32 computeFieldMinBits( const LayoutSchema& schema, const LayoutFieldDesc& desc ) { return getFieldOps( desc._type )._pComputeMinBits( schema, desc ); }

            static uint32 computeChildrenMinBits( const LayoutSchema& schema, const uint32 first, const uint32 count )
            {
                uint32 minBits = 0;
                for ( uint32 index = first; index < first + count; ++index )
                {
                    minBits += computeFieldMinBits( schema, schema._pField[index] );
                }
                return minBits;
            }

            static uint32 computeObjectMinBits( const LayoutSchema& schema )
            {
                const uint32 baseBits = schema._pBaseCast != nullptr ? computeObjectMinBits( requireDependency( schema, 0 ) ) : 0;
                return baseBits + computeChildrenMinBits( schema, 0, schema._fieldCount );
            }

            /** @brief `MaxCount` 로 길이를 묶은 종류(글 · 비트 묶음 · 가변 배열)의 최소 비트입니다. 빈 값도 개수는 쓴다. */
            static uint32 computeCountMinBits( const LayoutSchema& /*schema*/, const LayoutFieldDesc& desc ) { return static_cast<uint32>( BitMath::computeBitsRequired( 0, static_cast<int64>( desc._maxCount ) ) ); }

            /** @brief 수학 타입 · 펼친 중첩 타입의 최소 비트는 자식 칸의 합입니다. */
            static uint32 computeNestedMinBits( const LayoutSchema& schema, const LayoutFieldDesc& desc ) { return computeChildrenMinBits( schema, desc._firstChild, desc._childCount ); }

            /** @brief 범위의 두 끝이 모두 숫자인지입니다. 필드 이름이 낀 범위는 객체 없이 비트 수를 모른다. */
            static bool isLiteralRange( const LayoutFieldDesc& desc ) noexcept { return desc._min._type == LayoutFieldDesc::Bound::Type::Literal && desc._max._type == LayoutFieldDesc::Bound::Type::Literal; }
        };

        template <>
        struct LayoutInterpreter::FieldOf<LayoutFieldType::Bool> : LayoutInterpreter
        {
            static bool write( const LayoutSchema& /*schema*/, const LayoutFieldDesc& /*desc*/, BitWriter& writer, const void* /*pBase*/, const void* pValue,
                               const ScopedLayout& /*scope*/ )
            {
                writer.writeBool( *static_cast<const bool*>( pValue ) );
                return true;
            }

            static LayoutReadResult read( const LayoutSchema& /*schema*/, const LayoutFieldDesc& /*desc*/, BitReader& reader, void* /*pBase*/, void* pValue,
                                          const ScopedLayout& /*scope*/ )
            {
                *static_cast<bool*>( pValue ) = reader.readBool();
                return LayoutReadResult::Ok;
            }

            static constexpr auto equals = &equalsValueField<bool>;

            static uint32 computeMinBits( const LayoutSchema& /*schema*/, const LayoutFieldDesc& /*desc*/ ) { return 1; }
        };

        template <>
        struct LayoutInterpreter::FieldOf<LayoutFieldType::BitFieldBool> : LayoutInterpreter
        {
            static bool write( const LayoutSchema& /*schema*/, const LayoutFieldDesc& desc, BitWriter& writer, const void* pBase, const void* /*pValue*/,
                               const ScopedLayout& /*scope*/ )
            {
                writer.writeBool( desc._pGetBit( pBase ) );
                return true;
            }

            static LayoutReadResult read( const LayoutSchema& /*schema*/, const LayoutFieldDesc& desc, BitReader& reader, void* pBase, void* /*pValue*/,
                                          const ScopedLayout& /*scope*/ )
            {
                desc._pSetBit( pBase, reader.readBool() );
                return LayoutReadResult::Ok;
            }

            static bool equals( const LayoutSchema& /*schema*/, const LayoutFieldDesc& desc, const void* pBaseA, const void* pBaseB, const void* /*pA*/,
                                const void* /*pB*/ )
            {
                return desc._pGetBit( pBaseA ) == desc._pGetBit( pBaseB );
            }

            static uint32 computeMinBits( const LayoutSchema& /*schema*/, const LayoutFieldDesc& /*desc*/ ) { return 1; }
        };

        template <>
        struct LayoutInterpreter::FieldOf<LayoutFieldType::Integer> : LayoutInterpreter
        {
            static bool write( const LayoutSchema& /*schema*/, const LayoutFieldDesc& desc, BitWriter& writer, const void* /*pBase*/, const void* pValue,
                               const ScopedLayout& scope )
            {
                const int64 minValue = loadBound<int64>( desc._min, scope, LayoutFieldCodec::kNoLowerBound );
                const int64 maxValue = loadBound<int64>( desc._max, scope, LayoutFieldCodec::kNoUpperBound );
                const bool  bRanged  = desc._min.isPresent() && desc._max.isPresent();
                return dispatchInteger( desc._numberType, [&]( auto tag ) -> bool
                {
                    using T       = typename decltype( tag )::Type;
                    const T value = *static_cast<const T*>( pValue );
                    if ( bRanged )
                        return LayoutFieldCodec::writeRangedInteger( writer, value, minValue, maxValue );
                    return LayoutFieldCodec::writeVarInteger( writer, value, minValue, maxValue );
                } );
            }

            static LayoutReadResult read( const LayoutSchema& /*schema*/, const LayoutFieldDesc& desc, BitReader& reader, void* /*pBase*/, void* pValue,
                                          const ScopedLayout& scope )
            {
                const int64 minValue = loadBound<int64>( desc._min, scope, LayoutFieldCodec::kNoLowerBound );
                const int64 maxValue = loadBound<int64>( desc._max, scope, LayoutFieldCodec::kNoUpperBound );
                const bool  bRanged  = desc._min.isPresent() && desc._max.isPresent();
                return dispatchInteger( desc._numberType, [&]( auto tag ) -> LayoutReadResult
                {
                    using T  = typename decltype( tag )::Type;
                    T& value = *static_cast<T*>( pValue );
                    if ( bRanged )
                        return LayoutFieldCodec::readRangedInteger( reader, minValue, maxValue, value );
                    return LayoutFieldCodec::readVarInteger( reader, minValue, maxValue, value );
                } );
            }

            static constexpr auto equals = &equalsIntegerField;

            static uint32 computeMinBits( const LayoutSchema& /*schema*/, const LayoutFieldDesc& desc )
            {
                constexpr uint32 kVarIntChunkBits = 8;
                if ( desc._min.isPresent() == false || desc._max.isPresent() == false )
                    return kVarIntChunkBits;
                // 범위가 둘 다 숫자면 원소마다 쓰는 비트가 정해져 있다 — 길이만 크게 적은 바이트 덩어리에 받을 버퍼를 잡지 않는다.
                return isLiteralRange( desc ) ? static_cast<uint32>( BitMath::computeBitsRequired( desc._min._integer, desc._max._integer ) ) : 0u;
            }
        };

        template <>
        struct LayoutInterpreter::FieldOf<LayoutFieldType::Float32> : LayoutInterpreter
        {
            static bool write( const LayoutSchema& /*schema*/, const LayoutFieldDesc& desc, BitWriter& writer, const void* /*pBase*/, const void* pValue,
                               const ScopedLayout& scope )
            {
                const float32 value = *static_cast<const float32*>( pValue );
                if ( desc._step > 0.0f )
                {
                    const float32 minValue = loadBound<float32>( desc._min, scope, -std::numeric_limits<float32>::infinity() );
                    const float32 maxValue = loadBound<float32>( desc._max, scope, std::numeric_limits<float32>::infinity() );
                    return LayoutFieldCodec::writeQuantizedFloat32( writer, value, minValue, maxValue, desc._step );
                }
                // 범위 없는 실수는 경계가 ±무한대인 같은 길이다. 읽는 쪽이 거절할 무한대 · NaN 은 코덱이 쓰지 않는다.
                return LayoutFieldCodec::writeBoundedFloat32( writer, value, loadBound<float64>( desc._min, scope, LayoutFieldCodec::kNoLowerFloatBound ),
                                                              loadBound<float64>( desc._max, scope, LayoutFieldCodec::kNoUpperFloatBound ) );
            }

            static LayoutReadResult read( const LayoutSchema& /*schema*/, const LayoutFieldDesc& desc, BitReader& reader, void* /*pBase*/, void* pValue,
                                          const ScopedLayout& scope )
            {
                float32& value = *static_cast<float32*>( pValue );
                if ( desc._step > 0.0f )
                {
                    const float32 minValue = loadBound<float32>( desc._min, scope, -std::numeric_limits<float32>::infinity() );
                    const float32 maxValue = loadBound<float32>( desc._max, scope, std::numeric_limits<float32>::infinity() );
                    return LayoutFieldCodec::readQuantizedFloat32( reader, minValue, maxValue, desc._step, value );
                }
                // 범위 없는 실수는 경계가 ±무한대인 같은 길이다. 유한 검사는 코덱이 한다(`Archive` · `BinarySerializer` 와 같은 규칙).
                return LayoutFieldCodec::readBoundedFloat32( reader, loadBound<float64>( desc._min, scope, LayoutFieldCodec::kNoLowerFloatBound ),
                                                             loadBound<float64>( desc._max, scope, LayoutFieldCodec::kNoUpperFloatBound ), value );
            }

            static constexpr auto equals = &equalsBitsField<float32>;

            static uint32 computeMinBits( const LayoutSchema& /*schema*/, const LayoutFieldDesc& desc )
            {
                if ( desc._step <= 0.0f )
                    return static_cast<uint32>( sizeof( float32 ) * 8 );
                uint32     indexCount = 0;
                const bool bKnown     = isLiteralRange( desc ) && LayoutFieldCodec::tryComputeQuantizedIndexCount( static_cast<float32>( desc._min._float ), static_cast<float32>( desc._max._float ), desc._step, indexCount );
                return bKnown ? static_cast<uint32>( BitMath::computeBitsRequired( 0, static_cast<int64>( indexCount ) ) ) : 0u;
            }
        };

        template <>
        struct LayoutInterpreter::FieldOf<LayoutFieldType::Float64> : LayoutInterpreter
        {
            static bool write( const LayoutSchema& /*schema*/, const LayoutFieldDesc& desc, BitWriter& writer, const void* /*pBase*/, const void* pValue,
                               const ScopedLayout& scope )
            {
                return LayoutFieldCodec::writeBoundedFloat64( writer, *static_cast<const float64*>( pValue ), loadBound<float64>( desc._min, scope, LayoutFieldCodec::kNoLowerFloatBound ),
                                                              loadBound<float64>( desc._max, scope, LayoutFieldCodec::kNoUpperFloatBound ) );
            }

            static LayoutReadResult read( const LayoutSchema& /*schema*/, const LayoutFieldDesc& desc, BitReader& reader, void* /*pBase*/, void* pValue,
                                          const ScopedLayout& scope )
            {
                return LayoutFieldCodec::readBoundedFloat64( reader, loadBound<float64>( desc._min, scope, LayoutFieldCodec::kNoLowerFloatBound ),
                                                             loadBound<float64>( desc._max, scope, LayoutFieldCodec::kNoUpperFloatBound ), *static_cast<float64*>( pValue ) );
            }

            static constexpr auto equals = &equalsBitsField<float64>;

            static uint32 computeMinBits( const LayoutSchema& /*schema*/, const LayoutFieldDesc& /*desc*/ ) { return static_cast<uint32>( sizeof( float64 ) * 8 ); }
        };

        template <>
        struct LayoutInterpreter::FieldOf<LayoutFieldType::Enum> : LayoutInterpreter
        {
            static bool write( const LayoutSchema& /*schema*/, const LayoutFieldDesc& desc, BitWriter& writer, const void* /*pBase*/, const void* pValue,
                               const ScopedLayout& /*scope*/ )
            {
                const int64 value = dispatchInteger( desc._numberType, [&]( auto tag ) -> int64
                { return static_cast<int64>( *static_cast<const typename decltype( tag )::Type*>( pValue ) ); } );
                if ( isEnumValue( desc, value ) == false )
                    return false;
                return LayoutFieldCodec::writeRangedInteger( writer, value, desc._min._integer, desc._max._integer );
            }

            static LayoutReadResult read( const LayoutSchema& /*schema*/, const LayoutFieldDesc& desc, BitReader& reader, void* /*pBase*/, void* pValue,
                                          const ScopedLayout& /*scope*/ )
            {
                int64                  value  = 0;
                const LayoutReadResult result = LayoutFieldCodec::readRangedInteger( reader, desc._min._integer, desc._max._integer, value );
                if ( result != LayoutReadResult::Ok )
                    return result;
                if ( isEnumValue( desc, value ) == false )
                    return LayoutReadResult::OutOfRange;
                // 읽은 값은 [최소, 최대] 열거자 안이라 기반 타입에 그대로 들어간다.
                return dispatchInteger( desc._numberType, [&]( auto tag ) -> LayoutReadResult
                {
                    using T                    = typename decltype( tag )::Type;
                    *static_cast<T*>( pValue ) = static_cast<T>( value );
                    return LayoutReadResult::Ok;
                } );
            }

            static constexpr auto equals = &equalsIntegerField;

            static uint32 computeMinBits( const LayoutSchema& /*schema*/, const LayoutFieldDesc& desc ) { return static_cast<uint32>( BitMath::computeBitsRequired( desc._min._integer, desc._max._integer ) ); }
        };

        template <>
        struct LayoutInterpreter::FieldOf<LayoutFieldType::FlagEnum> : LayoutInterpreter
        {
            static bool write( const LayoutSchema& /*schema*/, const LayoutFieldDesc& desc, BitWriter& writer, const void* /*pBase*/, const void* pValue,
                               const ScopedLayout& /*scope*/ )
            {
                return dispatchInteger( desc._numberType, [&]( auto tag ) -> bool
                {
                    using T        = typename decltype( tag )::Type;
                    using Unsigned = std::make_unsigned_t<T>;
                    const T value  = *static_cast<const T*>( pValue );
                    if ( ( static_cast<uint64>( value ) & ~desc._enumMask ) != 0 )
                        return false;
                    writer.writeBits64( static_cast<uint64>( static_cast<Unsigned>( value ) ), static_cast<int32>( sizeof( Unsigned ) * 8 ) );
                    return true;
                } );
            }

            static LayoutReadResult read( const LayoutSchema& /*schema*/, const LayoutFieldDesc& desc, BitReader& reader, void* /*pBase*/, void* pValue,
                                          const ScopedLayout& /*scope*/ )
            {
                return dispatchInteger( desc._numberType, [&]( auto tag ) -> LayoutReadResult
                {
                    using T            = typename decltype( tag )::Type;
                    using Unsigned     = std::make_unsigned_t<T>;
                    const uint64 raw   = reader.readBits64( static_cast<int32>( sizeof( Unsigned ) * 8 ) );
                    const T      value = static_cast<T>( static_cast<Unsigned>( raw ) );
                    // 비트 플래그는 켜진 비트의 조합이라 범위가 없다. 등록된 비트 밖은 거절한다.
                    if ( ( static_cast<uint64>( value ) & ~desc._enumMask ) != 0 )
                        return LayoutReadResult::OutOfRange;
                    *static_cast<T*>( pValue ) = value;
                    return LayoutReadResult::Ok;
                } );
            }

            static constexpr auto equals = &equalsIntegerField;

            static uint32 computeMinBits( const LayoutSchema& /*schema*/, const LayoutFieldDesc& desc )
            {
                return dispatchInteger( desc._numberType, []( auto tag ) -> uint32
                { return static_cast<uint32>( sizeof( typename decltype( tag )::Type ) * 8 ); } );
            }
        };

        template <>
        struct LayoutInterpreter::FieldOf<LayoutFieldType::String> : LayoutInterpreter
        {
            static bool write( const LayoutSchema& /*schema*/, const LayoutFieldDesc& desc, BitWriter& writer, const void* /*pBase*/, const void* pValue,
                               const ScopedLayout& /*scope*/ )
            {
                return LayoutFieldCodec::writeString( writer, *static_cast<const string*>( pValue ), desc._maxCount );
            }

            static LayoutReadResult read( const LayoutSchema& /*schema*/, const LayoutFieldDesc& desc, BitReader& reader, void* /*pBase*/, void* pValue,
                                          const ScopedLayout& /*scope*/ )
            {
                return LayoutFieldCodec::readString( reader, desc._maxCount, *static_cast<string*>( pValue ) );
            }

            static constexpr auto equals         = &equalsValueField<string>;
            static constexpr auto computeMinBits = &computeCountMinBits;
        };

        template <>
        struct LayoutInterpreter::FieldOf<LayoutFieldType::Bitset> : LayoutInterpreter
        {
            static bool write( const LayoutSchema& /*schema*/, const LayoutFieldDesc& desc, BitWriter& writer, const void* /*pBase*/, const void* pValue,
                               const ScopedLayout& /*scope*/ )
            {
                return LayoutFieldCodec::writeBitset( writer, *static_cast<const DynamicBitset*>( pValue ), desc._maxCount );
            }

            static LayoutReadResult read( const LayoutSchema& /*schema*/, const LayoutFieldDesc& desc, BitReader& reader, void* /*pBase*/, void* pValue,
                                          const ScopedLayout& /*scope*/ )
            {
                return LayoutFieldCodec::readBitset( reader, desc._maxCount, *static_cast<DynamicBitset*>( pValue ) );
            }

            static constexpr auto equals         = &equalsValueField<DynamicBitset>;
            static constexpr auto computeMinBits = &computeCountMinBits;
        };

        template <>
        struct LayoutInterpreter::FieldOf<LayoutFieldType::Vector> : LayoutInterpreter
        {
            static bool write( const LayoutSchema& schema, const LayoutFieldDesc& desc, BitWriter& writer, const void* /*pBase*/, const void* pValue,
                               const ScopedLayout& scope )
            {
                if ( LayoutFieldCodec::writeCount( writer, desc._pSequenceOps->_pSize( pValue ), desc._maxCount ) == false )
                    return false;
                return writeElements( schema, desc, writer, pValue, scope );
            }

            static LayoutReadResult read( const LayoutSchema& schema, const LayoutFieldDesc& desc, BitReader& reader, void* /*pBase*/, void* pValue,
                                          const ScopedLayout& scope )
            {
                uint32                 count  = 0;
                const LayoutReadResult result = LayoutFieldCodec::readCount( reader, desc._maxCount, computeFieldMinBits( schema, schema._pField[desc._firstChild] ), count );
                if ( result != LayoutReadResult::Ok )
                    return result;
                if ( desc._pSequenceOps->_pResize( pValue, count ) == false )
                    return LayoutReadResult::OutOfRange; // 링의 용량보다 많은 원소(스키마의 `MaxCount` 가 용량보다 큼)
                return readElements( schema, desc, reader, pValue, scope );
            }

            static bool equals( const LayoutSchema& schema, const LayoutFieldDesc& desc, const void* /*pBaseA*/, const void* /*pBaseB*/, const void* pA,
                                const void* pB )
            {
                if ( desc._pSequenceOps->_pSize( pA ) != desc._pSequenceOps->_pSize( pB ) )
                    return false;
                return equalsElements( schema, desc, pA, pB );
            }

            static constexpr auto computeMinBits = &computeCountMinBits;
        };

        template <>
        struct LayoutInterpreter::FieldOf<LayoutFieldType::StaticArray> : LayoutInterpreter
        {
            static bool write( const LayoutSchema& schema, const LayoutFieldDesc& desc, BitWriter& writer, const void* /*pBase*/, const void* pValue,
                               const ScopedLayout& scope )
            {
                return writeElements( schema, desc, writer, pValue, scope );
            }

            static LayoutReadResult read( const LayoutSchema& schema, const LayoutFieldDesc& desc, BitReader& reader, void* /*pBase*/, void* pValue,
                                          const ScopedLayout& scope )
            {
                return readElements( schema, desc, reader, pValue, scope );
            }

            static bool equals( const LayoutSchema& schema, const LayoutFieldDesc& desc, const void* /*pBaseA*/, const void* /*pBaseB*/, const void* pA,
                                const void* pB )
            {
                return equalsElements( schema, desc, pA, pB );
            }

            static uint32 computeMinBits( const LayoutSchema& schema, const LayoutFieldDesc& desc )
            {
                const size_t count = desc._pSequenceOps->_pSize( nullptr ); // 고정 배열의 길이는 타입이 정한다(`LayoutArrayOpsOf::size` 는 객체를 읽지 않는다)
                return static_cast<uint32>( count ) * computeFieldMinBits( schema, schema._pField[desc._firstChild] );
            }
        };

        template <>
        struct LayoutInterpreter::FieldOf<LayoutFieldType::Math> : LayoutInterpreter
        {
            static bool write( const LayoutSchema& schema, const LayoutFieldDesc& desc, BitWriter& writer, const void* /*pBase*/, const void* pValue,
                               const ScopedLayout& scope )
            {
                return writeChildren( schema, desc._firstChild, desc._childCount, writer, pValue, scope );
            }

            static LayoutReadResult read( const LayoutSchema& schema, const LayoutFieldDesc& desc, BitReader& reader, void* /*pBase*/, void* pValue,
                                          const ScopedLayout& scope )
            {
                return readChildren( schema, desc._firstChild, desc._childCount, reader, pValue, scope );
            }

            static constexpr auto equals         = &equalsNestedField;
            static constexpr auto computeMinBits = &computeNestedMinBits;
        };

        template <>
        struct LayoutInterpreter::FieldOf<LayoutFieldType::Inline> : LayoutInterpreter
        {
            static bool write( const LayoutSchema& schema, const LayoutFieldDesc& desc, BitWriter& writer, const void* /*pBase*/, const void* pValue,
                               const ScopedLayout& scope )
            {
                const ScopedLayout inner{ pValue, &scope, scope._depth + 1, scope._objectDepth };
                return writeChildren( schema, desc._firstChild, desc._childCount, writer, pValue, inner );
            }

            static LayoutReadResult read( const LayoutSchema& schema, const LayoutFieldDesc& desc, BitReader& reader, void* /*pBase*/, void* pValue,
                                          const ScopedLayout& scope )
            {
                const ScopedLayout inner{ pValue, &scope, scope._depth + 1, scope._objectDepth };
                return readChildren( schema, desc._firstChild, desc._childCount, reader, pValue, inner );
            }

            static constexpr auto equals         = &equalsNestedField;
            static constexpr auto computeMinBits = &computeNestedMinBits;
        };

        template <>
        struct LayoutInterpreter::FieldOf<LayoutFieldType::Dependency> : LayoutInterpreter
        {
            static bool write( const LayoutSchema& schema, const LayoutFieldDesc& desc, BitWriter& writer, const void* /*pBase*/, const void* pValue,
                               const ScopedLayout& scope )
            {
                return writeObject( requireDependency( schema, desc._dependencyIndex ), writer, pValue, scope._objectDepth + 1 );
            }

            static LayoutReadResult read( const LayoutSchema& schema, const LayoutFieldDesc& desc, BitReader& reader, void* /*pBase*/, void* pValue,
                                          const ScopedLayout& scope )
            {
                const LayoutReadResult result = readObject( requireDependency( schema, desc._dependencyIndex ), reader, pValue, scope._objectDepth + 1 );
                // 반사 직렬화기의 읽기 끝과 같은 불변식(태그 목록 정렬)을 세운다. 자기 자신 의존(나무)은 이름을 들지 않아 그 형식의 처리기를 부르지 못한다.
                // 처리기를 올린 형식(TagContainer)은 나무가 아니라 지금 빠지는 값이 없다. 나무 형식에 처리기를 올리면 스키마가 자기 정규 이름을 들어야 한다.
                if ( result == LayoutReadResult::Ok && desc._dependencyIndex != LayoutFieldDesc::kSelfDependency )
                    SerializePostReadEntry::apply( schema._pDependency[desc._dependencyIndex]._fullyQualifiedName.view(), pValue );
                return result;
            }

            static bool equals( const LayoutSchema& schema, const LayoutFieldDesc& desc, const void* /*pBaseA*/, const void* /*pBaseB*/, const void* pA,
                                const void* pB )
            {
                return equalsObject( requireDependency( schema, desc._dependencyIndex ), pA, pB );
            }

            static uint32 computeMinBits( const LayoutSchema& schema, const LayoutFieldDesc& desc ) { return computeObjectMinBits( requireDependency( schema, desc._dependencyIndex ) ); }
        };

        const LayoutInterpreter::FieldOps& LayoutInterpreter::getFieldOps( const LayoutFieldType type ) noexcept
        {
            static constexpr EnumArray<LayoutFieldType, FieldOps> kArrFieldOp = EnumArray<LayoutFieldType, FieldOps>::makeEach( []( auto key )
            {
                using Impl = FieldOf<decltype( key )::value>;
                return FieldOps{ &Impl::write, &Impl::read, Impl::equals, Impl::computeMinBits };
            } );
            return kArrFieldOp[type];
        }
    } // namespace

    LayoutSchema::Dependency::Dependency( const utf8* pFieldName, const utf8* pTypeFullyQualifiedName )
        : _pFieldName{ pFieldName }
        , _fullyQualifiedName{ pTypeFullyQualifiedName }
        , _cache{}
    {
    }

    bool LayoutFieldCodec::isRangeEncodable( const int64 minValue, const int64 maxValue ) noexcept
    {
        // 폭은 64 비트까지 받는다. 시간 길이 칸은 int64 나노초라 몇 초 범위만 돼도 32 비트를 넘는다(60 초는 36 비트).
        return minValue <= maxValue;
    }

    void LayoutFieldCodec::writeRangedOffset( BitWriter& writer, const uint64 offset, const int64 minValue, const int64 maxValue )
    {
        writer.writeBits64( offset, BitMath::computeBitsRequired( minValue, maxValue ) );
    }

    uint64 LayoutFieldCodec::readRangedOffset( BitReader& reader, const int64 minValue, const int64 maxValue )
    {
        return reader.readBits64( BitMath::computeBitsRequired( minValue, maxValue ) );
    }

    bool LayoutFieldCodec::writeBoundedFloat32( BitWriter& writer, const float32 value, const float64 minValue, const float64 maxValue )
    {
        const float64 widened  = static_cast<float64>( value );
        const bool    bInRange = minValue <= widened && widened <= maxValue;
        if ( MathUtil::isFinite( value ) == false || bInRange == false )
            return false;
        writer.writeFloat( value );
        return true;
    }

    LayoutReadResult LayoutFieldCodec::readBoundedFloat32( BitReader& reader, const float64 minValue, const float64 maxValue, float32& outValue )
    {
        // 한쪽 경계만 적은 칸은 다른 쪽이 무한대라 범위 비교가 무한대를 통과시킨다 — 유한 검사를 따로 한다.
        const float32 value    = reader.readFloatBits();
        const float64 widened  = static_cast<float64>( value );
        const bool    bInRange = minValue <= widened && widened <= maxValue;
        if ( MathUtil::isFinite( value ) == false || bInRange == false )
            return LayoutReadResult::OutOfRange;
        outValue = value;
        return LayoutReadResult::Ok;
    }

    bool LayoutFieldCodec::writeBoundedFloat64( BitWriter& writer, const float64 value, const float64 minValue, const float64 maxValue )
    {
        const bool bInRange = minValue <= value && value <= maxValue;
        if ( MathUtil::isFinite( value ) == false || bInRange == false )
            return false;
        writer.writeBits64( BitUtil::doubleToBits( value ), BitMath::kUint64Bits );
        return true;
    }

    LayoutReadResult LayoutFieldCodec::readBoundedFloat64( BitReader& reader, const float64 minValue, const float64 maxValue, float64& outValue )
    {
        const float64 value    = BitUtil::bitsToDouble( reader.readBits64( BitMath::kUint64Bits ) );
        const bool    bInRange = minValue <= value && value <= maxValue;
        if ( MathUtil::isFinite( value ) == false || bInRange == false )
            return LayoutReadResult::OutOfRange;
        outValue = value;
        return LayoutReadResult::Ok;
    }

    bool LayoutFieldCodec::tryComputeQuantizedIndexCount( const float32 minValue, const float32 maxValue, const float32 step, uint32& outIndexCount )
    {
        if ( LayoutSerializerInternal::isQuantizedRangeValid( minValue, maxValue, step ) == false )
            return false;
        // 칸 수가 32 비트를 넘으면 정수 변환이 넘칩니다. 실수 양자화는 이 코덱 하나다.
        // 유한한 범위 밖 값은 경계로 자릅니다(`Step` 실수는 경계로 자른다). 범위는 선언의 `Min` · `Max` 라
        // 스키마 해시에 들어가고, 자른 값도 같은 해시의 받는 쪽이 같은 뜻으로 읽습니다.
        // 정수로 바꿀 바로 그 float32 값을 봅니다. float64 로 따로 셈하면 2^32 바로 아래 값이 검사를 지난 뒤 float32 에서 2^32 가 되고, 그 변환은 x64 와 ARM64 가 다릅니다.
        // 견주는 상수도 float32 로는 2^32 이고, NaN 도 거절하려고 `<` 의 반대로 적습니다.
        const float32 indexCount = ( maxValue - minValue ) / step;
        if ( ( indexCount < static_cast<float32>( std::numeric_limits<uint32>::max() ) ) == false )
            return false;
        outIndexCount = MathUtil::roundToInt<uint32>( indexCount );
        return true;
    }

    bool LayoutFieldCodec::writeQuantizedFloat32( BitWriter& writer, const float32 value, const float32 minValue, const float32 maxValue, const float32 step )
    {
        uint32 indexCount = 0;
        if ( MathUtil::isFinite( value ) == false || tryComputeQuantizedIndexCount( minValue, maxValue, step, indexCount ) == false )
            return false;
        writer.writeBits( LayoutSerializerInternal::computeQuantizedIndex( value, minValue, maxValue, step, indexCount ), BitMath::computeBitsRequired( 0, static_cast<int64>( indexCount ) ) );
        return true;
    }

    LayoutReadResult LayoutFieldCodec::readQuantizedFloat32( BitReader& reader, const float32 minValue, const float32 maxValue, const float32 step, float32& outValue )
    {
        uint32 indexCount = 0;
        if ( tryComputeQuantizedIndexCount( minValue, maxValue, step, indexCount ) == false )
            return LayoutReadResult::OutOfRange;
        const uint32 index = reader.readBits( BitMath::computeBitsRequired( 0, static_cast<int64>( indexCount ) ) );
        if ( index > indexCount )
            return LayoutReadResult::OutOfRange;
        outValue = LayoutSerializerInternal::computeQuantizedValue( index, minValue, maxValue, step );
        return LayoutReadResult::Ok;
    }

    bool LayoutFieldCodec::isBitEqual( const float32 a, const float32 b ) noexcept
    {
        return BitUtil::floatToBits( a ) == BitUtil::floatToBits( b );
    }

    bool LayoutFieldCodec::isBitEqual( const float64 a, const float64 b ) noexcept
    {
        return BitUtil::doubleToBits( a ) == BitUtil::doubleToBits( b );
    }

    bool LayoutFieldCodec::writeCount( BitWriter& writer, const size_t count, const uint32 maxCount )
    {
        if ( count > static_cast<size_t>( maxCount ) )
            return false;
        writer.writeBits( static_cast<uint32>( count ), BitMath::computeBitsRequired( 0, static_cast<int64>( maxCount ) ) );
        return true;
    }

    LayoutReadResult LayoutFieldCodec::readCount( BitReader& reader, const uint32 maxCount, const uint32 minElementBits, uint32& outCount )
    {
        const uint32 count = reader.readBits( BitMath::computeBitsRequired( 0, static_cast<int64>( maxCount ) ) );
        if ( count > maxCount )
            return LayoutReadResult::OutOfRange;
        const bool bFits = minElementBits == 0 || ReadLimits::canHoldCount( count, minElementBits, static_cast<uint64>( reader.getBitsRemaining() ) );
        if ( bFits == false )
            return LayoutReadResult::Truncated;
        outCount = count;
        return LayoutReadResult::Ok;
    }

    bool LayoutFieldCodec::writeString( BitWriter& writer, const string& value, const uint32 maxCount )
    {
        if ( writeCount( writer, value.size(), maxCount ) == false )
            return false;
        for ( const utf8 character : value )
        {
            writer.writeBits( static_cast<uint8>( character ), 8 );
        }
        return true;
    }

    LayoutReadResult LayoutFieldCodec::readString( BitReader& reader, const uint32 maxCount, string& outValue )
    {
        constexpr uint32       kCharacterBits = 8;
        uint32                 count          = 0;
        const LayoutReadResult result         = readCount( reader, maxCount, kCharacterBits, count );
        if ( result != LayoutReadResult::Ok )
            return result;
        outValue.resize( count );
        for ( uint32 index = 0; index < count; ++index )
        {
            outValue[index] = static_cast<utf8>( reader.readBits( 8 ) );
        }
        // 글자 필드의 입구이다. 잘린 읽기는 뒤의 넘침 검사가 Truncated 로 돌려주므로 여기서 내용을 판정하지 않는다.
        // 받은 글은 저장되어 다른 사람의 화면 · 로그로 나간다. 깨진 UTF-8 · NUL 을 키트마다 막지 않고 여기서 한 번 막는다(바이너리는 `vector<uint8>` 로 나른다).
        const bool bTextOk = reader.hasFailed() || ( StringUtil::isValidUTF8( string_view( outValue ) ) && outValue.find( '\0' ) == string::npos );
        return bTextOk ? LayoutReadResult::Ok : LayoutReadResult::InvalidText;
    }

    bool LayoutFieldCodec::writeBitset( BitWriter& writer, const DynamicBitset& value, const uint32 maxCount )
    {
        if ( writeCount( writer, value.size(), maxCount ) == false )
            return false;
        for ( uint32 bitIndex = 0; bitIndex < value.size(); ++bitIndex )
        {
            writer.writeBool( value.test( bitIndex ) );
        }
        return true;
    }

    LayoutReadResult LayoutFieldCodec::readBitset( BitReader& reader, const uint32 maxCount, DynamicBitset& outValue )
    {
        uint32                 count  = 0;
        const LayoutReadResult result = readCount( reader, maxCount, 1, count ); // 비트 하나가 1 비트다
        if ( result != LayoutReadResult::Ok )
            return result;
        DynamicBitset value( count );
        for ( uint32 bitIndex = 0; bitIndex < count; ++bitIndex )
        {
            value.set( bitIndex, reader.readBool() );
        }
        outValue = std::move( value );
        return LayoutReadResult::Ok;
    }

    expected<const LayoutSchema*> LayoutSerializer::findSchema( const TypeInfo& type )
    {
        const LayoutSchema* pCodec = static_cast<const LayoutSchema*>( type._pLayoutSchema );
        if ( pCodec == nullptr )
            return unexpected( Error{ Error::Type::NotFound, "type has no generated layout schema", type._name.c_str() } );
        expected<void> valid = validateSchema( *pCodec );
        if ( valid.has_value() == false )
            return unexpected( valid.error() );
        return pCodec;
    }

    expected<void> LayoutSerializer::validateSchema( const LayoutSchema& schema )
    {
        if ( schema.isEligible() == false )
            return unexpected( Error{ Error::Type::Unsupported, "type is not layout schema eligible", schema._pIneligibleReason } );
        if ( schema._dependencyState.load( std::memory_order_acquire ) == LayoutSchemaDependencyState::Valid )
            return {};

        vector<const LayoutSchema*> listVisited;
        expected<void>              dependencies = LayoutSerializerInternal::validateDependencies( schema, listVisited );
        if ( dependencies.has_value() == false )
            return unexpected( dependencies.error() );
        schema._dependencyState.store( LayoutSchemaDependencyState::Valid, std::memory_order_release );
        return {};
    }

    uint64 LayoutSerializer::computeSchemaHash( const uint32 version, const string_view canonical, const std::initializer_list<uint64> listNestedHash )
    {
        // 값이 세이브 · 마이그레이션 표(기록된 해시)에 남아 글은 길이 없이 바이트로 접는다. 가변 칸은 글 하나이고 뒤는 고정 8 바이트다.
        Hasher hasher;
        hasher.add( static_cast<uint64>( version ) ).add( reinterpret_cast<const uint8*>( canonical.data() ), canonical.size() );
        for ( const uint64 nestedHash : listNestedHash )
        {
            hasher.add( nestedHash );
        }
        return hasher.finish();
    }

    uint64 LayoutSerializer::getSchemaHash( const LayoutSchema& schema )
    {
        const uint64 cached = schema._schemaHash.load( std::memory_order_acquire );
        if ( cached != 0 )
            return cached;
        // 다른 타입의 해시는 다른 헤더 · 모듈일 수 있으므로 실행 시간에 그 스키마에서 얻어 의존 차례로 섞는다(`computeSchemaHash` 와 같은 식).
        uint64 hash = computeSchemaHash( kVersion, schema._pCanonical, {} );
        for ( uint32 index = 0; index < schema._dependencyCount; ++index )
        {
            hash = LayoutSerializerInternal::hashCombineInteger( hash, getSchemaHash( LayoutInterpreter::requireDependency( schema, index ) ) );
        }
        schema._schemaHash.store( hash, std::memory_order_release );
        return hash;
    }

    void LayoutSerializer::stopForMissingSchema( const hashed_string& fullyQualifiedName, const Error& reason )
    {
        // 대체 값(0 해시, 빈 결과)을 돌려주면 그 값이 핸드셰이크 해시나 롤백 상태에 섞입니다. 고칠 곳은 선언이므로 멈춥니다.
        FatalFormat::reportFatalError( "'%#' has no layout schema: %#", fullyQualifiedName.c_str(), reason );
    }

    bool LayoutSerializer::writeWithSchema( const LayoutSchema& schema, const void* pObject, BitWriter& writer )
    {
        writer.writeBits64( getSchemaHash( schema ), BitMath::kUint64Bits );
        return LayoutInterpreter::writeObject( schema, writer, pObject, 0 );
    }

    LayoutReadResult LayoutSerializer::readWithSchema( const LayoutSchema& schema, const hashed_string& typeFullyQualifiedName, BitReader& reader, void* pObject )
    {
        const uint64 schemaHash = reader.readBits64( BitMath::kUint64Bits );
        if ( reader.hasFailed() )
            return LayoutReadResult::Truncated;
        if ( schemaHash != getSchemaHash( schema ) )
        {
            // 마이그레이션 표: 키는 (대상 타입, 기록된 해시), 값은 옛 비트를 지금 객체로 읽는 함수다. 없으면 거절한다 — 옛 비트를 지금 배치로 읽는 폴백은 없다.
            const LayoutSchemaMigration* pMigration = LayoutSchemaMigration::find( typeFullyQualifiedName, schemaHash );
            if ( pMigration == nullptr )
                return LayoutReadResult::SchemaMismatch;
            const LayoutReadResult result = pMigration->_pFunction( reader, pObject );
            if ( reader.hasFailed() )
                return LayoutReadResult::Truncated;
            if ( result != LayoutReadResult::Ok )
                return result;
            // 옮긴 값도 같은 해시 길(`readBodyWithSchema`)과 같은 끝을 지난다 — 읽기 검증과 남은 바이트 거절.
            const LayoutReadResult validated = LayoutInterpreter::validateObject( schema, pObject );
            if ( validated != LayoutReadResult::Ok )
                return validated;
            const LayoutReadResult bodyEnd = LayoutInterpreter::validateBodyEnd( reader );
            if ( bodyEnd == LayoutReadResult::Ok )
                SerializePostReadEntry::apply( typeFullyQualifiedName.view(), pObject );
            return bodyEnd;
        }
        return readBodyWithSchema( schema, typeFullyQualifiedName, reader, pObject );
    }

    SW_DEFINE_REGISTRY( LayoutSchemaMigration::getEntries, RegistrationList<const LayoutSchemaMigration>, RegistrationOrder::Insertion )

    string LayoutSchemaMigration::getEntryName() const
    {
        return LayoutSerializerInternal::makeName( _pTypeFullyQualifiedName, _fromSchemaHash ).toString();
    }

    const LayoutSchemaMigration* LayoutSchemaMigration::find( const hashed_string& typeFullyQualifiedName, const uint64 fromSchemaHash )
    {
        return getEntries().findByName( LayoutSerializerInternal::makeName( typeFullyQualifiedName.c_str(), fromSchemaHash ).view() ); // 읽기 길에서 할당하지 않는다(스택 글)
    }

    bool LayoutSerializer::writeBodyWithSchema( const LayoutSchema& schema, const void* pObject, BitWriter& writer )
    {
        return LayoutInterpreter::writeObject( schema, writer, pObject, 0 );
    }

    LayoutReadResult LayoutSerializer::readPropertiesWithSchema( const LayoutSchema& schema, BitReader& reader, void* pObject )
    {
        const LayoutReadResult result = LayoutInterpreter::readObject( schema, reader, pObject, 0 );
        // 모자란 스트림은 0 을 읽으므로 그 전에 범위 · 열거자 검사가 먼저 걸릴 수 있습니다. 원인은 잘림입니다.
        if ( reader.hasFailed() )
            return LayoutReadResult::Truncated;
        return result;
    }

    bool LayoutSerializer::equalsFieldWithSchema( const LayoutSchema& schema, const uint32 fieldIndex, const void* pA, const void* pB )
    {
        return LayoutInterpreter::equalsChildren( schema, fieldIndex, 1, pA, pB );
    }

    LayoutReadResult LayoutSerializer::readBodyWithSchema( const LayoutSchema& schema, const hashed_string& typeFullyQualifiedName, BitReader& reader, void* pObject )
    {
        const LayoutReadResult result = readPropertiesWithSchema( schema, reader, pObject );
        if ( result != LayoutReadResult::Ok )
            return result;
        const LayoutReadResult bodyEnd = LayoutInterpreter::validateBodyEnd( reader );
        if ( bodyEnd == LayoutReadResult::Ok )
            SerializePostReadEntry::apply( typeFullyQualifiedName.view(), pObject ); // 안쪽 의존 객체는 `readField` 가 이미 세웠다
        return bodyEnd;
    }

    optional<float32> LayoutSerializer::findSteppedValue( const float32 value, const float32 minValue, const float32 maxValue, const float32 step )
    {
        uint32 indexCount = 0;
        if ( MathUtil::isFinite( value ) == false || LayoutFieldCodec::tryComputeQuantizedIndexCount( minValue, maxValue, step, indexCount ) == false )
            return nullopt;
        return LayoutSerializerInternal::computeQuantizedValue( LayoutSerializerInternal::computeQuantizedIndex( value, minValue, maxValue, step, indexCount ), minValue, maxValue, step );
    }

    bool LayoutSerializer::equalsWithSchema( const LayoutSchema& schema, const void* pA, const void* pB )
    {
        return LayoutInterpreter::equalsObject( schema, pA, pB );
    }
} // namespace sw
