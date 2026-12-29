#include "pch.h"

#include "Engine/Data/Serialization/Serializer/ContainerVisitor.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"

#include "Foundation/Reflection/IContainerWrapper.h"

namespace sw
{
    namespace
    {
        struct ContainerElementPlan;

        /** @brief 원소 모양 하나를 적고 읽는 법입니다. 모양은 이 줄 자체입니다 — 더할 때 `ContainerVisitorInternal` 에 줄 하나를 두고 `ContainerElementPlan::make` 가 고릅니다. */
        struct ContainerElementOps
        {
            void ( *_pWrite )( const void* pElement, const NestedContainerInfo& nested, const ContainerElementPlan& plan, ContainerSlot slot, ContainerVisitor::IWriter& writer,
                               const SerializeContext& context );
            ContainerReadResult ( *_pRead )( void* pElement, const NestedContainerInfo& nested, const ContainerElementPlan& plan, ContainerSlot slot, ContainerVisitor::IReader& reader,
                                             const SerializeContext& context );
            bool _bInsertedByFactory; ///< 원소를 넣는 것은 팩토리라, 시퀀스는 컨테이너를 비우지 않고 `readOwnedPointer` 만 부릅니다.
        };

        /** @brief 컨테이너 하나의 원소 계획입니다. 원소마다 타입 표를 다시 찾지 않게 순회 전에 한 번 만듭니다. */
        struct ContainerElementPlan
        {
            const TypeInfo*            _pElementType{ nullptr }; ///< 값 구조체 원소일 때 그 타입입니다.
            const ContainerElementOps* _pOps{ nullptr };         ///< 원소가 실리는 모양(중첩 컨테이너 · 소유 포인터 · 값 구조체 · 스칼라)을 적고 읽는 법입니다. `make` 가 고릅니다.
        };

        struct ContainerVisitorInternal
        {
            /** @brief 읽기 전에 잡는 원소 수의 상한입니다 — 파일의 개수 칸 하나로 큰 할당을 하지 않게. */
            static constexpr size_t kMaxReserveElementCount = MathUtil::kMaxUInt16;

            static void writeNested( const void* pElement, const NestedContainerInfo& nested, const ContainerElementPlan& /*plan*/, const ContainerSlot slot,
                                     ContainerVisitor::IWriter& writer, const SerializeContext& context )
            {
                writer.beginNestedContainer( slot );
                ContainerVisitor::write( ValueAddress{ pElement }, *nested._pElementNested, writer, context );
                writer.endNestedContainer( slot );
            }

            static void writeOwnedPointer( const void*                pElement, const NestedContainerInfo& /*nested*/, const ContainerElementPlan& /*plan*/, const ContainerSlot /*slot*/,
                                           ContainerVisitor::IWriter& writer, const SerializeContext& /*context*/ )
            {
                const void* const* ppObject = static_cast<const void* const*>( pElement );
                writer.writeOwnedPointer( ObjectAddress{ ppObject != nullptr ? *ppObject : nullptr } );
            }

            static void writeValueObject( const void* pElement, const NestedContainerInfo& nested, const ContainerElementPlan& plan, const ContainerSlot slot,
                                          ContainerVisitor::IWriter& writer, const SerializeContext& /*context*/ )
            {
                writer.writeValueObject( ValueAddress{ pElement }, nested._elementTypeName, *plan._pElementType, slot );
            }

            static void writeScalar( const void* pElement, const NestedContainerInfo& nested, const ContainerElementPlan& /*plan*/, const ContainerSlot slot,
                                     ContainerVisitor::IWriter& writer, const SerializeContext& /*context*/ )
            {
                writer.writeScalar( ValueAddress{ pElement }, nested._elementTypeName, slot );
            }

            [[nodiscard]] static ContainerReadResult readNested( void* pElement, const NestedContainerInfo&               nested, const ContainerElementPlan& /*plan*/,
                                                                 const ContainerSlot /*slot*/, ContainerVisitor::IReader& reader, const SerializeContext& context )
            {
                return ContainerVisitor::read( MutableValueAddress{ pElement }, *nested._pElementNested, reader, context );
            }

            /** @brief 시퀀스만 — `readSequence` 가 먼저 가른다(맵 값 계획은 이 모양을 만들지 않는다). */
            [[nodiscard]] static ContainerReadResult readOwnedPointerValue( void* /*pElement*/, const NestedContainerInfo& /*nested*/, const ContainerElementPlan& /*plan*/,
                                                                            const ContainerSlot /*slot*/, ContainerVisitor::IReader& /*reader*/, const SerializeContext& /*context*/ )
            {
                return ContainerReadResult::StreamBroken;
            }

            [[nodiscard]] static ContainerReadResult readValueObject( void* pElement, const NestedContainerInfo& nested, const ContainerElementPlan& plan,
                                                                      const ContainerSlot slot, ContainerVisitor::IReader& reader, const SerializeContext& /*context*/ )
            {
                return reader.readValueObject( MutableValueAddress{ pElement }, nested._elementTypeName, *plan._pElementType, slot );
            }

            [[nodiscard]] static ContainerReadResult readScalar( void* pElement, const NestedContainerInfo& nested, const ContainerElementPlan& /*plan*/,
                                                                 const ContainerSlot slot, ContainerVisitor::IReader& reader, const SerializeContext& /*context*/ )
            {
                return reader.readScalar( MutableValueAddress{ pElement }, nested._elementTypeName, slot );
            }

            static constexpr ContainerElementOps kNestedContainer{ &writeNested, &readNested, false };              ///< 원소가 또 컨테이너입니다(`NestedContainerInfo::_pElementNested`).
            static constexpr ContainerElementOps kOwnedPointer{ &writeOwnedPointer, &readOwnedPointerValue, true }; ///< 다형 소유 포인터(`T*`) — 런타임 타입 + 본문. 시퀀스 원소만입니다.
            static constexpr ContainerElementOps kValueObject{ &writeValueObject, &readValueObject, false };        ///< 반사된 값 구조체(`ValueSerializer::findNestedObjectType`).
            static constexpr ContainerElementOps kScalar{ &writeScalar, &readScalar, false };                       ///< 그 밖의 값(텍스트 · 바이너리 핸들러 · enum).

            [[nodiscard]] static ContainerReadResult readSequence( void* pContainer, const ISequenceContainerWrapper& sequence, const NestedContainerInfo& nested,
                                                                   ContainerVisitor::IReader& reader, const SerializeContext& context )
            {
                size_t                    expectedCount{ 0 };
                const ContainerReadResult opened = reader.beginSequence( expectedCount );
                if ( opened != ContainerReadResult::Read )
                    return opened;

                const ContainerElementPlan plan = ContainerVisitorInternal::make( nested, ContainerSlot::SequenceElement, context );
                if ( plan._pOps->_bInsertedByFactory )
                {
                    return reader.forEachElement( SW_DELEGATE_LAMBDA( ContainerElementVisitDelegate, [&reader]( size_t ) -> ContainerReadResult
                    {
                        return reader.readOwnedPointer();
                    } ) );
                }

                sequence.clear( pContainer );
                if ( expectedCount > 0 )
                    sequence.reserve( pContainer, MathUtil::min( expectedCount, kMaxReserveElementCount ) );

                // 읽기는 형식이, 넣는 방법은 컨테이너가 정한다 — `set` 은 다 읽은 뒤 넣고, 고정 배열은 순번의 칸을 채운다.
                SequenceElementReader elementReader{ pContainer, sequence, nested, plan, reader, context };
                return reader.forEachElement( SW_DELEGATE_METHOD( ContainerElementVisitDelegate, &SequenceElementReader::readElement, &elementReader ) );
            }

            /**
             * @brief 시퀀스 원소를 하나씩 읽어 넣는 상태입니다. 읽기 · 채우기 콜백은 이 객체의 멤버 함수로 붙는다 — 참조 여섯을 람다로 캡처하면 델리게이트 인라인 버퍼를 넘는다.
             * @details 두 콜백 모두 `forEachElement` 안에서 불리고 끝난다(이 객체는 `readSequence` 의 지역이다).
             */
            struct SequenceElementReader
            {
                void*                            _pContainer{ nullptr };
                const ISequenceContainerWrapper& _sequence;
                const NestedContainerInfo&       _nested;
                const ContainerElementPlan&      _plan;
                ContainerVisitor::IReader&       _reader;
                const SerializeContext&          _context;
                ContainerReadResult              _result{ ContainerReadResult::Read }; ///< 지금 원소의 읽기 결과(원소마다 다시 정한다)
                bool                             _bFilled{ false };                    ///< 지금 원소를 넣을 칸이 있었다

                ContainerReadResult readElement( size_t elementIndex )
                {
                    _result              = ContainerReadResult::Read;
                    _bFilled             = false;
                    const bool bAppended = _sequence.appendElement( _pContainer, elementIndex, SW_DELEGATE_METHOD( ElementFillDelegate, &SequenceElementReader::fillElement, this ) );
                    // 넣을 칸이 없었다(고정 배열보다 원소가 많다) — 형식이 그 원소를 지나간다.
                    if ( bAppended == false && _bFilled == false )
                        return _reader.skipElement( elementIndex );
                    return _result;
                }

                bool fillElement( void* pElement )
                {
                    _bFilled = true;
                    _result  = _plan._pOps->_pRead( pElement, _nested, _plan, ContainerSlot::SequenceElement, _reader, _context );
                    return _result == ContainerReadResult::Read;
                }
            };

            /** @brief 맵 항목(키 · 값)을 하나씩 읽어 넣는 상태입니다. 콜백은 멤버 함수로 붙는다(참조 여덟은 델리게이트 인라인 버퍼를 넘는다). `readMap` 의 지역이다. */
            struct MapElementReader
            {
                void*                       _pContainer;
                const IMapContainerWrapper& _map;
                const NestedContainerInfo&  _nested;
                const ContainerElementPlan& _plan;
                ContainerVisitor::IReader&  _reader;
                const SerializeContext&     _context;
                StagedMapEntry&             _entry; ///< 읽어 채우는 항목 — 원소마다 기본값으로 되돌린다

                ContainerReadResult readElement( size_t /*elementIndex*/ )
                {
                    const ContainerReadResult keyResult = _reader.readMapKey( MutableValueAddress{ _entry.getKey() }, _nested._keyTypeName );
                    // 키를 못 읽어도 자리를 알면 값을 읽는다 — 바이너리는 값을 지나야 다음 항목 자리에 선다.
                    ContainerReadResult valueResult{ ContainerReadResult::StreamBroken };
                    if ( ContainerVisitor::shouldStopReading( keyResult ) == false )
                        valueResult = _plan._pOps->_pRead( _entry.getValue(), _nested, _plan, ContainerSlot::MapValue, _reader, _context );

                    const bool bInsert = keyResult == ContainerReadResult::Read && valueResult == ContainerReadResult::Read;
                    if ( bInsert )
                        _map.insertKeyValue( _pContainer, _entry.getKey(), _entry.getValue() );
                    _entry.reset();
                    if ( bInsert )
                        return ContainerReadResult::Read;
                    return ContainerVisitor::mergeResult( ContainerVisitor::mergeResult( keyResult, valueResult ), ContainerReadResult::FieldFailed );
                }
            };

            [[nodiscard]] static ContainerReadResult readMap( void* pContainer, const IMapContainerWrapper& map, const NestedContainerInfo& nested,
                                                              ContainerVisitor::IReader& reader, const SerializeContext& context )
            {
                size_t                    expectedCount{ 0 };
                const ContainerReadResult opened = reader.beginMap( expectedCount );
                if ( opened != ContainerReadResult::Read )
                    return opened;

                map.clear( pContainer );
                const ContainerElementPlan plan = ContainerVisitorInternal::make( nested, ContainerSlot::MapValue, context );
                StagedMapEntry             entry{ map };
                MapElementReader           elementReader{ pContainer, map, nested, plan, reader, context, entry };
                return reader.forEachElement( SW_DELEGATE_METHOD( ContainerElementVisitDelegate, &MapElementReader::readElement, &elementReader ) );
            }

            /**
             * @brief @p nested 의 원소를 @p slot 자리에 둘 때의 계획을 만듭니다. 판정 순서는 중첩 → 소유 포인터 → 값 구조체 → 스칼라입니다.
             * @details 맵 값은 소유 포인터가 되지 않습니다 — 세 형식 모두 맵 값의 다형을 싣지 않고, 그 이름은 스칼라 길로 흐릅니다.
             */
            static ContainerElementPlan make( const NestedContainerInfo& nested, ContainerSlot slot, const SerializeContext& context )
            {
                ContainerElementPlan plan{};
                if ( nested._pElementNested != nullptr )
                {
                    plan._pOps = &ContainerVisitorInternal::kNestedContainer;
                }
                else if ( slot == ContainerSlot::SequenceElement && ValueSerializer::isOwnedPointerElementType( nested._elementTypeName ) )
                {
                    plan._pOps = &ContainerVisitorInternal::kOwnedPointer;
                }
                else
                {
                    plan._pElementType = ValueSerializer::findNestedObjectType( nested._elementTypeName, nested.findBinding( nested._elementTypeName ), context );
                    plan._pOps         = ( plan._pElementType != nullptr ) ? &ContainerVisitorInternal::kValueObject : &ContainerVisitorInternal::kScalar;
                }
                return plan;
            }
        };
    } // namespace

    void ContainerVisitor::write( const ValueAddress container, const NestedContainerInfo& nested, IWriter& writer, const SerializeContext& context )
    {
        const void* const pContainer = container.get();
        if ( pContainer == nullptr || nested._pWrapper == nullptr )
            return;

        const ISequenceContainerWrapper* pSequence = nested._pWrapper->asSequence();
        if ( pSequence != nullptr )
        {
            const ContainerElementPlan plan         = ContainerVisitorInternal::make( nested, ContainerSlot::SequenceElement, context );
            const size_t               elementCount = pSequence->getSize( pContainer );
            writer.beginSequence( elementCount );
            for ( size_t elementIndex = 0; elementIndex < elementCount; ++elementIndex )
            {
                plan._pOps->_pWrite( pSequence->getElementConst( pContainer, elementIndex ), nested, plan, ContainerSlot::SequenceElement, writer, context );
            }
            writer.endSequence();
            return;
        }

        const IMapContainerWrapper* pMap = nested._pWrapper->asMap();
        if ( pMap == nullptr )
            return;
        const ContainerElementPlan plan = ContainerVisitorInternal::make( nested, ContainerSlot::MapValue, context );
        writer.beginMap( pMap->getSize( pContainer ) );
        pMap->forEach( pContainer, [&]( const void* pKey, const void* pValue )
        {
            writer.beginMapEntry( ValueAddress{ pKey }, nested._keyTypeName );
            plan._pOps->_pWrite( pValue, nested, plan, ContainerSlot::MapValue, writer, context );
            writer.endMapEntry();
        } );
        writer.endMap();
    }

    ContainerReadResult ContainerVisitor::read( const MutableValueAddress container, const NestedContainerInfo& nested, IReader& reader, const SerializeContext& context )
    {
        void* const pContainer = container.get();
        if ( pContainer == nullptr || nested._pWrapper == nullptr )
            return ContainerReadResult::StreamBroken;

        const ISequenceContainerWrapper* pSequence = nested._pWrapper->asSequence();
        if ( pSequence != nullptr )
            return ContainerVisitorInternal::readSequence( pContainer, *pSequence, nested, reader, context );
        const IMapContainerWrapper* pMap = nested._pWrapper->asMap();
        if ( pMap != nullptr )
            return ContainerVisitorInternal::readMap( pContainer, *pMap, nested, reader, context );
        return ContainerReadResult::StreamBroken;
    }

    ContainerReadResult ContainerVisitor::mergeResult( const ContainerReadResult lhs, const ContainerReadResult rhs ) noexcept
    {
        return ( static_cast<uint8>( rhs ) > static_cast<uint8>( lhs ) ) ? rhs : lhs;
    }

    bool ContainerVisitor::shouldStopReading( const ContainerReadResult result ) noexcept
    {
        return result >= ContainerReadResult::StreamBroken;
    }

    FieldReadResult ContainerVisitor::toFieldResult( const ContainerReadResult result ) noexcept
    {
        if ( result == ContainerReadResult::ObjectRejected )
            return FieldReadResult::ObjectRejected;
        return makeFieldResult( result == ContainerReadResult::Read );
    }

    ContainerReadResult ContainerVisitor::toElementResult( const FieldReadResult result ) noexcept
    {
        if ( result == FieldReadResult::Read )
            return ContainerReadResult::Read;
        return result == FieldReadResult::FieldFailed ? ContainerReadResult::FieldFailed : ContainerReadResult::ObjectRejected;
    }

    FieldReadResult ContainerVisitor::makeFieldResult( const bool bRead ) noexcept
    {
        return bRead ? FieldReadResult::Read : FieldReadResult::FieldFailed;
    }
} // namespace sw
