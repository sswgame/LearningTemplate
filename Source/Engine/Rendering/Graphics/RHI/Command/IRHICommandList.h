/**
 * @file IRHICommandList.h
 * @brief GPU 명령을 기록하는 커맨드 리스트 인터페이스입니다.
 * @details 기록 API(뷰포트, PSO, 렌더 패스, 바인딩, 드로우)를 이 한 곳에 모은다.
 *          백엔드는 `IRHICommandContext` 를 상속한 컨텍스트 하나로 이 인터페이스를 구현한다. 프레임 스트림과 `createCommandList` 의 리스트가 같은 형식이고,
 *          기록 범위(`beginCommandList` · `closeCommandList`)는 리스트에만 뜻이 있다(언리얼 `FRHICommandList` → `IRHICommandContext` 한 단계).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Rendering/Graphics/Core/RHISurfaceExtent.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIRenderPassInfo.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHITextureParameter.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIViewport.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct RHIBufferSlice;
    struct RHIBufferTransition;
    struct RHITextureTransition;

    enum class ComputeRWTextureSlot : uint8; // 정의는 Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h(칸 이름 표와 같은 자리)

    /**
     * @class IRHIPassCommandList
     * @brief 패스 몸통이 받는 기록 면입니다 — 그리기 · 바인딩 · 디스패치 · 렌더 패스는 있고 자원 상태 전이 · UAV 배리어 · 버퍼 복사와 기록 범위(열기 · 닫기)는 없다.
     * @details 그래프 패스 몸통(뷰 · 프레임)이 이 형식을 받는다. 전이는 그래프가 선언에서 내고(레벨 프롤로그 · 실행 끝의 되돌림), 패스 안 왕복과 연속 디스패치의 UAV 배리어는
     *          쓰기로 선언한 자원만 `RenderGraphPassContext::transition` · `uavBarrier` 로 한다 — 병렬 기록에서 선언하지 않은 자원의 추적 상태를 워커가 바꾸던 모양을
     *          쓸 수 없게 한다. wgpu 의 `RenderPassEncoder` 가 전이 · 복사를 받지 않고 언리얼 RDG 패스가 전이를 선언에서 받는 것과 같은 자리다.
     *          전이까지 하는 전체 리스트는 이것을 넓힌 `IRHICommandList` 다(그래프 · 프레임 단위 일 · 백엔드).
     */
    REFLECT( DevReflect )
    class SW_API IRHIPassCommandList
    {
    public:
        REFLECT_BODY( DevReflect );

        // ------------------------------------------------------------------------------
        // 1) 수명: 복사 금지
        // ------------------------------------------------------------------------------
        virtual ~IRHIPassCommandList()                               = default;
        IRHIPassCommandList()                                        = default;
        IRHIPassCommandList( const IRHIPassCommandList& )            = delete;
        IRHIPassCommandList& operator=( const IRHIPassCommandList& ) = delete;

        // ------------------------------------------------------------------------------
        // 2) 뷰포트, PSO, 렌더 패스
        // ------------------------------------------------------------------------------
        /**
         * @brief 열린 패스의 뷰포트를 설정합니다. 가위 사각형도 이 뷰포트 전체로 되돌립니다(`beginRenderPass` 도 그 패스 크기로 되돌립니다). 패스 밖에서는 아무 일도 하지 않습니다.
         * @details 가위를 설정하고 잊어버려도 다음 뷰포트나 다음 패스로 새지 않는다(언리얼 `RHISetViewport` 가 가위를 끄는 것과 같다).
         */
        virtual void setViewport( const RHIViewport& viewport ) = 0;
        /**
         * @brief 가위 사각형을 설정합니다. 이 밖의 픽셀은 그리지 않으며, 다음 `setViewport` 나 `beginRenderPass` 까지 유지됩니다.
         * @details 단위는 렌더 타깃 픽셀이고 원점은 왼쪽 위다(`RHIViewport` 와 같다). 클리어와 `blitTexture` 는 가위를 따르지 않는다(D3D, Vulkan 규약이며
         *          GL 은 그동안 가위 테스트를 끈다). 축 정렬 사각 클리핑 전용이고, 둥글거나 회전한 클리핑은 셰이더가 처리한다.
         */
        virtual void setScissorRect( const RHIScissorRect& rect ) = 0;
        /**
         * @brief 이 지점의 GPU 시각을 슬롯에 기록합니다. 지원하지 않는 백엔드에서는 아무 일도 하지 않습니다.
         * @param slotIndex `IRHIDevice::getTimestampSlotCount()` 미만이어야 합니다.
         */
        virtual void writeTimestamp( uint32 /*slotIndex*/ ) {}

        /**
         * @brief 그래픽스 PSO 를 겁니다. 다른 PSO 면 셰이더 슬롯과 정점 버퍼 슬롯을 비운다(같은 PSO 면 그대로) — 버퍼 · 텍스처 · 정점 스트림은 패스를 열고 PSO 를 건 뒤에 건다.
         * @details 앞 드로우의 스트림이 남으면 그 슬롯을 읽는 다음 PSO 가 남은 스트림을 조용히 읽는다. 비워 두면 거는 것을 잊은 드로우는
         *          버려지고 알려진다(`RHIDrawDiagnostics::validateVertexSlotsBound`). 백엔드는 드로우마다 바인딩 표에서 정점 버퍼를 다시 걸므로 비용이 없다.
         */
        virtual void setPipelineState( RHIPipelineStateHandle pso )             = 0;
        virtual void beginRenderPass( const RHIRenderPassBeginInfo& beginInfo ) = 0;
        virtual void endRenderPass()                                            = 0;
        /**
         * @brief 열린 패스를 닫되 네이티브 패스는 열어 둡니다(D3D12 SUSPENDING_PASS · Vulkan VK_RENDERING_SUSPENDING_BIT 자리). 패스 밖에서는 아무 일도 하지 않습니다.
         * @details 바로 다음 `beginRenderPass` 가 같은 첨부 · 크기 · 저장 동작이고 로드가 Load · DontCare 면 네이티브 패스를 닫았다 열지 않고 이어 그린다. 타일러에서는
         *          타일 메모리를 메인 메모리로 내보냈다 다시 읽는 왕복이 빠진다(언리얼 RDG 렌더 패스 병합 · 유니티 NativeRenderPass). 사이에 다른 일이 오거나 다음 패스가
         *          다르면 그 앞에서 알리지 않고 닫는다. 부르는 쪽이 예측을 틀려도 그림은 `endRenderPass` 와 같다. 이어 그린 패스도 그래픽스 바인딩이 비고 뷰포트는 패스 전체다.
         */
        virtual void suspendRenderPass() = 0;
        /**
         * @brief 타깃을 패스의 load op 로 지우고 곧바로 닫습니다(드로우 없는 패스 — 언리얼 `ClearRenderTarget` 자리).
         * @details 지우기만 하는 패스를 연 채 두면 뒤의 업로드 · 렌더러 준비가 패스 안에서 일어난다(`RHI.BufferUpdateInsideRenderPass` — 게임 뷰와 미리보기 씬이 그랬다).
         *          열고 닫기를 한 호출로 묶어 그 모양을 쓸 수 없게 한다.
         */
        void clearRenderTargets( const RHIRenderPassBeginInfo& beginInfo )
        {
            beginRenderPass( beginInfo );
            endRenderPass();
        }

        // ------------------------------------------------------------------------------
        // 3) 드로우: 메시 버텍스/인덱스, 머티리얼 CB
        // ------------------------------------------------------------------------------
        virtual void setVertexBuffer( uint32 slot, RHIBufferHandle buffer, uint32 stride, uint32 offset ) = 0;
        /**
         * @brief 삼각형 리스트를 그립니다.
         * @details 상수 버퍼(b0/b1)는 여기 인자가 아니라 **bindConstantBuffer( index, shaderslot::k*ConstantBuffer )** 로
         *          미리 바인딩한다. 슬롯은 항상 이름(계약 상수)으로 지정한다. 상수 버퍼를 위치 인자로 받으면 순서를 하나
         *          바꿔 넘긴 호출 한 줄이 다섯 백엔드에서 동시에 검은 화면을 낸다.
         * @param startVertex 시작 정점입니다. `SV_VertexID` 가 이 값을 포함하는지는 API 마다 다르다(D3D11 · D3D12 는 더하지 않는다 — D3D11.3 기능 명세 8.16).
         *                    셰이더가 시작을 알아야 하면 루트 상수나 PassCB 로 넘긴다(화면 회전 g_SwSurfaceQuarterTurns, 렌즈 플레어 g_SwDrawFirst).
         */
        virtual void draw( uint32 vertexCount, uint32 startVertex ) = 0;
        /**
         * @brief 삼각형 리스트를 인스턴싱으로 그립니다.
         * @details 지금 씬 드로우는 이 함수가 아니라 `drawIndirect` 를 쓴다(인스턴스 슬롯은 인스턴스 슬롯 스트림이 준다).
         * @param instanceCount 인스턴스 개수입니다.
         * @param startInstance 시작 인스턴스입니다. `SV_InstanceID` 가 이 값을 포함하는지는 API 마다 다르므로, 셰이더가 인스턴스 위치를
         *                      알아야 하면 인스턴스 슬롯 스트림(`constant::render::kInstanceSlotStreamSlot`)으로 받습니다.
         */
        virtual void drawInstanced( uint32 vertexCount, uint32 instanceCount, uint32 startVertex, uint32 startInstance ) = 0;
        virtual void setIndexBuffer( RHIBufferHandle buffer, uint32 indexStride, uint32 offset )                         = 0;
        /**
         * @brief 건 인덱스 버퍼(`setIndexBuffer`)로 삼각형 리스트를 인스턴싱으로 그립니다.
         * @param startIndex 인덱스 버퍼 안의 첫 인덱스 자리입니다.
         * @param baseVertex 인덱스마다 더하는 정점 자리입니다(정점 풀에 여러 메시가 이어 놓였을 때 메시의 첫 정점).
         */
        virtual void drawIndexedInstanced( uint32 indexCount, uint32 instanceCount, uint32 startIndex, int32 baseVertex, uint32 startInstance ) = 0;

        // ------------------------------------------------------------------------------
        // 4) 컴퓨트: PSO, 디스패치, 루트 상수, UAV
        // ------------------------------------------------------------------------------
        /**
         * @brief 컴퓨트 PSO 를 건다. 다른 PSO 면 컴퓨트 셰이더 슬롯을 비운다 — 슬롯은 PSO 뒤에 건다. 등록되지 않은 핸들도 기록하므로 앞 컴퓨트 PSO 가 남지 않는다.
         * @note 디스패치(`dispatchCompute` · `dispatchIndirect`)는 등록된 컴퓨트 PSO 가 걸려 있어야 한다 — 없으면 다섯 백엔드 모두 오류로 멈춘다(드로우의 그래픽스 PSO 와 같은 계약).
         *       PSO 가 0 이면 부르는 쪽이 디스패치를 건너뛰는 것이 렌더러의 규칙이다.
         */
        virtual void setComputePipelineState( RHIPipelineStateHandle pso )                                           = 0;
        virtual void dispatchCompute( uint32 threadGroupCountX, uint32 threadGroupCountY, uint32 threadGroupCountZ ) = 0;
        /**
         * @brief 일의 크기(스레드 수)로 디스패치합니다 — 그룹 수는 축마다 올림( 스레드 / 그룹 크기 )이고, 일이 없는 축(0)이 있으면 디스패치하지 않습니다.
         * @details 그룹 크기는 걸려 있는 컴퓨트 PSO 의 셰이더(`[numthreads]` 리플렉션, `IRHIDevice::getPipelineShaderInfo`)가 정한다 — 부르는 쪽이 같은 수를 다시 적으면 셰이더만 고쳤을 때
         *          조용히 덜 · 더 돈다(유니티 `GetKernelThreadGroupSizes` 자리). 컴퓨트 PSO 가 걸려 있지 않으면 assert 뒤 건너뛴다.
         */
        virtual void dispatchThreads( uint32 threadCountX, uint32 threadCountY, uint32 threadCountZ ) = 0;
        /**
         * @brief 컴퓨트 루트 상수(푸시 상수)를 씁니다.
         * @details 블록은 `shaderslot::kRootConstantDwords` 칸이고 다섯 백엔드가 같다. 넘는 쓰기는 자르지 않고 통째로 버리며 알린다(`RHI.RootConstantsOverflow`).
         *          컴퓨트와 그래픽스의 블록은 따로다. 새 기록 스트림의 값은 0 이고, PSO 를 바꿔도 남는다.
         */
        virtual void setComputeRootConstants( uint32 num32BitValues, const void* pData, uint32 destinationOffsetIn32BitValues ) = 0;
        /**
         * @brief 그래픽스 스테이지에 루트 상수(푸시 상수)를 씁니다. 드로우마다 바뀌는 소수의 값 전용입니다.
         * @details 언리얼이 `FMeshDrawCommand` 의 느슨한 파라미터를 드로우별로 싣는 방식에 해당한다. 상수 버퍼로
         *          보내면 드로우마다 버퍼를 새로 잡거나(할당과 디스크립터) 덮어써야 한다. 덮어쓰면 GPU 는 마지막
         *          값만 본다. 루트 상수와 푸시 상수는 커맨드 리스트에 값이 그대로 실려 그 문제가 없다.
         *          용량은 `shaderslot::kRootConstantDwords` 이다(넘으면 알리고 버린다).
         *          DX12 는 루트 상수, Vulkan 은 푸시 상수를 쓰고, DX11 과 GL 은 계약 슬롯 b2 의 상수 버퍼로 흉내 낸다.
         */
        virtual void setGraphicsRootConstants( uint32 num32BitValues, const void* pData, uint32 destinationOffsetIn32BitValues ) = 0;
        /**
         * @brief 셰이더가 읽을 텍스처 @p srv 를 입력 자리 @p parameter 에 걸고, 셰이더에 넘길 번호(루트 상수 · 상수 버퍼의 텍스처 번호 칸)를 돌려줍니다. PSO 를 건 뒤 부릅니다.
         * @details 네이티브 bindless(DX12 · Vulkan · WebGPU)는 걸 것이 없고 @p srv 그대로다. 에뮬(DX11 · GL)은 자리의 칸(`RHITextureParameter::getEmulatedRegister`)에 걸고
         *          엔진 역할 · 이름 붙은 입력이면 0, 머티리얼 칸이면 서수를 돌려준다(셰이더는 `SW_PASS_FLAG_NATIVE_BINDLESS` 가 꺼져 있으면 번호 대신 칸을 읽는다).
         *          부르는 쪽이 백엔드 능력을 묻고 갈래를 쓰면 한쪽 갈래만 고쳐 다른 백엔드가 검은 화면이 된다. 언리얼은 텍스처가 셰이더 매개변수라 호출자가 bindless 여부를 모르고, 이 함수가 그 자리다.
         *          머티리얼 칸의 맨 번호는 감마 공간에서 색을 스스로 고르는 UI(캔버스 · ImGui)만 쓴다. 선형 공간에서 샘플하는 자리(입자 · 층 굽기)는 표시 신호 표지를 얹는
         *          `Texture2D::bindMaterialTexture`, 기록 전에 값만 정하는 자리는 `Texture2D::getMaterialTextureIndex` 를 쓴다.
         */
        virtual RHIShaderTextureRef bindTextureParameter( RHITextureParameter parameter, RHITextureSRVIndex srv ) = 0;
        /**
         * @brief `bindTextureParameter` 의 컴퓨트 단계 판입니다. 컴퓨트 PSO 를 건 뒤(`ComputeShaderParameters::apply` 뒤) 부릅니다.
         * @details 에뮬 백엔드의 컴퓨트도 엔진 칸과 이름 붙은 입력 칸을 선언한다(binding_texture.hlsli 11-2). 머티리얼 칸은 컴퓨트에 없다.
         */
        virtual RHIShaderTextureRef bindComputeTextureParameter( RHITextureParameter parameter, RHITextureSRVIndex srv ) = 0;
        /**
         * @brief 컴퓨트 RW 텍스처 @p uav 를 RW 칸 @p rwSlot(셰이더 형식의 칸 상수)에 걸고, 셰이더에 넘길 번호(`Bindless::storeRwTexture2D` 의 index)를 돌려줍니다.
         * @details 네이티브 bindless 는 걸 것이 없어 @p uav 를 그대로 돌려준다. 에뮬(DX11 · GL · WebGPU)은 u(`kComputeTextureUAV0` + @p rwSlot)에 걸고 @p rwSlot 을 돌려준다.
         *          `bindTextureParameter` 와 같은 까닭이다. 부르는 쪽이 능력을 묻고 번호와 칸을 따로 고르면 한쪽만 고쳐질 수 있다. 컴퓨트 PSO 를 건 뒤 부른다.
         */
        virtual RHIShaderTextureRef bindComputeRWTexture( ComputeRWTextureSlot rwSlot, RHIUnorderedAccessIndex uav ) = 0;

        // ------------------------------------------------------------------------------
        // 4-1) 리플렉션 기반 바인딩: 셰이더가 선언한 레지스터로 CB/SRV 버퍼를 바인딩한다.
        //      (ShaderParameterBinder 가 ShaderBindingLayout 의 _registerIndex 를 slot 으로 전달한다.)
        // ------------------------------------------------------------------------------
        /**
         * @brief 상수 버퍼를 지정한 레지스터 슬롯(bN)에 바인딩합니다.
         * @param constantBufferIndex bindless 디스크립터 인덱스입니다(엔진 CB, 머티리얼 CB).
         * @param slot                HLSL `register(bN)` 의 N 입니다.
         */
        virtual void bindConstantBuffer( RHIBufferSRVIndex constantBufferIndex, uint32 slot ) = 0;

        /**
         * @brief 기록 중에 상수 버퍼 내용을 갱신합니다. 이 리스트의 드로우와 디스패치가 이 값을 봅니다(언리얼 `RHIUpdateUniformBuffer( RHICmdList, … )`).
         * @details 기록 밖(머티리얼 파라미터)에서 쓰는 값은 페이지 구간(`ConstantBufferPagePool::write` — 쓸 때마다 새 구간)이고, 기록 경로(패스 CB,
         *          컴퓨트 CB)는 이 함수를 쓴다. DX11 은 이 리스트의 Deferred Context 에 `Map(WRITE_DISCARD)` 해서 런타임이 리스트 단위로 버퍼를
         *          버저닝하고 WebGPU 는 상수 링의 새 칸을 받지만, DX12, Vulkan, GL 은 버퍼의 이번 프레임 슬롯에 쓴다. 그래서 한 버퍼는 프레임에 한 번만 쓴다
         *          (드로우마다 다른 값이면 구간을 나눈다. `updateConstantBufferSlice` · `EngineConstantRing` 참고). 두 번째 쓰기는 다섯 백엔드가 `IRHICommandContext::updateConstantBuffer` 에서
         *          진단 오류로 알린다(`RHI.ConstantBufferRewrittenInFrame`, 개발 구성). @p size 가 버퍼의 쓰기 칸(`createBuffer(Constant)` 크기를 백엔드 정렬로 올린 것)을 넘으면
         *          다섯 백엔드 모두 쓰지 않고 `RHI.BufferWriteOutside` 를 남긴다(`IRHIDevice::findBufferAccessBytes`).
         */
        virtual void updateConstantBuffer( RHIBufferHandle buffer, const void* pData, uint32 size ) = 0;

        /**
         * @brief 기록 중에 상수 버퍼 페이지의 구간 @p slice 하나를 씁니다. 프레임마다 되감는 덩어리 링(`EngineConstantRing`)이 칸마다 부른다.
         * @details 페이지 구간 쓰기(`IRHIDevice::writeConstantBufferSlice`)와 같은 길이다. DX12 · Vulkan · GL 은 이번 프레임 칸의 오프셋에, WebGPU 는 큐 쓰기로,
         *          DX11 은 즉시 컨텍스트의 `UpdateSubresource1(NO_OVERWRITE)` 로 쓴다(그래서 DX11 은 앞 프레임이 읽는 구간을 다시 쓰지 않게 링이 프레임마다 덩어리 묶음을 바꾼다 —
         *          `RHICapabilities::_bConstantPageWritesInPlace`). 한 구간은 프레임에 한 번만 쓴다. 바인딩은 구간 디스크립터로 한다(DX11 `VSSetConstantBuffers1` 의 FirstConstant ·
         *          DX12 루트 CBV 주소 · Vulkan 동적 UBO 오프셋 · WebGPU 묶음 오프셋). 언리얼 프레임 단위 유니폼 버퍼 할당 · D3D12 선형 할당기 자리다.
         */
        virtual void updateConstantBufferSlice( const RHIBufferSlice& slice, const void* pData, uint32 size ) = 0;

        /**
         * @brief 구조화 버퍼 또는 바이트 주소 SRV 버퍼를 지정한 레지스터 슬롯(tN)에 바인딩합니다.
         * @param index bindless 디스크립터 인덱스입니다.
         * @param slot  HLSL `register(tN)` 의 N 입니다.
         */
        virtual void bindStructuredBuffer( RHIBufferSRVIndex index, uint32 slot ) = 0;

        // ------------------------------------------------------------------------------
        // 5) blit: 컬러 복사 (`kRHIBackBufferTexture` 는 스왑체인, 0 은 오류). 텍스처 상태 전이는 `IRHICommandList` 에만 있다
        // ------------------------------------------------------------------------------

        /**
         * @brief 텍스처의 밉 0 을 다른 텍스처로 복사합니다. `kRHIBackBufferTexture` 는 백버퍼다. destinationTexture 가 백버퍼면 화면으로 내보내고, sourceTexture 가 백버퍼면 화면에 나갈 이미지를 읽는다(테스트와 진단용).
         * @details 받는 조합은 하나다(`RHICheckedTextureBlit`). 둘 다 컬러 렌더 타깃인 Texture2D 이고 형식 · 크기가 같다. 백버퍼는 `getBackBufferFormat` 형식에 논리 크기다.
         *          밖이면 다섯 백엔드가 같이 `RHI.BlitNotAllowed` 로 알리고 복사하지 않는다(크기 맞추기 · 형식 변환 · 겹치는 부분만 복사 같은 대체는 없다). 0 은 오류로 알리고 버린다.
         *          GL 은 창의 0행이 아래쪽이라 읽을 때 뒤집으므로, 결과 텍스처의 0행은 항상 화면 위쪽이다.
         *          주의: 백버퍼는 Present 뒤에 내용이 버려지므로(플립 모델) Present 전에 프레임 스트림에 기록한다.
         *          끝 상태(텍스처끼리 · 텍스처 → 백버퍼): 원본은 셰이더 읽기, 대상 텍스처는 렌더 타깃이다 — 그래프는 원본을 읽기로 선언했으므로 복사 뒤의 다른 읽기가 전이를 다시 받지 않는다.
         */
        virtual void blitTexture( RHITextureHandle sourceTexture, RHITextureHandle destinationTexture ) = 0;

        // ------------------------------------------------------------------------------
        // 6) 인디렉트: 드로우, 디스패치
        // ------------------------------------------------------------------------------
        /**
         * @brief 간접 인자로 그립니다. 한 번 그리는 것은 drawCount == 1 인 멀티 드로우입니다.
         * @details 단일 드로우와 멀티 드로우를 한 함수로 둔다. 개수만 다른 두 경로로 나누면 안 쓰이는 쪽이 조용히 틀린다
         *          (PSO 프로그램, 토폴로지, 정점 버퍼 바인딩 누락).
         * @param argumentBuffer       `RHIDrawIndirectCommand` 배열입니다.
         * @param argumentBufferOffset 첫 커맨드의 바이트 오프셋입니다.
         * @param drawCount            그릴 커맨드 수입니다. 커맨드는 연속으로 놓여 있다고 봅니다.
         * @param countBuffer          실제 개수를 GPU 가 기록해 두는 버퍼입니다(0 이면 drawCount 를 그대로 씁니다).
         *                             지원하지 않는 백엔드는 drawCount 로 폴백합니다.
         * @param countBufferOffset    그 버퍼 안의 바이트 오프셋입니다.
         */
        virtual void drawIndirect( RHIBufferHandle argumentBuffer, uint32 argumentBufferOffset, uint32 drawCount, RHIBufferHandle countBuffer, uint32 countBufferOffset ) = 0;
        /**
         * @brief 스레드 그룹 수를 GPU 가 기록해 둔 버퍼로 컴퓨트를 디스패치합니다.
         * @param argumentBuffer `RHIDispatchIndirectCommand` 하나입니다. 그 구조체가 이 버퍼의 레이아웃 기준입니다.
         *        값을 채우는 것은 C++ 이 아니라 컴퓨트 셰이더라서, 여기 말고는 그 이름이 불릴 곳이 없습니다.
         * @param argumentBufferOffset 그 버퍼 안의 바이트 오프셋입니다.
         */
        virtual void dispatchIndirect( RHIBufferHandle argumentBuffer, uint32 argumentBufferOffset ) = 0;
        /**
         * @brief 인덱스 버퍼를 쓰는 드로우를 GPU 가 기록해 둔 인자로 발행합니다(`drawIndirect` 와 같은 모양 — 여러 개 · 개수 버퍼).
         * @param argumentBuffer `RHIDrawIndexedIndirectCommand` 가 이어 놓인 버퍼입니다. 위와 같은 이유로 그 구조체가 레이아웃 기준입니다.
         * @param argumentBufferOffset 그 버퍼 안의 바이트 오프셋입니다.
         * @param drawCount 그릴 커맨드 수(개수 버퍼가 있으면 상한)입니다.
         * @param countBuffer 실제 개수를 GPU 가 기록해 두는 버퍼입니다(0 이면 drawCount 그대로). 지원하지 않는 백엔드는 drawCount 를 쓴다.
         */
        virtual void drawIndexedIndirect( RHIBufferHandle argumentBuffer, uint32 argumentBufferOffset, uint32 drawCount, RHIBufferHandle countBuffer, uint32 countBufferOffset ) = 0;
        // ------------------------------------------------------------------------------
        // 7) GPU 디버그 마커
        // ------------------------------------------------------------------------------
        /** @brief 이름 붙은 구간을 엽니다. @p pName 은 null 이 아니다 — 빈 이름이라고 건너뛰면 짝인 `endEventMarker` 가 바깥 구간을 닫는다. */
        virtual void beginEventMarker( const utf8* pName ) = 0;
        /** @brief 마지막에 연 구간을 닫습니다. */
        virtual void endEventMarker() = 0;
        /**
         * @brief GPU 브레드크럼 — 이 지점에 GPU 가 닿으면 @p markerID 를 디바이스 소실 뒤에도 읽을 수 있는 자리에 남깁니다(`GPUBreadcrumbs::beginPass` · `endPass` 가 패스 이름 표의 id 로 부른다).
         * @details 백엔드마다 방법이 다르다: DX12 는 `WriteBufferImmediate`(MARKER_IN), Vulkan 은 `vkCmdSetCheckpointNV`(`VK_NV_device_diagnostic_checkpoints`), 없으면 `vkCmdWriteBufferMarkerAMD`(`VK_AMD_buffer_marker`). DX11 · OpenGL 은 GPU 쪽 표지 수단이 없어
         *          아무것도 하지 않는다(`RHICapabilities::_bGPUBreadcrumbs` 가 거짓). 소실 뒤 읽는 쪽은 `IRHIDevice::readLastBreadcrumbs` 다. 0 은 표지가 아니다. 최상위 비트가 선 값은 패스의 끝 표지다(`GPUBreadcrumbs::kEndMarkerBit` — DX12 는 끝 칸에 MARKER_OUT 으로 쓴다).
         */
        virtual void writeBreadcrumb( uint32 markerID ) = 0;

    private:
        // ------------------------------------------------------------------------------
        // 8) 컴퓨트 레지스터 번호 걸기 — 패스 몸통은 부르지 않는다. 셰이더 매개변수 구조체(`ComputeShaderParameters`)가 PSO 를 만들 때 리플렉션에서 푼 번호로만 건다.
        //    번호를 손으로 적던 모양(셰이더의 레지스터를 고치면 C++ 의 같은 숫자를 함께 고쳐야 했다)을 쓸 수 없게 한다. 백엔드 · 전달자는 오버라이드한다(`IRHICommandContext`).
        // ------------------------------------------------------------------------------
        friend class ComputeShaderBindings;

        /** @brief 컴퓨트 스테이지의 u# 에 쓰기 버퍼 · RW 텍스처를 겁니다(UAV 레지스트리의 인덱스). 네이티브 bindless 의 RW 텍스처 칸(u4..u6)은 배열 번호로 읽어 무시된다. 테스트는 개발 메서드로 부른다. */
        FUNCTION( TestCallable )
        virtual void bindComputeUAV( RHIUnorderedAccessIndex index, uint32 slot ) = 0;
        /**
         * @brief 컴퓨트 스테이지에 상수 버퍼를 지정한 레지스터 슬롯(bN)에 바인딩합니다.
         * @details 컴퓨트 패스(gpu_cull 등) 전용이다. bindConstantBuffer 는 그래픽스 스테이지만 대상으로 한다.
         * @param constantBufferIndex bindless 디스크립터 인덱스입니다.
         * @param slot                HLSL `register(bN)` 의 N 입니다.
         */
        FUNCTION( TestCallable )
        virtual void bindComputeConstantBuffer( RHIBufferSRVIndex constantBufferIndex, uint32 slot ) = 0;
        /**
         * @brief 컴퓨트 스테이지에 읽기 전용 구조화 SRV 버퍼를 지정한 레지스터 슬롯(tN)에 바인딩합니다.
         * @param index bindless 디스크립터 인덱스입니다.
         * @param slot  HLSL `register(tN)` 의 N 입니다.
         */
        FUNCTION( TestCallable )
        virtual void bindComputeStructuredBuffer( RHIBufferSRVIndex index, uint32 slot ) = 0;
    };

    class IRHICommandList;

    /**
     * @class RHIClosedCommandList
     * @brief 닫은 커맨드 리스트 하나입니다 — 제출 입구(`IRHIDevice::executeCommandList` · `submitAsyncCompute`)가 받는 유일한 값이고 `IRHICommandList::closeCommandList` 만 만듭니다.
     * @details 리스트 포인터를 그대로 받으면 닫지 않은 리스트 · 이미 낸 리스트를 내도 컴파일된다(DX12 는 장치가 죽고 Vulkan 은 검증 오류, GL 은 조용하다). 옮기기만 되므로 한 번 닫은 것을 두 번 낼 수 없다.
     *          기본값은 빈 값이고 제출이 무시한다(기록하지 못한 패스).
     */
    class RHIClosedCommandList
    {
    public:
        RHIClosedCommandList() = default;
        RHIClosedCommandList( RHIClosedCommandList&& other ) noexcept
            : _pList{ other._pList }
        {
            other._pList = nullptr;
        }
        RHIClosedCommandList& operator=( RHIClosedCommandList&& other ) noexcept
        {
            _pList       = other._pList;
            other._pList = nullptr;
            return *this;
        }
        RHIClosedCommandList( const RHIClosedCommandList& )            = delete;
        RHIClosedCommandList& operator=( const RHIClosedCommandList& ) = delete;

        /** @brief 닫은 리스트입니다. 빈 값이면 nullptr 입니다. */
        IRHICommandList* get() const { return _pList; }

    private:
        friend class IRHICommandList;
        explicit RHIClosedCommandList( IRHICommandList& list )
            : _pList{ &list }
        {
        }

    private:
        IRHICommandList* _pList{ nullptr };
    };

    /**
     * @class IRHICommandList
     * @brief GPU 그래픽스 명령과 컴퓨트 명령을 기록하는 커맨드 리스트입니다 — 패스 기록 면(`IRHIPassCommandList`)에 기록 범위와 자원 상태 전이 · 버퍼 복사를 더한다.
     * @details 그래프(레벨 프롤로그 · `RenderGraphPassContext::transition`), 프레임 단위 일(프리패스 · 화면 출력), 백엔드가 이 형식을 쓴다.
     */
    class SW_API IRHICommandList : public IRHIPassCommandList
    {
    public:
        ~IRHICommandList() override = default;
        IRHICommandList()           = default;

        // ------------------------------------------------------------------------------
        // 기록 범위
        // ------------------------------------------------------------------------------
        virtual void beginCommandList() = 0;
        /** @brief 기록을 닫고 제출할 값을 돌려줍니다. 다시 기록하려면 `beginCommandList` 다(돌려받은 값을 낸 뒤). */
        [[nodiscard]] RHIClosedCommandList closeCommandList()
        {
            endCommandList();
            return RHIClosedCommandList{ *this };
        }
        /**
         * @brief 만들어진 뒤 이 리스트에 기록한 컴퓨트 스레드 수(그룹 수 × 그룹 크기)의 합입니다. 다시 열어도 0 으로 돌리지 않으니 앞뒤 값의 차이로 씁니다.
         * @details 렌더 그래프가 비동기 컴퓨트 묶음의 일의 양을 잰다(`RenderGraph::setMinAsyncThreadCount`).
         *          shortcut: 간접 디스패치는 그룹 수를 CPU 가 몰라 세지 않는다, 비동기 큐 후보 패스가 간접 디스패치를 쓰게 되면 되읽은 인자로 센다.
         */
        uint64 getDispatchedThreadCount() const { return _dispatchedThreadCount; }

        // ------------------------------------------------------------------------------
        // 텍스처 상태 전이 (`kRHIBackBufferTexture` 는 스왑체인, 0 은 오류)
        // ------------------------------------------------------------------------------
        virtual void transitionTextureToShaderRead( RHITextureHandle texture ) = 0;

        /**
         * @brief 텍스처를 렌더 타깃(또는 뎁스)으로 쓸 수 있는 상태로 만듭니다.
         * @details `transitionTextureToShaderRead` 와 짝을 이룬다. 그래프가 레벨을 병렬로 기록하기 전에
         *          단일 스레드에서 미리 불러 두는 용도다. 그러면 패스 콜백이 이미 맞는 상태를 보므로
         *          기록 중에 리소스 상태 같은 공유 데이터를 바꾸지 않는다. 배리어를 기록
         *          스레드에서 결정하던 구조는 이 프로젝트에서 실제로 여러 번 깨졌다.
         * @note 컬러인지 뎁스인지는 백엔드가 자기 텍스처 레코드를 보고 판단한다. 호출하는 쪽이
         *       그것을 알아내려면 첨부 포맷을 다시 뒤져야 하고, 그러다 틀리면 배리어가 어긋난다.
         * @note GL 은 상태가 없어 아무 일도 하지 않는다. DX11 은 전이가 없지만 이 텍스처가 바인딩된 PS SRV 슬롯을 해제한다. 그대로 두면
         *       첨부로 바인딩할 때 런타임이 SRV 를 NULL 로 강제하고 해저드 경고를 낸다.
         */
        virtual void transitionTextureToRenderTarget( RHITextureHandle texture ) = 0;

        /**
         * @brief 텍스처를 컴퓨트가 쓰는 RW 텍스처(UAV) 상태로 만듭니다. 디스패치 전에 부릅니다.
         * @details DX12 는 UNORDERED_ACCESS 전이이고, Vulkan 은 GENERAL 레이아웃 전이다. DX11 은 할 일이 없고, GL 은 이미지 접근 배리어다.
         *          다시 샘플링하려면 transitionTextureToShaderRead 를 부른다.
         */
        virtual void transitionTextureToUnorderedAccess( RHITextureHandle texture ) = 0;

        /**
         * @brief 힙에 겹쳐 놓은 텍스처(`RHITextureDesc::_placement`)를 이제부터 이 텍스처로 쓴다고 알립니다 — 같은 바이트의 앞 텍스처 쓰기가 끝난 뒤에 이 텍스처를 쓴다.
         * @details DX12 는 앨리어싱 배리어(앞 리소스를 특정하지 않는 형태)다. 겹쳐 놓기가 없는 백엔드(능력 `_bPlacedTextures` 거짓)는 그런 텍스처가 없어 할 일이 없다 — 기본 구현이 그것이다.
         *          첫 쓰기 전이(`transitionTextureToRenderTarget`) 앞에 부른다. 핸들 0 은 오류로 알리고 버린다.
         */
        virtual void beginTextureAlias( RHITextureHandle texture ) = 0;

        /**
         * @brief 여러 텍스처의 전이를 한 번에 냅니다. 상태마다 같은 이름의 단일 함수(`prepareTextureFor*`)와 같은 일이고, 이미 그 상태인 텍스처는 건너뛴다.
         * @details DX12 는 `ResourceBarrier` 한 번, Vulkan 은 `vkCmdPipelineBarrier` 한 번(단계는 모든 전이의 합)으로 낸다 — 둘 다 배리어 배열 하나로 여러 자원을
         *          옮길 수 있다(https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12graphicscommandlist-resourcebarrier ·
         *          https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdPipelineBarrier.html). DX11 · GL · WebGPU 는 텍스처마다 단일 함수의 일을 한다.
         *          렌더 타깃 상태의 `kRHIBackBufferTexture` 는 스왑체인이고 핸들 0 은 오류로 알리고 그 원소만 버린다. 같은 텍스처가 둘 들면 안 된다. 앨리어싱 시작(`beginTextureAlias`)은 이 묶음 앞에 따로 낸다.
         *          그래프 레벨 프롤로그(`FrameGraphExecutor::onGraphLevelPrologue`)가 레벨마다 한 번 부른다(언리얼 RDG 가 패스 앞 전이를 한 배치로 내는 자리).
         */
        virtual void transitionTextures( const RHITextureTransition* pTransition, uint32 count ) = 0;

        // ------------------------------------------------------------------------------
        // 버퍼 상태 전이 · UAV 배리어 · 버퍼 복사(원본 · 도착의 상태를 부르는 쪽이 옮긴다)
        // ------------------------------------------------------------------------------
        /**
         * @brief 버퍼를 @p newState 로 쓰기 전에 앞선 접근이 끝나고 보이게 합니다.
         * @details 백엔드마다 상태를 이렇게 옮긴다. 다섯 백엔드의 `switch` 는 `default:` 없이 모든 `RHIBufferState` 를 다뤄(DX11 은 UAV 를 뗄지, 나머지는 아래 값) 새 상태를 더하면
         *          컴파일 경고로 모든 백엔드가 결정을 요구한다. 텍스처 상태는 RHI 계약에 없다(백엔드가 렌더 패스 · 복사 안에서 스스로 옮긴다).
         *
         *          | 상태 | DX11 | DX12 (리소스 상태) | Vulkan (접근 / 스테이지) | GL (`glMemoryBarrier`) |
         *          |---|---|---|---|---|
         *          | Common | 컴퓨트 UAV 를 뗀다 | COMMON | 0 / TOP_OF_PIPE | 없음 |
         *          | ShaderResource | UAV 를 뗀다 | NON_PIXEL · PIXEL_SHADER_RESOURCE | SHADER_READ / 정점 · 프래그먼트 · 컴퓨트 | SHADER_STORAGE · SHADER_IMAGE_ACCESS |
         *          | UnorderedAccess | 없음(`bindComputeUAV` 가 건다) | UNORDERED_ACCESS | SHADER_WRITE · READ / 컴퓨트 · 프래그먼트 | SHADER_STORAGE |
         *          | IndirectArgument | UAV 를 뗀다 | INDIRECT_ARGUMENT | INDIRECT_COMMAND_READ / DRAW_INDIRECT | SHADER_STORAGE · COMMAND |
         *          | CopyDestination | UAV 를 뗀다 | COPY_DEST | TRANSFER_WRITE / TRANSFER | BUFFER_UPDATE |
         *          | CopySource | UAV 를 뗀다 | COPY_SOURCE | TRANSFER_READ / TRANSFER | BUFFER_UPDATE |
         *          | VertexOrConstant | UAV 를 뗀다 | VERTEX_AND_CONSTANT_BUFFER | VERTEX_ATTRIBUTE_READ · UNIFORM_READ / 정점 입력 · 정점 · 프래그먼트 · 컴퓨트 | VERTEX_ATTRIB_ARRAY · UNIFORM |
         *          | Index | UAV 를 뗀다 | INDEX_BUFFER | INDEX_READ / 정점 입력 | ELEMENT_ARRAY |
         *
         *          GL 은 버퍼를 가리지 않고 전역 배리어를 낸다. 컴퓨트가 쓴 버퍼를 SSBO 가 아니라 UBO 로 읽으려면 `VertexOrConstant` 로 넘겨야 `UNIFORM` 비트가 걸린다.
         */
        virtual void transitionBuffer( RHIBufferHandle buffer, RHIBufferState newState ) = 0;
        /**
         * @brief 여러 버퍼의 전이를 한 번에 냅니다(`transitionBuffer` 와 같은 상태 표). 이미 그 상태인 버퍼 · 핸들 0 은 건너뛴다.
         * @details DX12 는 `ResourceBarrier` 한 번, Vulkan 은 `vkCmdPipelineBarrier` 한 번으로 낸다(단계는 모든 전이의 합). DX11 · GL · WebGPU 는 버퍼마다 같은 일을 한다 —
         *          DX11 은 할 일이 없고 GL 은 전역 배리어라 묶어도 같다. 같은 버퍼가 둘 들면 안 된다(모으는 `RHIBufferTransitionBatch` 가 하나로 합친다).
         */
        virtual void transitionBuffers( const RHIBufferTransition* pTransition, uint32 count ) = 0;
        /**
         * @brief 버퍼 앞쪽 @p sizeBytes 를 읽기 버퍼(`IRHIDevice::createBuffer(Readback)`)로 복사합니다. GPU 가 끝낸 뒤 CPU 가 읽는 비동기 되읽기의 기록 쪽입니다.
         * @param source    복사할 버퍼. 부르기 전에 `transitionBuffer( source, RHIBufferState::CopySource )` 로 옮겨 둔다(DX12 · Vulkan 은 상태가 맞아야 한다).
         * @param readback  `createBuffer(Readback)` 가 만든 버퍼. 원본보다 작지 않아야 한다.
         * @details 복사는 이 리스트의 GPU 순서에 들어간다. 끝났는지는 `IRHIDevice::enqueueFrameCompletion` 통지(`Completed`)가 알려 주고, 그 통지 안에서 `readReadbackBuffer` 로 읽는다.
         *          렌더 패스 밖에서 불러야 한다(Vulkan 은 열린 패스를 닫는다).
         */
        virtual void copyBufferToReadback( RHIBufferHandle source, RHIBufferHandle readback, uint32 sizeBytes ) = 0;
        /**
         * @brief GPU 버퍼 @p source 의 [@p sourceOffset, +@p sizeBytes) 를 @p destination 의 @p destinationOffset 에 복사합니다(감사 R-15 — 정점 풀이 CPU 정점 대신 GPU 원본에서 채운다).
         * @details 부르기 전에 원본은 `RHIBufferState::CopySource`, 도착은 `RHIBufferState::CopyDestination` 로 옮겨 둔다(DX12 · Vulkan 은 상태가 맞아야 한다 — `transitionBuffers`).
         *          두 버퍼는 달라야 하고 범위는 각 버퍼 안이어야 한다. 렌더 패스 밖에서 불러야 한다(열린 패스는 닫는다). 백엔드: DX12 `CopyBufferRegion` · Vulkan `vkCmdCopyBuffer` ·
         *          GL `glCopyBufferSubData` · WebGPU `copyBufferToBuffer`(오프셋 · 크기가 4 의 배수여야 한다) · DX11 `CopySubresourceRegion`.
         */
        virtual void copyBufferRegion( RHIBufferHandle destination, uint64 destinationOffset, RHIBufferHandle source, uint64 sourceOffset, uint64 sizeBytes ) = 0;
        /**
         * @brief 앞선 디스패치의 UAV 쓰기가 끝난 뒤에 다음 디스패치가 읽도록 막습니다.
         * @details 상태가 바뀌지 않는 전이(UAV → UAV)는 `transitionBuffer` 가 아무것도 하지 않는다.
         *          그런데 컴퓨트 두 개가 같은 버퍼를 이어서 쓰고 읽으면 그 사이에 장벽이 필요하다.
         *          컬링이 채운 가시 목록을 정렬이 바로 읽는 경우가 그렇다. 없으면 정렬이 아직 채워지지 않은
         *          목록을 읽는다(드라이버와 백엔드마다 결과가 달라져 재현이 어렵다).
         *          DX12 는 UAV 배리어, Vulkan 은 버퍼 메모리 배리어, GL 은 glMemoryBarrier 를 쓰고,
         *          DX11 은 디스패치가 컨텍스트에서 직렬화되므로 할 일이 없다.
         */
        virtual void uavBarrier( RHIBufferHandle buffer ) = 0;
        /**
         * @brief 앞선 디스패치의 텍스처 UAV(RW 텍스처) 쓰기가 끝난 뒤에 다음 디스패치가 읽고 쓰도록 막습니다 — 버퍼 판(`uavBarrier`)의 텍스처 짝이다.
         * @details 상태가 그대로(UAV → UAV)라 전이로는 알 수 없는 의존이다(컴퓨트 패스 둘이 같은 첨부를 RW 로 이어 쓴다). 핸들 0 은 오류로 알리고 버린다.
         *          DX12 는 그 리소스의 UAV 배리어, Vulkan 은 GENERAL → GENERAL 이미지 메모리 배리어(가시성만), GL 은 이미지 접근 · 텍스처 읽기 glMemoryBarrier,
         *          DX11 · WebGPU 는 디스패치 · 패스가 순서를 지켜 할 일이 없다.
         */
        virtual void uavBarrierTexture( RHITextureHandle texture ) = 0;
#if !defined( SW_SHIPPING ) // 개발 전용(장벽 누락 찾기 -gv_serializePasses · 셰이더 메시지 링) — 배포는 선언도 몸통도 없다
        /**
         * @brief 앞선 모든 GPU 일이 끝나고 그 쓰기가 보인 뒤에 다음 일을 시작하게 하는 전역 장벽입니다. 장벽 누락 찾기(`RenderGraph::setPassBarrier`, 언리얼 `r.RDG.ImmediateMode`)와 셰이더 메시지 링(`GPUMessageChannel::setRingBarrier`)이 쓴다.
         * @note 배포 구성에는 선언도 몸통도 없다. 가상 함수라 `SW_DEV_ONLY_FUNCTION`(함수 포인터 자리)으로는 뺄 수 없어 선언 · 몸통을 조건부 컴파일로 감쌌다.
         *       부르는 곳은 FrameGraphExecutor 의 템플릿 `issueFullBarrier` 하나다(`SW_DEV_ONLY_FUNCTION` 으로 걸어 배포는 만들지 않는다).
         * @details 렌더 패스 밖에서 낸다(열린 패스는 닫는다). 리소스 상태는 바꾸지 않는다. 백엔드:
         *          DX12 는 리소스 없는 UAV 배리어와 리소스 없는 앨리어싱 배리어(문서: "NULL, which indicates that any UAV access could require the barrier"),
         *          Vulkan 은 ALL_COMMANDS → ALL_COMMANDS 전역 VkMemoryBarrier(MEMORY_WRITE → MEMORY_READ | MEMORY_WRITE), GL 은 glMemoryBarrier( GL_ALL_BARRIER_BITS ),
         *          DX11 · WebGPU 는 장벽 API 가 없고 런타임이 위험을 추적해 순서를 지키므로 할 일이 없다.
         */
        virtual void fullBarrier() = 0;
#endif

    protected:
        /** @brief 네이티브 기록을 닫습니다. 부르는 쪽은 `closeCommandList` 를 쓴다. */
        virtual void endCommandList() = 0;

    protected:
        uint64 _dispatchedThreadCount{ 0 }; ///< 디스패치를 기록하는 쪽이 더한다(`getDispatchedThreadCount`)
    };
} // namespace sw
