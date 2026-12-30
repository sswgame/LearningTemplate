/**
 * @file LightCookieAtlas.h
 * @brief 2D · 3D 빛의 쿠키(빛 텍스처)를 텍스처 하나(아틀라스)의 칸에 모읍니다. 빛 받는 스프라이트와 3D 조명 식은 패스 역할 텍스처 `LightCookieAtlas` 하나만 읽습니다.
 * @details 빛마다 텍스처를 바인딩하지 않는 이유: 에뮬 백엔드(DX11 · GL)는 패스 텍스처가 역할마다 한 칸(shaderslot::emulated)뿐이고 머티리얼 칸은 드로우의 머티리얼 것이다.
 *          아틀라스 하나면 네 백엔드가 같은 경로(역할 텍스처 + 칸 번호)로 읽는다(유니티 HDRP 의 쿠키 아틀라스와 같은 자리). 칸은 `shaderslot::kLightCookieCellCount` 개이고,
 *          칸 번호는 2D 빛이면 빛 원소, 3D 빛(스폿 · 점광)이면 확장 원소의 `_extra.w` 에 적는다(lighting.hlsli LightCookie::sampleAtlasCell).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Graphics/Core/RHIFormat.h"
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPULight.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"

namespace sw
{
    struct GPULightCookie;

    class FramePSOManager;
    class IRHIDevice;
    struct RHIPipelineStateDesc;
    class Texture2D;

    /**
     * @class LightCookieAtlas
     * @brief 쿠키 텍스처 경로마다 아틀라스 칸 하나를 주고, 텍스처를 텍스처 캐시에 비동기로 요청해 핸들로 쥐어 둡니다(렌더 스레드).
     * @details 이번 프레임에 안 쓰인 쿠키는 칸과 핸들을 돌려준다. 새로 칸을 받거나 텍스처가 다시 읽힌(핫 리로드 · 디바이스 교체) 칸은 그릴 목록에 오른다 —
     *          `FrameGraphExecutor::drawLightCookieAtlas` 가 그 칸에 텍스처를 옮겨 그린다. 렌더 스레드는 디스크를 기다리지 않는다 — 읽는 동안 그 빛은 쿠키 없이 그리고,
     *          준비된 프레임부터 칸 번호를 적는다(언리얼 · 유니티도 스트리밍이 끝날 때까지 쿠키 · 텍스처 없이 그린다). 칸이 모자라거나 텍스처를 못 읽으면 오류를 한 번 남기고
     *          그 빛은 쿠키 없이 그린다(칸 번호를 적지 않는다 — 다른 칸의 쿠키가 비치지 않는다).
     */
    class SW_API LightCookieAtlas
    {
    public:
        /** @brief 칸에 옮겨 그리는 PSO 의 서술입니다 — 전체 화면 블릿 셰이더를 아틀라스 포맷으로(PSO 는 `FramePSOManager` 가 서술로 찾거나 만든다). */
        [[nodiscard]] static RHIPipelineStateDesc makeCellPSODesc();

        /** @brief 그릴 칸 하나입니다. */
        struct CellDraw
        {
            uint32           _cell{ 0 };
            const Texture2D* _pTexture{ nullptr };
        };

        LightCookieAtlas();
        ~LightCookieAtlas();
        LightCookieAtlas( const LightCookieAtlas& )            = delete;
        LightCookieAtlas& operator=( const LightCookieAtlas& ) = delete;

        /** @brief 쿠키가 있는 프레임(@p bHasCookies)의 칸 PSO 를 청해 둡니다(`assignCells` 앞). 만드는 중이면 `assignCells` 가 새 칸을 다음 프레임으로 미룬다. */
        void ensurePSO( FramePSOManager& psoManager, bool bHasCookies );
        /** @brief 이번 프레임의 칸 PSO 입니다. 만드는 중이거나 못 만들었으면 0 이고, 그때는 그릴 칸도 없습니다. */
        RHIPipelineStateHandle getCellPSO() const { return _cellPSO; }
        /**
         * @brief 이번 프레임의 쿠키에 칸을 나누고 @p inoutListLight 의 그 원소에 칸 번호(`_extra.w`)를 적습니다. 아틀라스 렌더 타깃이 없으면 만듭니다.
         * @details 칸 PSO 가 없으면(`ensurePSO`) 아직 그리지 않은 칸은 번호를 적지 않는다 — 빛이 빈 칸을 읽지 않고, 그 칸은 PSO 가 선 프레임에 그릴 목록에 오른다.
         * @param listCookie `GPULightBuffer::collectSceneLights` 가 모은 쿠키 목록(원소 번호 · 경로)
         */
        void assignCells( IRHIDevice* pDevice, const vector<GPULightCookie>& listCookie, vector<GPULight>& inoutListLight );
        /** @brief 이번 프레임에 그릴 칸들입니다(새 칸 · 다시 읽힌 텍스처). `clearPendingDraws` 까지 남습니다. */
        const vector<CellDraw>& getPendingDraws() const { return _listPendingDraw; }
        void                    clearPendingDraws() { _listPendingDraw.clear(); }
        /** @brief 아틀라스 렌더 타깃입니다. 쿠키가 하나도 없거나 만들지 못했으면 nullptr 입니다. */
        const Texture2D* findAtlas() const;
        /** @brief 이번 프레임에 칸을 받은 쿠키가 있는지입니다 — 없으면 역할 텍스처를 걸지 않는다. */
        bool hasCookies() const { return _bHasCookies == SW_TRUE; }
        /** @brief 칸 @p cell 의 아틀라스 텍셀 사각형(x, y, 한 변)입니다. */
        static void computeCellRect( uint32 cell, uint32& outX, uint32& outY, uint32& outSize );
        /** @brief 빌린 텍스처를 모두 돌려주고 아틀라스를 놓습니다(디바이스 해제 · 종료). */
        void release( IRHIDevice* pDevice );

    private:
        struct Entry
        {
            hashed_string    _path{};
            TextureHandle    _load{};           ///< 쿠키 텍스처 로드(참조를 쥔다) — 준비되기 전에는 그 빛이 쿠키 없이 그린다
            RHITextureHandle _drawnHandle{ 0 }; ///< 칸에 그린 때의 텍스처 핸들 — 다시 읽기 · 디바이스 교체로 바뀌면 다시 그린다
            uint32           _cell{ 0 };
            uint8            _bUsed{ SW_FALSE };
            uint8            _bFailureReported{ SW_FALSE }; ///< 못 읽은 쿠키의 오류를 한 번만 남긴다(실패한 핸들을 쥐어 프레임마다 다시 읽지 않는다)
            uint8            _bRedrawNextFrame{ SW_FALSE }; ///< 다시 묶은 SRV 번호는 다음 프레임부터 새 텍스처를 보인다(D3D12 · Vulkan 링 사본) — 처음 그린 다음 프레임에 한 번 더 그린다

            /** @brief 준비된 쿠키 텍스처입니다. 읽는 중이거나 못 읽었으면 nullptr 입니다. */
            const Texture2D* findReadyTexture() const { return _load.isReady() ? _load.getOperation()->getTexture() : nullptr; }
        };

        /** @brief 비어 있는 칸 번호입니다. 없으면 `kLightCookieCellCount` 입니다. */
        uint32 findFreeCell() const;

    private:
        vector<Entry>             _listEntry;
        vector<CellDraw>          _listPendingDraw;
        unique_ptr<Texture2D>     _atlas;
        RHIPipelineStateHandle    _cellPSO{ 0 };          ///< 이번 프레임의 칸 PSO(`ensurePSO`)
        RHITextureHandle          _drawnAtlasHandle{ 0 }; ///< 칸을 그린 때의 아틀라스 핸들 — 디바이스 교체로 바뀌면(내용이 비었다) 모든 칸을 다시 그린다
        uint8                     _bHasCookies{ SW_FALSE };
        uint8                     _bOverflowReported{ SW_FALSE };
        RHIRejectedRequestCache<> _atlasCreate; ///< 이 장치에서 아틀라스를 못 만들었으면 `release` 까지 다시 만들지 않는다
    };
} // namespace sw
