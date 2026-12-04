#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/SkinLayerCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Engine/Graphics/Texture/Texture2DAssetKind.h"
#include "Engine/Serialization/XML/XMLDocument.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalogReadResult.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceXMLUtil.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct SkinLayerInternal
        {
            static constexpr float32 kByteMax       = 255.0f; ///< 번짐 텍스처 한 채널의 끝 값
            static constexpr float32 kTexelMidpoint = 0.5f;   ///< 번짐 이동 0 의 채널 값

            static float32 quantizeUnit( float32 value, uint32 steps )
            {
                return static_cast<float32>( MathUtil::roundToInt<uint32>( MathUtil::saturate( value ) * static_cast<float32>( steps ) ) ) / static_cast<float32>( steps );
            }

            static float32 applyOverlay( float32 below, float32 layer ) { return below < 0.5f ? 2.0f * below * layer : 1.0f - 2.0f * ( 1.0f - below ) * ( 1.0f - layer ); }
        };
    } // namespace
} // namespace sw

namespace sw
{
    uint32 SkinLayerValue::encodeFine( float32 value, float32 minValue, float32 maxValue )
    {
        const float32 unit = MathUtil::saturate( ( value - minValue ) / ( maxValue - minValue ) );
        return MathUtil::roundToInt<uint32>( unit * static_cast<float32>( kFineSteps ) );
    }

    float32 SkinLayerValue::decodeFine( uint32 step, float32 minValue, float32 maxValue )
    {
        return minValue + ( maxValue - minValue ) * ( static_cast<float32>( MathUtil::min( step, kFineSteps ) ) / static_cast<float32>( kFineSteps ) );
    }

    void SkinLayerValue::quantize()
    {
        _color    = SRGBColor{ SkinLayerInternal::quantizeUnit( _color._r, kColorSteps ), SkinLayerInternal::quantizeUnit( _color._g, kColorSteps ), SkinLayerInternal::quantizeUnit( _color._b, kColorSteps ),
                            SkinLayerInternal::quantizeUnit( _color._a, kColorSteps ) };
        _opacity  = SkinLayerInternal::quantizeUnit( _opacity, kColorSteps );
        _offset   = float2{ decodeFine( encodeFine( _offset._x, 0.0f, 1.0f ), 0.0f, 1.0f ), decodeFine( encodeFine( _offset._y, 0.0f, 1.0f ), 0.0f, 1.0f ) };
        _scale    = float2{ decodeFine( encodeFine( _scale._x, kMinScale, kMaxScale ), kMinScale, kMaxScale ), decodeFine( encodeFine( _scale._y, kMinScale, kMaxScale ), kMinScale, kMaxScale ) };
        _rotation = Radians::fromDegrees( decodeFine( encodeFine( _rotation.degrees(), -kMaxRotation, kMaxRotation ), -kMaxRotation, kMaxRotation ) );
    }

    bool SkinLayerValue::operator==( const SkinLayerValue& other ) const
    {
        return _layer == other._layer && _color == other._color && _offset == other._offset && _scale == other._scale && _opacity == other._opacity && _rotation == other._rotation &&
               _bMirror == other._bMirror && _bHidden == other._bHidden;
    }

    float2 SkinLayerValue::toLayerUV( const float2& skinUV, bool bMirrorCopy ) const
    {
        const float2  source  = bMirrorCopy ? float2{ 1.0f - skinUV._x, skinUV._y } : skinUV;
        const float2  local   = source - _offset;
        const float32 radians = -_rotation.radians();
        const float32 cosine  = MathUtil::cos( radians );
        const float32 sine    = MathUtil::sin( radians );
        const float2  rotated{ local._x * cosine - local._y * sine, local._x * sine + local._y * cosine };
        const float2  layerUV{ rotated._x / MathUtil::max( _scale._x, kMinScale ) + 0.5f, rotated._y / MathUtil::max( _scale._y, kMinScale ) + 0.5f };
        return bMirrorCopy ? float2{ 1.0f - layerUV._x, layerUV._y } : layerUV;
    }

    bool SkinLayerValue::readFromXML( const XMLNode& node, ValidationContext& context, string_view sourceName )
    {
        // 속성은 리플렉션 칸이다(필수 층 이름 · 범위 · 모르는 속성은 XMLFields 가 알린다). 적지 않은 칸은 지금 값이 남는다. 회전 범위는 kMaxRotation 과 같다(PROPERTY 는 글자 범위만 받는다).
        SkinLayerValueParams def;
        def._color       = _color;
        def._opacity     = _opacity;
        def._offset      = _offset;
        def._scale       = _scale;
        def._rotation    = _rotation;
        def._bMirror     = _bMirror != SW_FALSE;
        def._bHidden     = _bHidden != SW_FALSE;
        const bool bRead = AppearanceXMLUtil::overlayProperties( node, def, context, sourceName );
        _layer           = def._layer;
        _color           = def._color;
        _opacity         = def._opacity;
        _offset          = def._offset;
        _scale           = def._scale;
        _rotation        = def._rotation;
        _bMirror         = def._bMirror ? SW_TRUE : SW_FALSE;
        _bHidden         = def._bHidden ? SW_TRUE : SW_FALSE;
        return bRead && _layer.empty() == false;
    }

    void SkinLayerValue::writeToXML( const XMLNode& node ) const
    {
        fixed_string<constant::buffer::kMax64> color;
        formatstring( color.data(), color.capacity(), "%# %# %# %#", _color._r, _color._g, _color._b, _color._a );
        fixed_string<constant::buffer::kMax64> opacity;
        formatstring( opacity.data(), opacity.capacity(), "%#", _opacity );
        fixed_string<constant::buffer::kMax64> offset;
        formatstring( offset.data(), offset.capacity(), "%# %#", _offset._x, _offset._y );
        fixed_string<constant::buffer::kMax64> scale;
        formatstring( scale.data(), scale.capacity(), "%# %#", _scale._x, _scale._y );
        fixed_string<constant::buffer::kMax64> angle;
        formatstring( angle.data(), angle.capacity(), "%#", PackedValueTraits<Radians>::toFloats( _rotation )._arrValue[0] ); // 다시 읽으면 같은 각인 가장 짧은 도
        node.appendAttribute( "layer", _layer.c_str() );
        node.appendAttribute( "color", color.c_str() );
        node.appendAttribute( "opacity", opacity.c_str() );
        node.appendAttribute( "offset", offset.c_str() );
        node.appendAttribute( "scale", scale.c_str() );
        node.appendAttribute( "rotation", angle.c_str() );
        if ( _bMirror == SW_TRUE )
            node.appendAttribute( "mirror", "true" );
        if ( _bHidden == SW_TRUE )
            node.appendAttribute( "hidden", "true" );
    }

    bool SkinLayerDef::isInsideRegion( const float2& skinUV ) const
    {
        return skinUV._x >= _regionMin._x && skinUV._y >= _regionMin._y && skinUV._x <= _regionMax._x && skinUV._y <= _regionMax._y;
    }

    SkinLayerSmearState::SkinLayerSmearState()
        : _listOffset{}
        , _listDilution{}
        , _revision{ 0 }
        , _resolution{ 0 }
        , _bDirty{ SW_FALSE }
    {
    }

    void SkinLayerSmearState::initialize( uint16 resolution )
    {
        _resolution = resolution;
        _listOffset.assign( static_cast<size_t>( resolution ) * resolution, float2{} );
        _listDilution.assign( static_cast<size_t>( resolution ) * resolution, 0.0f );
        _bDirty = SW_FALSE;
        ++_revision;
    }

    void SkinLayerSmearState::clear()
    {
        if ( _bDirty == SW_FALSE )
            return;
        std::fill( _listOffset.begin(), _listOffset.end(), float2{} );
        std::fill( _listDilution.begin(), _listDilution.end(), 0.0f );
        _bDirty = SW_FALSE;
        ++_revision;
    }

    void SkinLayerSmearState::serializeState( StateIO& io )
    {
        io.expect( _resolution );
        io.flag( _bDirty );
        if ( io.isReading() )
        {
            std::fill( _listOffset.begin(), _listOffset.end(), float2{} );
            std::fill( _listDilution.begin(), _listDilution.end(), 0.0f );
            ++_revision;
        }
        if ( _bDirty == SW_FALSE )
            return;
        for ( size_t cell = 0; cell < _listOffset.size() && io.isOk(); ++cell )
        {
            io.value( _listOffset[cell] );
            io.value( _listDilution[cell] );
        }
    }

    uint32 SkinLayerSmearState::findCell( const float2& uv ) const
    {
        const float32 last = static_cast<float32>( _resolution - 1 );
        const uint32  x    = MathUtil::roundToInt<uint32>( MathUtil::clamp( uv._x, 0.0f, 1.0f ) * last );
        const uint32  y    = MathUtil::roundToInt<uint32>( MathUtil::clamp( uv._y, 0.0f, 1.0f ) * last );
        return y * _resolution + x;
    }

    void SkinLayerSmearState::apply( const float2& uv, const float2& displacement, float32 radius, float32 dilution )
    {
        if ( _resolution == 0 )
            return;
        const float32 cellSize = 1.0f / static_cast<float32>( _resolution );
        const int32   reach    = static_cast<int32>( radius / cellSize ) + 1;
        const int32   centerX  = MathUtil::roundToInt<int32>( MathUtil::clamp( uv._x, 0.0f, 1.0f ) * static_cast<float32>( _resolution - 1 ) );
        const int32   centerY  = MathUtil::roundToInt<int32>( MathUtil::clamp( uv._y, 0.0f, 1.0f ) * static_cast<float32>( _resolution - 1 ) );
        for ( int32 y = MathUtil::max( centerY - reach, 0 ); y <= MathUtil::min( centerY + reach, static_cast<int32>( _resolution ) - 1 ); ++y )
        {
            for ( int32 x = MathUtil::max( centerX - reach, 0 ); x <= MathUtil::min( centerX + reach, static_cast<int32>( _resolution ) - 1 ); ++x )
            {
                const float2  cellUV{ static_cast<float32>( x ) / static_cast<float32>( _resolution - 1 ), static_cast<float32>( y ) / static_cast<float32>( _resolution - 1 ) };
                const float32 distance = ( cellUV - uv ).getLength();
                if ( distance > radius )
                    continue;
                const float32 falloff = 1.0f - distance / MathUtil::max( radius, cellSize );
                const size_t  index   = static_cast<size_t>( y ) * _resolution + static_cast<size_t>( x );
                _listOffset[index] += displacement * falloff;
                _listDilution[index] = MathUtil::saturate( _listDilution[index] + dilution * falloff );
            }
        }
        _bDirty = SW_TRUE;
        ++_revision;
    }

    void SkinLayerSmearState::advect( const float2& uv, const float2& direction, float32 radius, float32 amount, float32 resistance, float32 dilution )
    {
        const float32 strength = MathUtil::max( amount, 0.0f ) * ( 1.0f - MathUtil::saturate( resistance ) );
        if ( strength <= 0.0f )
            return;
        apply( uv, direction * ( strength * radius ), radius, strength * dilution );
    }

    void SkinLayerSmearState::drag( const float2& uv, const float2& direction, float32 radius, float32 amount, float32 resistance )
    {
        const float32 strength = MathUtil::max( amount, 0.0f ) * ( 1.0f - MathUtil::saturate( resistance ) );
        if ( strength <= 0.0f )
            return;
        apply( uv, direction * ( strength * radius ), radius, 0.0f );
    }

    float2 SkinLayerSmearState::sampleOffset( const float2& uv ) const
    {
        return _resolution == 0 ? float2{} : _listOffset[findCell( uv )];
    }

    float32 SkinLayerSmearState::sampleDilution( const float2& uv ) const
    {
        return _resolution == 0 ? 0.0f : _listDilution[findCell( uv )];
    }

    void SkinLayerSmearState::makeTexturePixels( float32 offsetRange, vector<uint8>& outListPixel ) const
    {
        using Internal              = SkinLayerInternal;
        constexpr float32 kByteMax  = Internal::kByteMax;
        const size_t      cellCount = static_cast<size_t>( _resolution ) * _resolution;
        outListPixel.assign( cellCount * 4, 0 );
        const float32 scale = offsetRange > 0.0f ? Internal::kTexelMidpoint / offsetRange : 0.0f;
        for ( size_t cell = 0; cell < cellCount; ++cell )
        {
            const float2& offset       = _listOffset[cell];
            outListPixel[cell * 4]     = MathUtil::roundToInt<uint8>( MathUtil::saturate( Internal::kTexelMidpoint + offset._x * scale ) * kByteMax );
            outListPixel[cell * 4 + 1] = MathUtil::roundToInt<uint8>( MathUtil::saturate( Internal::kTexelMidpoint + offset._y * scale ) * kByteMax );
            outListPixel[cell * 4 + 2] = MathUtil::roundToInt<uint8>( MathUtil::saturate( _listDilution[cell] ) * kByteMax );
            outListPixel[cell * 4 + 3] = static_cast<uint8>( kByteMax );
        }
    }

    float3 SkinSurfaceSample::blend( const float3& below, const float3& layer, float32 coverage, SkinLayerBlend mode )
    {
        float3 blended = layer;
        switch ( mode )
        {
            case SkinLayerBlend::Normal:
                blended = layer;
                break;
            case SkinLayerBlend::Multiply:
                blended = float3{ below._x * layer._x, below._y * layer._y, below._z * layer._z };
                break;
            case SkinLayerBlend::Overlay:
                blended = float3{ SkinLayerInternal::applyOverlay( below._x, layer._x ), SkinLayerInternal::applyOverlay( below._y, layer._y ), SkinLayerInternal::applyOverlay( below._z, layer._z ) };
                break;
        }
        return float3::lerp( below, blended, MathUtil::saturate( coverage ) );
    }

    SkinSurfaceSample SkinSurfaceSample::composite( span<const SkinLayerSample> listLayer ) const
    {
        SkinSurfaceSample result = *this;
        for ( const SkinLayerSample& layer : listLayer )
        {
            const float32 coverage = MathUtil::saturate( layer._coverage );
            result._albedo         = blend( result._albedo, float3{ layer._color._x, layer._color._y, layer._color._z }, coverage, layer._blend );
            result._roughness      = MathUtil::lerp( result._roughness, layer._roughness, coverage * layer._roughnessWeight );
            result._metallic       = MathUtil::lerp( result._metallic, layer._metallic, coverage * layer._metallicWeight );
        }
        return result;
    }

    bool SkinLayerCatalog::load( const XMLNode& root, ValidationContext& context, string_view sourceName )
    {
        clear();
        const size_t errorCountBefore = context.getIssues().size();
        (void)AppearanceXMLUtil::reportUnknownAttributes( root, nullptr, 0, context, sourceName );
        /** 비공개 목록에 더하므로 함수 안의 형식으로 둔다. 오류는 문맥에 남아 로드가 지므로 줄은 늘 true 다. */
        struct CatalogReader
        {
            SkinLayerCatalog& _catalog;
            string_view       _sourceName;

            bool readLayer( const XMLNode& node, ValidationContext& context )
            {
                auto [layer, bLayerRead] = AppearanceXMLUtil::readProperties<SkinLayerDef>( node, context, _sourceName );
                if ( bLayerRead == false )
                    return true;
                const bool bInvalidRegion = layer._regionMin._x >= layer._regionMax._x || layer._regionMin._y >= layer._regionMax._y;
                if ( bInvalidRegion )
                    context.addError( "Appearance.SkinLayerRegionInvalid", "%#: skin layer '%#' needs regionMin < regionMax", _sourceName, layer._id.c_str() );
                if ( _catalog.findLayer( layer._id ) != nullptr )
                {
                    context.addError( "Appearance.IDDuplicate", "%#: <SkinLayer> has a duplicate id '%#'", _sourceName, layer._id.c_str() );
                    return true;
                }
                _catalog._listLayer.push_back( layer );
                return true;
            }
        };
        using Element                          = XMLCatalogElement<CatalogReader>;
        static constexpr Element kArrElement[] = {
            Element::of<&CatalogReader::readLayer>( "SkinLayer" ),
        };
        CatalogReader reader{ *this, sourceName };
        (void)XMLCatalogReadResult::readChildren( reader, root, context, kArrElement, XMLSourceText{ sourceName, {} } );
        return context.getIssues().size() == errorCountBefore;
    }

    SkinLayerDef::SkinLayerDef()
        : _bPlaceable{ SW_FALSE }
    {
    }

    const SkinLayerDef* SkinLayerCatalog::findLayer( const hashed_string& id ) const
    {
        return VectorUtil::findBy<&SkinLayerDef::_id>( _listLayer, id );
    }
} // namespace sw
