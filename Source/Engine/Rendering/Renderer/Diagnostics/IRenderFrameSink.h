/**
 * @file IRenderFrameSink.h
 * @brief 주 렌더러의 프레임(그래프 · 씬 드로우 · 그림자 뷰)을 기록하는 개발 구현의 인터페이스와, 그 구현이 프레임 앞에서 정하는 값(`RenderFrameDevSettings`)입니다.
 * @details 거는 대상은 `DevCallTable::_renderFrame` 이고 구현은 `Dev/Tools/Client/Render/RenderFrameSink.cpp` 다. 화면 밖 렌더러는 `onPassSelected` 만 부른다(`FrameRenderState::Dependencies::isMainRenderer`).
 *          장치 자원을 쥐는 검사(`IRenderFrameValidator`)와 합치지 않는다. 그쪽은 실행기마다 하나씩 만든다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Graphics/Diagnostics/GPUMessageChannel.h"
#include "Engine/Rendering/Renderer/Scene/GPUMeshBatchBinding.h"

namespace sw
{
    class GPUScene;
    class RenderGraph;
    struct GPUMeshBatch;
    struct GPUMeshBatchPSO;
    struct RenderFramePacket;
    struct RenderPassTypeInfo;

    /**
     * @struct RenderFrameDevSettings
     * @brief 개발 도구가 한 프레임 동안 렌더러에 시키는 것입니다. 기본값은 아무것도 시키지 않는 것이고, 배포는 늘 기본값입니다.
     * @details 프레임 앞에 한 번 받아 그 프레임의 패스가 모두 같은 값을 본다. 기록 워커가 드로우마다 묻는 자리는 `_bRecordDraws` 한 칸만 읽는다.
     */
    struct RenderFrameDevSettings
    {
        GPUMessageSelection _messageSelection{};       ///< 셰이더 출력(`SW_GPU_PRINT_TEXT`)을 적을 픽셀 · 스레드 · 정점 · 프리미티브
        hashed_string       _visualizedAttachment;     ///< Present 가 원래 원본 대신 보일 첨부. 비면 바꾸지 않는다
        hashed_string       _extractedAttachment;      ///< 렌더 타깃 창이 보는 첨부. 쓰기를 생략하거나 버리지 않는다(`FrameGraphExecutor::isAttachmentExtracted`). 비면 없다
        hashed_string       _capturedPass;             ///< 주 시점에서 이 뷰 패스가 끝난 직후의 컬러 출력을 사본으로 남긴다(`IRenderFrameValidator::recordPassCapture`). 비면 없다
        uint8               _bRecordDraws{ SW_FALSE }; ///< 씬 드로우와 그림자 뷰를 알릴지
    };

    /** @brief 멀티 드로우 한 번입니다. 가리키는 것은 부르는 동안만 살아 있습니다. */
    struct RenderDrawGroupParams
    {
        const GPUScene&          _scene; ///< 배치의 머티리얼을 찾는다
        const hashed_string&     _passName;
        const GPUMeshBatchPSO&   _pso;
        span<const GPUMeshBatch> _listBatch; ///< 묶인 배치. 비어 있지 않다
        DrawGroupBreak           _break{ DrawGroupBreak::None };
    };

    /**
     * @class IRenderFrameSink
     * @brief 패킷은 게임 스레드가, 프레임의 시작 · 끝과 패스 고르기는 렌더 스레드가, 드로우 묶음과 그림자 뷰는 병렬 기록 워커도 함께 부릅니다.
     */
    class IRenderFrameSink
    {
    public:
        virtual ~IRenderFrameSink() = default;

        /** @brief 게임 스레드가 활성 씬의 주 패킷을 다 지은 뒤입니다. 표시 플래그가 끈 기능의 값을 @p inoutPacket 에서 뺍니다. */
        virtual void onPacketBuilt( RenderFramePacket& inoutPacket ) const = 0;
        /** @brief 뷰 하나의 패스 고르기가 종류 @p type 의 효과가 꺼졌는지 정한 뒤입니다. @p inoutbEffectOff 를 true 로 바꾸면 그 뷰에서 꺼진 효과로 다룹니다. 뷰마다 · 패스마다 부릅니다. */
        virtual void onPassSelected( const RenderPassTypeInfo& type, bool& inoutbEffectOff ) const = 0;
        /** @brief 프레임의 맨 앞입니다. 첨부를 나눠 쓰는 계획도 보여 줄 첨부를 읽습니다. @p inoutSettings 는 기본값으로 온다. */
        virtual void onFrameBegin( RenderFrameDevSettings& inoutSettings ) const = 0;
        /** @brief 두 그래프의 실행 순서가 정해졌고 씬을 기록하기 전입니다. @p inoutSettings 는 `onFrameBegin` 이 정한 값이다. */
        virtual void onGraphsReady( const RenderGraph& viewGraph, const RenderGraph& frameGraph, RenderFrameDevSettings& inoutSettings ) const = 0;
        /** @brief 주 시점의 씬 드로우 묶음을 내기 직전입니다. @p inoutbIssueDraw 를 false 로 바꾸면 그 드로우를 내지 않습니다. `_bRecordDraws` 를 켠 프레임만 부릅니다. */
        virtual void onDrawGroup( const RenderDrawGroupParams& params, bool& inoutbIssueDraw ) const = 0;
        /** @brief 주 시점이 이 프레임에 그리는 그림자 뷰 수입니다. `_bRecordDraws` 를 켠 프레임만 부릅니다. */
        virtual void onShadowViews( uint32 viewCount ) const = 0;
        /** @brief 프레임을 제출한 뒤입니다. */
        virtual void onFrameEnd() const = 0;
    };
} // namespace sw
