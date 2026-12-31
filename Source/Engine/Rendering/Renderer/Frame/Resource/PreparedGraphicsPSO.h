/**
 * @file PreparedGraphicsPSO.h
 * @brief 그래픽스 PSO 하나의 앞단(스테이지 컴파일 · 정점 리플렉션 · 바인딩 레이아웃)과, 그것으로 PSO 를 만드는 뒷단입니다.
 * @details 앞단은 셰이더를 컴파일하고 디스크를 읽을 수 있어 렌더 스레드가 짓지 않는다. 여러 PSO 를 만드는 쪽(패스 PSO 셋업 · 변형 · 코드 PSO 의
 *          빌더 `MaterialPSOBuilder`)은 앞단을 워커에서 짓고(`prepare`), 드라이버 생성만 한 스레드가 늘 같은 차례로 한다(`create`) — 핸들 칸 번호가
 *          만드는 차례를 따르고(결정적 실행의 결과가 같아야 한다), GL 은 컨텍스트가 그 스레드에 묶이며, 병렬 드라이버 생성은 이득 9 % 로 기각됐다(`MaterialPSOBuilder.h`).
 *          언리얼 PSO 프리캐시가 셰이더를 먼저 모으고 파이프라인 생성은 따로 미루는 자리다.
 */
#pragma once
#include "Core/Base/Macros.h"

#include "Engine/Rendering/Graphics/RHI/Pipeline/RHICompiledGraphicsStages.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineState.h"

namespace sw
{
    class IRHIDevice;
    class ShaderBindingLayout;
    class ShaderBindingLayoutCache;
    struct RHIPipelineStateDesc;

    /**
     * @struct PreparedGraphicsPSO
     * @brief 서술 하나의 앞단 결과입니다. 서술은 `prepare` 만 받고 스테이지가 들고 가므로 `create` 는 서술을 다시 받지 않는다.
     */
    struct SW_API PreparedGraphicsPSO
    {
        RHICompiledGraphicsStages  _stages{};
        const ShaderBindingLayout* _pLayout{ nullptr }; ///< @p desc 의 바인딩 레이아웃(캐시가 소유). 셰이더 컴파일이 지면 nullptr 이다. 앞단이 섰는지는 `_bCompiled` 가 답한다
        bool                       _bCompiled{ false }; ///< 앞단이 성공했다(실패 이유는 앞단이 남겼다)

        /** @brief 앞단을 짓습니다. 장치 자원 · 공유 상태를 쓰지 않아(캐시는 자기 잠금) 작업 풀 본문에서 서로 다른 칸으로 함께 불러도 된다. */
        void prepare( const IRHIDevice& device, const RHIPipelineStateDesc& desc, ShaderBindingLayoutCache& layoutCache );
        /** @brief 앞단으로 PSO 를 만듭니다. 앞단이 실패했으면 빈 값이다. 한 스레드가 차례로 부른다. 구간은 부르는 쪽이 제 스레드 이름으로 연다(렌더 `RT.PSO.*`, 빌더 `Job.PSO.create`). */
        [[nodiscard]] RHIPipelineState create( IRHIDevice& device ) const;
        /**
         * @brief 첫 컬러 대상의 포맷만 @p format 으로 바꾼 앞단입니다. 바이트코드 · 레이아웃은 대상 포맷과 무관하므로 셰이더를 컴파일하지 않는다.
         * @details 주 출력에 그리는 패스가 쓴다 — 백버퍼 포맷은 실행 중에 바뀌고(표면 다시 만들기 · HDR 전환), 그때 렌더 스레드가 셰이더를 기다리지 않게.
         */
        [[nodiscard]] PreparedGraphicsPSO makeForColorFormat( RHIFormat format ) const;
        /** @brief @p pso(이 앞단으로 만든 것)의 레이아웃입니다. 만들지 못했으면 nullptr 이다. */
        [[nodiscard]] const ShaderBindingLayout* findLayout( const RHIPipelineState& pso ) const { return pso.isValid() ? _pLayout : nullptr; }
    };
} // namespace sw
