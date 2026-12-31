/**
 * @file PassCapture.h
 * @brief 주 시점의 뷰 패스 하나가 끝난 직후의 컬러 출력과 스텐실을 사본으로 떠 렌더 타깃 목록에 싣습니다 — 패스별 중간 텍스처와 G버퍼 나눠 보기 · 씬 뷰 픽셀 값이 함께 읽는다.
 * @details 프레임 끝의 첨부는 뒤 패스가 덧그렸거나 메모리를 나눠 쓰는 다른 첨부가 덮었다. 그래서 그 자리의 내용이 아니라 패스 직후의 사본을 본다(언리얼 VisualizeTexture 의 `이름@번호`, RenderDoc 의 패스별 출력).
 *          `RenderDebugChecks` 가 하나 든다. 패스는 창이 고른다(`RenderTargetRegistrySubsystem::setCapturedPass`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureSlot.h"

namespace sw
{
    class FramePSOManager;
    class IRHICommandList;
    class IRHIDevice;
    class RenderTargetRegistrySubsystem;
    class TransientAttachmentPool;
    struct RHIPipelineStateDesc;
    struct RenderGraphPassDesc;
    struct RenderTargetInfo;

    /** @class PassCapture @brief 고른 패스의 사본 텍스처입니다. 갖추기 · 놓기는 렌더 스레드, 뜨기는 그 패스의 기록 워커가 한다. */
    class SW_DEV_TOOLS_API PassCapture
    {
    public:
        /**
         * @brief @p pPass 의 컬러 출력마다 같은 크기 · 형식의 사본을 갖추고 목록에 싣습니다. 모양이 앞 프레임과 같으면 텍스처를 다시 만들지 않는다. nullptr 이면 놓는다.
         * @details 깊이는 뜨지 않는다(`blitTexture` 는 컬러만 받는다). 기하 패스 뒤로 덮이지 않아 목록의 첨부를 그대로 보면 된다.
         *          스텐실은 셰이더가 읽는 뷰가 어느 백엔드에도 없어, 패스가 깊이를 열면 비트마다 스텐실 테스트로 그려 `Stencil@<패스>` 로 옮긴다(언리얼 Buffer Visualization 의 Custom Stencil 자리).
         */
        void prepare( IRHIDevice& device, FramePSOManager& psoManager, const RenderGraphPassDesc* pPass, const TransientAttachmentPool& pool, RenderTargetRegistrySubsystem& registry );
        /** @brief 갖춘 사본에 지금 내용을 복사합니다. 렌더 패스 밖에서 부른다. */
        void record( IRHICommandList& cmd ) const;
        /** @brief 목록에서 빼고 사본을 놓습니다. 여러 번 불러도 된다. */
        void release( IRHIDevice* pDevice, RenderTargetRegistrySubsystem* pRegistry );

    private:
        /** @struct Copy @brief 출력 하나의 원본과 사본입니다. */
        struct Copy
        {
            string           _name;        ///< `RenderTargetRegistrySubsystem::CaptureName` 의 글
            RHITextureHandle _source{ 0 }; ///< 이번 프레임의 첨부
            RHITextureDesc   _desc{};      ///< 사본의 서술
            RHITextureSlot   _target{};
            uint8            _bStencil{ SW_FALSE }; ///< `_source` 는 깊이 첨부이고 그 스텐실을 옮긴다
        };

        /** @brief @p pPass 의 출력에서 뜰 것을 모읍니다(사본 텍스처는 비어 있다). */
        [[nodiscard]] static vector<Copy> collectSources( const RenderGraphPassDesc& pass, const TransientAttachmentPool& pool );
        /** @brief 같은 이름 · 서술이면 true 입니다. 텍스처를 그대로 쓴다. */
        [[nodiscard]] bool hasSameShape( const vector<Copy>& listSource ) const;

        /** @brief 스텐실 비트 @p bit 가 선 픽셀에만 값을 더하는 PSO 의 서술입니다. */
        [[nodiscard]] static RHIPipelineStateDesc makeStencilPSODesc( uint32 bit );
        /** @brief 사본 @p copy 의 깊이 첨부에서 스텐실을 비트마다 그려 옮깁니다. */
        void recordStencil( IRHICommandList& cmd, const Copy& copy ) const;

    private:
        static constexpr uint32 kStencilBitCount = std::numeric_limits<uint8>::digits;

        vector<Copy>           _listCopy;
        RHIPipelineStateHandle _arrStencilPSO[kStencilBitCount]{}; ///< 저장소의 것을 빌린다. 만드는 중이면 비어 있다
    };
} // namespace sw
