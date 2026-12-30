#include "pch.h"

#include "Engine/Rendering/Graphics/Texture/TextureLayerBakeRequest.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/String/StringUtil.h"

#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"

namespace sw
{
    namespace
    {
        /** @brief 두 성분을 `encodeUnorm16` 으로 바꿔 x 가 낮은 16 비트에 오게 묶습니다(Offset · Scale · Region 칸). */
        uint32 encodeUnorm16x2( const float2& value, float32 minValue, float32 maxValue )
        {
            return TextureLayerBakeConstants::encodeUnorm16( value._x, minValue, maxValue ) | ( TextureLayerBakeConstants::encodeUnorm16( value._y, minValue, maxValue ) << 16 );
        }
    } // namespace

    RHIPipelineStateDesc TextureLayerBakeRequest::makePSODesc( const string& shaderPath, RHIFormat targetFormat )
    {
        return RHIPipelineStateDesc::makeFullScreen( shaderPath, targetFormat, 2 );
    }

    TextureLayerBakeQueue::TextureLayerBakeQueue()
        : _mutex{}
        , _listPending{}
        , _listReady{}
        , _listBaked{}
        , _serial{ 0 }
    {
    }

    TextureLayerBakeQueue::~TextureLayerBakeQueue() = default;

    void TextureLayerBakeQueue::request( TextureLayerBakeRequest request )
    {
        if ( request._albedoTarget.empty() )
            return;
        const ScopedMemoryTag  memoryScope{ TextureCache::kMemoryTag };
        scoped_lock<mutex>     lock{ _mutex };
        const optional<size_t> pendingIndex = VectorUtil::findIndexBy<&TextureLayerBakeRequest::_albedoTarget>( _listPending, request._albedoTarget );
        if ( pendingIndex.has_value() )
            _listPending[*pendingIndex] = std::move( request ); // 같은 결과의 앞 요청은 낡았다
        else
            _listPending.push_back( std::move( request ) );
    }

    void TextureLayerBakeQueue::defer( TextureLayerBakeRequest request )
    {
        if ( request._albedoTarget.empty() )
            return;
        const ScopedMemoryTag memoryScope{ TextureCache::kMemoryTag };
        scoped_lock<mutex>    lock{ _mutex };
        // 그 사이 게임 스레드가 같은 결과의 새 요청을 냈으면 미룬 옛 요청은 버린다.
        const bool bNewerPending = VectorUtil::findIndexBy<&TextureLayerBakeRequest::_albedoTarget>( _listPending, request._albedoTarget ).has_value();
        if ( bNewerPending == false )
            _listPending.push_back( std::move( request ) );
    }

    void TextureLayerBakeQueue::selectReady( const TextureCache& textures )
    {
        vector<TextureLayerBakeRequest> listRequest;
        {
            scoped_lock<mutex> lock{ _mutex };
            listRequest.swap( _listPending );
        }
        const auto isPathReady = [&textures]( const string& path )
        {
            const Texture2D* const pTexture = textures.find( path );
            return pTexture != nullptr && pTexture->isRHIValid();
        };
        for ( TextureLayerBakeRequest& request : listRequest )
        {
            if ( textures.isCached( request._albedoTarget ) == false )
                continue; // 요청한 쪽이 결과를 놓았다 — 그릴 곳이 없다
            bool bReady = isPathReady( request._base ) && isPathReady( request._albedoTarget ) && isPathReady( request._surfaceTarget );
            bReady      = bReady && ( request.getDrawCount() < 2u || ( isPathReady( request._albedoScratch ) && isPathReady( request._surfaceScratch ) ) );
            for ( const TextureLayerBakeLayer& layer : request._listLayer )
            {
                bReady = bReady && isPathReady( layer._mask ) && ( layer._smear.empty() || isPathReady( layer._smear ) );
            }
            if ( bReady == false )
            {
                defer( std::move( request ) ); // 읽는 중이거나 디바이스 교체로 다시 만드는 중 — 다음 프레임에 다시
                continue;
            }
            scoped_lock<mutex> lock{ _mutex };
            // 그리지 않은 프레임이 이어지면 같은 결과의 앞 요청이 남아 있다 — 새 것으로 대체한다.
            VectorUtil::removeIf( _listReady, [&request]( const TextureLayerBakeRequest& ready )
            { return ready._albedoTarget == request._albedoTarget; } );
            _listReady.push_back( std::move( request ) );
        }
    }

    void TextureLayerBakeQueue::take( vector<TextureLayerBakeRequest>& outListRequest )
    {
        outListRequest.clear();
        scoped_lock<mutex> lock{ _mutex };
        outListRequest.swap( _listReady );
    }

    void TextureLayerBakeQueue::recordBaked( const string& albedoTarget )
    {
        scoped_lock<mutex> lock{ _mutex };
        ++_serial;
        _listBaked.push_back( pair<string, uint32>{ albedoTarget, _serial } );
        if ( _listBaked.size() > kHistoryCount )
            _listBaked.erase( _listBaked.begin() );
    }

    uint32 TextureLayerBakeQueue::getSerial() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _serial;
    }

    bool TextureLayerBakeQueue::wasBakedAfter( string_view albedoTarget, uint32 serial ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        return ContainerUtil::containsIf( _listBaked, [serial, albedoTarget]( const pair<string, uint32>& baked )
        { return baked.second > serial && StringUtil::equals( baked.first, albedoTarget ); } );
    }

    uint32 TextureLayerBakeQueue::getWaitingCount() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return static_cast<uint32>( _listPending.size() + _listReady.size() );
    }

    uint32 TextureLayerBakeConstants::encodeUnorm16( float32 value, float32 minValue, float32 maxValue )
    {
        const float32 range = maxValue - minValue;
        const float32 unit  = range > 0.0f ? MathUtil::saturate( ( value - minValue ) / range ) : 0.0f;
        return MathUtil::roundToInt<uint32>( unit * static_cast<float32>( kUnorm16Max ) );
    }

    void TextureLayerBakeConstants::packLayer( const TextureLayerBakeLayer& layer )
    {
        at( RootDword::Color )  = PackUtil::packUnorm8x4( layer._color );
        at( RootDword::Offset ) = encodeUnorm16x2( layer._offset, 0.0f, 1.0f );
        at( RootDword::Scale )  = encodeUnorm16x2( layer._scale, kMinScale, kMaxScale );
        uint32 rotationFlags    = encodeUnorm16( layer._rotationRadians * MathUtil::kRadianToDegree, -kMaxRotation, kMaxRotation ) | ( static_cast<uint32>( layer._blend & kBlendMask ) << kBlendShift );
        if ( layer._bPlaced == SW_TRUE )
            rotationFlags |= kFlagPlaced;
        if ( layer._bMirror == SW_TRUE )
            rotationFlags |= kFlagMirror;
        at( RootDword::RotationFlags ) = rotationFlags;
        at( RootDword::RegionMin )     = encodeUnorm16x2( layer._regionMin, 0.0f, 1.0f );
        at( RootDword::RegionMax )     = encodeUnorm16x2( layer._regionMax, 0.0f, 1.0f );
        at( RootDword::Surface )       = PackUtil::packUnorm8x4( float4{ layer._roughness, layer._roughnessWeight, layer._metallic, layer._metallicWeight } );
    }
} // namespace sw
