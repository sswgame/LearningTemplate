/**
 * @file FrameDisplayEncode.h
 * @brief HDR 화면 출력입니다 — 장면 출력 RT(R16G16B16A16F)와 SDR UI RT(RGBA8)를 따로 그리고, 프레임 끝에 UI 를 합성해 HDR10 · scRGB 백버퍼로 인코딩합니다.
 * @details 주 스왑체인이 HDR 색 공간이면(`IRHIDevice::getBackBufferColorSpace`) Present(장면 · 후처리 체인 · FSR RCAS)는 장면 출력 RT 에, 화면에 쓰는 나머지(Canvas · 캡처 → 화면 ·
 *          개발 겹치기 · 렌더 스레드 UI)는 UI RT 에 쓴다 — 그들은 모두 `getScreenTarget` 한 자리를 보므로 패스마다 HDR 변형이 없다.
 *          끝의 `recordToSwapchain` 이 UI 합성(`DisplayCompositeUI`)과 인코딩(`DisplayEncodeHDR10` · `DisplayEncodeScRGB`)을 기록한다. SDR 은 두 RT · 두 패스 모두 없다(비용 0,
 *          그래프 · 골든 그대로). 언리얼 HDR 출력(장면과 UI 를 따로 그려 `r.HDR.UI.CompositeMode` 로 합성) · Godot 4.5 HDR 출력과 같은 자리다.
 *          파이프라인 XML 밖의 그래프 밖 출력이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureSlot.h"
#include "Engine/Rendering/Graphics/View/DisplayOutputDesc.h"

namespace sw
{
    class FramePSOManager;
    class IRHICommandList;
    class IRHIDevice;

    /**
     * @class FrameDisplayEncode
     * @brief HDR 화면 출력의 두 RT 수명과 끝의 UI 합성 · 인코딩 기록입니다. 파일 머리말 참고.
     */
    class SW_API FrameDisplayEncode
    {
    public:
        FrameDisplayEncode( IRHIDevice* const& pDevice, const FramePSOManager& psoManager );
        FrameDisplayEncode( const FrameDisplayEncode& )            = delete;
        FrameDisplayEncode& operator=( const FrameDisplayEncode& ) = delete;

        /**
         * @brief 셋업(프레임마다)에서 두 RT 를 맞춥니다. 주 스왑체인이 SDR 이거나 화면이 없으면(@p width · @p height 가 0) 놓습니다.
         * @param output 이번 프레임의 출력 장치 값(패킷이 실은 — 능력에 맞춘 값)입니다. 종이 흰색 · 최대 휘도를 쓴다. HDR 인지는 장치의 색 공간이 정한다.
         * @details 만들지 못하면 멈춘다. RT 없이 HDR 백버퍼에 SDR 신호를 그대로 쓰면 그림이 깨진다. 새로 만든 프레임부터 써서 스왑체인에 SDR PSO(에디터 UI)로 그리는 프레임이 없게 한다.
         *          새로 만든 RT 는 내용이 정해지지 않아 `recordPendingClear` 가 그 프레임의 첫 쓰기 앞에 비운다.
         */
        void prepare( uint32 width, uint32 height, const DisplayOutputDesc& output );
        /**
         * @brief `prepare` 가 새로 만든 두 RT 를 비웁니다(장면은 불투명한 검정, UI 는 투명). 프레임의 첫 명령 목록 맨 앞(화면 쓰기보다 먼저)에서 부릅니다. 새로 만든 것이 없으면 아무것도 하지 않습니다.
         * @details UI RT 는 화면 쓰기(Canvas · 렌더 스레드 UI)가 Load 로 열고, 장면 RT 는 Present 가 없는 프레임에도 합성이 읽는다. 비우지 않으면 막 만든 메모리를 화면에 낸다.
         */
        void recordPendingClear( IRHICommandList& cmd );
        /** @brief 두 RT 를 놓습니다. 디바이스가 없으면 핸들만 잊습니다. */
        void release();

        /**
         * @brief HDR 출력 중(두 RT 가 있고 백버퍼가 지금 HDR 색 공간)이면 true 입니다. 거짓이면 화면 쓰기는 지금처럼 스왑체인으로 간다.
         * @details 색 공간은 셋업에서 적어 두지 않고 매번 장치에 묻는다. 그리지 않은 프레임은 `prepare` 를 건너뛰므로, 그사이 출력이 SDR 로 바뀌면
         *          지난 HDR 프레임의 RT 가 남는다. 그 RT 로 인코딩 PSO(R10G10B10A2)를 SDR 백버퍼에 그리면 렌더 타깃 포맷이 어긋난다.
         */
        bool isActive() const;
        /** @brief Present 가 쓸 장면 출력 RT 입니다(R16G16B16A16F, [0,1] 출력 신호). HDR 출력이 아니면 0 입니다. */
        RHITextureHandle getSceneTarget() const { return isActive() ? _sceneTarget._texture : RHITextureHandle{ 0 }; }
        /** @brief 화면에 쓰는 나머지(Canvas · 캡처 → 화면 · 개발 겹치기 · 렌더 스레드 UI)가 쓸 SDR UI RT 입니다(RGBA8, 미리 곱한 알파). HDR 출력이 아니면 0 입니다. */
        RHITextureHandle getUITarget() const { return isActive() ? _uiTarget._texture : RHITextureHandle{ 0 }; }
        /**
         * @brief 화면에 쓰는 나머지의 대상입니다 — HDR 출력이면 SDR UI RT, 아니면 스왑체인(`kRHIBackBufferTexture`, 미리 돌린 화면도 같다)입니다.
         * @details 회전(Android)과 HDR 출력(데스크톱)은 함께 오지 않는다. HDR 은 SDR 만 내는 Android 에 없다(RHICapabilities::_displayOutputSupport).
         */
        RHITextureHandle getScreenTarget() const { return isActive() ? _uiTarget._texture : kRHIBackBufferTexture; }
        /**
         * @brief 장면 출력 RT 에 그리는 뷰의 톤 곡선 어깨입니다(PassCB `g_DisplayOutput.x`, display_encode.hlsli). HDR 출력이 아니면 1(SDR 곡선 그대로)입니다.
         * @details `최대 휘도 / 종이 흰색`(선형 비). 출력 신호 1 이 최대 휘도가 되고, 어두운 쪽은 SDR 과 같은 휘도가 된다.
         */
        float32 getToneShoulder() const;
        /** @brief 두 RT 의 크기(화면 크기)입니다. HDR 출력이 아니면 0 이다. */
        uint32 getWidth() const { return _sceneTarget._desc._width; }
        uint32 getHeight() const { return _sceneTarget._desc._height; }
        /** @brief 장면 출력 RT 의 포맷입니다(렌더 타깃 목록이 적는다). */
        static RHIFormat getSceneFormat();

        /**
         * @brief 프레임 끝(마지막 화면 쓰기 뒤 · 표시 앞)에 UI 를 장면 출력 RT 위에 합성하고 백버퍼로 인코딩한 뒤, UI RT 를 비웁니다(다음 프레임의 쓰기가 Load 로 연다). RT 가 없으면 아무것도 하지 않습니다.
         * @details 끝나면 두 RT 를 렌더 타깃 상태로 둔다 — 다음 프레임의 첫 쓰기(Present · Canvas)가 그 상태를 믿는다.
         */
        void recordToSwapchain( IRHICommandList& cmd );

    private:
        /** @brief RT 하나를 갖춥니다. 실패하면 멈추므로 Kept 이거나 Created 다(prepare 머리말). */
        [[nodiscard]] RHITextureEnsureResult ensureTarget( RHITextureSlot& target, RHIFormat format, uint32 width, uint32 height, const utf8* pDebugName ) const;
        /** @brief 원본 @p srv 를 읽는 풀스크린 한 장을 @p pso 로 그립니다(열린 렌더 패스 안). @p quarterTurns 는 미리 돌린 백버퍼에 쓸 때의 회전 수다(fullscreen.hlsli). */
        void drawFullscreen( IRHICommandList& cmd, RHIPipelineStateHandle pso, RHITextureSRVIndex srv, float32 scale, uint32 quarterTurns ) const;
        /** @brief RT 하나를 검정(알파 @p alpha)으로 비웁니다(렌더 타깃 상태로 옮긴 뒤). */
        void clearTarget( IRHICommandList& cmd, const RHITextureSlot& target, float32 alpha ) const;

    private:
        IRHIDevice* const&     _pDevice; ///< 렌더러의 `_pDevice` 변수를 참조합니다
        const FramePSOManager& _psoManager;
        RHITextureSlot         _sceneTarget;
        RHITextureSlot         _uiTarget;
        DisplayOutputDesc      _output;            ///< 이번 프레임의 종이 흰색 · 최대 휘도
        uint8                  _bClearPending : 1; ///< `prepare` 가 RT 를 새로 만들어 `recordPendingClear` 가 비울 차례다
    };
} // namespace sw
