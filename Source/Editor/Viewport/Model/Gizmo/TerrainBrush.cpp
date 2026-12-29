#include "pch.h"

#include "Editor/Viewport/Model/Gizmo/TerrainBrush.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"

namespace sw::editor
{
    float32 TerrainBrushParams::getInnerRadius() const
    {
        return _radius * ( 1.0f - MathUtil::saturate( _falloff ) );
    }

    namespace
    {
        /** @brief 모드가 고치는 배열과, 높이를 고치는 모드의 샘플 하나 계산입니다(높이 모드가 아니면 nullptr). */
        struct TerrainBrushModeRow
        {
            TerrainBrushTarget _target;
            float32 ( *_pStepHeight )( float32 height, float32 amount, float32 flattenHeight, float32 neighborAverage );
        };

        struct TerrainBrushModeOps
        {
            static float32 raise( float32 height, float32 amount, float32, float32 ) { return height + amount; }
            static float32 lower( float32 height, float32 amount, float32, float32 ) { return height - amount; }
            static float32 flatten( float32 height, float32 amount, float32 flattenHeight, float32 ) { return height + ( flattenHeight - height ) * MathUtil::saturate( amount ); }
            static float32 smooth( float32 height, float32 amount, float32, float32 neighborAverage ) { return height + ( neighborAverage - height ) * MathUtil::saturate( amount ); }
        };

        constexpr EnumArray<TerrainBrushMode, TerrainBrushModeRow> kArrTerrainBrushModeRow = EnumArray<TerrainBrushMode, TerrainBrushModeRow>::makeKeyed( {
            {     TerrainBrushMode::Raise,   { TerrainBrushTarget::Height, &TerrainBrushModeOps::raise }},
            {     TerrainBrushMode::Lower,   { TerrainBrushTarget::Height, &TerrainBrushModeOps::lower }},
            {   TerrainBrushMode::Flatten, { TerrainBrushTarget::Height, &TerrainBrushModeOps::flatten }},
            {TerrainBrushMode::PaintLayer,                  { TerrainBrushTarget::LayerWeight, nullptr }},
            {    TerrainBrushMode::Smooth,  { TerrainBrushTarget::Height, &TerrainBrushModeOps::smooth }},
            {   TerrainBrushMode::CutHole,                         { TerrainBrushTarget::Hole, nullptr }},
            {  TerrainBrushMode::FillHole,                         { TerrainBrushTarget::Hole, nullptr }},
            {TerrainBrushMode::EraseLayer,                  { TerrainBrushTarget::LayerWeight, nullptr }},
        } );

        /**
         * @brief 중심에서 @p distance 떨어진 곳의 가중치입니다.
         * @details 안쪽 반경 = 반경 × (1 − 감쇠) 안은 1, 반경 밖은 0, 그 사이는 smoothstep 으로 줄어든다.
         */
        float32 computeFalloffWeight( float32 distance, const TerrainBrushParams& params )
        {
            if ( params._radius <= 0.0f || distance >= params._radius )
                return 0.0f;
            const float32 inner = params.getInnerRadius();
            if ( distance <= inner )
                return 1.0f;
            return 1.0f - MathUtil::smoothstep( inner, params._radius, distance );
        }
    } // namespace

    TerrainBrushTarget TerrainBrush::getTarget( TerrainBrushMode mode )
    {
        return mode < TerrainBrushMode::Count ? kArrTerrainBrushModeRow[mode]._target : TerrainBrushTarget::Height;
    }

    TerrainBrushGrid TerrainBrush::makeHoleGrid( const TerrainBrushGrid& sampleGrid )
    {
        TerrainBrushGrid cellGrid{};
        cellGrid._origin     = float2{ sampleGrid._origin._x + sampleGrid._cellSize._x * 0.5f, sampleGrid._origin._y + sampleGrid._cellSize._y * 0.5f };
        cellGrid._cellSize   = sampleGrid._cellSize;
        cellGrid._resolution = sampleGrid._resolution >= 2 ? sampleGrid._resolution - 1 : 0u;
        return cellGrid;
    }

    bool TerrainBrush::applyHole( vector<uint8>& inoutListHole, uint32 cellResolution, const vector<TerrainBrushSample>& listSample, const TerrainBrushParams& params )
    {
        const bool bHoleMode = getTarget( params._mode ) == TerrainBrushTarget::Hole && params._mode != TerrainBrushMode::Count;
        if ( bHoleMode == false || inoutListHole.size() != static_cast<size_t>( cellResolution ) * cellResolution )
            return false;
        const uint8 holeFlag = params._mode == TerrainBrushMode::CutHole ? 1u : 0u;
        bool        bChanged = false;
        for ( const TerrainBrushSample& sample : listSample )
        {
            const bool bSkipped = sample._sampleX >= cellResolution || sample._sampleZ >= cellResolution || sample._weight < 0.5f;
            if ( bSkipped )
                continue;
            uint8& cell = inoutListHole[static_cast<size_t>( sample._sampleZ ) * cellResolution + sample._sampleX];
            bChanged    = bChanged || cell != holeFlag;
            cell        = holeFlag;
        }
        return bChanged;
    }

    void TerrainBrush::collectSamples( const float2& center, const TerrainBrushGrid& grid, const TerrainBrushParams& params,
                                       vector<TerrainBrushSample>& outListSample )
    {
        outListSample.clear();
        const bool bInvalidBrushInputs = grid._resolution < 2 || grid._cellSize._x <= 0.0f || grid._cellSize._y <= 0.0f || params._radius <= 0.0f;
        if ( bInvalidBrushInputs )
            return;
        const float32 maxIndex = static_cast<float32>( grid._resolution - 1 );
        const float32 minX     = MathUtil::clamp( MathUtil::floor( ( center._x - params._radius - grid._origin._x ) / grid._cellSize._x ), 0.0f, maxIndex );
        const float32 maxX     = MathUtil::clamp( MathUtil::ceil( ( center._x + params._radius - grid._origin._x ) / grid._cellSize._x ), 0.0f, maxIndex );
        const float32 minZ     = MathUtil::clamp( MathUtil::floor( ( center._y - params._radius - grid._origin._y ) / grid._cellSize._y ), 0.0f, maxIndex );
        const float32 maxZ     = MathUtil::clamp( MathUtil::ceil( ( center._y + params._radius - grid._origin._y ) / grid._cellSize._y ), 0.0f, maxIndex );
        for ( uint32 sampleZ = static_cast<uint32>( minZ ); sampleZ <= static_cast<uint32>( maxZ ); ++sampleZ )
        {
            for ( uint32 sampleX = static_cast<uint32>( minX ); sampleX <= static_cast<uint32>( maxX ); ++sampleX )
            {
                const float32 dx     = grid._origin._x + static_cast<float32>( sampleX ) * grid._cellSize._x - center._x;
                const float32 dz     = grid._origin._y + static_cast<float32>( sampleZ ) * grid._cellSize._y - center._y;
                const float32 weight = computeFalloffWeight( MathUtil::sqrt( dx * dx + dz * dz ), params );
                if ( weight > 0.0f )
                    outListSample.push_back( TerrainBrushSample{ sampleX, sampleZ, weight } );
            }
        }
    }

    bool TerrainBrush::applyHeight( vector<float32>& inoutListHeight, uint32 resolution, const vector<TerrainBrushSample>& listSample,
                                    const TerrainBrushParams& params, float32 flattenHeight, float32 deltaTime )
    {
        const bool bNotHeightMode = getTarget( params._mode ) != TerrainBrushTarget::Height || params._mode == TerrainBrushMode::Count;
        if ( bNotHeightMode || inoutListHeight.size() != static_cast<size_t>( resolution ) * resolution )
            return false;
        // 스무드의 목표(이웃 평균)는 쓰기 전에 모두 구한다. 다른 모드는 비워 둔다.
        vector<float32> listSmoothTarget;
        if ( params._mode == TerrainBrushMode::Smooth )
        {
            listSmoothTarget.reserve( listSample.size() );
            for ( const TerrainBrushSample& sample : listSample )
            {
                float32 sum{ 0.0f };
                uint32  count{ 0 };
                for ( int32 offsetZ = -1; offsetZ <= 1; ++offsetZ )
                {
                    for ( int32 offsetX = -1; offsetX <= 1; ++offsetX )
                    {
                        const int64 x        = static_cast<int64>( sample._sampleX ) + offsetX;
                        const int64 z        = static_cast<int64>( sample._sampleZ ) + offsetZ;
                        const bool  bOutside = x < 0 || z < 0 || x >= resolution || z >= resolution;
                        if ( bOutside )
                            continue;
                        sum += inoutListHeight[static_cast<size_t>( z ) * resolution + static_cast<size_t>( x )];
                        ++count;
                    }
                }
                listSmoothTarget.push_back( sum / static_cast<float32>( MathUtil::max( count, 1u ) ) ); // 격자 밖 샘플은 고르지 않으므로 자신은 늘 센다
            }
        }
        bool bChanged = false;
        for ( size_t sampleIndex = 0; sampleIndex < listSample.size(); ++sampleIndex )
        {
            const TerrainBrushSample& sample = listSample[sampleIndex];
            if ( sample._sampleX >= resolution || sample._sampleZ >= resolution )
                continue;
            float32&      height          = inoutListHeight[static_cast<size_t>( sample._sampleZ ) * resolution + sample._sampleX];
            const float32 amount          = params._strength * sample._weight * deltaTime;
            const float32 before          = height;
            const float32 neighborAverage = listSmoothTarget.empty() ? 0.0f : listSmoothTarget[sampleIndex];
            height                        = kArrTerrainBrushModeRow[params._mode]._pStepHeight( height, amount, flattenHeight, neighborAverage );
            bChanged                      = bChanged || height != before;
        }
        return bChanged;
    }

    bool TerrainBrush::applyLayerWeight( vector<SurfaceLayerWeights>& inoutListWeight, uint32 resolution, const vector<TerrainBrushSample>& listSample,
                                         const TerrainBrushParams& params, float32 deltaTime )
    {
        const bool bErase            = params._mode == TerrainBrushMode::EraseLayer;
        const bool bCannotPaintLayer = getTarget( params._mode ) != TerrainBrushTarget::LayerWeight || params._layerIndex >= SurfaceLayerWeights::kLayerCount ||
                                       inoutListWeight.size() != static_cast<size_t>( resolution ) * resolution;
        if ( bCannotPaintLayer )
            return false;
        bool bChanged = false;
        for ( const TerrainBrushSample& sample : listSample )
        {
            if ( sample._sampleX >= resolution || sample._sampleZ >= resolution )
                continue;
            SurfaceLayerWeights& weight = inoutListWeight[static_cast<size_t>( sample._sampleZ ) * resolution + sample._sampleX];
            const float32        amount = MathUtil::saturate( params._strength * sample._weight * deltaTime );
            const float32        target = weight.get( params._layerIndex );
            if ( amount <= 0.0f || ( bErase ? target <= 0.0f : target >= 1.0f ) )
                continue;
            // 목표 레이어를 1(칠하기) · 0(지우기) 쪽으로 amount 만큼 당기고, 나머지 레이어는 같은 비율로 맞춰 합 1 을 지킨다.
            const float32 goal      = bErase ? 0.0f : 1.0f;
            const float32 newWeight = target + ( goal - target ) * amount;
            const float32 others    = 1.0f - target;
            if ( others <= 0.0f ) // 지우는 레이어가 전부다 — 바탕이 받는다
            {
                if ( params._layerIndex == 0 )
                    continue;
                weight.set( params._layerIndex, newWeight );
                weight.set( 0, 1.0f - newWeight );
                bChanged = true;
                continue;
            }
            const float32 scale = ( 1.0f - newWeight ) / others;
            for ( uint32 layer = 0; layer < SurfaceLayerWeights::kLayerCount; ++layer )
            {
                weight.set( layer, layer == params._layerIndex ? newWeight : weight.get( layer ) * scale );
            }
            bChanged = true;
        }
        return bChanged;
    }
} // namespace sw::editor
