/**
 * @file FrameVirtualShadow.h
 * @brief 방향광 가상 그림자 맵의 GPU 자원(페이지 풀 · 레벨마다의 컬링 입력)과 이번 프레임의 상태입니다. 페이지 규칙은 `VirtualShadowClipmap` 이 정합니다.
 * @details 페이지는 프레임에 한 번, 컬링 뒤 · 뷰 그래프 앞에 프리패스 리스트로 그린다(`FrameGraphExecutor::drawVirtualShadowPages` — 그림자 PSO, 정적 메시만).
 *          이번 프레임 모든 뷰가 같은 풀(역할 `EngineTextureRole::VirtualShadowPool`) · 같은 표를 읽는다. 표는 라이트 버퍼의 그림자 타일 원소 뒤에 붙고 PassCB `g_VirtualShadowElement` 가 그 자리(+1)를 준다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/array.h"
#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/Core/RHIFormat.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureSlot.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderView.h"
#include "Engine/Rendering/Renderer/Lighting/VirtualShadowClipmap.h"

namespace sw
{
    class IRHIDevice;
    struct GPULight;
    enum class RHIBackend : uint32;

    /** @class FrameVirtualShadow @brief 가상 그림자 맵의 주인입니다(파일 머리말 참고). 렌더 스레드만 만집니다. */
    class FrameVirtualShadow
    {
    public:
        FrameVirtualShadow();
        FrameVirtualShadow( const FrameVirtualShadow& )            = delete;
        FrameVirtualShadow& operator=( const FrameVirtualShadow& ) = delete;

        /** @brief 백엔드 @p backend 의 조명 셰이더가 페이지 풀을 읽는지입니다(단계 텍스처 한도 — 셰이더의 `SW_SURFACE_READS_VIRTUAL_SHADOW` 와 같은 값이다). 웹만 아니다. */
        [[nodiscard]] SW_API static bool isSupported( RHIBackend backend );

        /**
         * @brief 이번 프레임의 페이지를 정합니다(기록 전). 켜져 있으면 @p inoutListElement 뒤에 표 원소를 붙입니다.
         * @param pDevice       없으면 아무것도 하지 않는다
         * @param bEnabled      설정 · 능력이 켰다(`gv_virtualShadowMap`, `isSupported`, GPU 컬링). 끄면 풀을 놓는다
         * @param pInput        이번 프레임 입력. nullptr 이면(그림자 빛 · PSO 가 없다) 캐시를 버리고 이 프레임은 쓰지 않는다
         * @param depthFormat   그림자 PSO 의 깊이 형식
         */
        void beginFrame( IRHIDevice* pDevice, bool bEnabled, const VirtualShadowInput* pInput, RHIFormat depthFormat, vector<GPULight>& inoutListElement );
        /** @brief 풀 · 상수 버퍼를 놓습니다. */
        void release( IRHIDevice* pDevice );

        /** @brief 셰이더가 페이지를 읽고 캐스케이드는 움직이는 메시만 그린다. */
        [[nodiscard]] bool isActive() const { return _elementIndex != 0; }
        /** @brief PassCB `g_VirtualShadowElement` — 표 원소의 시작(`_listTileElement` 안) + 1. 0 이면 끔이다. */
        [[nodiscard]] uint32                               getElementIndex() const { return _elementIndex; }
        [[nodiscard]] const RHITextureSlot&                getPool() const { return _pool; }
        [[nodiscard]] const vector<VirtualShadowPageDraw>& getPageDraws() const { return _clipmap.getPageDraws(); }
        /** @brief 레벨 @p level 에 이번 프레임 그릴 페이지가 있어 컬링 슬롯이 필요하다. */
        [[nodiscard]] bool              isLevelDrawn( uint32 level ) const { return ( _drawnLevelMask & ( 1u << level ) ) != 0u; }
        [[nodiscard]] const RenderView& getCullInput( uint32 level ) const { return _arrCullInput[level]; }
        [[nodiscard]] uint32            getCullSlot( uint32 level ) const { return _cullSlotBase + level; }
        void                            setCullSlotBase( uint32 cullSlotBase ) { _cullSlotBase = cullSlotBase; }
        [[nodiscard]] uint32            getResidentPageCount() const { return _clipmap.getResidentPageCount(); }
        /** @brief 이번 프레임에 그린 페이지에 빠진 배치가 있다. 다음 프레임에 다시 그린다. */
        void markIncomplete() { _clipmap.markIncomplete(); }
        /** @brief 이번 프레임의 페이지 그리기를 기록했습니다. 부르지 않은 프레임의 페이지는 다음 `beginFrame` 이 다시 그립니다. */
        void markDrawn() { _bDrawPending = SW_FALSE; }

    private:
        VirtualShadowClipmap                                 _clipmap;
        RHITextureSlot                                       _pool; ///< 페이지 풀(DSV · SRV)
        array<RenderView, VirtualShadowClipmap::kLevelCount> _arrCullInput;
        uint32                                               _cullSlotBase;
        uint32                                               _elementIndex;
        uint32                                               _drawnLevelMask;
        uint8                                                _bDrawPending; ///< 상주로 적은 페이지의 그리기가 아직 기록되지 않았다
    };
} // namespace sw
