/**
 * @file TerrainBrush.h
 * @brief 지형 칠하기 도구의 브러시 계산입니다(언리얼 Landscape Mode 의 Sculpt/Paint · 유니티 Terrain Tools 대응). ImGui 와 씬을 모르는 순수 로직입니다.
 * @details 브러시 중심(월드 x, z)과 지형 격자(원점 · 셀 크기 · 해상도)에서 바뀔 샘플과 가중치를 고르고, 높이 배열 또는 레이어 가중치 배열에 적용한다.
 *          높이와 가중치는 샘플 단위 배열(N × N, 행 우선이며 z 가 바깥)로 받는다 — `TerrainHeightfield::getHeightSamples` 와 같은 배치다.
 *          적용 결과는 `TerrainComponent::writeHeights` · `writeLayerWeights` 로 지형에 넣는다(틱 밖, 프레임에 한 번). 뷰포트 드래그 · 되돌리기 · 저장은 `TerrainBrushTool` 이 잇는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Base/Commands/EditorKeyBinding.h"

#include "Engine/World/Environment/Placement/SurfaceLayerWeights.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw::editor
{
    /** @brief 브러시가 하는 일입니다. 값은 지형 모드에서 그 하위 도구를 고르는 기본 키다. 콤보 · 고르는 명령 · 단축키 창이 이 줄을 읽고, 콘솔 `terrain.brush` 는 열거자 이름을 쓴다. */
    ENUM( Data = "EditorKeyBinding" )
    enum class TerrainBrushMode : uint8
    {
        Raise      ENUMERATOR( DisplayName = "Raise", Tooltip = "Raises the terrain under the brush", Data = { Key::Digit1, ModifierKey::Alt } ),                                           ///< 높이를 올린다
        Lower      ENUMERATOR( DisplayName = "Lower", Tooltip = "Lowers the terrain under the brush", Data = { Key::Digit2, ModifierKey::Alt } ),                                           ///< 높이를 내린다
        Flatten    ENUMERATOR( DisplayName = "Flatten", Tooltip = "Pulls the terrain to the height where the drag started", Data = { Key::Digit3, ModifierKey::Alt } ),                     ///< 목표 높이로 당긴다
        PaintLayer ENUMERATOR( DisplayName = "Paint Layer", Tooltip = "Paints the picked surface layer and plants the foliage that follows it", Data = { Key::Digit4, ModifierKey::Alt } ), ///< 레이어 하나의 가중치를 올리고 합을 1 로 맞춘다
        Smooth     ENUMERATOR( DisplayName = "Smooth", Tooltip = "Evens out bumps under the brush", Data = { Key::Digit5, ModifierKey::Alt } ),                                             ///< 높이를 이웃 3 × 3 평균으로 당긴다(언리얼 Smooth)
        CutHole    ENUMERATOR( DisplayName = "Cut Hole", Tooltip = "Cuts a hole in the terrain, for caves and tunnels", Data = { Key::Digit6, ModifierKey::Alt } ),                         ///< 셀에 구멍을 낸다(언리얼 Visibility 의 칠하기)
        FillHole   ENUMERATOR( DisplayName = "Fill Hole", Tooltip = "Closes the holes under the brush", Data = { Key::Digit7, ModifierKey::Alt } ),                                         ///< 셀의 구멍을 메운다
        EraseLayer ENUMERATOR( DisplayName = "Erase Layer", Tooltip = "Removes the picked surface layer and the foliage that follows it", Data = { Key::Digit8, ModifierKey::Alt } ),       ///< 레이어 하나의 가중치를 내리고 합을 1 로 맞춘다(폴리지 밀도 지우기)
        Count,
    };

    /** @brief 모드가 고치는 배열입니다. 드래그 사본 · 되돌리기 자료 · 쓰기 API 가 이 값 하나로 갈린다. */
    ENUM()
    enum class TerrainBrushTarget : uint8
    {
        Height,      ///< 샘플 높이(N × N) — `TerrainComponent::writeHeights`
        LayerWeight, ///< 스플랫 텍셀 가중치 — `writeLayerWeights`
        Hole,        ///< 셀 구멍 마스크((N − 1)²) — `writeHoles`
        Count,
    };

    /** @brief 브러시 설정입니다. */
    struct TerrainBrushParams
    {
        TerrainBrushMode _mode{ TerrainBrushMode::Raise };
        float32          _radius{ 4.0f };   ///< 월드 반경(m)
        float32          _strength{ 1.0f }; ///< 초당 변화량(높이는 m/s, 가중치는 1/s)
        float32          _falloff{ 0.5f };  ///< 0 = 가장자리까지 가득, 1 = 중심에서부터 줄어든다
        uint32           _layerIndex{ 0 };  ///< `PaintLayer` 가 올리고 `EraseLayer` 가 내리는 레이어(0..7)

        /** @brief 가중치가 1 로 가득한 안쪽 반경입니다. 감쇠 계산과 뷰포트의 안쪽 원이 함께 쓴다. */
        [[nodiscard]] float32 getInnerRadius() const;
    };

    /** @brief 브러시가 닿는 샘플 하나입니다. */
    struct TerrainBrushSample
    {
        uint32  _sampleX{ 0 };
        uint32  _sampleZ{ 0 };
        float32 _weight{ 0.0f }; ///< (0, 1]
    };

    /**
     * @struct TerrainBrush
     * @brief 브러시 감쇠, 닿는 샘플 고르기, 높이 · 가중치 적용입니다.
     */
    struct TerrainBrush
    {
        /** @brief 지형 격자의 배치입니다. 샘플 (0, 0) 이 `_origin` 이다. */
        struct Grid
        {
            float2 _origin{};   ///< 샘플 (0, 0) 의 월드 (x, z)
            float2 _cellSize{}; ///< 셀 한 변(x, z)
            uint32 _resolution{ 0 };
        };

        /** @brief @p mode 가 고치는 배열입니다. */
        static TerrainBrushTarget getTarget( TerrainBrushMode mode );

        /** @brief 중심 (x, z) 의 브러시가 닿는 샘플을 @p outListSample 에 채웁니다(지우고 채운다). 격자 밖은 잘라 냅니다. */
        static void collectSamples( const float2& center, const Grid& grid, const TerrainBrushParams& params,
                                    vector<TerrainBrushSample>& outListSample );

        /**
         * @brief 높이 배열에 한 프레임을 적용합니다. 평탄화는 @p flattenHeight 로 당깁니다(한 프레임에 목표를 넘지 않습니다).
         * @details 스무드는 프레임 시작의 높이로 샘플마다 이웃 3 × 3 평균(격자 밖 이웃은 뺀다)을 먼저 모두 구한 뒤 당긴다 — 샘플 순서가 결과를 바꾸지 않는다.
         * @return 바뀐 샘플이 있으면 true 입니다.
         */
        [[nodiscard]] static bool applyHeight( vector<float32>& inoutListHeight, uint32 resolution, const vector<TerrainBrushSample>& listSample,
                                               const TerrainBrushParams& params, float32 flattenHeight, float32 deltaTime );

        /**
         * @brief 샘플별 레이어 가중치(합 1) 배열에 `PaintLayer` · `EraseLayer` 한 프레임을 적용합니다. 칠한 샘플은 합이 1 로 다시 맞춰집니다.
         * @details 지울 때 그 레이어가 전부였던 샘플은 덮을 레이어가 없으므로 바탕(레이어 0)이 받는다. 바탕 자신이 전부면 지우지 않는다.
         * @return 바뀐 샘플이 있으면 true 입니다.
         */
        [[nodiscard]] static bool applyLayerWeight( vector<SurfaceLayerWeights>& inoutListWeight, uint32 resolution, const vector<TerrainBrushSample>& listSample,
                                                    const TerrainBrushParams& params, float32 deltaTime );

        /**
         * @brief 셀 구멍 마스크(@p cellResolution², 행 우선)에 `CutHole` · `FillHole` 을 적용합니다. 샘플은 셀 중심 격자(`makeHoleGrid`)로 고른 것이다.
         * @details 구멍은 켜고 끄는 값이라 세기 · 경과 시간을 보지 않는다. 감쇠 가중치가 반 이상인 셀만 바꾼다 — 감쇠가 칠하는 가장자리를 정한다.
         * @return 바뀐 셀이 있으면 true 입니다.
         */
        [[nodiscard]] static bool applyHole( vector<uint8>& inoutListHole, uint32 cellResolution, const vector<TerrainBrushSample>& listSample,
                                             const TerrainBrushParams& params );

        /** @brief 샘플 격자 @p sampleGrid 의 셀 중심 격자입니다(원점이 반 셀 옮겨지고 해상도가 하나 적다). 구멍 브러시가 셀을 고를 때 씁니다. */
        static Grid makeHoleGrid( const Grid& sampleGrid );
    };
} // namespace sw::editor
