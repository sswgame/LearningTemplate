#include "pch.h"

#include "Engine/Graphics/2D/SlicedSpriteDef.h"

#include "Core/Hash/HashUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/Memory/Memory.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/Cache/AssetCache.h"
#include "Engine/Asset/Cache/BuiltInAssetCacheRegistry.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Graphics/Mesh/Mesh.h"
#include "Engine/Graphics/Mesh/PrimitiveMeshBuilder.h"

namespace sw
{
    namespace
    {
        struct SpriteMeshBuilderInternal
        {
            /** @brief 한 축의 구간 하나입니다. 위치 [start, end] 와 그 구간이 읽는 프레임 좌표 [uvStart, uvEnd] 를 가집니다. */
            struct Span
            {
                float32 _start;
                float32 _end;
                float32 _uvStart;
                float32 _uvEnd;
            };

            /**
             * @brief 한 축을 구간으로 나눕니다(가로는 왼쪽에서 오른쪽, 세로는 아래에서 위). 시작 테두리, 가운데(늘이거나 반복), 끝 테두리 순서입니다.
             * @param length      그 축의 월드 길이
             * @param borderStart 시작 쪽 테두리(프레임 비율이며 자연 크기의 월드 길이와 같습니다)
             * @param borderEnd   끝 쪽 테두리
             * @param bFlipUV     좌표가 축과 반대로 자라는가(세로: v 는 위가 0)
             */
            static void makeSpans( float32 length, float32 borderStart, float32 borderEnd, bool bTiled, bool bFlipUV, vector<Span>& outListSpan )
            {
                outListSpan.clear();
                const float32 half = length * 0.5f;
                // 크기가 테두리 합보다 작으면 테두리를 비율대로 줄인다. 모서리 텍스처는 그대로 다 보인다(유니티와 같음).
                float32       worldStart = borderStart;
                float32       worldEnd   = borderEnd;
                const float32 borderSum  = borderStart + borderEnd;
                if ( borderSum > length && borderSum > 0.0f )
                {
                    const float32 scale = length / borderSum;
                    worldStart *= scale;
                    worldEnd *= scale;
                }

                float32 cursor = -half;
                if ( worldStart > 0.0f )
                {
                    outListSpan.push_back( Span{ cursor, cursor + worldStart, toUV( bFlipUV, 0.0f ), toUV( bFlipUV, borderStart ) } );
                    cursor += worldStart;
                }
                const float32 centerEnd    = half - worldEnd;
                const float32 centerLength = centerEnd - cursor;
                const float32 naturalTile  = 1.0f - borderStart - borderEnd;
                if ( centerLength > MathUtil::kEpsilon )
                {
                    if ( bTiled == false || naturalTile <= MathUtil::kLooseEpsilon )
                    {
                        outListSpan.push_back( Span{ cursor, centerEnd, toUV( bFlipUV, borderStart ), toUV( bFlipUV, 1.0f - borderEnd ) } );
                    }
                    else
                    {
                        // 자연 크기 타일로 반복한다. 마지막 타일은 남은 길이만큼 잘라 UV 도 그만큼만 쓴다. 타일 수가 상한을 넘으면 타일 크기를 키워 상한에 맞춘다.
                        float32      tileLength = naturalTile;
                        const uint32 tileCount  = static_cast<uint32>( MathUtil::ceil( centerLength / tileLength - MathUtil::kLooseEpsilon ) );
                        if ( tileCount > SlicedSpriteDef::kMaxTileCountPerAxis )
                            tileLength = centerLength / static_cast<float32>( SlicedSpriteDef::kMaxTileCountPerAxis );
                        while ( centerEnd - cursor > MathUtil::kEpsilon )
                        {
                            const float32 step     = MathUtil::min( tileLength, centerEnd - cursor );
                            const float32 fraction = step / tileLength;
                            outListSpan.push_back( Span{ cursor, cursor + step, toUV( bFlipUV, borderStart ), toUV( bFlipUV, borderStart + naturalTile * fraction ) } );
                            cursor += step;
                        }
                    }
                }
                cursor = centerEnd;
                if ( worldEnd > 0.0f )
                    outListSpan.push_back( Span{ cursor, half, toUV( bFlipUV, 1.0f - borderEnd ), toUV( bFlipUV, 1.0f ) } );
            }

            /** @brief 프레임 좌표(축 방향으로 자람)를 UV 로 옮깁니다. 세로는 v 가 위에서 0 이라 뒤집습니다. */
            static float32 toUV( bool bFlipUV, float32 frameCoord ) { return bFlipUV ? ( 1.0f - frameCoord ) : frameCoord; }

            static MeshVertex makeVertex( float32 x, float32 y, float32 normalZ, float32 u, float32 v )
            {
                return MeshVertex{
                    { x, y, 0.0f },
                    { 0.0f, 0.0f, normalZ },
                    { u, v },
                    { 1.0f, 1.0f, 1.0f, 1.0f },
                    { 0.0f, 0.0f, 0.0f, 0.0f }  // 탄젠트 — Mesh::setVertices 가 위치 · 노멀 · UV 로 구한다
                };
            }

            /**
             * @brief 사각형 하나를 삼각형 둘로 붙입니다. @p mirror 가 -1 이면 X 를 거울에 비춘 뒷면입니다.
             * @details 감김은 `createSpriteQuad` 와 같다. 앞면은 (왼아래, 오른위, 오른아래), (왼아래, 왼위, 오른위) 순서이다. X 를 뒤집으면 감김이 뒤집혀 노멀이 +Z 가 된다.
             */
            static void appendQuad( const Span& column, const Span& row, float32 mirror, vector<MeshVertex>& outListVertex )
            {
                const float32 normalZ = ( mirror > 0.0f ) ? -1.0f : 1.0f;
                const float32 left    = column._start * mirror;
                const float32 right   = column._end * mirror;
                outListVertex.push_back( makeVertex( left, row._start, normalZ, column._uvStart, row._uvStart ) );
                outListVertex.push_back( makeVertex( right, row._end, normalZ, column._uvEnd, row._uvEnd ) );
                outListVertex.push_back( makeVertex( right, row._start, normalZ, column._uvEnd, row._uvStart ) );
                outListVertex.push_back( makeVertex( left, row._start, normalZ, column._uvStart, row._uvStart ) );
                outListVertex.push_back( makeVertex( left, row._end, normalZ, column._uvStart, row._uvEnd ) );
                outListVertex.push_back( makeVertex( right, row._end, normalZ, column._uvEnd, row._uvEnd ) );
            }

            /** @brief 메시 캐시의 키 해시입니다(값의 비트를 섞습니다). */
            struct DescHash
            {
                size_t operator()( const SlicedSpriteDef& desc ) const noexcept
                {
                    uint32 arrWord[7]{};
                    Memory::copy( &arrWord[0], &desc._size, sizeof( float32 ) * 2 );
                    Memory::copy( &arrWord[2], &desc._border, sizeof( float32 ) * 4 );
                    arrWord[6]  = desc._bTiled;
                    uint64 hash = HashUtil::kFNVOffset64;
                    for ( const uint32 word : arrWord )
                    {
                        hash = HashUtil::fnvStep64( hash, word );
                    }
                    return static_cast<size_t>( hash );
                }
            };

            /** @brief 9-슬라이스와 타일 메시 표의 정책입니다. 표는 에셋 매니저가 내장 캐시로 만들어 소유한다. 놓인 항목은 마지막 사용자가 놓을 때 칸을 지운다. */
            struct SlicedMeshCachePolicy
            {
                using KeyType                                    = SlicedSpriteDef;
                using ValueType                                  = Mesh;
                using KeyHash                                    = DescHash;
                static constexpr const utf8*      kAssetKindName = "SlicedSpriteMesh";
                static constexpr AssetCacheSource kSource        = AssetCacheSource::Built;
            };

            /** @brief 값에 맞는 정점을 만들어 메시 하나로 만듭니다. 정점이 없으면(크기 0) nullptr 입니다. */
            static shared_ptr<Mesh> createSlicedMesh( const SlicedSpriteDef& desc )
            {
                vector<MeshVertex> listVertex;
                SlicedSpriteDef::makeSlicedVertices( desc, listVertex );
                if ( listVertex.empty() )
                    return {};
                shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
                mesh->setVertices( std::move( listVertex ) );
                return mesh;
            }

            /** @brief 9-슬라이스와 타일 메시 캐시입니다. 엔진 서비스가 없으면(캐시를 쓸 엔진이 없다) 멈춘다. */
            static AssetCache<SlicedMeshCachePolicy>& getSlicedMeshCache() { return engine::getSubsystem<AssetManager>().getAssetCache<AssetCache<SlicedMeshCachePolicy>>(); }
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool SlicedSpriteDef::operator==( const SlicedSpriteDef& other ) const
    {
        return Memory::compare( &_size, &other._size, sizeof( _size ) ) == 0 && Memory::compare( &_border, &other._border, sizeof( _border ) ) == 0 &&
               _bTiled == other._bTiled;
    }

    void SlicedSpriteDef::makeSlicedVertices( const SlicedSpriteDef& desc, vector<MeshVertex>& outListVertex )
    {
        using Internal = SpriteMeshBuilderInternal;
        outListVertex.clear();
        const float32 width  = MathUtil::max( desc._size._x, 0.0f );
        const float32 height = MathUtil::max( desc._size._y, 0.0f );
        if ( width <= 0.0f || height <= 0.0f )
            return;

        // 테두리는 0..1 로 제한하고, 마주 보는 둘의 합이 1 을 넘으면 비율대로 줄인다(가운데가 음수가 되지 않게).
        float32 left   = MathUtil::saturate( desc._border._x );
        float32 bottom = MathUtil::saturate( desc._border._y );
        float32 right  = MathUtil::saturate( desc._border._z );
        float32 top    = MathUtil::saturate( desc._border._w );
        if ( left + right > 1.0f )
        {
            const float32 scale = 1.0f / ( left + right );
            left *= scale;
            right *= scale;
        }
        if ( bottom + top > 1.0f )
        {
            const float32 scale = 1.0f / ( bottom + top );
            bottom *= scale;
            top *= scale;
        }

        vector<Internal::Span> listColumn;
        vector<Internal::Span> listRow;
        Internal::makeSpans( width, left, right, desc._bTiled != SW_FALSE, false, listColumn );
        // 세로는 아래에서 위로 자라고 v 는 위가 0 이므로 좌표를 뒤집는다. 아래 테두리가 시작 쪽이다.
        Internal::makeSpans( height, bottom, top, desc._bTiled != SW_FALSE, true, listRow );

        outListVertex.reserve( listColumn.size() * listRow.size() * 12 );
        const float32 arrMirror[2] = { 1.0f, -1.0f };
        for ( const float32 mirror : arrMirror )
        {
            for ( const Internal::Span& row : listRow )
            {
                for ( const Internal::Span& column : listColumn )
                {
                    Internal::appendQuad( column, row, mirror, outListVertex );
                }
            }
        }
    }

    shared_ptr<Mesh> SlicedSpriteDef::acquireSlicedMesh( const SlicedSpriteDef& desc )
    {
        const ScopedMemoryTag memoryScope{ PrimitiveMeshBuilder::kMemoryTag };
        return SpriteMeshBuilderInternal::getSlicedMeshCache().acquire( desc, &SpriteMeshBuilderInternal::createSlicedMesh );
    }
} // namespace sw

namespace sw
{
    SW_BUILT_IN_ASSET_CACHE( SlicedSpriteMeshCache, AssetCache<SpriteMeshBuilderInternal::SlicedMeshCachePolicy> );
} // namespace sw
