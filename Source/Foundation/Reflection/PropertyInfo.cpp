#include "pch.h"

#include "Foundation/Reflection/PropertyInfo.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Duration.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/DynamicBitset.h"
#include "Core/Container/pair.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/MemoryBlock.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"

#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/IContainerWrapper.h"
#include "Foundation/Reflection/PropertyEditorMetadata.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectValueBinding.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/ReflectionConstants.h"
#include "Foundation/Reflection/ReflectionEnumNames.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeDesc.h"
#include "Foundation/Reflection/TypeRegistry.h"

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

        /** @brief @p prop 의 값이나 원소 형식이 시간 길이면 칸 이름 접미가 뜻하는 한 단위의 나노초, 아니면 0 입니다. 생성자 끝에서 한 번 부른다. */
        int64 findDurationKeyUnit( const PropertyInfo& prop )
        {
            const hashed_string& durationName = ReflectBuiltinInfo::getBuiltinTypeName( ReflectBuiltinOf<Duration>::kIndex );
            const bool           bDuration    = prop._bIsContainer == SW_TRUE ? prop._elementTypeName == durationName : prop._typeName == durationName;
            return bDuration ? Duration::findKeyUnitNanoseconds( prop._name.view() ) : 0;
        }

        /** @brief 컨테이너가 아닌 칸에서 `MaxCount` 로 길이를 세는 형식(string · DynamicBitset)이면 그 형식, 아니면 None 입니다. */
        enum class MaxCountTextKind : uint8
        {
            None,
            String,
            Bitset,
        };

        MaxCountTextKind findMaxCountTextKind( const hashed_string& typeName )
        {
            // 형식 이름은 파서가 정규화해 싣는다(`sw::` 없음). DynamicBitset 은 원소 주소가 없어 컨테이너 래퍼가 아닌 글 핸들러로 읽힌다.
            static const hashed_string kBitsetTypeName( "DynamicBitset" );
            if ( ReflectBuiltinInfo::findBuiltinIndex( typeName ) == ReflectBuiltinIndex::kstring )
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
        : _containerWrapper{ nullptr }
        , _nestedContainer{ nullptr }
        , _pValueAccessor{ nullptr }
        , _pRepNotify{ nullptr }
        , _pStateValue{ nullptr }
        , _name{}
        , _typeName{}
        , _elementTypeName{}
        , _keyTypeName{}
        , _listAlias{}
        , _metadata{}
        , _pValueBindings{}
        , _pNestedLevels{}
        , _bitOffset{ 0 }
        , _containerKind{ ContainerKind::None }
        , _bIsContainer{ SW_FALSE }
        , _bIsBitField{ SW_FALSE }
        , _bExternalKey{ SW_FALSE }
        , _reservedFlags{ 0 }
        , _offset{ 0 }
        , _bitMask{ MathUtil::kMaxUInt8 }
        , _durationKeyUnit{ 0 }
    {
    }

    bool PropertyInfo::isNumber( const ReflectBuiltinIndex builtinIndex ) const
    {
        if ( builtinIndex == ReflectBuiltinOf<Duration>::kIndex )
            return _durationKeyUnit != 0;
        return ReflectBuiltinInfo::getBuiltinClass( builtinIndex ) == ReflectBuiltinClass::Number;
    }

    bool PropertyInfo::readNumber( const ReflectBuiltinIndex builtinIndex, const void* pValue, float64& outValue ) const
    {
        if ( builtinIndex != ReflectBuiltinOf<Duration>::kIndex )
            return ReflectBuiltinInfo::readNumber( builtinIndex, pValue, outValue );
        if ( pValue == nullptr || _durationKeyUnit == 0 )
            return false;
        outValue = static_cast<const Duration*>( pValue )->toKeyUnit( _durationKeyUnit );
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
        if ( pValue == nullptr || Duration::fromKeyUnit( value, _durationKeyUnit, duration ) == false )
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
            return readNumber( builtinIndex, pValue, outArrComponent[0] ) ? uint8{ 1 } : uint8{ 0 };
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
        const bool bNestedContainer = _nestedContainer != nullptr && _nestedContainer->_elementNested != nullptr;
        const bool bSequence        = _containerWrapper != nullptr && _containerWrapper->asSequence() != nullptr && bNestedContainer == false;
        return bSequence && getRangeComponentCount( ReflectBuiltinInfo::findBuiltinIndex( _elementTypeName ) ) != 0;
    }

    bool PropertyInfo::readMaxCountLength( const void* pValue, size_t& outLength ) const
    {
        const bool bDirectValue = _bIsBitField != SW_TRUE && hasValueAccessor() == false;
        if ( pValue == nullptr || bDirectValue == false )
            return false;
        if ( _bIsContainer == SW_TRUE )
        {
            if ( _containerWrapper == nullptr )
                return false;
            outLength = _containerWrapper->getSize( pValue );
            return true;
        }
        switch ( findMaxCountTextKind( _typeName ) )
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
            return _containerWrapper != nullptr;
        return findMaxCountTextKind( _typeName ) != MaxCountTextKind::None;
    }

    bool PropertyInfo::resolveBitField( size_t ownerSize, SetBitFunction pSetBit )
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

    const ReflectValueBinding* PropertyInfo::findKeyBinding() const noexcept
    {
        return _pValueBindings != nullptr ? &_pValueBindings->_key : nullptr;
    }

    ReflectValueFacts PropertyInfo::resolveValueFacts( const TypeRegistry& registry ) const
    {
        return resolvePropertyFacts( findValueBinding(), _typeName, registry );
    }

    ReflectValueFacts PropertyInfo::resolveElementFacts( const TypeRegistry& registry ) const
    {
        return resolvePropertyFacts( findElementBinding(), _elementTypeName, registry );
    }

    NestedContainerInfo PropertyInfo::getContainerShape() const
    {
        if ( _nestedContainer != nullptr )
        {
            NestedContainerInfo shape = *_nestedContainer;
            shape._pElementBinding    = findElementBinding();
            shape._pKeyBinding        = findKeyBinding();
            return shape;
        }

        NestedContainerInfo flat{};
        flat._pElementBinding = findElementBinding();
        flat._pKeyBinding     = findKeyBinding();
        flat._kind            = _containerKind;
        flat._typeName        = _typeName;
        flat._elementTypeName = _elementTypeName;
        flat._keyTypeName     = _keyTypeName;
        flat._wrapper         = _containerWrapper;
        return flat;
    }

    const ISequenceContainerWrapper* PropertyInfo::findStateSequence() const
    {
        if ( _bIsContainer == SW_FALSE || _containerWrapper == nullptr )
            return nullptr;
        const bool                       bNested   = _nestedContainer != nullptr && _nestedContainer->_elementNested != nullptr;
        const ISequenceContainerWrapper* pSequence = bNested ? nullptr : _containerWrapper->asSequence();
        return pSequence != nullptr && pSequence->allowsInPlaceElementWrite() ? pSequence : nullptr;
    }

    PropertyInfo::PropertyInfo( hashed_string name, hashed_string typeName, size_t offset,
                                bool bIsContainer, ContainerKind containerKind,
                                hashed_string elementTypeName, hashed_string keyTypeName,
                                const IContainerWrapper* pContainerWrapper,
                                hashed_string            alias )
        : _containerWrapper{ pContainerWrapper }
        , _nestedContainer{ nullptr }
        , _pValueAccessor{ nullptr }
        , _pRepNotify{ nullptr }
        , _pStateValue{ nullptr }
        , _name{ name }
        , _typeName{ typeName }
        , _elementTypeName{ elementTypeName }
        , _keyTypeName{ keyTypeName }
        , _listAlias{}
        , _metadata{}
        , _pValueBindings{ make_shared<PropertyValueBindings>() }
        , _pNestedLevels{}
        , _bitOffset{ 0 }
        , _containerKind{ containerKind }
        , _bIsContainer{ static_cast<uint8>( bIsContainer ? SW_TRUE : SW_FALSE ) }
        , _bIsBitField{ SW_FALSE }
        , _bExternalKey{ SW_FALSE }
        , _reservedFlags{ 0 }
        , _offset{ offset }
        , _bitMask{ MathUtil::kMaxUInt8 }
        , _durationKeyUnit{ 0 }
    {
        if ( alias.empty() == false )
            _listAlias.push_back( alias );
        _durationKeyUnit = findDurationKeyUnit( *this );
    }

    PropertyInfo::PropertyInfo( const PropertyDesc& desc )
        : PropertyInfo( hashed_string( desc._pName ), hashed_string( desc._pTypeName ), desc._offset )
    {
        if ( desc._pMetadata != nullptr )
            desc._pMetadata->applyTo( _metadata.edit() );
        if ( desc._pContainer != nullptr )
        {
            const PropertyContainerDesc& container = *desc._pContainer;
            _containerKind                         = container._kind;
            _bIsContainer                          = container._kind != ContainerKind::None ? SW_TRUE : SW_FALSE;
            _containerWrapper                      = container._pWrapper;
            if ( container._pElementTypeName != nullptr )
                _elementTypeName = hashed_string( container._pElementTypeName );
            if ( container._pKeyTypeName != nullptr )
                _keyTypeName = hashed_string( container._pKeyTypeName );
            _pNestedLevels   = makeNestedLevels( container._pNested );
            _nestedContainer = _pNestedLevels != nullptr ? _pNestedLevels->data() : nullptr;
            _durationKeyUnit = findDurationKeyUnit( *this ); // 원소 형식을 이제 안다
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
