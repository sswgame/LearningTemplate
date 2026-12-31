#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/HideSeek/Component/PaintColorComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/String/StringBuilder.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Material/MaterialStandardProperty.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct PaintColorComponentInternal
        {
            static constexpr size_t kBytesPerPixel = 4; ///< RGBA8
            static constexpr uint8  kOpaque        = 255;
            static constexpr uint32 kOriginPixel   = 0;
            static constexpr uint32 kRowPerBlock   = 4; ///< 평균색을 블록으로 더할 때 한 블록의 행 수

            static TextureCache* findTextureCache() { return AssetManager::findAssetCache<TextureCache>( GameInstanceSubsystem::findSubsystem<AssetManager>() ); }

            /** @brief 픽셀 (@p x, @p y) 의 색입니다. 나중 자국이 위에 덮습니다. */
            static float3 computeTexel( const float3& base, const vector<PaintStroke>& listStroke, uint32 x, uint32 y )
            {
                const float32 u     = ( static_cast<float32>( x ) + 0.5f ) / static_cast<float32>( PaintStroke::kCanvasSize );
                const float32 v     = ( static_cast<float32>( y ) + 0.5f ) / static_cast<float32>( PaintStroke::kCanvasSize );
                float3        color = base;
                for ( const PaintStroke& stroke : listStroke )
                {
                    float32 du       = MathUtil::abs( u - stroke._uv._x );
                    du               = MathUtil::min( du, 1.0f - du );
                    const float32 dv = v - stroke._uv._y;
                    if ( du * du + dv * dv <= stroke._radius * stroke._radius )
                        color = stroke._color;
                }
                return color;
            }
        };
    } // namespace

    float2 PaintStroke::computeAimUV( float32 localYaw, float32 pitch )
    {
        // 카메라는 보는 방향 반대쪽에 있으므로 붓은 몸에서 그쪽 면에 닿는다.
        const float32 angle = MathUtil::atan2( -MathUtil::cos( localYaw ), -MathUtil::sin( localYaw ) );
        const float32 turn  = angle / MathUtil::kTwoPi;
        return float2{ turn - MathUtil::floor( turn ), MathUtil::clamp( 0.5f - pitch / MathUtil::kPi, 0.0f, 1.0f ) };
    }

    bool PaintStroke::tryNormalize( PaintStroke& inoutStroke )
    {
        const bool bFinite = MathUtil::isFinite( inoutStroke._uv._x ) && MathUtil::isFinite( inoutStroke._uv._y ) && MathUtil::isFinite( inoutStroke._radius ) &&
                             MathUtil::isFinite( inoutStroke._color._x ) && MathUtil::isFinite( inoutStroke._color._y ) && MathUtil::isFinite( inoutStroke._color._z );
        if ( bFinite == false )
            return false;
        inoutStroke._uv     = float2{ MathUtil::clamp( inoutStroke._uv._x, 0.0f, 1.0f ), MathUtil::clamp( inoutStroke._uv._y, 0.0f, 1.0f ) };
        inoutStroke._radius = MathUtil::clamp( inoutStroke._radius, 0.0f, kMaxRadius );
        inoutStroke._color  = float3{ MathUtil::clamp( inoutStroke._color._x, 0.0f, 1.0f ), MathUtil::clamp( inoutStroke._color._y, 0.0f, 1.0f ),
                                      MathUtil::clamp( inoutStroke._color._z, 0.0f, 1.0f ) };
        return true;
    }

    void PaintStroke::rasterize( const float3& base, const vector<PaintStroke>& listStroke, vector<uint8>& outPixels )
    {
        constexpr size_t kBytesPerPixel = PaintColorComponentInternal::kBytesPerPixel;
        outPixels.assign( static_cast<size_t>( kCanvasSize ) * kCanvasSize * kBytesPerPixel, PaintColorComponentInternal::kOpaque );
        uint8* const pPixels = outPixels.data();
        // 읽는 것: 바탕색과 자국 목록. 쓰는 것: 제 행의 픽셀.
        TaskSubsystem::parallelFor( GameInstanceSubsystem::findSubsystem<TaskSubsystem>(), kCanvasSize, ParallelSchedule::byCost(), [&base, &listStroke, pPixels]( uint32 start, uint32 end )
        {
            for ( uint32 y = start; y < end; ++y )
            {
                for ( uint32 x = 0; x < kCanvasSize; ++x )
                {
                    const float3 color = PaintColorComponentInternal::computeTexel( base, listStroke, x, y );
                    const size_t at    = ( static_cast<size_t>( y ) * kCanvasSize + x ) * kBytesPerPixel;
                    pPixels[at]        = unorm8::fromFloat( color._x ).getRaw();
                    pPixels[at + 1]    = unorm8::fromFloat( color._y ).getRaw();
                    pPixels[at + 2]    = unorm8::fromFloat( color._z ).getRaw();
                }
            }
        } );
    }

    float3 PaintStroke::computeMeanColor( const float3& base, const vector<PaintStroke>& listStroke )
    {
        // 위장 규칙이 같은 프레임에 읽는 값이라 GPU 로 보내지 않는다. 읽는 것: 바탕색과 자국 목록. 쓰는 것: 제 블록의 합(블록 순서로 더해 워커 수와 상관없이 같은 비트).
        const auto addRow = [&base, &listStroke]( uint32 y, float3& inoutSum )
        {
            for ( uint32 x = 0; x < kCanvasSize; ++x )
            {
                inoutSum = inoutSum + PaintColorComponentInternal::computeTexel( base, listStroke, x, y );
            }
        };
        const auto combine = []( const float3& left, const float3& right )
        { return left + right; };
        const float3 sum = TaskSubsystem::parallelReduce( GameInstanceSubsystem::findSubsystem<TaskSubsystem>(), kCanvasSize, PaintColorComponentInternal::kRowPerBlock, float3{ 0.0f, 0.0f, 0.0f }, addRow, combine );

        const float32 inverse = 1.0f / static_cast<float32>( kCanvasSize * kCanvasSize );
        return float3{ sum._x * inverse, sum._y * inverse, sum._z * inverse };
    }

    PaintColorComponent::PaintColorComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    PaintColorComponent::~PaintColorComponent()
    {
        releaseCanvas();
    }

    void PaintColorComponent::setColor( const float3& color )
    {
        _color = color;
        _listStroke.clear();
        _meanColor = color;
    }

    void PaintColorComponent::addStroke( PaintStroke stroke )
    {
        if ( PaintStroke::tryNormalize( stroke ) == false )
            return;
        VectorUtil::pushKeepingLast( _listStroke, stroke, PaintStroke::kMaxCount );
        _meanColor = PaintStroke::computeMeanColor( _color, _listStroke );
    }

    void PaintColorComponent::setPaint( const float3& base, vector<PaintStroke> listStroke )
    {
        VectorUtil::keepLast( listStroke, PaintStroke::kMaxCount );
        if ( _color == base && _listStroke == listStroke )
            return;
        _color      = base;
        _listStroke = std::move( listStroke );
        _meanColor  = _listStroke.empty() ? _color : PaintStroke::computeMeanColor( _color, _listStroke );
    }

    void PaintColorComponent::releaseCanvas()
    {
        if ( _canvasPath.empty() )
            return;
        // 에셋 서비스가 먼저 내려갔으면(종료) 놓을 것이 없다.
        if ( TextureCache* pCache = PaintColorComponentInternal::findTextureCache() )
            pCache->releaseCPUTexture( _canvasPath );
        _canvasPath.clear();
        _listBaked.clear();
    }

    void PaintColorComponent::applyColor()
    {
        MeshComponent* const    pMesh     = getOwner().getComponent<MeshComponent>();
        MaterialInstance* const pInstance = pMesh != nullptr ? pMesh->getOrCreateMaterialInstance() : nullptr;
        if ( pInstance == nullptr )
            return;
        const hashed_string albedo = kMaterialStandardProperties._albedoMap.makeName();
        if ( _listStroke.empty() )
        {
            // 같은 값이면 인스턴스가 다시 올리지 않는다.
            pInstance->setVectorParameter( _colorParameter, float4{ _color._x, _color._y, _color._z, 1.0f } );
            if ( _canvasPath.empty() == false )
            {
                pInstance->setTextureParameter( albedo, string_view{} );
                releaseCanvas();
            }
            return;
        }
        TextureCache* pCache = PaintColorComponentInternal::findTextureCache();
        if ( pCache == nullptr )
            return;
        pInstance->setVectorParameter( _colorParameter, float4{ 1.0f, 1.0f, 1.0f, 1.0f } );
        const bool bBaked = _canvasPath.empty() == false && _bakedBase == _color;
        if ( bBaked && _listBaked == _listStroke )
            return;
        vector<uint8> pixels;
        PaintStroke::rasterize( _color, _listStroke, pixels );
        if ( _canvasPath.empty() )
        {
            StringBuilder<constant::buffer::kMax128> stem;
            stem.appendFormat( "paint/%#_", getOwnerObjectID() );
            const string path = pCache->makeUniqueCPUTexturePath( stem.view() );
            if ( pCache->createCPUTexture( path, PaintStroke::kCanvasSize, PaintStroke::kCanvasSize, std::move( pixels ) ) == false )
            {
                SW_LOG_ERROR_ID( "PaintColor.CanvasNotCreated", "Paint canvas '%#' could not be created", path.c_str() );
                return;
            }
            _canvasPath = path;
            pInstance->setTextureParameter( albedo, _canvasPath );
        }
        else
        {
            pCache->requestRegionUpdate( _canvasPath, PaintColorComponentInternal::kOriginPixel, PaintColorComponentInternal::kOriginPixel, PaintStroke::kCanvasSize, PaintStroke::kCanvasSize, std::move( pixels ) );
        }
        _listBaked = _listStroke;
        _bakedBase = _color;
    }
} // namespace sw
