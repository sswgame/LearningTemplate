#include "pch.h"

#include "Foundation/Reflection/PropertyMetadata.h"

#include "Core/ReflectionSchema/ReflectionConstants.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/PropertyEditorMetadata.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeDesc.h"
#include "Foundation/Reflection/TypeRegistry.h"

/**
 * @file PropertyMetadata.cpp
 * @brief `TypeMetadata` · `PropertyMetadata` · `FunctionMetadata` 의 기본값과 에디터 메타데이터 읽기입니다.
 */
namespace sw
{
    TypeMetadata::TypeMetadata() noexcept
        : _pEditor{ nullptr }
        , _version{ 0 }
        , _bOverridesTick{ SW_FALSE }
        , _bOverridesSubTick{ SW_FALSE }
        , _bOverridesSerializeState{ SW_FALSE }
        , _bStateBytesRoot{ SW_FALSE }
        , _reservedTraits{ 0 }
    {
    }

    const TypeEditorMetadata& TypeMetadata::getEditor() const noexcept
    {
        return _pEditor != nullptr ? *_pEditor : TypeEditorMetadata::getDefault();
    }

    PropertyMetadata::PropertyMetadata() noexcept
        : _pEditor{ nullptr }
        , _defaultValue{}
        , _pApplyDefault{ nullptr }
        , _assetType{}
        , _catalogKeyTag{}
        , _repNotify{}
        , _nameSource{}
        , _pReadMinRange{ nullptr }
        , _pReadMaxRange{ nullptr }
        , _pEditCondition{ nullptr }
        , _minRange{ 0.0f }
        , _maxRange{ 1.0f }
        , _maxCount{ 0 }
        , _unit{}
        , _flags{ 0 }
    {
    }

    const PropertyEditorMetadata& PropertyMetadata::getEditor() const noexcept
    {
        return _pEditor != nullptr ? *_pEditor : PropertyEditorMetadata::getDefault();
    }

    void PropertyMetadataDesc::applyTo( PropertyMetadata& outMetadata ) const
    {
        outMetadata._flags          = _flags;
        outMetadata._minRange       = _minRange;
        outMetadata._maxRange       = _maxRange;
        outMetadata._unit           = _unit;
        outMetadata._maxCount       = _maxCount;
        outMetadata._pApplyDefault  = _pApplyDefault;
        outMetadata._pReadMinRange  = _pReadMinRange;
        outMetadata._pReadMaxRange  = _pReadMaxRange;
        outMetadata._pEditCondition = _pEditCondition;
        for ( uint32 index = 0; index < _textCount; ++index )
        {
            const utf8* const pText = _pText[index]._pText;
            switch ( _pText[index]._kind )
            {
                case PropertyMetadataTextKind::DefaultValue:
                    outMetadata._defaultValue = pText;
                    break;
                case PropertyMetadataTextKind::AssetType:
                    outMetadata._assetType = pText;
                    break;
                case PropertyMetadataTextKind::CatalogKeyTag:
                    outMetadata._catalogKeyTag = pText;
                    break;
                case PropertyMetadataTextKind::RepNotify:
                    outMetadata._repNotify = hashed_string{ pText };
                    break;
                case PropertyMetadataTextKind::NameSource:
                    outMetadata._nameSource = hashed_string{ pText };
                    break;
            }
        }
    }

    PropertyAllowedRange PropertyMetadata::computeAllowedRange( const void* pOwner ) const noexcept
    {
        // 경계 하나는 숫자이거나 필드다(둘이 함께 있지 않다). 필드 경계는 그 객체의 지금 값이라 객체 없이 부르면 읽기 함수가 nullptr 를 밟는다.
        const bool bFieldBound = _pReadMinRange != nullptr || _pReadMaxRange != nullptr;
        if ( bFieldBound && pOwner == nullptr )
            reportFatalError( "computeAllowedRange: a field-bound Min/Max needs the owner object" );
        PropertyAllowedRange range;
        range._bHasMin = hasFlag( PropertyMetadataFlag::kHasMinRange ) || _pReadMinRange != nullptr;
        range._bHasMax = hasFlag( PropertyMetadataFlag::kHasMaxRange ) || _pReadMaxRange != nullptr;
        range._min     = _pReadMinRange != nullptr ? _pReadMinRange( pOwner ) : static_cast<float64>( _minRange );
        range._max     = _pReadMaxRange != nullptr ? _pReadMaxRange( pOwner ) : static_cast<float64>( _maxRange );
        return range;
    }

    FunctionMetadata::FunctionMetadata() noexcept
        : _pEditor{ nullptr }
        , _maxCallsPerSecond{ 0 }
        , _netRole{ FunctionNetRole::Local }
        , _bReliable{ SW_FALSE }
        , _bValidate{ SW_FALSE }
        , _bConstructor{ SW_FALSE }
        , _bStatic{ SW_FALSE }
        , _bConst{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    const FunctionEditorMetadata& FunctionMetadata::getEditor() const noexcept
    {
        return _pEditor != nullptr ? *_pEditor : FunctionEditorMetadata::getDefault();
    }

} // namespace sw
