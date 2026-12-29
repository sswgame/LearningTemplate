#include "pch.h"

#include "Engine/Rendering/Renderer/Lighting/VirtualShadowClipmap.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Graphics/Shader/Binding/GPULight.h"
#include "Engine/Rendering/Renderer/Frame/View/OcclusionTileSnapshot.h"

namespace sw
{
    namespace
    {
        struct VirtualShadowClipmapInternal
        {
            /** @brief 창 폭 / 요청 거리. 카메라 앞뒤로 두 배씩이다. */
            static constexpr float32 kWindowDistanceRatio = 4.0f;
            /** @brief 표 원소의 float4 한 줄 */
            static constexpr uint32 kRowFloats = 4;

            /** @brief 빛 축이 이만큼(내적) 안에서 바뀌면 같은 축으로 본다. 캐스케이드 행렬의 배율 잡음이 캐시를 버리지 않는다. */
            static constexpr float32 kBasisTolerance = MathUtil::kEpsilon;
            /** @brief 그림자 거리가 이 비율 안에서 바뀌면 페이지를 지킨다. */
            static constexpr float32 kDistanceTolerance = 0.01f;
            /** @brief 뷰 깊이 차이가 이보다 작으면 직교 카메라다(모서리를 깊이로 자르지 않는다). */
            static constexpr float32 kMinDepthRange      = MathUtil::kCoarseEpsilon;
            static constexpr float32 kDepthBiasTexels    = 1.5f;
            static constexpr float32 kNormalOffsetTexels = 1.5f;
            /** @brief 깊이 구간 — 중심에서 빛 쪽으로 · 반대쪽으로의 길이(그림자 거리의 배수). 중심은 그림자 거리 단위로만 옮긴다(옮기면 모두 다시 그린다). */
            static constexpr float32 kDepthBehind = 4.0f;
            static constexpr float32 kDepthAhead  = 3.0f;

            static int32 toPage( float32 lightCoordinate, float32 pageSize ) { return static_cast<int32>( MathUtil::floor( lightCoordinate / pageSize ) ); }

            static float3 unproject( const float4x4& inverseViewProj, float32 ndcX, float32 ndcY, float32 ndcZ )
            {
                const float4  point = float4::transform( float4{ ndcX, ndcY, ndcZ, 1.0f }, inverseViewProj );
                const float32 scale = 1.0f / point._w;
                return float3{ point._x * scale, point._y * scale, point._z * scale };
            }

            static float3 readAxis( const float4x4& viewProj, uint32 columnIndex )
            {
                const float4 column = viewProj.getColumn( columnIndex );
                return float3{ column._x, column._y, column._z }.normalized();
            }

            /** @brief 레벨 @p level 의 페이지 한 변(월드 단위, 테두리 제외)입니다. */
            static float32 computePageWorldSize( uint32 level, float32 shadowDistance )
            {
                const float32 requestDistance = shadowDistance / static_cast<float32>( 1u << ( VirtualShadowClipmap::kLevelCount - 1u - level ) );
                return requestDistance * VirtualShadowClipmapInternal::kWindowDistanceRatio / static_cast<float32>( VirtualShadowClipmap::kWindowPages );
            }
        };
    } // namespace

    VirtualShadowClipmap::VirtualShadowClipmap()
        : _arrSlot{}
        , _mapSlot{}
        , _arrLevel{}
        , _listRequest{}
        , _listPageDraw{}
        , _arrVisible{}
        , _resolutionBias{ 0 }
        , _lightRight{}
        , _lightUp{}
        , _lightDirection{}
        , _staticGeneration{ 0 }
        , _frameIndex{ 0 }
        , _shadowDistance{ 0.0f }
        , _depthNear{ 0.0f }
        , _depthFar{ 0.0f }
        , _bActive{ SW_FALSE }
    {
    }

    uint64 VirtualShadowClipmap::makeKey( uint32 level, int32 pageX, int32 pageY )
    {
        constexpr uint64 kMask = ( 1ull << 30u ) - 1ull;
        return ( static_cast<uint64>( level ) << 60u ) | ( ( static_cast<uint64>( static_cast<uint32>( pageX ) ) & kMask ) << 30u ) |
               ( static_cast<uint64>( static_cast<uint32>( pageY ) ) & kMask );
    }

    void VirtualShadowClipmap::update( const VirtualShadowInput& input )
    {
        ++_frameIndex;
        _listPageDraw.clear();
        _bActive = SW_FALSE;
        if ( input._shadowDistance <= 0.0f || updateLightSpace( input ) == false )
        {
            invalidate();
            return;
        }
        collectRequests( input );
        filterRequests( input );
        allocatePages();
    }

    void VirtualShadowClipmap::invalidate()
    {
        _arrSlot.fill( PoolSlot{} );
        _mapSlot.clear();
        _listPageDraw.clear();
        _bActive = SW_FALSE;
    }

    void VirtualShadowClipmap::markIncomplete()
    {
        for ( const VirtualShadowPageDraw& draw : _listPageDraw )
        {
            const uint64 key = makeKey( draw._level, draw._pageX, draw._pageY );
            const auto   it  = _mapSlot.find( key );
            if ( it == _mapSlot.end() )
                continue;
            _arrSlot[it->second] = PoolSlot{};
            _mapSlot.erase( key );
        }
    }

    bool VirtualShadowClipmap::updateLightSpace( const VirtualShadowInput& input )
    {
        using Internal         = VirtualShadowClipmapInternal;
        const float3 right     = Internal::readAxis( input._lightViewProj, 0 );
        const float3 up        = Internal::readAxis( input._lightViewProj, 1 );
        const float3 direction = Internal::readAxis( input._lightViewProj, 2 );
        const bool   bHasPlane = right.getLengthSquared() > 0.0f && up.getLengthSquared() > 0.0f;
        if ( bHasPlane == false || direction.getLengthSquared() <= 0.0f )
            return false;

        const float32 alignment     = MathUtil::min( right.dot( _lightRight ), MathUtil::min( up.dot( _lightUp ), direction.dot( _lightDirection ) ) );
        const bool    bBasisChanged = alignment < 1.0f - Internal::kBasisTolerance;
        // 축이 그대로면 지난 축을 계속 쓴다 — 페이지의 월드 자리가 비트까지 같다.
        const float3 usedDirection = bBasisChanged ? direction : _lightDirection;
        // 거리는 카메라 절두체의 역행렬에서 나와 프레임마다 끝자리가 흔들린다 — 조금 바뀐 값은 지난 거리를 그대로 쓴다.
        const bool    bDistanceChanged = MathUtil::abs( input._shadowDistance - _shadowDistance ) > _shadowDistance * Internal::kDistanceTolerance;
        const float32 distance         = bDistanceChanged ? input._shadowDistance : _shadowDistance;
        const float32 depthCenter      = MathUtil::floor( input._cameraPosition.dot( usedDirection ) / distance ) * distance;
        const float32 depthNear        = depthCenter - distance * Internal::kDepthBehind;
        const float32 depthFar         = depthCenter + distance * Internal::kDepthAhead;

        const bool bSceneChanged = input._staticGeneration != _staticGeneration || bDistanceChanged;
        const bool bDepthChanged = depthNear != _depthNear || depthFar != _depthFar;
        const bool bSpaceChanged = bBasisChanged || bDepthChanged;
        if ( bSpaceChanged == false && bSceneChanged == false )
            return true;

        invalidate();
        if ( bBasisChanged )
        {
            _lightRight     = right;
            _lightUp        = up;
            _lightDirection = direction;
        }
        _staticGeneration = input._staticGeneration;
        _shadowDistance   = distance;
        _depthNear        = depthNear;
        _depthFar         = depthFar;
        return true;
    }

    void VirtualShadowClipmap::collectRequests( const VirtualShadowInput& input )
    {
        using Internal = VirtualShadowClipmapInternal;
        _listRequest.clear();

        const float4x4    inverseViewProj = input._cameraViewProj.inverse();
        array<float3, 4>  arrNearCorner{};
        array<float3, 4>  arrFarCorner{};
        array<float32, 4> arrNearDepth{};
        array<float32, 4> arrFarDepth{};
        for ( uint32 corner = 0; corner < 4; ++corner )
        {
            const float32 ndcX    = ( corner & 1u ) != 0u ? 1.0f : -1.0f;
            const float32 ndcY    = ( corner & 2u ) != 0u ? 1.0f : -1.0f;
            arrNearCorner[corner] = Internal::unproject( inverseViewProj, ndcX, ndcY, 0.0f );
            arrFarCorner[corner]  = Internal::unproject( inverseViewProj, ndcX, ndcY, 1.0f );
            arrNearDepth[corner]  = float4::transform( float4{ arrNearCorner[corner], 1.0f }, input._cameraViewProj )._w;
            arrFarDepth[corner]   = float4::transform( float4{ arrFarCorner[corner], 1.0f }, input._cameraViewProj )._w;
        }

        const float32 cameraLightX = input._cameraPosition.dot( _lightRight );
        const float32 cameraLightY = input._cameraPosition.dot( _lightUp );
        // 거친 레벨부터 — 풀 칸을 먼저 받는다.
        for ( uint32 step = 0; step < kLevelCount; ++step )
        {
            const uint32  level           = kLevelCount - 1u - step;
            const float32 requestDistance = _shadowDistance / static_cast<float32>( 1u << step );
            const float32 pageSize        = VirtualShadowClipmapInternal::computePageWorldSize( level, _shadowDistance );
            Level&        window          = _arrLevel[level];
            window._pageSize              = pageSize;
            window._originX               = Internal::toPage( cameraLightX, pageSize ) - static_cast<int32>( kWindowPages / 2u );
            window._originY               = Internal::toPage( cameraLightY, pageSize ) - static_cast<int32>( kWindowPages / 2u );

            float32 minX = MathUtil::kMaxFloat;
            float32 minY = MathUtil::kMaxFloat;
            float32 maxX = -MathUtil::kMaxFloat;
            float32 maxY = -MathUtil::kMaxFloat;
            for ( uint32 corner = 0; corner < 4; ++corner )
            {
                const float32 nearDepth = arrNearDepth[corner];
                const float32 farDepth  = arrFarDepth[corner];
                float32       first     = 0.0f;
                float32       last      = 1.0f;
                if ( MathUtil::abs( farDepth - nearDepth ) > Internal::kMinDepthRange )
                {
                    const float32 minDepth = MathUtil::min( nearDepth, farDepth );
                    const float32 sliceFar = MathUtil::min( requestDistance, MathUtil::max( nearDepth, farDepth ) );
                    if ( sliceFar <= minDepth )
                        continue;
                    first = ( minDepth - nearDepth ) / ( farDepth - nearDepth );
                    last  = ( sliceFar - nearDepth ) / ( farDepth - nearDepth );
                }
                for ( const float32 ratio : { first, last } )
                {
                    const float3  point  = arrNearCorner[corner] + ( arrFarCorner[corner] - arrNearCorner[corner] ) * ratio;
                    const float32 lightX = point.dot( _lightRight );
                    const float32 lightY = point.dot( _lightUp );
                    minX                 = MathUtil::min( minX, lightX );
                    minY                 = MathUtil::min( minY, lightY );
                    maxX                 = MathUtil::max( maxX, lightX );
                    maxY                 = MathUtil::max( maxY, lightY );
                }
            }
            if ( maxX < minX )
                continue;

            const int32 firstX = MathUtil::max( Internal::toPage( minX, pageSize ), window._originX );
            const int32 firstY = MathUtil::max( Internal::toPage( minY, pageSize ), window._originY );
            const int32 lastX  = MathUtil::min( Internal::toPage( maxX, pageSize ), window._originX + static_cast<int32>( kWindowPages ) - 1 );
            const int32 lastY  = MathUtil::min( Internal::toPage( maxY, pageSize ), window._originY + static_cast<int32>( kWindowPages ) - 1 );
            for ( int32 pageY = firstY; pageY <= lastY; ++pageY )
            {
                for ( int32 pageX = firstX; pageX <= lastX; ++pageX )
                {
                    _listRequest.push_back( PageRequest{ pageX, pageY, level } );
                }
            }
        }
    }

    void VirtualShadowClipmap::markVisiblePages( const OcclusionTileSnapshot& snapshot )
    {
        using Internal = VirtualShadowClipmapInternal;
        _arrVisible.fill( SW_FALSE );
        const float4x4 inverseViewProj = snapshot._viewProj.inverse();
        const float32  tileSize        = static_cast<float32>( snapshot._tileSize );
        // shortcut: 타일마다 모서리 여덟을 CPU 가 푼다(1080p 약 8 천 타일). 렌더 스레드 프로파일에 잡히면 마킹을 컴퓨트 비트맵으로 옮긴다.
        for ( uint32 row = 0; row < snapshot._rows; ++row )
        {
            for ( uint32 column = 0; column < snapshot._columns; ++column )
            {
                const size_t  tile     = static_cast<size_t>( row ) * snapshot._columns + column;
                const float32 minDepth = snapshot._listTileMinDepth[tile];
                if ( minDepth >= 1.0f )
                    continue; // 하늘뿐인 타일
                const float32 maxDepth = MathUtil::max( snapshot._listTileDepth[tile], minDepth );
                const float32 left     = static_cast<float32>( column ) * tileSize;
                const float32 top      = static_cast<float32>( row ) * tileSize;
                const float32 right    = MathUtil::min( left + tileSize, snapshot._depthWidth );
                const float32 bottom   = MathUtil::min( top + tileSize, snapshot._depthHeight );

                array<float3, 4>  arrNearPoint{};
                array<float3, 4>  arrFarPoint{};
                array<float32, 4> arrNearDepth{};
                array<float32, 4> arrFarDepth{};
                for ( uint32 corner = 0; corner < 4; ++corner )
                {
                    const float32 ndcX   = ( ( corner & 1u ) != 0u ? right : left ) / snapshot._depthWidth * 2.0f - 1.0f;
                    const float32 ndcY   = 1.0f - ( ( corner & 2u ) != 0u ? bottom : top ) / snapshot._depthHeight * 2.0f;
                    arrNearPoint[corner] = Internal::unproject( inverseViewProj, ndcX, ndcY, minDepth );
                    arrFarPoint[corner]  = Internal::unproject( inverseViewProj, ndcX, ndcY, maxDepth );
                    arrNearDepth[corner] = float4::transform( float4{ arrNearPoint[corner], 1.0f }, snapshot._viewProj )._w;
                    arrFarDepth[corner]  = float4::transform( float4{ arrFarPoint[corner], 1.0f }, snapshot._viewProj )._w;
                }

                for ( uint32 level = 0; level + 1u < kLevelCount; ++level )
                {
                    // 그 레벨을 요청하는 거리까지만 — 하늘이 섞인 타일의 먼 끝이 창을 통째로 켜지 않는다.
                    const float32 requestDistance = _shadowDistance / static_cast<float32>( 1u << ( kLevelCount - 1u - level ) );
                    float32       minX            = MathUtil::kMaxFloat;
                    float32       minY            = MathUtil::kMaxFloat;
                    float32       maxX            = -MathUtil::kMaxFloat;
                    float32       maxY            = -MathUtil::kMaxFloat;
                    for ( uint32 corner = 0; corner < 4; ++corner )
                    {
                        const float32 nearDepth = arrNearDepth[corner];
                        const float32 farDepth  = arrFarDepth[corner];
                        if ( nearDepth > requestDistance && farDepth - nearDepth > Internal::kMinDepthRange )
                            continue;
                        float32 ratio = 1.0f;
                        if ( farDepth > requestDistance && farDepth - nearDepth > Internal::kMinDepthRange )
                            ratio = ( requestDistance - nearDepth ) / ( farDepth - nearDepth );
                        const float3 farPoint = arrNearPoint[corner] + ( arrFarPoint[corner] - arrNearPoint[corner] ) * ratio;
                        for ( const float3& point : { arrNearPoint[corner], farPoint } )
                        {
                            minX = MathUtil::min( minX, point.dot( _lightRight ) );
                            minY = MathUtil::min( minY, point.dot( _lightUp ) );
                            maxX = MathUtil::max( maxX, point.dot( _lightRight ) );
                            maxY = MathUtil::max( maxY, point.dot( _lightUp ) );
                        }
                    }
                    if ( maxX < minX )
                        continue;
                    const Level& window = _arrLevel[level];
                    const int32  last   = static_cast<int32>( kWindowPages ) - 1;
                    const int32  firstX = MathUtil::max( Internal::toPage( minX, window._pageSize ) - window._originX, 0 );
                    const int32  firstY = MathUtil::max( Internal::toPage( minY, window._pageSize ) - window._originY, 0 );
                    const int32  lastX  = MathUtil::min( Internal::toPage( maxX, window._pageSize ) - window._originX, last );
                    const int32  lastY  = MathUtil::min( Internal::toPage( maxY, window._pageSize ) - window._originY, last );
                    for ( int32 localY = firstY; localY <= lastY; ++localY )
                    {
                        for ( int32 localX = firstX; localX <= lastX; ++localX )
                        {
                            _arrVisible[level * kWindowPages * kWindowPages + static_cast<uint32>( localY ) * kWindowPages + static_cast<uint32>( localX )] = SW_TRUE;
                        }
                    }
                }
            }
        }
    }

    void VirtualShadowClipmap::filterRequests( const VirtualShadowInput& input )
    {
        const OcclusionTileSnapshot* const pTiles    = input._pDepthTiles;
        const bool                         bHasTiles = pTiles != nullptr && pTiles->isValid() && pTiles->_listTileMinDepth.size() == pTiles->_listTileDepth.size();
        if ( bHasTiles )
        {
            markVisiblePages( *pTiles );
            VectorUtil::removeIf( _listRequest, [this]( const PageRequest& request )
            {
                if ( request._level == kLevelCount - 1u )
                    return false;
                const Level& window = _arrLevel[request._level];
                const uint32 localX = static_cast<uint32>( request._pageX - window._originX );
                const uint32 localY = static_cast<uint32>( request._pageY - window._originY );
                return _arrVisible[request._level * kWindowPages * kWindowPages + localY * kWindowPages + localX] == SW_FALSE;
            } );
        }

        array<uint32, kLevelCount> arrRequestCount{};
        for ( const PageRequest& request : _listRequest )
        {
            ++arrRequestCount[request._level];
        }
        _resolutionBias = computeResolutionBias( arrRequestCount, _resolutionBias );
        VectorUtil::removeIf( _listRequest, [this]( const PageRequest& request )
        { return request._level < _resolutionBias; } );
    }

    uint32 VirtualShadowClipmap::computeResolutionBias( const array<uint32, kLevelCount>& arrRequestCount, uint32 previousBias )
    {
        const auto countFrom = [&arrRequestCount]( uint32 firstLevel )
        {
            uint32 count = 0;
            for ( uint32 level = firstLevel; level < kLevelCount; ++level )
            {
                count += arrRequestCount[level];
            }
            return count;
        };
        uint32 needed = 0;
        while ( needed + 1u < kLevelCount && countFrom( needed ) > kPoolSlotCount )
        {
            ++needed;
        }
        if ( needed >= previousBias )
            return needed;
        constexpr uint32 kReleaseSlotCount = kPoolSlotCount - kPoolSlotCount / 4u;
        return countFrom( previousBias - 1u ) <= kReleaseSlotCount ? previousBias - 1u : previousBias;
    }

    void VirtualShadowClipmap::allocatePages()
    {
        // 이미 있는 페이지를 먼저 적는다 — 새 페이지가 이번에 쓰는 칸을 밀어내지 않는다.
        for ( const PageRequest& request : _listRequest )
        {
            const auto it = _mapSlot.find( makeKey( request._level, request._pageX, request._pageY ) );
            if ( it != _mapSlot.end() )
                _arrSlot[it->second]._lastUsedFrame = _frameIndex;
        }

        uint32 coarseRequested = 0;
        uint32 coarseResident  = 0;
        uint32 fineAllocated   = 0;
        for ( const PageRequest& request : _listRequest )
        {
            const bool bCoarsest = request._level == kLevelCount - 1u;
            if ( bCoarsest )
                ++coarseRequested;
            const uint64 key = makeKey( request._level, request._pageX, request._pageY );
            if ( ContainerUtil::contains( _mapSlot, key ) )
            {
                if ( bCoarsest )
                    ++coarseResident;
                continue;
            }
            if ( bCoarsest == false && fineAllocated >= kFinePagesPerFrame )
                continue;
            const uint32 slotIndex = findFreeSlot();
            if ( slotIndex == kPoolSlotCount )
                continue;

            PoolSlot& slot = _arrSlot[slotIndex];
            if ( slot._bUsed )
                _mapSlot.erase( makeKey( slot._page._level, slot._page._pageX, slot._page._pageY ) );
            slot = PoolSlot{ request, _frameIndex, true };
            _mapSlot.emplace( key, slotIndex );

            const float32         pageSize = _arrLevel[request._level]._pageSize;
            const float32         border   = pageSize * static_cast<float32>( kBorderTexels ) / static_cast<float32>( kInnerTexels );
            const float32         minX     = static_cast<float32>( request._pageX ) * pageSize;
            const float32         minY     = static_cast<float32>( request._pageY ) * pageSize;
            VirtualShadowPageDraw draw{};
            draw._viewProj = makeRectViewProj( minX - border, minY - border, minX + pageSize + border, minY + pageSize + border );
            draw._pageX    = request._pageX;
            draw._pageY    = request._pageY;
            draw._level    = request._level;
            draw._cellX    = slotIndex % kPoolPages;
            draw._cellY    = slotIndex / kPoolPages;
            _listPageDraw.push_back( draw );
            if ( bCoarsest )
                ++coarseResident;
            else
                ++fineAllocated;
        }
        _bActive = coarseRequested > 0 && coarseResident == coarseRequested ? SW_TRUE : SW_FALSE;
    }

    uint32 VirtualShadowClipmap::findFreeSlot() const
    {
        uint32 oldestSlot  = kPoolSlotCount;
        uint64 oldestFrame = _frameIndex;
        for ( uint32 slotIndex = 0; slotIndex < kPoolSlotCount; ++slotIndex )
        {
            const PoolSlot& slot = _arrSlot[slotIndex];
            if ( slot._bUsed == false )
                return slotIndex;
            if ( slot._lastUsedFrame < oldestFrame )
            {
                oldestFrame = slot._lastUsedFrame;
                oldestSlot  = slotIndex;
            }
        }
        return oldestSlot;
    }

    float4x4 VirtualShadowClipmap::makeRectViewProj( float32 minX, float32 minY, float32 maxX, float32 maxY ) const
    {
        const float32 scaleX  = 2.0f / ( maxX - minX );
        const float32 scaleY  = 2.0f / ( maxY - minY );
        const float32 scaleZ  = 1.0f / ( _depthFar - _depthNear );
        const float32 centerX = ( minX + maxX ) * 0.5f;
        const float32 centerY = ( minY + maxY ) * 0.5f;
        // 행 벡터 규약: clip = world * M. 열이 빛 축(x · y · 깊이)이다.
        return float4x4{ _lightRight._x * scaleX, _lightUp._x * scaleY, _lightDirection._x * scaleZ, 0.0f,
                         _lightRight._y * scaleX, _lightUp._y * scaleY, _lightDirection._y * scaleZ, 0.0f,
                         _lightRight._z * scaleX, _lightUp._z * scaleY, _lightDirection._z * scaleZ, 0.0f,
                         -centerX * scaleX, -centerY * scaleY, -_depthNear * scaleZ, 1.0f };
    }

    bool VirtualShadowClipmap::tryMakeLevelCullViewProj( uint32 level, float4x4& outViewProj ) const
    {
        int32 firstX = 0;
        int32 firstY = 0;
        int32 lastX  = 0;
        int32 lastY  = 0;
        bool  bAny   = false;
        for ( const VirtualShadowPageDraw& draw : _listPageDraw )
        {
            if ( draw._level != level )
                continue;
            firstX = bAny ? MathUtil::min( firstX, draw._pageX ) : draw._pageX;
            firstY = bAny ? MathUtil::min( firstY, draw._pageY ) : draw._pageY;
            lastX  = bAny ? MathUtil::max( lastX, draw._pageX ) : draw._pageX;
            lastY  = bAny ? MathUtil::max( lastY, draw._pageY ) : draw._pageY;
            bAny   = true;
        }
        if ( bAny == false )
            return false;
        const float32 pageSize = _arrLevel[level]._pageSize;
        const float32 border   = pageSize * static_cast<float32>( kBorderTexels ) / static_cast<float32>( kInnerTexels );
        outViewProj            = makeRectViewProj( static_cast<float32>( firstX ) * pageSize - border, static_cast<float32>( firstY ) * pageSize - border,
                                                   static_cast<float32>( lastX + 1 ) * pageSize + border, static_cast<float32>( lastY + 1 ) * pageSize + border );
        return true;
    }

    void VirtualShadowClipmap::appendElements( vector<GPULight>& inoutList ) const
    {
        using Internal = VirtualShadowClipmapInternal;
        // 머리 원소 둘: 빛 축 · 상수, 레벨 창.
        GPULight header{};
        header._positionRadius = float4{ _lightRight, 0.0f };
        header._colorIntensity = float4{ _lightUp, _depthNear };
        header._directionType  = float4{ _lightDirection, 1.0f / ( _depthFar - _depthNear ) };
        header._params         = float4{ static_cast<float32>( kBorderTexels ) / static_cast<float32>( kPageTexels ),
                                         static_cast<float32>( kInnerTexels ) / static_cast<float32>( kPageTexels ), 1.0f / static_cast<float32>( kPoolPages ),
                                         1.0f / static_cast<float32>( kPoolResolution ) };
        header._extra          = float4{ Internal::kDepthBiasTexels, Internal::kNormalOffsetTexels, static_cast<float32>( kInnerTexels ), 0.0f };
        inoutList.push_back( header );

        array<float4, kLevelCount> arrWindow{};
        for ( uint32 level = 0; level < kLevelCount; ++level )
        {
            const Level& window = _arrLevel[level];
            arrWindow[level]    = float4{ static_cast<float32>( window._originX ), static_cast<float32>( window._originY ), window._pageSize, 0.0f };
        }
        GPULight levels{};
        levels._positionRadius = arrWindow[0];
        levels._colorIntensity = arrWindow[1];
        levels._directionType  = arrWindow[2];
        levels._params         = arrWindow[3];
        inoutList.push_back( levels );

        // 페이지 표: (레벨, 창 안 y, x) → 풀 칸 + 1. 0 은 없음이다.
        array<float32, size_t{ kElementCount - kHeaderElements } * kFloatsPerElement> arrEntry{};
        const int32                                                                   windowPages = static_cast<int32>( kWindowPages );
        for ( uint32 slotIndex = 0; slotIndex < kPoolSlotCount; ++slotIndex )
        {
            const PoolSlot& slot = _arrSlot[slotIndex];
            if ( slot._bUsed == false )
                continue;
            const Level& window = _arrLevel[slot._page._level];
            const int32  localX = slot._page._pageX - window._originX;
            const int32  localY = slot._page._pageY - window._originY;
            const bool   bInX   = 0 <= localX && localX < windowPages;
            const bool   bInY   = 0 <= localY && localY < windowPages;
            if ( ( bInX && bInY ) == false )
                continue;
            const uint32 entryIndex = slot._page._level * kWindowPages * kWindowPages + static_cast<uint32>( localY ) * kWindowPages + static_cast<uint32>( localX );
            arrEntry[entryIndex]    = static_cast<float32>( slotIndex + 1u );
        }
        for ( uint32 first = 0; first < static_cast<uint32>( arrEntry.size() ); first += kFloatsPerElement )
        {
            GPULight element{};
            element._positionRadius = float4{ &arrEntry[first] };
            element._colorIntensity = float4{ &arrEntry[first + Internal::kRowFloats] };
            element._directionType  = float4{ &arrEntry[first + Internal::kRowFloats * 2u] };
            element._params         = float4{ &arrEntry[first + Internal::kRowFloats * 3u] };
            element._extra          = float4{ &arrEntry[first + Internal::kRowFloats * 4u] };
            inoutList.push_back( element );
        }
    }
} // namespace sw
