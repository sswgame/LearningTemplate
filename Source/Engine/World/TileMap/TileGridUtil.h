/**
 * @file TileGridUtil.h
 * @brief 타일 격자에서 충돌 사각형(병합), 외곽선(그림자, 다각형 충돌), 이동 비용 격자를 만듭니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Spatial/GridTopology.h"

namespace sw
{
    class TileSetAsset;

    /** @brief 격자 셀로 측정한 사각형입니다. 왼위 셀 (x, y) 와 셀 수(폭, 높이)를 담으며, y 는 아래로 자랍니다. */
    struct TileRect
    {
        int32 _x{ 0 };
        int32 _y{ 0 };
        int32 _width{ 0 };
        int32 _height{ 0 };
    };

    /**
     * @brief 격자 꼭짓점 좌표로 측정한 외곽선 한 토막입니다. 시작과 끝(꼭짓점, y 는 아래로)과 바깥쪽(단단한 셀에서 빈 셀 쪽) 방향을 담습니다.
     * @details 같은 방향을 보는 이웃 변은 한 토막으로 이어 붙인다. 바깥쪽 방향이 있어서 2D 그림자가 "빛을 등진 변"만 가림막으로 쓸 수 있다
     *          (단단한 셀 안쪽 픽셀이 자기 변에 가려지지 않는다).
     */
    struct TileEdge
    {
        int2 _start{};
        int2 _end{};
        int2 _outward{};
    };

    /**
     * @struct TileChunkGrid
     * @brief 타일 레이어를 한 변 `_chunkSize` 칸의 정사각 청크로 나눈 배치입니다. 오른쪽 · 아래 끝 청크는 남은 칸만큼 작습니다.
     * @details 청크마다 그리기 배치 하나를 두면 빈 청크는 항목을 만들지 않고(성긴 큰 맵), 칸 하나를 칠할 때 그 청크만 건드린다.
     *          유니티 Tilemap 의 Chunk 모드 · Godot TileMapLayer 의 rendering quadrant 에 해당한다. 청크 번호는 행 우선이다.
     */
    struct TileChunkGrid
    {
        GridTopology _map{};    ///< 맵의 칸 격자
        GridTopology _chunks{}; ///< 청크 격자(청크 번호)
        int32        _chunkSize{ 1 };

        /** @brief 맵 크기와 청크 한 변으로 배치를 만듭니다. 한 변이 1 보다 작으면 1 입니다. */
        static TileChunkGrid make( int32 mapWidth, int32 mapHeight, int32 chunkSize )
        {
            TileChunkGrid grid{};
            grid._map       = GridTopology( mapWidth, mapHeight ); // 음수 크기는 0 이다
            grid._chunkSize = chunkSize > 0 ? chunkSize : 1;
            grid._chunks    = GridTopology( ( grid._map._width + grid._chunkSize - 1 ) / grid._chunkSize, ( grid._map._height + grid._chunkSize - 1 ) / grid._chunkSize );
            return grid;
        }
        /** @brief 청크 수입니다. */
        int32 getChunkCount() const { return _chunks.getCellCount(); }
        /** @brief 칸 (x, y) 가 든 청크 번호입니다. 칸은 맵 안이어야 합니다. */
        int32 computeChunkIndex( int32 x, int32 y ) const
        {
            SW_ASSERT( _map.isInside( x, y ) ); // 음수 칸은 0 쪽으로 나눠 떨어져 맵 밖인데도 청크 안 번호가 된다
            return _chunks.toIndex( x / _chunkSize, y / _chunkSize );
        }
        /** @brief 청크가 덮는 칸 사각형입니다(끝 청크는 남은 칸만큼). */
        TileRect computeChunkRect( int32 chunkIndex ) const
        {
            const int2 chunk = _chunks.toCell( chunkIndex );
            TileRect   rect{};
            rect._x                = chunk._x * _chunkSize;
            rect._y                = chunk._y * _chunkSize;
            const int32 restWidth  = _map._width - rect._x;
            const int32 restHeight = _map._height - rect._y;
            rect._width            = restWidth < _chunkSize ? restWidth : _chunkSize;
            rect._height           = restHeight < _chunkSize ? restHeight : _chunkSize;
            return rect;
        }
        /** @brief 칸 (x, y) 의 청크 안 번호입니다(청크 안 행 우선, 폭은 그 청크의 실제 폭). */
        uint32 computeEntryIndex( int32 x, int32 y ) const
        {
            const TileRect rect = computeChunkRect( computeChunkIndex( x, y ) );
            return static_cast<uint32>( GridTopology( rect._width, rect._height ).toIndex( x - rect._x, y - rect._y ) );
        }
    };

    /**
     * @struct TileGridUtil
     * @brief 단단한 셀 표시(셀마다 0 또는 1, 행 우선)에서 물리, 그림자, 내비게이션이 쓰는 형태를 만듭니다.
     * @details 유니티의 TilemapCollider2D 와 CompositeCollider2D(사각형 병합, 외곽선 다각형), Godot 의 TileSet physics layer 와 navigation layer 에 해당한다.
     */
    struct SW_API TileGridUtil
    {
        /**
         * @brief 단단한 셀을 겹치지 않는 사각형 몇 개로 덮습니다(행 방향 줄을 잡고, 아래 행에 같은 위치와 같은 폭의 줄이 있으면 이어 붙입니다).
         * @details 셀마다 상자 하나를 두는 것보다 바디 수가 크게 준다(벽 한 줄이 상자 하나가 된다). 모든 단단한 셀이 정확히 한 사각형에 속한다.
         */
        static void mergeSolidRectangles( const vector<uint8>& listSolid, int32 width, int32 height, vector<TileRect>& outListRect );

        /** @brief 단단한 셀과 빈 셀(맵 밖은 빈 셀) 사이의 변을 같은 방향끼리 이어 외곽선 토막으로 만듭니다. */
        static void traceSolidOutline( const vector<uint8>& listSolid, int32 width, int32 height, vector<TileEdge>& outListEdge );

        /** @brief 브러시 번호 + 1(0 = 빈 셀)인 @p brushNumber 가 단단한지입니다. 타일셋에 없는 번호는 false 입니다. */
        static bool isSolidBrush( const TileSetAsset& tileSet, uint16 brushNumber );
        /** @brief 셀마다 브러시 번호 + 1(0 = 빈 셀)에서 단단한 셀 표시를 만듭니다. */
        static void makeSolidMask( const TileSetAsset& tileSet, const vector<uint16>& listBrushIndex, vector<uint8>& outListSolid );

        /**
         * @brief 셀마다 이동 비용을 만듭니다. GameFramework `NavGrid` 와 같은 값(10 = 보통, 255 = 막힘)이라 그대로 넣으면 됩니다.
         * @details 빈 셀은 @p emptyCost, 단단한 브러시는 255, 그 밖은 브러시의 `navCost` 를 쓴다.
         */
        static void makeNavCosts( const TileSetAsset& tileSet, const vector<uint16>& listBrushIndex, uint8 emptyCost, vector<uint8>& outListCost );

        /**
         * @brief 열 · 행으로 나눈 아틀라스에서 셀 번호(행 우선, 0 = 왼쪽 위)의 UV 사각형 (u, v, 폭, 높이) 입니다. 타일셋과 에디터의 Sprite Clip 이 같은 식을 씁니다.
         * @details 열 · 행이 1 보다 작으면 1 로 봅니다. 열이 1 보다 작은(틀린) 격자는 한 칸이라 어느 번호든 첫 칸이고, 음수 번호는 0 으로 봅니다.
         */
        static float4 computeCellUVRect( int32 cell, int32 columnCount, int32 rowCount );
        /** @brief 이미지 안의 0..1 위치(@p u, @p v)가 놓인 셀 번호입니다. 이미지 밖이면 비어 있습니다. */
        static optional<int32> findCellAtUV( float32 u, float32 v, int32 columnCount, int32 rowCount );
    };
} // namespace sw
