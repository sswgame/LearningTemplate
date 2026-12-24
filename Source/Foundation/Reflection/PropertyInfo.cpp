#include "pch.h"

#include "Foundation/Reflection/PropertyInfo.h"

#include "Core/Base/Duration.h"
#include "Core/Container/DynamicBitset.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/MemoryBlock.h"
#include "Core/ReflectionSchema/ReflectUnit.h"
#include "Core/ReflectionSchema/ReflectionConstants.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringUtil.h"

#include "Foundation/Reflection/IContainerWrapper.h"
#include "Foundation/Reflection/PropertyEditorMetadata.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectValueBinding.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeDesc.h"
#include "Foundation/Reflection/TypeRegistry.h"

#include <charconv>

/**
 * @file PropertyInfo.cpp
 * @brief 프로퍼티의 리플렉션 정보입니다.
 */
namespace sw
{
    namespace
    {
        /** @brief 묶음이 있고 @p registry 가 엔진 레지스트리면 묶음에서, 아니면 이름으로 찾습니다 — 묶음은 엔진 레지스트리 세대의 사실이라 다른 레지스트리의 답을 담지 않는다. */
        ReflectValueFacts resolvePropertyFacts( const ReflectValueBinding* pBinding, const hashed_string& typeName, const TypeRegistry& registry )
        {
            if ( pBinding != nullptr && TypeRegistry::findBound() == &registry )
                return pBinding->resolve( typeName, registry );
            return ReflectValueFacts::find( typeName, registry );
        }

        /** @brief 중첩 단계 표를 바깥 → 안 순서의 목록으로 짓습니다. 단계가 없으면 nullptr 입니다. */
        shared_ptr<const vector<NestedContainerInfo>> makeNestedLevels( const NestedContainerDesc* pOuter )
        {
            if ( pOuter == nullptr )
                return nullptr;
            size_t levelCount = 0;
            for ( const NestedContainerDesc* pLevel = pOuter; pLevel != nullptr; pLevel = pLevel->_pElementNested )
            {
                ++levelCount;
            }
            shared_ptr<vector<NestedContainerInfo>> pLevels = make_shared<vector<NestedContainerInfo>>();
            pLevels->resize( levelCount ); // 단계끼리 주소로 잇는다 — 채우기 전에 한 번만 잡는다
            size_t levelIndex = 0;
            for ( const NestedContainerDesc* pLevel = pOuter; pLevel != nullptr; pLevel = pLevel->_pElementNested )
            {
                NestedContainerInfo& info = ( *pLevels )[levelIndex++];
                info._kind                = pLevel->_kind;
                info._typeName            = hashed_string( pLevel->_pTypeName );
                info._elementTypeName     = hashed_string( pLevel->_pElementTypeName );
                info._keyTypeName         = hashed_string( pLevel->_pKeyTypeName );
                info._wrapper             = pLevel->_pWrapper;
                info._elementNested       = levelIndex < levelCount ? &( *pLevels )[levelIndex] : nullptr;
            }
            return pLevels;
        }

        /** @brief 컨테이너가 아닌 칸에서 `MaxCount` 로 길이를 세는 형식(string · DynamicBitset)이면 그 형식, 아니면 None 입니다. */
        enum class MaxCountTextKind : uint8
        {
            None,
            String,
            Bitset,
        };

        MaxCountTextKind findMaxCountTextKind( const ReflectBuiltinIndex builtinIndex, const hashed_string& typeName )
        {
            // 형식 이름은 파서가 정규화해 싣는다(`sw::` 없음). DynamicBitset 은 원소 주소가 없어 컨테이너 래퍼가 아닌 글 핸들러로 읽힌다.
            static const hashed_string kBitsetTypeName( "DynamicBitset" );
            if ( builtinIndex == ReflectBuiltinIndex::kstring )
                return MaxCountTextKind::String;
            return typeName == kBitsetTypeName ? MaxCountTextKind::Bitset : MaxCountTextKind::None;
        }
    } // namespace
} // namespace sw

namespace sw
{
    const string* PropertyInfo::findCustomMeta( const hashed_string& key ) const noexcept
    {
        return _metadata->getEditor().findCustomMeta( key );
    }

    PropertyInfo::PropertyInfo() noexcept
        : _container{}
        , _pValueAccessor{ nullptr }
        , _pRepNotify{ nullptr }
        , _pStateValue{ nullptr }
        , _name{}
        , _typeName{}
        , _listAlias{}
        , _metadata{}
        , _pValueBindings{}
        , _pNestedLevels{}
        , _bitOffset{ 0 }
        , _bIsContainer{ SW_FALSE }
        , _bIsBitField{ SW_FALSE }
        , _bExternalKey{ SW_FALSE }
        , _reservedFlags{ 0 }
        , _offset{ 0 }
        , _bitMask{ MathUtil::kMaxUInt8 }
    {
    }

    PropertyName PropertyInfo::getPropertyName() const
    {
        return PropertyName::fromData( _name );
    }

    int64 PropertyInfo::getDurationKeyUnit() const noexcept
    {
        const hashed_string& durationName = ReflectBuiltinInfo::getBuiltinTypeName( ReflectBuiltinOf<Duration>::kIndex );
        const bool           bDuration    = _bIsContainer == SW_TRUE ? _container._elementTypeName == durationName : _typeName == durationName;
        return bDuration ? ReflectUnit::getNanosecondsOf( _metadata->_unit ) : 0;
    }

    PropertyAllowedRange PropertyInfo::computeAllowedRange( const void* pOwner ) const noexcept
    {
        PropertyAllowedRange range = _metadata->computeAllowedRange( pOwner );
        if ( getDurationKeyUnit() == 0 )
            return range;
        // 숫자 경계는 float32 로 보관하는데 시간 길이는 칸 단위의 float64 로 견준다. 적은 글(0.1)을 되살려야 경계와 같은 값이 밖이 되지 않는다.
        const auto restoreWritten = []( const float32 bound )
        {
            utf8       arrText[constant::buffer::kMax64]{};
            const auto written = std::to_chars( arrText, arrText + sizeof( arrText ), bound ); // float32 의 가장 짧은 표기는 15 자를 넘지 않는다
            float64    value   = static_cast<float64>( bound );
            const bool bParsed = StringUtil::parseDouble( string_view{ arrText, static_cast<size_t>( written.ptr - arrText ) }, value );
            SW_ASSERT( bParsed );
            return value;
        };
        if ( _metadata->_pReadMinRange == nullptr && range._bHasMin )
            range._min = restoreWritten( _metadata->_minRange );
        if ( _metadata->_pReadMaxRange == nullptr && range._bHasMax )
            range._max = restoreWritten( _metadata->_maxRange );
        return range;
    }

    bool PropertyInfo::isNumber( const ReflectBuiltinIndex builtinIndex ) const
    {
        if ( builtinIndex == ReflectBuiltinOf<Duration>::kIndex )
            return ReflectUnit::getNanosecondsOf( _metadata->_unit ) != 0;
        return ReflectBuiltinInfo::getBuiltinClass( builtinIndex ) == ReflectBuiltinClass::Number;
    }

    bool PropertyInfo::readNumber( const ReflectBuiltinIndex builtinIndex, const void* pValue, float64& outValue ) const
    {
        if ( builtinIndex != ReflectBuiltinOf<Duration>::kIndex )
            return ReflectBuiltinInfo::readNumber( builtinIndex, pValue, outValue );
        const int64 unitNanoseconds = ReflectUnit::getNanosecondsOf( _metadata->_unit );
        if ( pValue == nullptr || unitNanoseconds == 0 )
            return false;
        outValue = static_cast<const Duration*>( pValue )->toKeyUnit( unitNanoseconds );
        return true;
    }

    bool PropertyInfo::readObjectNumber( const ReflectBuiltinIndex builtinIndex, const void* pInstance, float64& outValue ) const
    {
        if ( pInstance == nullptr )
            return false;
        if ( _bIsBitField == SW_TRUE )
        {
            outValue = getValue<bool>( pInstance ) ? 1.0 : 0.0;
            return true;
        }
        const void* pValue = getRawPointer( pInstance );
        if ( readNumber( builtinIndex, pValue, outValue ) )
            return true;
        int64 integer = 0;
        if ( ReflectBuiltinInfo::getBuiltinClass( builtinIndex ) != ReflectBuiltinClass::Bool || ReflectBuiltinInfo::readInteger( builtinIndex, pValue, integer ) == false )
            return false;
        outValue = static_cast<float64>( integer );
        return true;
    }

    bool PropertyInfo::writeObjectNumber( const ReflectBuiltinIndex builtinIndex, void* pInstance, const float64 value ) const
    {
        if ( pInstance == nullptr )
            return false;
        if ( _bIsBitField == SW_TRUE || ReflectBuiltinInfo::getBuiltinClass( builtinIndex ) == ReflectBuiltinClass::Bool )
        {
            setValue<bool>( static_cast<uint8*>( pInstance ), value != 0.0 );
            return true;
        }
        return writeNumber( builtinIndex, getRawPointer( pInstance ), value );
    }

    bool PropertyInfo::writeNumber( const ReflectBuiltinIndex builtinIndex, void* pValue, const float64 value ) const
    {
        if ( builtinIndex != ReflectBuiltinOf<Duration>::kIndex )
            return ReflectBuiltinInfo::writeNumber( builtinIndex, pValue, value );
        Duration duration;
        if ( pValue == nullptr || Duration::fromKeyUnit( value, ReflectUnit::getNanosecondsOf( _metadata->_unit ), duration ) == false )
            return false;
        *static_cast<Duration*>( pValue ) = duration;
        return true;
    }

    uint8 PropertyInfo::getRangeComponentCount( const ReflectBuiltinIndex builtinIndex ) const
    {
        if ( isNumber( builtinIndex ) )
            return 1;
        const uint8 componentCount = ReflectBuiltinInfo::getBuiltinComponentCount( builtinIndex );
        switch ( ReflectBuiltinTraitTable::get( builtinIndex )._layout )
        {
            case ReflectBuiltinLayout::Ticks:
            {
                return 1;
            }
            case ReflectBuiltinLayout::Float32:
            {
                if ( builtinIndex == ReflectBuiltinIndex::kEulerAngles )
                    return 0;
                return componentCount <= kMaxRangeComponentCount ? componentCount : 0;
            }
            case ReflectBuiltinLayout::Int32:
            {
                return componentCount <= kMaxRangeComponentCount ? componentCount : 0;
            }
            case ReflectBuiltinLayout::Number:
            case ReflectBuiltinLayout::Angle:
            case ReflectBuiltinLayout::None:
            {
                break;
            }
        }
        return 0;
    }

    uint8 PropertyInfo::readRangeComponents( const ReflectBuiltinIndex builtinIndex, const void* pValue, float64 ( &outArrComponent )[kMaxRangeComponentCount] ) const
    {
        const uint8 count = pValue != nullptr ? getRangeComponentCount( builtinIndex ) : uint8{ 0 };
        if ( count == 0 )
            return 0;
        if ( isNumber( builtinIndex ) )
        {
            if ( readNumber( builtinIndex, pValue, outArrComponent[0] ) == false )
                return 0;
            return 1;
        }
        switch ( ReflectBuiltinTraitTable::get( builtinIndex )._layout )
        {
            case ReflectBuiltinLayout::Ticks:
            {
                // ticks 줄은 int64 틱 수 하나인 표준 배치 형식이다(`ReflectedValue.cpp` 가 컴파일 때 본다). 경계는 float32 라 2^53 을 넘는 틱의 정밀도는 상관없다.
                outArrComponent[0] = static_cast<float64>( *static_cast<const int64*>( pValue ) );
                return 1;
            }
            case ReflectBuiltinLayout::Float32:
            {
                for ( uint8 index = 0; index < count; ++index )
                {
                    outArrComponent[index] = static_cast<float64>( static_cast<const float32*>( pValue )[index] ); // f32 는 빈틈 없는 float32 성분이다
                }
                return count;
            }
            case ReflectBuiltinLayout::Int32:
            {
                for ( uint8 index = 0; index < count; ++index )
                {
                    outArrComponent[index] = static_cast<float64>( static_cast<const int32*>( pValue )[index] );
                }
                return count;
            }
            case ReflectBuiltinLayout::Number:
            case ReflectBuiltinLayout::Angle:
            case ReflectBuiltinLayout::None:
            {
                break;
            }
        }
        return 0;
    }

    bool PropertyInfo::isDeclaredRangeReadable() const
    {
        if ( _metadata->hasAllowedRange() == false )
            return true;
        if ( _bIsBitField == SW_TRUE || hasValueAccessor() )
            return false;
        if ( _bIsContainer == SW_FALSE )
            return getRangeComponentCount( ReflectBuiltinInfo::findBuiltinIndex( _typeName ) ) != 0;
        return findFlatSequence() != nullptr && getRangeComponentCount( ReflectBuiltinInfo::findBuiltinIndex( _container._elementTypeName ) ) != 0;
    }

    bool PropertyInfo::readMaxCountLength( const ReflectBuiltinIndex builtinIndex, const void* pValue, size_t& outLength ) const
    {
        const bool bDirectValue = _bIsBitField != SW_TRUE && hasValueAccessor() == false;
        if ( pValue == nullptr || bDirectValue == false )
            return false;
        if ( _bIsContainer == SW_TRUE )
        {
            if ( _container._wrapper == nullptr )
                return false;
            outLength = _container._wrapper->getSize( pValue );
            return true;
        }
        switch ( findMaxCountTextKind( builtinIndex, _typeName ) )
        {
            case MaxCountTextKind::String:
            {
                outLength = static_cast<const string*>( pValue )->size();
                return true;
            }
            case MaxCountTextKind::Bitset:
            {
                outLength = static_cast<const DynamicBitset*>( pValue )->size();
                return true;
            }
            case MaxCountTextKind::None:
            {
                break;
            }
        }
        return false;
    }

    bool PropertyInfo::isDeclaredMaxCountReadable() const
    {
        if ( _metadata->_maxCount == 0 )
            return true;
        if ( _bIsBitField == SW_TRUE || hasValueAccessor() )
            return false;
        if ( _bIsContainer == SW_TRUE )
            return _container._wrapper != nullptr;
        return findMaxCountTextKind( ReflectBuiltinInfo::findBuiltinIndex( _typeName ), _typeName ) != MaxCountTextKind::None; // 등록 때 한 번이라 이름으로 찾는다
    }

    bool PropertyInfo::resolveBitField( size_t ownerSize, PropertySetBitFunction pSetBit )
    {
        _bIsBitField = SW_TRUE;
        _offset      = 0;
        _bitOffset   = 0;
        _bitMask     = 0;
        if ( pSetBit == nullptr || ownerSize == 0 )
            return false;

        // 그 타입이 요구할 수 있는 어떤 정렬보다 넉넉하게. 비트필드의 저장 단위(uint32, uint64)를 통째로 읽고 쓰는 코드가 나온다.
        constexpr size_t kAlignment  = 64;
        MemoryBlock      zeroedBlock = MemoryBlock::allocateAligned( ownerSize, kAlignment );
        uint8*           pZeroed     = zeroedBlock.getAs<uint8>();
        Memory::set( pZeroed, 0, ownerSize );
        pSetBit( pZeroed );

        size_t changedByteCount = 0;
        size_t changedByteIndex = 0;
        for ( size_t byteIndex = 0; byteIndex < ownerSize; ++byteIndex )
        {
            if ( pZeroed[byteIndex] != 0 )
            {
                ++changedByteCount;
                changedByteIndex = byteIndex;
            }
        }
        const uint8 changedBits = ( changedByteCount == 1 ) ? pZeroed[changedByteIndex] : uint8{ 0 };
        zeroedBlock.reset();

        const bool bSingleBit = changedBits != 0 && ( changedBits & static_cast<uint8>( changedBits - 1 ) ) == 0;
        if ( bSingleBit == false )
        {
            SW_LOG_ERROR_ID( "Reflection.BitFieldNotLocated", "Bit field '%#' could not be located (%# bytes changed)",
                             _name.c_str(), static_cast<uint64>( changedByteCount ) );
            return false;
        }
        _offset    = changedByteIndex;
        _bitMask   = changedBits;
        _bitOffset = static_cast<uint32>( changedByteIndex * 8 + MathUtil::countTrailingZeros( changedBits ) );
        return true;
    }

    const ReflectValueBinding* PropertyInfo::findValueBinding() const noexcept
    {
        return _pValueBindings != nullptr ? &_pValueBindings->_value : nullptr;
    }

    const ReflectValueBinding* PropertyInfo::findElementBinding() const noexcept
    {
        return _pValueBindings != nullptr ? &_pValueBindings->_element : nullptr;
    }

    ReflectValueFacts PropertyInfo::resolveValueFacts( const TypeRegistry& registry ) const
    {
        return resolvePropertyFacts( findValueBinding(), _typeName, registry );
    }

    ReflectValueFacts PropertyInfo::resolveElementFacts( const TypeRegistry& registry ) const
    {
        return resolvePropertyFacts( findElementBinding(), _container._elementTypeName, registry );
    }

    const ISequenceContainerWrapper* PropertyInfo::findFlatSequence() const
    {
        const bool bNoSequence = _bIsContainer == SW_FALSE || _container._wrapper == nullptr;
        if ( bNoSequence || _container._elementNested != nullptr )
            return nullptr;
        return _container._wrapper->asSequence();
    }

    const ISequenceContainerWrapper* PropertyInfo::findStateSequence() const
    {
        const ISequenceContainerWrapper* pSequence = findFlatSequence();
        return pSequence != nullptr && pSequence->allowsInPlaceElementWrite() ? pSequence : nullptr;
    }

    PropertyInfo::PropertyInfo( hashed_string name, hashed_string typeName, size_t offset,
                                bool bIsContainer, ContainerKind containerKind,
                                hashed_string elementTypeName, hashed_string keyTypeName,
                                const IContainerWrapper* pContainerWrapper )
        : PropertyInfo()
    {
        _name                       = name;
        _typeName                   = typeName;
        _pValueBindings             = make_shared<PropertyValueBindings>();
        _container._kind            = containerKind;
        _container._typeName        = typeName;
        _container._elementTypeName = elementTypeName;
        _container._keyTypeName     = keyTypeName;
        _container._wrapper         = pContainerWrapper;
        _container._pElementBinding = &_pValueBindings->_element; // 사본끼리 묶음을 나누므로(`_pValueBindings`) 주소가 사본에서도 맞다
        _container._pKeyBinding     = &_pValueBindings->_key;
        _bIsContainer               = bIsContainer ? SW_TRUE : SW_FALSE;
        _offset                     = offset;
    }

    PropertyInfo::PropertyInfo( const PropertyDesc& desc )
        : PropertyInfo( hashed_string( desc._pName ), hashed_string( desc._pTypeName ), desc._offset )
    {
        if ( desc._pMetadata != nullptr )
            desc._pMetadata->applyTo( _metadata.edit() );
        if ( desc._pContainer != nullptr )
        {
            const PropertyContainerDesc& container = *desc._pContainer;
            _container._kind                       = container._kind;
            _bIsContainer                          = container._kind != ContainerKind::None ? SW_TRUE : SW_FALSE;
            _container._wrapper                    = container._pWrapper;
            if ( container._pElementTypeName != nullptr )
                _container._elementTypeName = hashed_string( container._pElementTypeName );
            if ( container._pKeyTypeName != nullptr )
                _container._keyTypeName = hashed_string( container._pKeyTypeName );
            // 단계 표의 맨 바깥 줄은 위 칸과 같은 종류 · 이름 · 래퍼다(생성기가 같은 값으로 낸다). 그 줄에서는 컨테이너 형식 이름만 받고, 안쪽 단계만 목록으로 짓는다.
            if ( container._pNested != nullptr )
            {
                _container._typeName      = hashed_string( container._pNested->_pTypeName );
                _pNestedLevels            = makeNestedLevels( container._pNested->_pElementNested );
                _container._elementNested = _pNestedLevels != nullptr ? _pNestedLevels->data() : nullptr;
            }
        }
        if ( desc._pBinding == nullptr )
            return;
        const PropertyBindingDesc& binding = *desc._pBinding;
        _pValueAccessor                    = binding._pValueAccessor;
        _pRepNotify                        = binding._pRepNotify;
        _pStateValue                       = binding._pStateValue;
        if ( _pStateValue != nullptr && _pValueBindings != nullptr ) // 생성기는 시퀀스면 원소 형식의 코덱을 낸다
            ( _bIsContainer == SW_TRUE ? _pValueBindings->_element : _pValueBindings->_value ).bindStateValue( _pStateValue );
        if ( binding._pHandleTargetTypeName != nullptr )
            _handleTargetTypeName = hashed_string( binding._pHandleTargetTypeName );
        _bExternalKey = binding._bExternalKey != SW_FALSE ? SW_TRUE : SW_FALSE;
        _listAlias.reserve( binding._aliasCount );
        for ( uint32 aliasIndex = 0; aliasIndex < binding._aliasCount; ++aliasIndex )
        {
            _listAlias.push_back( hashed_string( binding._ppAlias[aliasIndex] ) );
        }
        // 파서가 측정한 바이트를 박지 않는다. 파서는 Debug 정의를 모르고 측정한다(`resolveBitField` 설명).
        // 못 찾은 칸을 "읽기 false · 쓰기 무시" 로 두면 세이브 · 씬 저장이 그 칸을 빼고 성공하므로 멈춘다(`TypeRegistry` 의 Min/Max 검사와 같은 규칙).
        if ( binding._pSetBit != nullptr && resolveBitField( binding._ownerSize, binding._pSetBit ) == false )
            reportFatalError( "Bit field '%#' (type '%#') could not be located in this build layout", _name.c_str(), _typeName.c_str() );
    }
} // namespace sw
