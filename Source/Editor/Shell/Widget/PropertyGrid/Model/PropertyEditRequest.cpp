#include "pch.h"

#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyEditRequest.h"

#include "Core/Memory/Memory.h"
#include "Core/Memory/MemoryBlock.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridBuiltinValue.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridLayout.h"

#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"

#include "Foundation/Reflection/EnumInfo.h"
#include "Foundation/Reflection/IContainerWrapper.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw::editor
{
    namespace
    {
        struct PropertyEditRequestInternal
        {
            /** @brief 경로를 푼 값 자리 — 프로퍼티를 가진 객체와 프로퍼티. 원소 · 맵 값은 만든 원소 프로퍼티를 함께 든다(오프셋 0 이라 값 주소가 곧 객체 주소다). */
            struct Slot
            {
                MutableObjectAddress     _instance{ nullptr };
                const PropertyInfo*      _pProp{ nullptr };
                unique_ptr<PropertyInfo> _pOwnedProp{};
            };

            /** @brief 맵 항목 하나의 순회 순번과 값 주소입니다. 찾지 못했으면 `_pValue` 가 nullptr 입니다. */
            struct MapEntry
            {
                size_t _ordinal{ 0 };
                void*  _pValue{ nullptr };
            };

            /**
             * @brief 맵 항목마다 순회 순번 · 키 글 · 값 주소를 @p fn 에 넘깁니다. @p fn 이 true 를 돌려주면 뒤 항목은 보지 않습니다.
             * @details 맵 항목을 찾는 길(UI 순번 → 키 글, 경로 마디 · 지우기 · 더하기의 키 글 → 항목)이 모두 이 순회 하나를 쓴다. 키 글은 저작 문맥의 값 글이다.
             *          @p pContainer 가 const 이면 읽기 순회(`forEach`)이고 값 주소도 const 다.
             */
            template <typename TContainer, typename TFn>
            static void forEachMapEntry( const PropertyInfo& prop, const IMapContainerWrapper& mapWrapper, TContainer* pContainer, TFn&& fn )
            {
                static_assert( std::is_void_v<std::remove_const_t<TContainer>>, "forEachMapEntry takes a type-erased container address" );
                const SerializeContext& context  = SerializeContext::getDefault( SerializePurpose::Authoring );
                size_t                  ordinal  = 0;
                bool                    bStopped = false;
                // 키 글 버퍼는 한 번 만들어 항목마다 비워 쓴다. 항목마다 힙 글을 지으면 큰 맵의 찾기 한 번이 항목 수만큼 할당한다.
                StringBuilder<constant::buffer::kMax8192> keyText;
                const auto                                visit = [&]( const void* pKey, TContainer* pValue )
                {
                    if ( bStopped )
                        return;
                    keyText.clear();
                    ValueSerializer::valueToText( keyText, ValueAddress{ pKey }, prop._container._keyTypeName, context );
                    bStopped = fn( ordinal++, keyText.view(), pValue );
                };
                if constexpr ( std::is_const_v<TContainer> )
                {
                    mapWrapper.forEach( pContainer, SW_DELEGATE_LAMBDA( MapForEachDelegate, [&]( const void* pKey, const void* pValue )
                    { visit( pKey, pValue ); } ) );
                }
                else
                {
                    mapWrapper.forEachMutable( pContainer, SW_DELEGATE_LAMBDA( MapForEachMutableDelegate, [&]( const void* pKey, void* pValue )
                    { visit( pKey, pValue ); } ) );
                }
            }

            /** @brief 키 글이 @p keyText 인 맵 항목입니다. */
            static MapEntry findMapEntry( const PropertyInfo& prop, const IMapContainerWrapper& mapWrapper, void* pContainer, string_view keyText )
            {
                MapEntry found;
                forEachMapEntry( prop, mapWrapper, pContainer, [&]( size_t ordinal, string_view entryKeyText, void* pValue )
                {
                    if ( entryKeyText != keyText )
                        return false;
                    found = MapEntry{ ordinal, pValue };
                    return true;
                } );
                return found;
            }

            /** @brief 컨테이너 프로퍼티 @p prop(인스턴스 @p pInstance)의 @p node 자리 값 주소입니다. 없으면 nullptr 입니다. */
            static void* findContainerValue( const PropertyInfo& prop, void* pInstance, const PropertyEditPath::Node& node )
            {
                if ( prop._container._pWrapper == nullptr )
                    return nullptr;
                void* const pContainer = prop.getRawPointer( pInstance );
                if ( pContainer == nullptr )
                    return nullptr;
                if ( node._step == PropertyPathStep::Element )
                {
                    const ISequenceContainerWrapper* pSeq = prop._container._pWrapper->asSequence();
                    if ( pSeq == nullptr || static_cast<size_t>( node._ordinal ) >= pSeq->getSize( pContainer ) )
                        return nullptr;
                    return pSeq->getElement( pContainer, node._ordinal );
                }
                const IMapContainerWrapper* pMap = prop._container._pWrapper->asMap();
                return pMap != nullptr ? findMapEntry( prop, *pMap, pContainer, node._keyText )._pValue : nullptr;
            }

            /** @brief 인스턴스 @p root(타입 @p type)에서 @p path 를 풉니다. 그리드의 모으기(`PropertyGridViewModel::appendChildRows`)와 같은 걸음이다. */
            static bool tryResolve( MutableObjectAddress root, const TypeInfo& type, const TypeRegistry& registry, const PropertyEditPath& path, Slot& outSlot )
            {
                const PropertyInfo* pProp = type.findProperty( path._root );
                if ( pProp == nullptr )
                    return false;
                void*                    pInstance = root.get();
                unique_ptr<PropertyInfo> pOwned;
                for ( const PropertyEditPath::Node& node : path._listNode )
                {
                    if ( node._step == PropertyPathStep::Field )
                    {
                        const TypeInfo*     pFieldType = pProp->_bIsContainer ? nullptr : registry.findType( pProp->_typeName );
                        void* const         pNested    = pProp->getRawPointer( pInstance );
                        const PropertyInfo* pField     = pFieldType != nullptr ? pFieldType->findProperty( node._name ) : nullptr;
                        if ( pNested == nullptr || pField == nullptr )
                            return false;
                        pInstance = pNested;
                        pProp     = pField; // 레지스트리의 것이다 — 앞 마디가 만든 원소 프로퍼티는 이제 놓아도 된다
                        pOwned.reset();
                        continue;
                    }
                    void* const pValue = findContainerValue( *pProp, pInstance, node );
                    if ( pValue == nullptr )
                        return false;
                    unique_ptr<PropertyInfo> pElementProp = make_unique<PropertyInfo>( PropertyGridLayout::makeElementProperty( *pProp ) );
                    pInstance                             = pValue;
                    pProp                                 = pElementProp.get();
                    pOwned                                = std::move( pElementProp );
                }
                outSlot._instance   = MutableObjectAddress{ pInstance };
                outSlot._pProp      = pProp;
                outSlot._pOwnedProp = std::move( pOwned );
                return true;
            }

            /** @brief 시퀀스의 @p ordinal 번째 원소 글입니다(저작 문맥의 값 글). 화면의 순번을 요청에 담을 글로 바꾸는 쪽과 적용 쪽이 같은 함수를 쓴다. */
            static string formatElementText( const PropertyInfo& prop, const ISequenceContainerWrapper& sequence, const void* pContainer, size_t ordinal )
            {
                return ValueSerializer::formatValueText( ValueAddress{ sequence.getElementConst( pContainer, ordinal ) }, prop._container._elementTypeName,
                                                         SerializeContext::getDefault( SerializePurpose::Authoring ), prop.findElementBinding() );
            }

            /** @brief 원소 글이 @p elementText 인 원소의 순번입니다. 없으면 크기(범위 밖)라 지우기 · 고치기가 거절한다. */
            static size_t findElement( const PropertyInfo& prop, const ISequenceContainerWrapper& sequence, const void* pContainer, string_view elementText )
            {
                const size_t count = sequence.getSize( pContainer );
                for ( size_t ordinal = 0; ordinal < count; ++ordinal )
                {
                    if ( formatElementText( prop, sequence, pContainer, ordinal ) == elementText )
                        return ordinal;
                }
                return count;
            }

            static bool setValue( const Slot& slot, const TaskValue& value, uint64 changeMask )
            {
                const PropertyInfo& prop = *slot._pProp;
                if ( prop._bIsBitField == SW_TRUE )
                {
                    const bool* pValue = value.getStoredSize() == sizeof( bool ) ? value.getPointer<bool>() : nullptr;
                    if ( pValue == nullptr )
                        return false;
                    prop.setValue<bool>( slot._instance.get(), *pValue );
                    return true;
                }
                const PropertyGridBuiltinValue* pBuiltin = PropertyGridBuiltinValue::findBuiltin( prop._typeName.c_str() );
                void* const                     pMember  = prop.getValuePointer<void>( slot._instance.get() );
                if ( pBuiltin == nullptr || pMember == nullptr )
                    return false;
                if ( changeMask == 0 )
                    return pBuiltin->_pWriteValue( value, pMember );
                // 바뀐 float32 성분만 옮긴다 — 다중 선택의 나머지 대상은 다른 축을 지킨다.
                const uint8* pSource = static_cast<const uint8*>( pBuiltin->_pFindTaskValue( value ) );
                if ( pSource == nullptr )
                    return false;
                for ( size_t component = 0; component < value.getStoredSize() / sizeof( float32 ); ++component )
                {
                    const size_t offset = component * sizeof( float32 );
                    if ( ( changeMask & ( uint64{ 1 } << component ) ) != 0 )
                        Memory::copy( static_cast<uint8*>( pMember ) + offset, pSource + offset, sizeof( float32 ) );
                }
                return true;
            }

            static bool setNumber( const Slot& slot, float64 storedValue )
            {
                const PropertyInfo&             prop          = *slot._pProp;
                const PropertyGridBuiltinValue* pBuiltin      = PropertyGridBuiltinValue::findBuiltin( prop._typeName.c_str() );
                void* const                     pMember       = prop.getValuePointer<void>( slot._instance.get() );
                const bool                      bNumberWidget = pBuiltin != nullptr && ( pBuiltin->_widget == PropertyGridValueWidget::Number || pBuiltin->_widget == PropertyGridValueWidget::Duration );
                if ( bNumberWidget == false || pMember == nullptr )
                    return false;
                // 위젯은 `UIMin` · `UIMax` 안에서 움직이고, 값은 항상 `Min` · `Max` 로 제한한다(`PropertyGridNumericRange` — 직접 입력이 범위 밖일 수 있다).
                // 수는 칸의 수 읽기와 같은 단위다(시간 길이는 칸 단위로 센 수, `PropertyInfo::writeNumber`).
                const PropertyGridNumericRange range = PropertyGridLayout::getNumericRange( prop, ObjectAddress{ slot._instance } );
                return prop.writeNumber( static_cast<ReflectBuiltinIndex>( pBuiltin->_index ), pMember, PropertyGridLayout::clampToAllowedRange( range, storedValue ) );
            }

            static bool setText( const Slot& slot, const string& text )
            {
                // 그 프로퍼티 하나만 쓴다(비트필드는 그 비트만). `{"이름":값}` 을 JSON 으로 읽히면 읽기에서 빠진 프로퍼티마다 기본값을 채워 다른 프로퍼티까지 바뀐다.
                if ( PropertySerializer::applyPropertyText( *slot._pProp, slot._instance, text, SerializeContext::getDefault( SerializePurpose::Authoring ) ) )
                    return true;
                SW_LOG_WARNING_ID( "EditorPropertyGrid.CouldNotApplied", "'%#' could not be applied to %#", text.c_str(), slot._pProp->_name.c_str() );
                return false;
            }

            static bool setEnum( const Slot& slot, const TypeRegistry& registry, int64 value, uint64 changeMask )
            {
                const EnumInfo* pEnumInfo = registry.findEnum( slot._pProp->_typeName );
                void* const     pMemory   = slot._pProp->getValuePointer<void>( slot._instance.get() );
                if ( pEnumInfo == nullptr || pMemory == nullptr )
                    return false;
                const int64 mask = static_cast<int64>( changeMask );
                if ( mask != 0 )
                    value = ( pEnumInfo->readValueFromMemory( pMemory ) & ~mask ) | ( value & mask );
                // enum 의 실제 크기로 쓴다. int32 로 쓰면 uint8 enum 뒤의 필드를 덮어쓴다(`CameraComponent::_role` 을 고르면 `_bOrthographic` 이 꺼졌다).
                pEnumInfo->writeValueToMemory( pMemory, value );
                return true;
            }

            /**
             * @brief 깊이 0 프로퍼티에 기본 인스턴스 @p defaultRoot 의 값을 옮깁니다. 기본 인스턴스가 없거나 경로에 마디가 있으면 false 입니다.
             * @details 값 글로 옮기지 않는다 — 컨테이너의 글은 원소 수(`[n]`)뿐이고 빈 optional 은 글이 없어 되읽지 못한다.
             */
            static bool resetToDefault( const Slot& slot, const PropertyEditPath& path, ObjectAddress defaultRoot )
            {
                const bool bHasDefault = path._listNode.empty() && defaultRoot.get() != nullptr;
                if ( bHasDefault == false || PropertySerializer::isOwnedPointerContainer( *slot._pProp ) )
                    return false;
                if ( PropertySerializer::copyPropertyValue( *slot._pProp, defaultRoot, slot._instance, SerializeContext::getDefault( SerializePurpose::Authoring ) ) )
                    return true;
                SW_LOG_WARNING_ID( "EditorPropertyGrid.CouldNotReset", "%# 을 기본값으로 되돌리지 못했습니다", slot._pProp->_name.c_str() );
                return false;
            }

            static bool addMapEntry( const PropertyInfo& prop, void* pContainer, string_view keyText )
            {
                const IMapContainerWrapper* pMapWrapper = prop._container._pWrapper->asMap();
                if ( pMapWrapper == nullptr )
                    return false;
                const IMapContainerWrapper& mapWrapper = *pMapWrapper;
                const SerializeContext&     context    = SerializeContext::getDefault( SerializePurpose::Authoring );
                // 키를 키 타입으로 읽어 본다. 같은 키(텍스트가 같다)가 이미 있으면 값을 덮어쓰지 않는다.
                const StagedMapEntry entry{ mapWrapper };
                void* const          pKey      = entry.getKey();
                bool                 bInserted = false;
                if ( ValueSerializer::parseTextValue( MutableValueAddress{ pKey }, prop._container._keyTypeName, keyText, context ) )
                {
                    const string stagedText = ValueSerializer::formatValueText( ValueAddress{ pKey }, prop._container._keyTypeName, context );
                    if ( findMapEntry( prop, mapWrapper, pContainer, stagedText )._pValue == nullptr )
                    {
                        mapWrapper.insertKeyValue( pContainer, pKey, entry.getValue() );
                        bInserted = true;
                    }
                }
                return bInserted;
            }

            /** @brief 컨테이너 편집입니다. 비우기 · 기본 원소 더하기는 컨테이너가 풀리면 true, 지우기 · 고치기 · 더하기는 실제로 했을 때만 true 다. */
            static bool editContainer( const Slot& slot, const PropertyEditRequest& request )
            {
                const PropertyInfo& prop = *slot._pProp;
                if ( prop._container._pWrapper == nullptr )
                    return false;
                void* const pContainer = prop.getRawPointer( slot._instance.get() );
                if ( pContainer == nullptr )
                    return false;
                const ISequenceContainerWrapper* pSeq    = prop._container._pWrapper->asSequence();
                const SerializeContext&          context = SerializeContext::getDefault( SerializePurpose::Authoring );
                const auto                       fill    = [&]( void* pElement ) -> bool
                { return ValueSerializer::parseTextValue( MutableValueAddress{ pElement }, prop._container._elementTypeName, request._text, context, prop.findElementBinding() ); };
                switch ( request._type )
                {
                    case PropertyEditType::AddElement:
                    {
                        if ( pSeq != nullptr )
                            pSeq->addDefaultElement( pContainer );
                        return true;
                    }
                    case PropertyEditType::ClearElements:
                    {
                        if ( pSeq != nullptr )
                            pSeq->clear( pContainer );
                        return true;
                    }
                    case PropertyEditType::RemoveMapEntry:
                    {
                        // 요청은 한 틱 뒤 게임 단계에 적용되고 그 사이 맵 순회 차례가 같다는 계약이 없어 키 글로 찾는다.
                        const IMapContainerWrapper* pMap = prop._container._pWrapper->asMap();
                        if ( pMap == nullptr )
                            return false;
                        const MapEntry entry = findMapEntry( prop, *pMap, pContainer, request._text );
                        return entry._pValue != nullptr && pMap->removeAt( pContainer, entry._ordinal );
                    }
                    case PropertyEditType::AddMapEntry:
                    {
                        return addMapEntry( prop, pContainer, request._text );
                    }
                    case PropertyEditType::ReplaceKeyedElement:
                    {
                        return pSeq != nullptr && pSeq->replaceElement( pContainer, findElement( prop, *pSeq, pContainer, request._elementText ), SW_DELEGATE_LAMBDA( ElementFillDelegate, fill ) );
                    }
                    case PropertyEditType::RemoveKeyedElement:
                    {
                        return pSeq != nullptr && pSeq->removeAt( pContainer, findElement( prop, *pSeq, pContainer, request._elementText ) );
                    }
                    case PropertyEditType::AddKeyedElement:
                    {
                        return pSeq != nullptr && pSeq->appendElement( pContainer, pSeq->getSize( pContainer ), SW_DELEGATE_LAMBDA( ElementFillDelegate, fill ) );
                    }
                    case PropertyEditType::SetValue:
                    case PropertyEditType::SetNumber:
                    case PropertyEditType::SetText:
                    case PropertyEditType::SetEnum:
                    case PropertyEditType::ResetToDefault:
                    {
                        return false;
                    }
                }
                return false;
            }
        };
    } // namespace

    PropertyEditResult PropertyEditRequest::applyTo( MutableObjectAddress root, const TypeInfo& type, const TypeRegistry& registry, ObjectAddress defaultRoot ) const
    {
        using Internal = PropertyEditRequestInternal;
        Internal::Slot slot;
        if ( root.get() == nullptr || Internal::tryResolve( root, type, registry, _path, slot ) == false )
            return PropertyEditResult::Unresolved;
        bool bApplied = false;
        switch ( _type )
        {
            case PropertyEditType::SetValue:
                bApplied = Internal::setValue( slot, _value, _changeMask );
                break;
            case PropertyEditType::SetNumber:
                bApplied = Internal::setNumber( slot, _number );
                break;
            case PropertyEditType::SetText:
                bApplied = Internal::setText( slot, _text );
                break;
            case PropertyEditType::SetEnum:
                bApplied = Internal::setEnum( slot, registry, _integer, _changeMask );
                break;
            case PropertyEditType::ResetToDefault:
                bApplied = Internal::resetToDefault( slot, _path, defaultRoot );
                break;
            case PropertyEditType::AddElement:
            case PropertyEditType::ClearElements:
            case PropertyEditType::RemoveMapEntry:
            case PropertyEditType::AddMapEntry:
            case PropertyEditType::ReplaceKeyedElement:
            case PropertyEditType::RemoveKeyedElement:
            case PropertyEditType::AddKeyedElement:
                bApplied = Internal::editContainer( slot, *this );
                break;
        }
        return bApplied ? PropertyEditResult::Applied : PropertyEditResult::Rejected;
    }

    bool PropertyEditRequest::tryGetMapKeyText( const PropertyInfo& prop, const void* pContainer, size_t ordinal, string& outKeyText )
    {
        const IMapContainerWrapper* pMap = prop._container._pWrapper != nullptr ? prop._container._pWrapper->asMap() : nullptr;
        if ( pMap == nullptr || pContainer == nullptr )
            return false;
        bool bFound = false;
        PropertyEditRequestInternal::forEachMapEntry( prop, *pMap, pContainer, [&]( size_t entryOrdinal, string_view keyText, const void* /*pValue*/ )
        {
            if ( entryOrdinal != ordinal )
                return false;
            outKeyText = string{ keyText };
            bFound     = true;
            return true;
        } );
        return bFound;
    }

    bool PropertyEditRequest::tryGetElementText( const PropertyInfo& prop, const void* pContainer, size_t ordinal, string& outElementText )
    {
        const ISequenceContainerWrapper* pSeq      = prop._container._pWrapper != nullptr ? prop._container._pWrapper->asSequence() : nullptr;
        const bool                       bSequence = pSeq != nullptr && pContainer != nullptr;
        if ( bSequence == false || ordinal >= pSeq->getSize( pContainer ) )
            return false;
        outElementText = PropertyEditRequestInternal::formatElementText( prop, *pSeq, pContainer, ordinal );
        return true;
    }
} // namespace sw::editor
