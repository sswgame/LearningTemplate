/**
 * @file CullSlots.h
 * @brief 이번 프레임의 컬링 슬롯입니다 — 슬롯 번호, 슬롯마다 그리는 패스 · 보는 레이어, 주 시점 캐스케이드와 점광 · 스폿 타일의 컬링 입력.
 * @details 번호는 더한 차례(`CullSlots::add`)다. 번호를 줄 때 그 슬롯의 값을 함께 적으므로 슬롯 수를 따로 세지 않는다.
 *          차례는 `FrameRenderer::assignCullSlots` 가 정한다: 뷰마다 둘(시점 · 그림자) → 캐스케이드 → 점광 · 스폿 타일 → 비 가림 맵 → 가상 그림자 레벨.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderView.h"
#include "Engine/Rendering/Renderer/Scene/GPUScene.h"

namespace sw
{
    struct ShadowTileDraw;
    struct ViewShadowData;
    class IRHIDevice;

    /** @class CullSlots @brief 컬링 슬롯 번호를 나눠 주는 곳이자 그림자 타일 컬링 입력의 주인입니다(파일 머리말 참고). 렌더 스레드만 만지고 기록 중에는 읽기만 합니다. */
    class SW_API CullSlots
    {
    public:
        /** @brief 번호가 이어진 슬롯 구간입니다. */
        struct Range
        {
            uint32 _base{ 0 };
            uint32 _count{ 0 };

            /** @brief 구간의 @p index 번째 슬롯입니다. 자기 슬롯을 받지 못했으면(구간 밖) 뷰의 합친 그림자 칸 @p sharedSlot 입니다. */
            uint32 select( uint32 index, uint32 sharedSlot ) const { return index < _count ? _base + index : sharedSlot; }
        };

        CullSlots()                              = default;
        CullSlots( const CullSlots& )            = delete;
        CullSlots& operator=( const CullSlots& ) = delete;

        /** @brief 지난 프레임의 번호를 비웁니다. 컬링 입력(상수 버퍼)은 남는다. */
        void beginFrame();
        /** @brief 슬롯 하나를 더하고 그 번호를 돌려줍니다. */
        uint32 add( const GPUCullSlotVisibility& visibility );
        /**
         * @brief 주 시점 방향광 @p shadow 의 캐스케이드마다 슬롯을 더합니다. 캐스케이드마다 자기 절두체(그 타일의 그림자 행렬)로 거른다.
         * @details 상수 버퍼를 하나라도 만들지 못하면 오류를 남기고 하나도 더하지 않는다 — 그 프레임은 합친 칸이다(같은 그림, 컬링만 덜 좁다). 추가 뷰(CCTV · PiP)는 작은 장면이라 늘 합친 칸이다.
         */
        void addCascades( IRHIDevice& device, const ViewShadowData& shadow );
        /**
         * @brief 점광 · 스폿 그림자 타일(점광은 큐브 면)마다 슬롯을 더합니다(감사 RN-5 — 합친 칸은 방향광 볼륨까지 덮는다). @p listTile 의 앞 @p slotLimit 개만 받고 나머지는 합친 칸이다.
         * @details 잡아 둔 칸 수만큼 슬롯을 지킨다 — 슬롯 수가 바뀌면 GPU 장면을 통째로 다시 올리므로 빛이 나가도 줄이지 않는다. 타일이 없는 칸의 값은 기본값이다.
         *          상수 버퍼를 하나라도 만들지 못하면 오류를 남기고 그 프레임의 모든 타일이 합친 칸이다.
         */
        void addLocalShadows( IRHIDevice& device, const vector<ShadowTileDraw>& listTile, uint32 slotLimit );
        /** @brief 컬링 상수 버퍼를 놓고 구간을 비웁니다. 다음 프레임이 다시 만든다. */
        void release( IRHIDevice* pDevice );

        /** @brief 슬롯마다의 패스 · 레이어입니다(번호 차례). 길이가 슬롯 수다. */
        const vector<GPUCullSlotVisibility>& getVisibility() const { return _listVisibility; }
        /** @brief 주 시점 캐스케이드의 슬롯 구간입니다. 비었으면 합친 칸 하나로 모든 캐스케이드를 거른다. */
        const Range& getCascades() const { return _cascades; }
        /** @brief 자기 슬롯을 받은 점광 · 스폿 타일의 구간입니다. 번호는 `FrameShadowData::_listLocalTile` 의 차례(빛 우선순위)다. */
        const Range& getLocalShadows() const { return _localShadows; }
        /** @brief 캐스케이드 @p cascadeIndex(`getCascades` 안)의 컬링 입력입니다. */
        const RenderView& getCascadeInput( uint32 cascadeIndex ) const { return _arrCascadeInput[cascadeIndex]; }
        /** @brief 점광 · 스폿 타일 @p tileIndex(`getLocalShadows` 안)의 컬링 입력입니다. */
        const RenderView& getLocalShadowInput( uint32 tileIndex ) const { return _listLocalShadowInput[tileIndex]; }
        /** @brief 자기 슬롯을 받지 못한 점광 · 스폿 타일이 있으면 true 입니다 — 합친 칸이 방향광 말고 그 타일도 그린다. */
        bool hasSharedLocalTile() const { return _bSharedLocalTile == SW_TRUE; }

    private:
        vector<GPUCullSlotVisibility> _listVisibility{};
        RenderView                    _arrCascadeInput[shaderslot::kShadowCascadeMax]{};
        vector<RenderView>            _listLocalShadowInput{}; ///< 줄이지 않는다(`addLocalShadows`)
        Range                         _cascades{};
        Range                         _localShadows{};
        uint8                         _bSharedLocalTile{ SW_FALSE };
    };
} // namespace sw
