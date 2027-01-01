/**
 * @file TerrainHeightLayerStack.h
 * @brief 지형의 비파괴 높이 레이어 스택(넣기 · 빼기 · 합치기)과 원본 높이 저장입니다. 레이어를 내는 쪽이 개발 전용(길 미리보기 · 에디터 저장)이라 DevTools 에 둔다.
 * @details 언리얼 Landscape Edit Layers 의 편집 · 합성 자리다. 지형에는 Engine 창구 `TerrainHeightOverlay` 로 붙고(첫 레이어가 들어올 때 넣고 마지막이 빠질 때 뺀다),
 *          지형은 원본 쓰기 · 다시 읽기마다 이 스택을 거쳐 그린다. 배포에는 이 모듈이 없어 지형에 덮개가 들어오지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/World/Environment/Terrain/TerrainComponent.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    struct HeightfieldAsset;

    /** @brief 높이 레이어가 아래 높이에 섞이는 방식입니다. */
    ENUM()
    enum class TerrainHeightBlend : uint8
    {
        Replace, ///< 마스크만큼 레이어 높이로 덮는다(길 깎기 · 평탄화)
        Add,     ///< 마스크만큼 레이어 높이를 더한다(둔덕 · 도랑)
    };

    /**
     * @brief 비파괴 높이 레이어 하나입니다. 원본 높이(에셋 + 브러시 편집) 위에 순서대로 덮이고, 합친 높이는 파생 값입니다.
     * @details 레이어 값은 낸 쪽(`SplineRoadComponent` 같은 정의 컴포넌트)이 자기 저장된 정의(스플라인 · 단면)에서 다시 짓는다.
     *          지형은 원본만 저장하므로 저장 · 다시 열기 · 정의 이동에서 원래 땅이 남는다.
     */
    struct SW_DEV_TOOLS_API TerrainHeightLayer
    {
        const void*        _pSource{ nullptr }; ///< 레이어를 낸 쪽입니다. 레이어는 저장하지 않는 일시 값이라 주소가 열쇠다
        int32              _order{ 0 };         ///< 작은 것부터 덮는다(같으면 넣은 순서)
        TerrainHeightBlend _blend{ TerrainHeightBlend::Replace };
        vector<float32>    _listHeight; ///< 샘플마다 레이어 높이(월드 m, 높이장과 같은 N × N 배치)
        vector<float32>    _listWeight; ///< 샘플마다 마스크(0..1, 같은 배치)
        TerrainSampleRect  _rect{};     ///< 마스크가 0 이 아닌 샘플을 덮는 사각형. 밖은 읽지 않는다
        float3             _origin{};   ///< 레이어를 지은 높이장의 원점. `setLayer` 가 적는다
        float2             _cellSize{}; ///< 레이어를 지은 높이장의 셀 크기. `setLayer` 가 적는다

        /** @brief @p inoutListHeight(같은 배치)의 @p rect 와 이 레이어 사각형이 겹치는 샘플에 이 레이어를 덮습니다. 크기가 맞지 않으면 아무것도 하지 않습니다. */
        void applyTo( vector<float32>& inoutListHeight, uint32 resolution, const TerrainSampleRect& rect ) const;
    };

    /**
     * @class TerrainHeightLayerStack
     * @brief 지형 하나의 높이 레이어들(덮는 순서)입니다. 지형이 덮개로 들고(`TerrainComponent::setHeightOverlay`), 정적 함수가 지형을 받아 고친다.
     */
    REFLECT( DevReflect )
    class SW_DEV_TOOLS_API TerrainHeightLayerStack final : public TerrainHeightOverlay
    {
    public:
        REFLECT_BODY( DevReflect );
        TerrainHeightLayerStack();

        const vector<float32>& compose( const vector<float32>& listBase, uint32 resolution, const TerrainSampleRect& rect ) override;

        /**
         * @brief @p terrain 에 높이 레이어를 넣거나(같은 `_pSource` 면 바꾼다) 다시 합칩니다. 옛 사각형과 새 사각형을 합친 자리만 다시 합치고 그 청크만 낡힌다.
         * @return 지형이 없거나 레이어 크기가 높이장과 맞지 않으면 오류를 남기고 false 이며 아무것도 바꾸지 않습니다. 틱 밖에서만 부른다.
         */
        [[nodiscard]] static bool setLayer( TerrainComponent& terrain, TerrainHeightLayer layer );
        /**
         * @brief @p terrain 에 @p pSource 의 레이어가 있고 지금 높이장의 배치(해상도 · 원점 · 셀 크기)에서 지은 것이면 true 입니다. 아니면 낸 쪽이 다시 지어 넣는다.
         * @details 높이장 세대로 견주지 않는다. 세대는 높이를 쓸 때마다 오르므로 한 지형의 길 둘이 서로의 쓰기를 보고 프레임마다 다시 깎는다.
         */
        [[nodiscard]] static bool hasFittingLayer( const TerrainComponent& terrain, const void* pSource );
        /**
         * @brief @p manager 의 지형 가운데 @p pKeep 이 아닌 모든 지형에서 @p pSource 의 높이 레이어를 뺍니다. 뺀 지형 수를 돌려줍니다. 틱 밖에서만 부른다.
         * @details 레이어를 낸 쪽이 넣은 지형 포인터를 들고 있지 않게 한다. 지형이 먼저 사라져도 레지스트리를 돌아 살아 있는 지형만 본다.
         */
        static uint32 removeLayerExcept( const GameObjectManager& manager, const void* pSource, const TerrainComponent* pKeep );
        /** @brief @p terrain 의 원본 높이로 높이장 에셋 값을 만듭니다(에디터 저장. 레이어가 덮은 높이는 싣지 않는다). */
        static void makeBaseHeightfieldAsset( const TerrainComponent& terrain, HeightfieldAsset& outData );

    private:
        /** @brief @p terrain 에서 @p pSource 의 레이어를 빼고 그 자리를 다시 합칩니다. 마지막 레이어면 덮개도 뺀다. 없으면 false 입니다. 틱 밖에서만 부른다. */
        FUNCTION( TestCallable )
        static bool removeLayer( TerrainComponent& terrain, const void* pSource );

    private:
        FUNCTION( TestCallable )
        static TerrainHeightLayerStack* findMutable( const TerrainComponent& terrain );

        PROPERTY( NoSave )
        vector<TerrainHeightLayer> _listLayer;
        vector<float32>            _listComposedHeight; ///< 합치기 스크래치
    };
} // namespace sw
