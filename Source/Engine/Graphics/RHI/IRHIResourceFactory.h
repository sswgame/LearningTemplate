#pragma once
#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/EnumUtil.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/PassKey.h"
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Graphics/RHI/RHIBufferDesc.h"
#include "Engine/Graphics/RHI/RHIBufferSlice.h"
#include "Engine/Graphics/RHI/RHIHandle.h"
#include "Engine/Graphics/RHI/RHITextureAllocationInfo.h"
#include "Engine/Graphics/RHI/RHITextureDesc.h"
#include "Engine/Graphics/RHI/RHIThreadGroupSize.h"
#include "Engine/Graphics/RHI/RHITransferTicket.h"

namespace sw
{
    class AsyncBufferReadback;
    class CanvasGlyphAtlasTexture;
    class RHICheckedBufferRegions;
    class RHICheckedBufferWrite;
    class RHICheckedTextureReadback;
    class RHICheckedTextureRegionUpload;
    class RHICheckedTextureUpload;
    class ConstantBufferPagePool;
    class IRHIDevice;
    class MeshRenderData;
    class Texture2D;
    class TransientAttachmentPool;
    struct RHIConstantBuffer;
    struct RHIGeometryBuffer;
    struct RHIPipelineState;
    struct RHIReleasedResource;
    struct RHIStructuredBuffer;
    struct RHITextureSlot;

    struct RHICapabilities;
    struct RHIDeviceLimits;
    struct RHICompiledGraphicsStages;
    struct RHICompiledShaderStage;
    struct RHIPipelineStateDesc;
    enum class ShaderTargetFormat : uint8;

    /**
     * @class RHIResourceCreateKey
     * @brief `IRHIResourceFactory` 의 자원 생성이 받는 빈 값입니다 — 아래 소유 형식만 만들 수 있습니다.
     * @details 생성이 날 핸들을 돌려주므로, 아무나 부르면 자리마다 놓는 순서(뷰 등록 해제 → 자원) · 실패 때 되돌리기 · 다시 만들기를 손으로 적는다(빠뜨리면 자원이 새거나 bindless 표에
     *          죽은 번호가 남는다). 새 자리는 소유 형식(`RHITextureSlot` · `RHIStructuredBuffer` · `RHIConstantBuffer` · `RHIGeometryBuffer` · `RHIPipelineState`)을 쓰고, 이 목록에는 수명 규칙이 다른
     *          풀 · 에셋만 더한다. 생성자를 본문과 함께 적는 것은 `= default` 면 C++17 에서 집합체라 누구나 `{}` 로 만들기 때문이다.
     *          복사는 바탕(`PassKey`)이 막는다. 생성 함수는 `const RHIResourceCreateKey&` 로 받는다.
     */
    class RHIResourceCreateKey : public PassKey
    {
    private:
        RHIResourceCreateKey() {}

    private:
        friend class AsyncBufferReadback;
        friend class CanvasGlyphAtlasTexture;
        friend class ConstantBufferPagePool;
        friend class MeshRenderData;
        friend class Texture2D;
        friend class TransientAttachmentPool;
        friend struct RHIConstantBuffer;
        friend struct RHIGeometryBuffer;
        friend struct RHIPipelineState;
        friend struct RHIStructuredBuffer;
        friend struct RHITextureSlot;
    };

    /**
     * @brief 산 텍스처의 모양과 용도입니다(`IRHIResourceFactory::describeTexture`). 공용 입구(bindless 등록 · 블릿 · 업로드 검사)는 백엔드를 묻지 않고 이 값으로 판정한다.
     * @details 값은 만들 때의 서술(`RHITextureDesc`)과 같다. 깊이 형식은 백엔드가 고른 네이티브 형식과 상관없이 `constant::render::kDepthStencilFormat` 이다.
     */
    struct RHITextureInfo
    {
        RHIFormat              _format{ RHIFormat::Unknown };
        uint32                 _width{ 0 };
        uint32                 _height{ 0 };
        uint32                 _mipLevels{ 0 };
        uint32                 _arraySize{ 0 }; ///< 면 수(배열 원소 · 큐브 면)
        RHITextureDimension    _dimension{ RHITextureDimension::Texture2D };
        uint8                  _bRenderTarget        : 1; ///< 컬러 렌더 타깃으로 만들었다(`RHITextureDesc::_bIsRenderTarget`, 깊이는 넣지 않는다)
        uint8                  _bDepthStencil        : 1; ///< 깊이 · 스텐실로 만들었다(`RHITextureDesc::_bIsDepthStencil`)
        uint8                  _bShaderResource      : 1; ///< SRV 로 만들었다(`RHITextureDesc::_bIsShaderResource`)
        uint8                  _bUnorderedAccess     : 1; ///< UAV 로 만들었다(`RHITextureDesc::_bIsUnorderedAccess`)
        uint8                  _bFirstUploadComplete : 1; ///< 첫 쓰기 전송이 끝났거나 전송한 적이 없다(`RHITransferSerials::isFirstUploadComplete`)
        [[maybe_unused]] uint8 _reserved             : 3;

        RHITextureInfo()
            : _bRenderTarget{ SW_FALSE }
            , _bDepthStencil{ SW_FALSE }
            , _bShaderResource{ SW_FALSE }
            , _bUnorderedAccess{ SW_FALSE }
            , _bFirstUploadComplete{ SW_FALSE }
            , _reserved{ 0 }
        {
        }
    };

    /**
     * @brief PSO 하나의 셰이더 리플렉션에서 기록이 읽는 사실입니다(`IRHIResourceFactory::getPipelineShaderInfo`). PSO 를 만들 때 한 번 적는다.
     * @details 루트 상수 바이트는 개발 구성의 드로우 · 디스패치가 C++ 가 쓴 칸과 견준다(`IRHICommandContext`). 언리얼 RHI 검증이 바인딩한 셰이더 매개변수를 셰이더의 매개변수 표와 견주는 자리다.
     */
    struct RHIPipelineShaderInfo
    {
        RHIThreadGroupSize _groupSize{};            ///< 컴퓨트 스테이지의 스레드 그룹 크기(그래픽스 PSO 는 0)
        uint32             _rootConstantBytes{ 0 }; ///< 스테이지들이 읽는 루트 상수 바이트의 최대(`RHICompiledShaderStage::_rootConstantBytes`, 모르면 0)
    };

    /**
     * @class IRHIResourceFactory
     * @brief RHI 버퍼, 텍스처, PSO, 렌더 패스의 생성과 파괴, 그리고 bindless 등록을 담당하는 인터페이스입니다.
     */
    class SW_API IRHIResourceFactory
    {
    public:
        IRHIResourceFactory()                                        = default;
        virtual ~IRHIResourceFactory()                               = default;
        IRHIResourceFactory( const IRHIResourceFactory& )            = delete;
        IRHIResourceFactory& operator=( const IRHIResourceFactory& ) = delete;

        // ------------------------------------------------------------------------------
        // 리소스: PSO, 렌더 패스, 버퍼, 텍스처
        // ------------------------------------------------------------------------------
        /**
         * @brief 그래픽스 파이프라인 상태(PSO)를 만듭니다.
         * @details 모든 PSO 생성이 지나는 한 입구다 — 셰이더 컴파일과 드라이버 링크 · 특수화(GL 은 프레임 하나에 수십 초)를 컴파일 바쁜 시간
         *          (`ShaderCacheSubsystem::getCompileBusyTimeAccumulator`)에 센다. 자동화 시한이 그 시간을 뺀다.
         *          셰이더는 여기서 한 번 컴파일한다: 서술체 해석 → 기동 능력으로 선택 스테이지 거절 → 컴파일 → 정점 리플렉션(실패면 끊는다) → 정점 속성 마스크.
         *          백엔드는 그 바이트코드 서술(`RHICompiledGraphicsStages`)만 받는다(`createPipelineStateNative`). 실패는 오류 로그와 핸들 0 이다.
         */
        RHIPipelineStateHandle createPipelineState( const RHIResourceCreateKey&, const RHIPipelineStateDesc& desc );

        /**
         * @brief 컴퓨트 파이프라인 상태(PSO)를 만듭니다.
         * @param listDefine 컴파일 매크로("NAME" 또는 "NAME=VALUE")입니다 — 그래픽스 PSO 의 `RHIPipelineStateDesc::_listShaderDefine` 과 같은 퍼뮤테이션입니다(셰이더 assert 변형이 쓴다).
         */
        RHIPipelineStateHandle createComputePipelineState( const RHIResourceCreateKey&, string_view shaderPath, string_view entryPoint = {}, const vector<string>& listDefine = {} );
        /** @brief PSO @p pso 의 셰이더 사실(컴퓨트 그룹 크기 · 루트 상수 바이트)입니다. 이 팩터리가 만든 PSO 가 아니면 모두 0 입니다(`IRHICommandContext` 가 PSO 를 걸 때 읽는다). */
        RHIPipelineShaderInfo getPipelineShaderInfo( RHIPipelineStateHandle pso ) const;

        /**
         * @brief 공통 앞단이 쓸 장치(버퍼 갱신 순서 검사)와 PSO 앞단이 읽을 셰이더 형식 · 능력을 묶습니다. 장치 기동이 백엔드 초기화 뒤 한 번 부른다(`IRHIDevice::initialize`).
         * @details 능력은 장치가 기동 때 채워 든 값(`IRHIDevice` 의 기동 능력)을 참조로 든다 — PSO 마다 값 반환 가상(`IRHIDevice::getCapabilities`)을 부르지 않는다.
         *          장치가 팩토리를 소유하므로 참조가 팩토리보다 오래 산다. 묶기 전의 PSO 생성은 오류다. 묶기 전의 버퍼 갱신(백엔드 기동)은 프레임이 없어 볼 순서가 없다.
         */
        void bindDevice( IRHIDevice& device, ShaderTargetFormat shaderTargetFormat, const RHICapabilities& startupCapabilities );

        /** @brief 상수 버퍼를 만듭니다. 쓰는 길은 기록 경로(`IRHICommandList::updateConstantBuffer`) 하나다 — 기록 밖에서 쓰는 값은 페이지 구간(`writeConstantBufferSlice`)이다. */
        [[nodiscard]] RHIBufferHandle createConstantBuffer( const RHIResourceCreateKey&, uint32 size );

        /**
         * @brief 구간(`RHIBufferSlice`)으로 나눠 쓰는 상수 버퍼 페이지를 만듭니다(감사 R-4).
         * @details 프레임 칸 복제는 `createConstantBuffer` 와 같고, 구간마다 따로 갱신 · 등록한다. 넷(DX12 · Vulkan · GL · WebGPU)은 `createConstantBuffer` 와 같은 버퍼이고,
         *          DX11 은 구간 갱신(`UpdateSubresource1`)이 되는 기본 용도 버퍼다(동적 버퍼의 WRITE_DISCARD 는 페이지 전체를 버린다).
         */
        [[nodiscard]] RHIBufferHandle createConstantBufferPage( const RHIResourceCreateKey&, uint32 size );
        /**
         * @brief 새로 받은 페이지 구간 @p slice 에 내용을 씁니다(이번 프레임 칸 — 나머지 칸은 링이 그 칸으로 돌아올 때 같은 오프셋에 채운다, `RHIConstantBufferMirror`).
         * @details 쓴 구간은 놓을 때까지 고치지 않는다 — 값이 바뀌면 새 구간을 받아 쓴다(`ConstantBufferPagePool::write`, 키를 받는 곳이 그 풀이다). 그래서 이미 기록한 드로우 · GPU 가 읽는 중인
         *          구간을 덮지 않고, 쓰기는 기록과 순서를 맞추지 않아도 된다(WebGPU 큐 쓰기 · DX11 `D3D11_COPY_NO_OVERWRITE` 가 이 규칙에 기댄다).
         * @param size `slice._size` 이하여야 합니다(풀이 크기로 구간을 고른다). 넘거나 구간이 페이지 밖이면 쓰지 않고 오류다(`RHICheckedBufferWrite`).
         */
        void writeConstantBufferSlice( const RHIResourceCreateKey&, const RHIBufferSlice& slice, const void* pData, uint32 size );

        /**
         * @brief CPU 접근(구간 갱신 · 상수 버퍼 쓰기 · 되읽기 버퍼 읽기)이 닿을 수 있는 바이트입니다. 상수 버퍼(페이지 포함)는 프레임 칸 하나이고 그 밖은 버퍼 크기다. 모르는(놓은) 핸들이면 0 입니다.
         * @details 범위 검사가 백엔드마다 갈리지 않게 공용 입구(`updateBufferRegions` · `readReadbackBuffer` · `IRHICommandContext::updateConstantBuffer` …)가 이 값으로 본다.
         */
        [[nodiscard]] uint64 findBufferAccessBytes( RHIBufferHandle buffer ) const { return findBufferAccessBytesNative( buffer ); }

        /**
         * @brief 버퍼 @p buffer 를 만든 입구의 종류가 @p allowed 안인지 봅니다. 아니거나 모르는(놓은) 핸들이면 `RHI.BufferKindRejected` 를 남기고 false 입니다. 어느 스레드에서든 부른다.
         * @details 복사 · 간접 인자 · 되읽기 · 정점 갱신 입구가 이 하나로 본다. 다섯 백엔드가 네이티브 객체(힙 형식 · 용도 비트 · STAGING)로 따로 가리던 것을 대신한다.
         */
        [[nodiscard]] bool requireBufferKind( RHIBufferHandle buffer, RHIBufferKindSet allowed, const utf8* pCaller ) const;

        /** @brief 구조화(Structured) 버퍼나 스토리지(Storage) 버퍼를 만듭니다. */
        [[nodiscard]] RHIBufferHandle createStructuredBuffer( const RHIResourceCreateKey&, uint32 elementSize, uint32 elementCount );

        /**
         * @brief 구조 · 스토리지 버퍼, 내용을 담아 만든 정점 · 인덱스 버퍼, GPU 정점 풀 버퍼의 여러 조각을 한 번에 갱신합니다.
         * @param pBaseSource 조각들의 `_srcOffset` 이 가리키는 원본 블롭입니다.
         *
         * @details 오프셋이 필요한 이유는 하나다. 바뀐 것만 올리기 위해서다. 인스턴스 8000개 중 10개만
         *          움직였는데 버퍼 전체를 올리면 800개가 움직일 때와 같은 비용이 든다.
         *
         *          메모리는 백엔드마다 다르다. DX12 · Vulkan 은 기기 로컬이라 스테이징 복사, DX11 · GL 은 즉시 컨텍스트의 갱신(UpdateSubresource, glBufferSubData), WebGPU 는 큐 쓰기다.
         *          버퍼 종류마다 몸통이 같아 입구도 하나다(언리얼 `RHIUpdateBuffer` 도 종류로 나누지 않는다).
         *
         *          순서. 프레임을 기록하는 스레드의 갱신은 기록 순서대로 실행된다 — 앞서 낸 리스트의 읽기 뒤, 뒤에 내는 리스트 앞이다(DX12 · Vulkan 은 프레임 스트림의 복사, DX11 · GL 은
         *          즉시 컨텍스트, WebGPU 는 앞 기록을 먼저 낸 큐 쓰기). 언리얼 RHI 도 명령 리스트 안의 `UpdateBuffer` 로 순서를 지킨다. 렌더 스레드의 프레임 밖 갱신은
         *          다음 제출의 맨 앞에 실행된다. 렌더 스레드 밖의 갱신은 원본을 복사해 큐에 넣고 `Accepted` 를 돌려준다. 다음 `IRHIDevice::beginFrame` 이 그 프레임의 기록보다 먼저 내고,
         *          거기서 `Busy` 면 큐에 남아 그다음 프레임에 다시 낸다. 렌더 그래프를 기록하는 스레드에서 부르면 `Rejected` 다(배포 구성 포함, `IRHIDevice::routeBufferUpload`).
         *
         *          범위 · 정렬은 이 입구가 본다. 한 조각이라도 버퍼를 넘거나 오프셋 · 크기가 4 의 배수가 아니면 다섯 백엔드 모두 아무것도 쓰지 않고
         *          `RHI.BufferWriteOutside` · `RHI.BufferRegionUnaligned` 를 남긴다(`RHICheckedBufferRegions`). 프레임 업로드 예산(`IRHIDevice::chargeUploadBytes`)은
         *          `Accepted` 인 갱신의 조각 크기 합만 센다.
         * @return 텍스처 제출과 같은 결과다. `Accepted` 는 원본을 이미 복사했다. `Busy` 는 스테이징을 못 얻어 아무것도 쓰지 않았고, 부르는 쪽이 다음 프레임에 다시 낸다.
         *         `Rejected` 는 종류 · 범위 · 정렬 · 핸들 · 장치가 틀려 다시 내도 안 된다. 조각이 0 개면 할 일이 없어 `Accepted` 다.
         */
        [[nodiscard]] RHISubmitResult updateBufferRegions( RHIBufferHandle buffer, const void* pBaseSource, const RHIBufferCopyRegion* pRegions, uint32 regionCount );

        /** @brief 한 조각만 갱신합니다(`updateBufferRegions` 의 영역 1개). */
        [[nodiscard]] RHISubmitResult updateBufferRange( RHIBufferHandle buffer, const void* pData, uint32 size, uint32 byteOffset )
        {
            const RHIBufferCopyRegion region{ 0, byteOffset, size };
            return updateBufferRegions( buffer, pData, &region, 1 );
        }

        /** @brief 버퍼를 앞에서부터 갱신합니다(`updateBufferRange` 의 오프셋 0). */
        [[nodiscard]] RHISubmitResult updateBuffer( RHIBufferHandle buffer, const void* pData, uint32 size ) { return updateBufferRange( buffer, pData, size, 0 ); }

        /** @brief 내용을 담아 정점 버퍼를 만듭니다. 레이아웃은 PSO 의 입력 레이아웃(`constant::render::getMeshVertexAttributes`)이 정합니다. */
        [[nodiscard]] RHIBufferHandle createVertexBuffer( const RHIResourceCreateKey&, const void* pData, uint32 sizeBytes );
        /**
         * @brief 내용 없이 GPU 쪽에만 있는 정점 버퍼를 만듭니다. GPU 복사(`IRHICommandList::copyBufferRegion`)의 도착이 되는 버퍼다(감사 R-15, 정점 풀이 CPU 정점 대신 GPU 원본에서 채운다).
         * @details 내용 없이 만든다. 내용은 GPU 복사나, 동적 메시면 `updateBufferRegions` 의 스테이징 복사로 들어온다(`GPUMeshVertexPool::queueMeshFill`).
         *          백엔드: DX12 default 힙(상태 추적, COMMON 으로 시작) · Vulkan 전송 도착 · 원본 용도(호스트 보임 메모리, 엔진의 모든 Vulkan 버퍼와 같다) · DX11 DEFAULT ·
         *          GL 빈 `glBufferData` · WebGPU CopyDst · CopySrc. 처음 내용은 0 이다(DX12 · Vulkan 은 정해지지 않아 복사 전에는 읽지 않는다).
         */
        [[nodiscard]] RHIBufferHandle createGPUVertexBuffer( const RHIResourceCreateKey&, uint32 sizeBytes );

        /**
         * @brief 범용 GPU 버퍼(구조화 · UAV · 인다이렉트 인자 · raw)를 만듭니다. 정점 · 인덱스 · 상수 버퍼는 각자의 생성 함수(`createVertexBuffer` · `createIndexBuffer` · `createConstantBuffer`)다.
         * @details 서술체는 `isValidBufferDesc` 를 지켜야 한다 — 원소 크기 · 원소 수가 0 이 아니고 바이트 수가 그 곱이다. 예전 기본 구현은 비면 값을 지어냈다(바이트 0 → 256, 원소 0 → 4 바이트 · 1 개).
         *          기본 구현은 구조 버퍼(`createStructuredBuffer`)로 만들고 처음 내용을 올린다. 다른 버퍼 종류가 필요한 백엔드(DX11 인다이렉트 인자 · GL SSBO)가 덮는다.
         */
        [[nodiscard]] RHIBufferHandle createBuffer( const RHIResourceCreateKey&, const RHIBufferDesc& desc );
        /** @brief @p desc 가 범용 버퍼 서술로 맞으면 true, 아니면 무엇이 틀렸는지 @p pCaller 와 함께 오류로 남기고 false 입니다. 값을 대신 채우지 않는다. */
        [[nodiscard]] static bool isValidBufferDesc( const RHIBufferDesc& desc, const utf8* pCaller );

        /**
         * @brief 내용을 담아 인덱스 버퍼(uint16, uint32)를 만듭니다. 인덱스 크기는 바인딩할 때(`setIndexBuffer`) 다시 알려 줍니다.
         * @details 백엔드마다 인덱스 버퍼 용도로 만들어야 한다(D3D11_BIND_INDEX_BUFFER, VK_BUFFER_USAGE_INDEX_BUFFER_BIT 등).
         *          주의: 구조화 버퍼로 대신하면 안 된다(D3D11 은 BUFFER_STRUCTURED 에 BIND_INDEX_BUFFER 를 붙일 수 없고, Vulkan 은
         *          검증 레이어가 용도 위반으로 잡는다). 드라이버가 받아 줘서 그려지는 백엔드도 있어 이미지만으로는 드러나지 않는다.
         */
        [[nodiscard]] RHIBufferHandle createIndexBuffer( const RHIResourceCreateKey&, const void* pData, uint32 sizeBytes );

        /**
         * @brief GPU 에서 CPU 로 되읽을 읽기 전용 버퍼(@p elementSize x @p elementCount 바이트)를 만듭니다. 만들지 못하면 0 입니다.
         * @details 비동기 되읽기의 도착지다 — `IRHICommandList::copyBufferToReadback` 이 채우고, 그 프레임이 끝난 뒤(`IRHIDevice::notifyFrameCompletion` 의 `Completed`) `readReadbackBuffer` 로 읽는다.
         *          원본이 구조화 버퍼면 같은 원소 크기로 만든다(DX11 은 구조화 버퍼끼리만 복사한다). 지우는 것은 `IRHIDevice::releaseHandle` 이다.
         */
        [[nodiscard]] RHIBufferHandle createReadbackBuffer( const RHIResourceCreateKey&, uint32 elementSize, uint32 elementCount );

        /**
         * @brief 읽기 버퍼의 앞쪽 @p sizeBytes 를 @p pDestination 에 복사합니다. 끝난 작업을 기다리지 않습니다(DX11 은 드라이버의 사용 추적을 맞추려 짧게 기다리는 Map 이다).
         * @details 복사를 기록한 프레임의 GPU 작업이 끝난 뒤에만 부른다 — `IRHIDevice::notifyFrameCompletion` 의 `Completed` 통지 안이 그 자리다. 콜백은 완료를 확인하는 스레드에서 불리므로
         *          이 함수는 어느 스레드에서 불러도 안전하다(DX11 은 즉시 컨텍스트를 잠그고 GL 은 컨텍스트를 빌린다). 끝나기 전에 부르면 결과가 정해져 있지 않다(DX11 은 GPU 가 끝나기를 기다리고, DX12 · Vulkan 은 이전 내용이거나 0, GL 은 드라이버가 암묵적으로 기다린다).
         * @return 핸들이 읽기 버퍼가 아니거나 크기가 버퍼를 넘거나 내용을 가져오지 못하면 false 입니다(이유는 로그). 읽기 버퍼인지는 이 입구가 종류로 본다(`requireBufferKind`).
         */
        [[nodiscard]] bool readReadbackBuffer( RHIBufferHandle readback, uint32 sizeBytes, void* pDestination );

        /**
         * @brief 2D 텍스처(렌더 타깃 포함)를 만듭니다. 아직 아무도 모르는 자원이라 어느 스레드에서든 부른다(능력 `_bThreadSafeResourceCreation`) — 패스를 병렬로 기록하는 동안 막는 것은
         *        등록 · 해제뿐이다(기록 워커가 읽는 표를 바꾼다).
         * @details 모양(`RHITextureDesc::isShapeValid`)이 틀렸거나 이 장치가 샘플링하지 못하는 압축 형식이면 다섯 백엔드가 같은 오류로 거절한다(`RHI.TextureShapeInvalid` · `RHI.TextureFormatUnsupported`).
         */
        [[nodiscard]] RHITextureHandle createTexture2D( const RHIResourceCreateKey&, const RHITextureDesc& desc );

        /**
         * @brief @p desc 텍스처를 힙에 놓을 때의 크기 · 정렬입니다(DX12 `GetResourceAllocationInfo`). 능력 `_bPlacedTextures` 가 없으면 {0, 0} 이다.
         * @details 트랜지언트 풀이 수명이 겹치지 않는 첨부를 힙의 같은 바이트에 놓는 계획(`RenderGraphMemoryPlan`)에 쓴다.
         */
        RHITextureAllocationInfo getTextureAllocationInfo( const RHITextureDesc& desc );
        /** @brief 렌더 타깃 · 깊이 텍스처를 겹쳐 놓을 힙을 만듭니다. 능력이 없거나 못 만들면 0 입니다(오류는 백엔드가 남긴다). */
        [[nodiscard]] RHITransientHeapHandle createTransientHeap( const RHIResourceCreateKey&, uint64 sizeBytes );
        /**
         * @brief 힙 @p heap 의 @p offsetBytes 에 텍스처를 놓습니다. 서술 · 뷰 · 파괴 규칙은 `createTexture2D` 와 같다. 능력이 없으면 0 입니다.
         * @details 같은 바이트를 쓰는 다른 텍스처가 앞서 쓰였을 수 있으므로 프레임의 첫 쓰기 앞에 `IRHICommandList::beginTextureAlias` 를 부르고, 첫 쓰기는 지우기여야 한다(내용이 정해져 있지 않다).
         */
        [[nodiscard]] RHITextureHandle createPlacedTexture2D( const RHIResourceCreateKey&, const RHITextureDesc& desc, RHITransientHeapHandle heap, uint64 offsetBytes );

        /**
         * @brief 텍스처에 디버그 이름을 붙입니다 — RenderDoc · PIX 캡처, DRED 페이지 폴트, 검증 레이어 메시지가 이 이름으로 리소스를 보여 준다(파이프라인 XML 의 첨부 이름).
         * @details DX12 `ID3D12Object::SetName`, DX11 `SetPrivateData( WKPDID_D3DDebugObjectName )`, Vulkan `vkSetDebugUtilsObjectNameEXT`(VK_EXT_debug_utils 가 있을 때), GL `glObjectLabel`.
         *          메모리 추적기의 같은 자원에도 적는다(메모리 스냅숏 · RT 목록). 붙일 수단이 없는 백엔드(WebGPU · 테스트 목)는 추적기에만 적힌다. 텍스처를 만든 스레드에서 부른다.
         */
        void setTextureDebugName( RHITextureHandle texture, const utf8* pName );

        /**
         * @brief 텍스처가 실제로 만들어진 RHIFormat 을 반환합니다(없는 핸들이면 Unknown).
         * @details 렌더 타깃에 그리는 PSO 는 대상의 실제 포맷으로 만들어야 한다. 언리얼이 PSO 초기화자의
         *          RenderTargetFormats 를 바인딩된 FRHITexture::GetFormat() 에서 뽑는 것과 같은 방식이다.
         *          백버퍼(`kRHIBackBufferTexture`)는 여기가 아니라 `IRHIDevice::getBackBufferFormat()` 이 알려 준다.
         */
        [[nodiscard]] RHIFormat getTextureFormat( RHITextureHandle texture ) const;

        /**
         * @brief 산 텍스처의 형식 · 크기 · 용도를 채웁니다. 모르는(놓은) 핸들 · 백버퍼면 false 이고 로그를 남기지 않습니다. 기록 워커를 포함해 어느 스레드에서든 부른다.
         * @details 텍스처 모양을 보는 판정(bindless 등록 · 블릿 · 업로드)은 모두 이 값을 쓴다. 백엔드마다 네이티브 서술을 따로 읽으면 같은 입력이 백엔드마다 다르게 끝난다.
         */
        [[nodiscard]] bool describeTexture( RHITextureHandle texture, RHITextureInfo& outInfo ) const { return texture != kRHIBackBufferTexture && describeTextureNative( texture, outInfo ); }

        // ------------------------------------------------------------------------------
        // 전송: 제출 → 티켓 → 폴링
        // ------------------------------------------------------------------------------
        // 규칙: 이 인터페이스에는 GPU 완료를 기다리는 가상 함수를 새로 만들지 않는다. 기다리는 변형은 Engine 의 `RHITransferUtil::...AndWait` 헬퍼이고
        //       vtable 밖에 있다. 소비자는 `pollTransfer` 가 `Ready` 를 돌려준 뒤에야 텍스처를 bindless 에 등록한다 — 백엔드가 레코드의 첫 업로드 시리얼로
        //       이를 확인하고, 첫 업로드가 끝나지 않은 텍스처의 등록은 오류를 남기고 `kInvalidDescriptorIndex` 를 돌려준다(주석이 아니라 코드가 막는다). 그 뒤의 구간 갱신은
        //       아래 3(b) 가 순서를 지키므로 등록을 막지 않는다(`RHITextureTransferSerials`).
        // 계약 (제출 함수 공통):
        //   1. 반환하기 전에 소스 메모리를 복사한다. 호출자는 바로 버퍼를 재사용한다.
        //   2. GPU 완료를 기다리지 않는다. 결과는 세 가지다.
        //      - `Accepted`: 티켓이 유효하다.
        //      - `Busy`: 다시 시도하면 될 수 있을 때만 쓴다(지금은 스테이징 링이나 단독 버퍼 총량이 차 있지만 GPU 가 진행하면 비는 경우). 티켓은 무효이고 호출자가 다음 프레임에 다시 제출한다.
        //      - `Rejected`: 다시 시도해도 안 되는 요청이다. 검사에 걸린 것(포맷, 범위, 데이터 크기, 잘못된 핸들)과 링 · 단독 버퍼 총량 상한보다 큰 요청, 장치 손실이 여기에 든다.
        //        이유는 로그로 남는다.
        //   3. 순서는 양방향이다. (a) 이 전송은 앞서 제출된 프레임(`endFrame` 이 이미 반환한 프레임) 뒤에 실행되고, (b) 뒤에 제출될 모든 프레임 커맨드 앞에 실행된다.
        //      (c) 같은 텍스처에 대한 제출끼리는 제출 순서대로 실행된다. (d) 되읽기는 요청 시점까지 제출된 프레임(직전 프레임까지)의 쓰기를 본다.
        //      진행 중인 프레임 안에서 `executeCommandList` 로 넘긴 리스트는 (a) 에 들지 않는다: DX12 · Vulkan 은 그 리스트들을 `endFrame` 까지 모아 두었다가 한 번에 내므로
        //      전송이 그 앞에 끼고, DX11 · GL 은 곧바로 실행한다. 아직 제출하지 않고 기록 중인 커맨드 리스트가 어느 내용을 보는지도 백엔드마다 달라 정해져 있지 않으므로
        //      호출자는 전송을 그리기 기록 전에 제출한다.
        //      렌더 타깃처럼 프레임 커맨드가 상태(레이아웃 · 리소스 상태)를 바꾸는 텍스처의 전송은 RT 기록 밖 구간에서만 제출한다. 기록 중인 프레임과 같은 텍스처의 상태를 두 곳에서 바꾸지 않게 하는 규칙이다.
        //      공통 입구가 판정한다(`IRHIDevice::acceptTextureUpload` · `acceptTextureReadback`). 내용이 있는 텍스처의 다시 쓰기는 렌더 스레드의 패스 기록 밖에서만 받고, 열린 프레임이 기록한 텍스처의
        //      되읽기는 거절한다(둘 다 배포 구성도). 나머지는 개발 구성에서 멈춘다. 이미 낸 프레임이 읽는 내용은 덮지 않는다 — 다섯 백엔드 모두 전송을 그래픽스 큐에
        //      순서대로 내고(DX12 배리어 · Vulkan ALL_COMMANDS 배리어 · WebGPU 큐 순서 · DX11 · GL 은 드라이버), 비동기 컴퓨트 큐의 일은 `endFrame` 이 그래픽스 큐에서 기다린다.
        //   4. 스레드: 제출 함수는 어느 스레드에서나 부를 수 있다. DX12 · Vulkan 은 자기 락으로, DX11 은 렌더 스레드의 프레임 스트림도 지나는 즉시 컨텍스트의
        //      런타임 임계 구역(`D3D11ImmediateContext::lock()`)으로 직렬화하고, GL 은 제출 함수가 `ScopedOpenGLContext` 로 컨텍스트를 빌린다
        //      (렌더 스레드가 쥐고 있으면 프레임 끝에 놓을 때까지 기다린다). GL 의 비 RT 스레드 제출은 컨텍스트를 두고 RT 와 겨루므로 프레임 경로 밖(동기 `acquire`, 도구)에서만 쓴다.
        //   5. 시리얼은 큐에 낸 순서대로 같은 락 안에서 매긴다(`RHITransferSerials::issue`). 락 밖에서 매기면 시리얼 순서가 큐 실행 순서와 어긋나 워터마크가 끝나지 않은 제출을 덮는다.
        //      티켓에는 장치 세대가 실려 있어, 백엔드를 바꾼 뒤의 옛 티켓은 새 장치에서 `Failed` 다.
        //   6. 전송 중인 텍스처를 해제(`IRHIDevice::releaseHandle`)하면 백엔드가 GPU 자원 해제를 전송이 끝난 뒤로 미룬다(해제 큐). 호출자는 전송 중에도 안전하게 파괴할 수 있지만 그 티켓의 결과는 쓸 수 없다.
        //   7. 진행: 프레임을 돌리지 않아도 `pollTransfer` 를 되풀이하면 결국 `Ready` 나 `Failed` 가 된다. 아직 GPU 에 내보내지 않은 일(DX12 의 열린 복사 리스트, GL 의 flush 안 된 명령)은
        //      제출이나 폴링이 내보낸다. 단 GL 은 컨텍스트를 기다리지 않으므로(`pollTransfer` 참고) 컨텍스트를 가진 스레드의 폴링 · 제출 · `endFrame` 이 워터마크를 올린다.

        /**
         * @brief 2D 텍스처에 픽셀을 올리도록 제출합니다. 밉 0 부터 차례로, 행은 빈틈없이(DDS 배치) 받습니다.
         * @details createTexture2D 가 _bIsShaderResource 로 만든 컬러 포맷(비압축, BC)만 받고, 깊이와 Unknown 은
         *          받지 않는다(RHIFormatInfo::getBlockInfo 참고). 밉 크기와 오프셋 규칙은 이 입구의 `RHICheckedTextureUpload` 한 곳이 정한다.
         *          매 프레임 갱신하는 용도가 아니다.
         * @return `Accepted` 면 티켓으로 `pollTransfer` 한다. 포맷이 업로드할 수 없는 것이거나 데이터가 모자라면 `Rejected` 다.
         */
        [[nodiscard]] RHITransferSubmit submitTextureUpload( RHITextureHandle texture, const RHITextureUploadDesc& desc );

        /**
         * @brief 2D 텍스처의 밉 하나, 면 하나의 사각형 구간에 픽셀을 올리도록 제출합니다(비압축 컬러 포맷만). 나머지 픽셀은 그대로 둡니다.
         * @details 글리프 아틀라스처럼 가끔, 작게 바뀌는 텍스처용이고, 매 프레임 큰 구간을 올리는 용도가 아니다.
         *          검사(포맷, 범위, 데이터 크기)는 이 입구의 `RHICheckedTextureRegionUpload` 한 곳이 한다.
         * @return 검사에 걸리면 `Rejected` 입니다(이유는 로그에 남깁니다).
         */
        [[nodiscard]] RHITransferSubmit submitTextureRegionUpload( RHITextureHandle texture, const RHITextureRegionUploadDesc& desc );

        /**
         * @brief 텍스처의 면(`arraySlice`: 배열 원소 또는 큐브 면, 2D 는 0) 하나의 밉 하나를 CPU 로 읽도록 요청합니다. 행은 빈틈없이(업로드와 같은 배치,
         *        BC 는 블록 행) 채웁니다.
         * @param outLayout 밉 크기와 행 바이트입니다. 제출 시점에 바로 채웁니다(_pData 는 쓰지 않는다). 결과 바이트는 `takeTextureReadback` 이 준다.
         * @details 깊이 텍스처는 네 백엔드 모두 `kRHIDepthReadbackFormat` 배치(텍셀마다 0..1 깊이 float32, 스텐실 없음)로 채운다.
         *          요청 시점까지 제출된 이 텍스처의 쓰기가 읽기에 보인다(순서 규칙 3).
         * @return 포맷이 대상이 아니거나 밉이나 면이 범위 밖이면 `Rejected` 다. 열린 프레임이 이 텍스처를 기록했어도 `Rejected` 다(`IRHIDevice::acceptTextureReadback`, 다음 프레임에 다시 낸다).
         */
        [[nodiscard]] RHITransferSubmit submitTextureReadback( RHITextureHandle texture, uint32 mip, uint32 arraySlice, RHITextureMipSpan& outLayout );

        /**
         * @brief 제출한 전송의 진행 상태를 값싸게 묻습니다. 기다리지 않습니다.
         * @details `Ready` 는 완료 워터마크 이상으로 판정하므로 `Ready` 를 본 뒤 같은 티켓을 다시 물어도 `Ready` 이고, 티켓을 해제하는 함수는 없다.
         *          무효 티켓, 다른 장치 세대의 티켓, 발급한 적 없는 시리얼은 오류를 남기고 `Failed` 다. 어느 스레드에서나 부를 수 있고, 프레임을 돌리지 않아도 되풀이하면 결국
         *          `Ready` 나 `Failed` 가 된다(계약 7).
         *          GL 은 컨텍스트를 기다리며 빌리지 않는다: 원자 워터마크를 읽고, 이 스레드가 이미 컨텍스트를 가졌을 때만 GL 에 물어 워터마크를 올린다.
         *          컨텍스트가 없는 스레드의 폴링은 컨텍스트를 가진 쪽(RT 의 `endFrame`, 제출 스레드)이 올려 둔 워터마크만 본다.
         */
        [[nodiscard]] virtual AsyncLoadState pollTransfer( RHITransferTicket ticket ) = 0;

        /**
         * @brief 완료된 읽기 결과를 한 번 가져갑니다.
         * @param ticket `submitTextureReadback` 이 돌려준 티켓입니다. `pollTransfer` 가 `Ready` 를 돌려준 뒤에 부릅니다.
         * @param outBytes 결과 바이트입니다(제출 때 받은 `outLayout` 의 배치).
         * @return 읽기 티켓이 아니거나(업로드 티켓), 아직 `Ready` 가 아니거나, 이미 가져갔거나 버렸으면 false 입니다(이유는 로그).
         */
        [[nodiscard]] virtual bool takeTextureReadback( RHITransferTicket ticket, vector<uint8>& outBytes ) = 0;

        /**
         * @brief 가져가지 않을 읽기 결과를 버립니다. 시간 초과, `Failed`, 호출자가 더는 필요 없을 때 부릅니다.
         * @details 읽기 티켓은 결과(또는 결과를 담은 스테이징)를 백엔드가 들고 있으므로 `take` 나 이 함수로 놓지 않으면 새어 나간다. 아직 `Pending` 이어도 부를 수 있다 —
         *          진행 중인 GPU 복사가 쓰는 자원은 백엔드가 복사가 끝난 뒤에 해제한다. 업로드 티켓, 무효 티켓, 이미 가져갔거나 버린 티켓은 아무 일도 하지 않는다.
         *          Engine 쪽 호출은 `RHITransferUtil::PendingReadback` 의 소멸자가 맡는다(손으로 짝을 맞추지 않는다).
         */
        virtual void discardTextureReadback( RHITransferTicket ticket ) = 0;

        // ------------------------------------------------------------------------------
        // Bindless: 텍스처/버퍼/UAV 등록과 해제
        // ------------------------------------------------------------------------------
        // 다섯 백엔드가 같은 검사를 지난다: 패스를 병렬로 기록하는 동안은 멈추고(`IRHIDevice::requireRegistryMutableNow` — 예약만 예외), 모르는 핸들 · 등록할 수 없는 형태 · 끝나지 않은 첫 업로드 ·
        // 페이지 밖 구간은 같은 로그 ID(`RHI.Bindless…`)로 거절한다. 백엔드(`…Native`)는 검사한 자원의 번호와 뷰만 만든다.
        /**
         * @brief Bindless 테이블에 텍스처를 등록하고 SRV 인덱스를 발급합니다.
         * @details 텍스처 인덱스와 버퍼 인덱스는 서로 다른 공간이다. DX12 만 하나의 셰이더 가시
         *          힙을 공유하고, DX11/OpenGL/Vulkan 은 텍스처 테이블과 버퍼 테이블을 따로 둔다. 같은 정수가
         *          양쪽에서 각각 다른 리소스를 가리킬 수 있다. 그래서 해제도 종류별로 나뉜다.
         *          첫 업로드가 끝나지 않은 텍스처는 등록하지 않는다. 공통 입구가 레코드의 첫 업로드 시리얼이 완료 워터마크 아래인지 확인하고, 아니면 오류를 남기고
         *          `kInvalidDescriptorIndex` 를 돌려준다(소비자는 `pollTransfer` 가 `Ready` 를 돌려준 뒤에 등록한다). 뒤의 구간 갱신이 남아도 막지 않는다 — 이미 내보낸
         *          텍스처를 다른 쪽(에디터 UI)이 등록할 수 있다(`RHITextureTransferSerials`).
         *          등록마다 새 번호다(네 백엔드가 같다). 같은 텍스처를 여러 쪽(엔진 · 에디터 UI)이 등록해도 각자의 번호를 각자 해제한다 — 번호를 나눠 주면 한쪽의 해제가
         *          다른 쪽이 쓰는 번호를 놓는다(Vulkan 이 그랬다, 2026-11-02 에디터 RHI 렌더러). 텍스처 해제(`IRHIDevice::releaseHandle`)는 그 텍스처의 번호를 모두 놓는다(네 백엔드가 같다 —
         *          DX12 만 번호를 남겨 늦은 해제가 다시 발급된 번호를 놓았다). 텍스처 주인이 아닌 쪽은 번호를 해제하지 않고 파괴에 맡긴다.
         */
        RHITextureSRVIndex registerBindlessTexture( RHITextureHandle texture );
        /**
         * @brief 산 텍스처 번호 @p index 가 @p texture 를 가리키게 합니다. 번호는 그대로다(감사 R-6 — 밉 올리기 · 내리기 · 크기 변경 · 핫 리로드가 머티리얼을 다시 묶지 않는다).
         * @details 조건은 등록과 같다(첫 업로드가 끝난 Texture2D, 병렬 기록 밖). 번호와 주인별 번호 목록의 자리만 옮기고 옛 텍스처는 부르는 쪽이 부순다(그 파괴는 이 번호를 놓지 않는다).
         *          에뮬레이션(DX11 · GL · WebGPU)은 기록 때 번호를 자원으로 풀므로 등록표 값만 바꾼다. 네이티브 bindless(DX12 · Vulkan)는 진행 중 프레임이 읽는
         *          디스크립터를 덮지 않도록 링 슬롯마다의 사본에 그 슬롯의 차례에 쓴다(`RHIDescriptorRingMirror`) — 늦어도 다음 프레임부터 보인다.
         *          언리얼 `RHIUpdateTextureReference` · Godot `texture_replace` 자리다.
         * @return 산 번호가 아니거나 텍스처가 조건에 맞지 않으면 false 이고 아무것도 바꾸지 않는다.
         */
        [[nodiscard]] bool rebindBindlessTexture( RHITextureSRVIndex index, RHITextureHandle texture );
        /**
         * @brief 텍스처 번호 하나만 예약합니다. 어느 스레드에서든 부른다(병렬 기록 중에도 — 번호 발급기만 짧은 잠금으로 건드리고 기록 경로가 읽는 칸은 바꾸지 않는다).
         * @details 예약한 번호는 아직 산 칸이 아니다 — `activateReservedBindlessTexture` 가 렌더 스레드에서 디스크립터를 쓰고 살린다(`IRHIDevice::reserveBindlessTexture` 가 둘을 잇는다).
         *          텍스처 캐시가 로드를 시작할 때 번호를 정해 두어, 로드가 끝나도 번호가 바뀌지 않게 한다(감사 R-6 — 언리얼 `FD3D12BindlessDescriptorManager` 도 할당은 스레드 안전이고 갱신은 뒤에 한다).
         * @return 표가 차면 kInvalidDescriptorIndex 입니다.
         */
        [[nodiscard]] RHITextureSRVIndex reserveBindlessTextureIndex();
        /**
         * @brief 예약한 번호 @p index 에 @p texture 를 등록해 산 칸으로 만듭니다(렌더 스레드, 병렬 기록 밖 — 등록과 같은 조건). 실패하면 false 이고 번호는 예약된 채 남는다.
         */
        [[nodiscard]] bool activateReservedBindlessTexture( RHITextureSRVIndex index, RHITextureHandle texture );
        /**
         * @brief 살아 있는 텍스처의 첫 업로드가 끝나 등록 · 샘플해도 되는지 묻습니다(전송한 적이 없으면 true, 없는 핸들이면 false). 오류를 남기지 않습니다.
         * @details 받은 핸들의 내력을 모르는 쪽(에디터 UI 가 패널에서 받는 텍스처)이 등록 전에 묻는다 — 끝날 때까지 그 텍스처를 그리지 않고 다음 프레임에 다시 묻는다.
         *          예전에는 "넘기는 쪽이 첫 업로드를 끝낸 것만 넘긴다" 는 약속뿐이라 창 실행의 체인에서 가끔 `RHI.RegisterBeforeTransferDone` 가 났다.
         */
        [[nodiscard]] bool isTextureReadyToSample( RHITextureHandle texture ) const;

        /**
         * @brief registerBindlessTexture 가 발급한 텍스처 SRV 인덱스를 해제합니다.
         * @details 버퍼 인덱스를 여기에 넘기거나 텍스처 인덱스를 unregisterBindlessResource 에 넘기면
         *          안 된다. 후자는 실제로 사고가 난 적이 있다. 트랜지언트 텍스처 SRV 0, 1, 2 가 버퍼
         *          프리리스트로 들어가 살아 있는 패스 상수 버퍼 슬롯 0, 1, 2 를 빈 것으로 만들었고, 다음에
         *          등록된 인스턴스 구조 버퍼가 슬롯 2 를 차지해 Vulkan set 0 에 STORAGE 세트가 바인딩되었다.
         *          텍스처 해제는 등록을 스스로 정리하므로 파괴 직전이라면 이 호출은 생략해도 된다.
         */
        void unregisterBindlessTexture( RHITextureSRVIndex index );

        /** @brief Bindless 테이블에 버퍼를 등록하고 인덱스를 발급합니다. */
        RHIBufferSRVIndex registerBindlessBufferSRV( RHIBufferHandle buffer );
        /**
         * @brief 상수 버퍼 페이지의 구간 하나를 상수 버퍼로 등록합니다(감사 R-4). 셰이더는 버퍼 하나를 등록한 것과 같은 상수 버퍼를 읽는다.
         * @details DX12 루트 CBV 주소 + 오프셋, Vulkan 디스크립터 offset · range, GL `glBindBufferRange`, WebGPU 바인딩 오프셋, DX11 `*SetConstantBuffers1`.
         *          해제는 `unregisterBindlessResource` 이고, 페이지를 부수면 그 구간 번호가 모두 함께 놓인다.
         */
        RHIBufferSRVIndex registerBindlessBufferSRV( const RHIBufferSlice& slice );

        /**
         * @brief registerBindlessBufferSRV 가 발급한 버퍼 인덱스를 해제합니다.
         * @details 이미 비어 있는 슬롯(다른 종류의 인덱스, 이중 해제)은 프리리스트에 다시 넣지 않는다.
         *          한 번이라도 넣으면 같은 인덱스가 두 리소스에 발급되어 조용히 엉뚱한 버퍼가 바인딩된다.
         */
        void unregisterBindlessResource( RHIBufferSRVIndex index );

        /** @brief bindless UAV 를 등록하고 인덱스를 발급합니다. */
        RHIUnorderedAccessIndex registerBindlessBufferUAV( RHIBufferHandle buffer );

        /**
         * @brief 텍스처(생성 시 _bIsUnorderedAccess)를 컴퓨트 RW 텍스처로 등록하고 인덱스를 발급합니다.
         * @details DX12 와 Vulkan 은 RW 텍스처 배열(g_SwBindlessRWTex2D)의 원소 인덱스라 셰이더가 그 값으로 고른다(루트 상수 등으로 넘긴다).
         *          DX11 과 GL 은 bindComputeUAV( index, shaderslot::kComputeTextureUAV0 + 서수 ) 로 슬롯에 바인딩하고 셰이더는 서수를 쓴다.
         *          해제는 unregisterBindlessUAV 이고, 버퍼 UAV 와 같은 인덱스 공간을 쓴다.
         */
        RHIUnorderedAccessIndex registerBindlessTextureUAV( RHITextureHandle texture );

        /** @brief bindless UAV 등록을 해제합니다. */
        void unregisterBindlessUAV( RHIUnorderedAccessIndex index );

    protected:
        // ------------------------------------------------------------------------------
        // 자원 생성: 백엔드 구현. 부르는 쪽은 키를 받는 공개 판이다(`RHIResourceCreateKey`, 설명도 거기 있다). 크기 · 모양 · 형식 검사는 거기서 했다
        // ------------------------------------------------------------------------------
        [[nodiscard]] virtual RHIBufferHandle createConstantBufferNative( uint32 size )                               = 0;
        [[nodiscard]] virtual RHIBufferHandle createConstantBufferPageNative( uint32 size )                           = 0;
        [[nodiscard]] virtual RHIBufferHandle createStructuredBufferNative( uint32 elementSize, uint32 elementCount ) = 0;
        [[nodiscard]] virtual RHIBufferHandle createVertexBufferNative( const void* pData, uint32 sizeBytes )         = 0;
        [[nodiscard]] virtual RHIBufferHandle createGPUVertexBufferNative( uint32 sizeBytes )                         = 0;
        [[nodiscard]] virtual RHIBufferHandle createBufferNative( const RHIBufferDesc& desc );
        [[nodiscard]] virtual RHIBufferHandle createIndexBufferNative( const void* pData, uint32 sizeBytes )        = 0;
        [[nodiscard]] virtual RHIBufferHandle createReadbackBufferNative( uint32 elementSize, uint32 elementCount ) = 0;
        /** @brief 방금 만든 버퍼의 할당 바이트입니다(추적기 — 모르면 `kRHIMemoryUnknownBytes`). 추적은 입구가 하므로 백엔드가 빠뜨릴 수 없다. */
        [[nodiscard]] virtual uint64 findAllocationBytesNative( RHIBufferHandle buffer ) const = 0;
        /** @brief 방금 @p desc 로 만든 텍스처의 할당 바이트입니다. 할당 크기를 물을 API 가 없으면 서술로 계산한 크기다(`RHIMemorySizeBasis::Logical`). */
        [[nodiscard]] virtual uint64           findAllocationBytesNative( RHITextureHandle texture, const RHITextureDesc& desc ) const    = 0;
        [[nodiscard]] virtual bool             readReadbackBufferNative( RHIBufferHandle readback, uint32 sizeBytes, void* pDestination ) = 0;
        [[nodiscard]] virtual RHITextureHandle createTexture2DNative( const RHITextureDesc& desc )                                        = 0;
        /** @brief 네이티브 객체에 디버그 이름을 붙입니다. 진단용이라 수단이 없는 백엔드는 할 일이 없다. */
        virtual void setTextureDebugNameNative( RHITextureHandle texture, const utf8* pName )
        {
            (void)texture;
            (void)pName;
        }
        [[nodiscard]] virtual RHITextureAllocationInfo getTextureAllocationInfoNative( const RHITextureDesc& desc )
        {
            (void)desc;
            return {};
        }
        [[nodiscard]] virtual RHITransientHeapHandle createTransientHeapNative( uint64 sizeBytes )
        {
            (void)sizeBytes;
            return nullptr;
        }
        [[nodiscard]] virtual RHITextureHandle createPlacedTexture2DNative( const RHITextureDesc& desc, RHITransientHeapHandle heap, uint64 offsetBytes )
        {
            (void)desc;
            (void)heap;
            (void)offsetBytes;
            return nullptr;
        }

        // ------------------------------------------------------------------------------
        // bindless — 백엔드 구현. 부르는 쪽은 공통 입구이고, 감시 · 핸들 · 형태 검사는 거기서 했다. 무효 번호 · false 는 "표가 찼거나 뷰를 만들지 못했다"(등록) · "산 번호가 아니다"(해제 · 다시 묶기)다
        // ------------------------------------------------------------------------------
        /** @brief `describeTexture` 의 백엔드 몸통입니다. 모르는 핸들이면 false 입니다(로그는 입구가 남긴다). 상태를 바꾸지 않는다(기록 중에도 불린다). */
        [[nodiscard]] virtual bool                    describeTextureNative( RHITextureHandle texture, RHITextureInfo& outInfo ) const            = 0;
        [[nodiscard]] virtual RHITextureSRVIndex      registerBindlessTextureNative( RHITextureHandle texture )                                   = 0;
        [[nodiscard]] virtual bool                    rebindBindlessTextureNative( RHITextureSRVIndex index, RHITextureHandle texture )           = 0;
        [[nodiscard]] virtual RHITextureSRVIndex      reserveBindlessTextureIndexNative()                                                         = 0;
        [[nodiscard]] virtual bool                    activateReservedBindlessTextureNative( RHITextureSRVIndex index, RHITextureHandle texture ) = 0;
        [[nodiscard]] virtual bool                    unregisterBindlessTextureNative( RHITextureSRVIndex index )                                 = 0;
        [[nodiscard]] virtual RHIBufferSRVIndex       registerBindlessBufferSRVNative( RHIBufferHandle buffer )                                   = 0;
        [[nodiscard]] virtual RHIBufferSRVIndex       registerBindlessBufferSRVNative( const RHIBufferSlice& slice )                              = 0;
        [[nodiscard]] virtual bool                    unregisterBindlessResourceNative( RHIBufferSRVIndex index )                                 = 0;
        [[nodiscard]] virtual RHIUnorderedAccessIndex registerBindlessBufferUAVNative( RHIBufferHandle buffer )                                   = 0;
        [[nodiscard]] virtual RHIUnorderedAccessIndex registerBindlessTextureUAVNative( RHITextureHandle texture )                                = 0;
        [[nodiscard]] virtual bool                    unregisterBindlessUAVNative( RHIUnorderedAccessIndex index )                                = 0;

        // ------------------------------------------------------------------------------
        // 버퍼 쓰기 — 백엔드 구현. 부르는 쪽은 공통 입구(키를 받는 `writeConstantBufferSlice` · `updateBufferRegions`)이고, 순서 · 범위 검사는 거기서 했다.
        // 인자는 검사를 지나야만 생기는 형식이라 백엔드는 범위를 다시 보지 않고, 빈 값은 받지 않는다
        // ------------------------------------------------------------------------------
        /** @brief `findBufferAccessBytes` 의 백엔드 몸통입니다. 어느 스레드에서든 불린다(쓰기 입구와 같은 스레드). */
        [[nodiscard]] virtual uint64 findBufferAccessBytesNative( RHIBufferHandle buffer ) const          = 0;
        virtual void                 writeConstantBufferSliceNative( const RHICheckedBufferWrite& write ) = 0;
        /** @brief `updateBufferRegions` 의 백엔드 몸통입니다. 스테이징을 못 얻으면 `Busy`, 장치 · 핸들이 없으면 `Rejected` 이고 둘 다 아무것도 쓰지 않는다. */
        [[nodiscard]] virtual RHISubmitResult updateBufferRegionsNative( const RHICheckedBufferRegions& regions ) = 0;

        // ------------------------------------------------------------------------------
        // 텍스처 전송 — 백엔드 구현. 부르는 쪽은 공통 입구(`submitTextureUpload` · `submitTextureRegionUpload` · `submitTextureReadback`)이고, 순서 검사는 거기서 했다.
        // 인자는 검사(업로드: 형식 · 면 · 밉 · 행 · 데이터 크기, 되읽기: 밉 · 면 · 형식 · 결과 배치)를 지나야만 생기는 형식이라 백엔드는 그것을 다시 보지 않는다
        // ------------------------------------------------------------------------------
        [[nodiscard]] virtual RHITransferSubmit submitTextureUploadNative( const RHICheckedTextureUpload& upload )             = 0;
        [[nodiscard]] virtual RHITransferSubmit submitTextureRegionUploadNative( const RHICheckedTextureRegionUpload& upload ) = 0;
        [[nodiscard]] virtual RHITransferSubmit submitTextureReadbackNative( const RHICheckedTextureReadback& readback )       = 0;

        // ------------------------------------------------------------------------------
        // 자원 해제 — 백엔드 구현. 부르는 쪽은 `IRHIDevice::releaseHandle( 핸들 )` 하나다(종류는 핸들 형식이 고른다).
        // 장치가 해제 시점(렌더 스레드 · 넘긴 프레임 · 끝나지 않은 전송 · 프레임 펜스)과 메모리 추적을 맡고, 백엔드는 표에서 빼고 네이티브 객체를 놓는 일(`RHIReleasedResource`)만 넘긴다.
        // 반환은 "산 핸들이었다" 다 — 거짓이면 이미 놓았거나 모르는 핸들이라 장치가 검사 구성에서 단언한다(같은 핸들 두 번 해제).
        // ------------------------------------------------------------------------------
        friend class IRHIDevice;

        /** @brief GPU 버퍼 리소스를 표에서 뺍니다. 그 버퍼의 bindless 번호도 모두 놓는다. */
        [[nodiscard]] virtual bool destroyBufferNative( RHIBufferHandle buffer, RHIReleasedResource& outReleased ) = 0;
        /** @brief GPU 텍스처 리소스를 표에서 뺍니다. 그 텍스처의 bindless 번호도 모두 놓는다. 전송 중이면 그 시리얼을 함께 넘긴다(전송 계약 6). */
        [[nodiscard]] virtual bool destroyTextureNative( RHITextureHandle texture, RHIReleasedResource& outReleased ) = 0;
        /** @brief 파이프라인 상태 객체를 표에서 뺍니다. */
        [[nodiscard]] virtual bool destroyPipelineStateNative( RHIPipelineStateHandle pso, RHIReleasedResource& outReleased ) = 0;
        /** @brief 놓은 PSO 의 셰이더 사실을 지웁니다(장치가 `destroyPipelineStateNative` 뒤에 부른다). */
        void removePipelineShaderInfo( RHIPipelineStateHandle pso );
        /** @brief 버퍼 @p buffer 의 종류를 적습니다. 생성 입구(`trackCreated`)가 부르고, 입구를 거치지 않고 핸들을 내는 테스트 가짜도 부른다(핸들 0 은 적지 않는다). */
        void recordBufferKind( RHIBufferHandle buffer, RHIBufferKind kind );
        /** @brief 놓은 버퍼의 종류와 큐에 남은 갱신을 지웁니다(장치가 `destroyBufferNative` 뒤에 부른다). 핸들 칸이 다시 쓰여도 옛 갱신이 새 버퍼에 닿지 않는다. */
        void removeBufferKind( RHIBufferHandle buffer );
        /** @brief 놓은 텍스처를 "내용이 있는 텍스처" 에서 뺍니다(장치가 `destroyTextureNative` 뒤에 부른다). 핸들 칸이 다시 쓰여도 새 텍스처의 첫 업로드가 다시 쓰기로 보이지 않는다. */
        void removeUploadedTexture( RHITextureHandle texture );
        /** @brief 렌더 스레드 밖에서 큐에 넣은 버퍼 갱신을 냅니다. `IRHIDevice::beginFrame` 만 부른다(친구). `Busy` 인 갱신은 큐 앞에 남긴다. */
        void flushQueuedBufferUploads();
        /** @brief 힙 핸들을 놓습니다. 그 위에 놓인 텍스처는 각자 힙을 붙들므로(텍스처 파괴가 끝날 때까지) 텍스처보다 먼저 불러도 된다. 힙이 없는 백엔드는 핸들을 내지 않는다. */
        [[nodiscard]] virtual bool destroyTransientHeapNative( RHITransientHeapHandle heap )
        {
            (void)heap;
            return false;
        }

        /**
         * @brief 백엔드의 그래픽스 PSO 생성입니다 — 부르는 쪽은 `createPipelineState` 를 쓴다(컴파일 시계).
         * @param desc   렌더 상태 · RT 형식 · 정점 형식을 읽는다. 셰이더 경로는 라벨 · 로그에만 쓴다(컴파일하지 않는다).
         * @param stages 앞단이 컴파일한 스테이지 바이트코드와 판정(픽셀 스테이지 유무 · RT 수 · 선택 스테이지 · 정점 속성 마스크)입니다.
         */
        [[nodiscard]] virtual RHIPipelineStateHandle createPipelineStateNative( const RHIPipelineStateDesc& desc, const RHICompiledGraphicsStages& stages ) = 0;

        /** @brief 백엔드의 컴퓨트 PSO 생성입니다 — 부르는 쪽은 `createComputePipelineState` 를 쓴다(컴파일 시계). @p label 은 셰이더 경로(라벨 · 로그)입니다. */
        [[nodiscard]] virtual RHIPipelineStateHandle createComputePipelineStateNative( const RHICompiledShaderStage& computeStage, string_view label ) = 0;

    private:
        /** @brief 패스를 병렬로 기록하는 동안이면 멈춥니다(`IRHIDevice::requireRegistryMutableNow`). 장치를 묶기 전(백엔드 기동)이면 기록이 없다. */
        void requireRegistryMutable( const utf8* pCaller ) const;
        /** @brief 만들 수 있는 텍스처 서술인지 봅니다. 아니면 다섯 백엔드가 같은 오류를 남기고 false 입니다. */
        [[nodiscard]] bool validateTextureDesc( const RHITextureDesc& desc, const utf8* pCaller ) const;
        /**
         * @brief 생성 입구가 견주는 장치 한도입니다. 묶은 뒤에는 기동 능력의 한도이고, 묶기 전(백엔드 기동 · 장치 없는 테스트)에는 모든 장치가 주는 하한(`RHIDeviceLimits` 기본값)이다.
         * @details 하한은 기동이 장치를 고를 때 보장한 값이라 묶기 전 요청을 그보다 넓게 받을 근거가 없다.
         */
        [[nodiscard]] const RHIDeviceLimits& getDeviceLimits() const;
        /** @brief SRV 로 등록할 수 있는 텍스처인지 봅니다(산 Texture2D · 셰이더 리소스 · 첫 업로드 끝). 아니면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool validateBindlessTexture( RHITextureHandle texture, const utf8* pCaller ) const;
        /**
         * @brief 상수 버퍼 @p buffer 의 구간이 들어갈 바이트(프레임 칸 하나 = `findBufferAccessBytes`)입니다. 상수 버퍼가 아니거나 모르는 핸들이면 0 입니다. 로그를 남기지 않는다.
         * @details 다섯 백엔드 모두 상수 버퍼 · 페이지가 구간을 받는다. DX11 은 D3D11.1 상수 버퍼 오프셋이 없으면 기동하지 않고, GL 은 GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT 가
         *          256 의 약수인지 초기화가 확인한다. 그래서 백엔드에 묻지 않는다.
         */
        [[nodiscard]] uint32 findConstantPageBytes( RHIBufferHandle buffer ) const;
        /** @brief 버퍼를 만든 입구의 종류입니다. 모르는(놓은) 핸들이면 false 입니다. */
        [[nodiscard]] bool findBufferKind( RHIBufferHandle buffer, RHIBufferKind& outKind ) const;

        /** @brief 검사를 지난 갱신을 백엔드에 내고, 받았으면 프레임 예산에 셉니다. */
        [[nodiscard]] RHISubmitResult submitBufferRegions( const RHICheckedBufferRegions& regions );
        /** @brief 검사를 지난 갱신의 원본을 복사해 큐에 넣습니다(렌더 스레드 밖의 갱신, `flushQueuedBufferUploads` 가 낸다). */
        void queueBufferRegions( const RHICheckedBufferRegions& regions );
        /** @brief 텍스처 전송을 받을지 장치에 묻습니다(`IRHIDevice::acceptTextureUpload`). 받아들인 전송이 이미 있으면 다시 쓰기다. 장치를 묶기 전이면 받는다. */
        [[nodiscard]] bool acceptTextureUpload( RHITextureHandle texture, const utf8* pWhat );
        /** @brief 받아들인 텍스처 전송이면 그 텍스처를 내용이 있다고 적고 프레임 예산에 셉니다. 결과는 그대로 돌려준다. */
        [[nodiscard]] RHITransferSubmit recordUploadedTexture( RHITextureHandle texture, uint64 bytes, const RHITransferSubmit& submit );
        /** @brief 만든 자원을 GPU 메모리 추적기에 올리고 그대로 돌려줍니다(핸들 0 은 올리지 않는다). 장치를 묶기 전이면 올리지 않는다(백엔드 기동). 버퍼 종류는 묶기와 상관없이 적는다. */
        RHIBufferHandle  trackCreated( RHIBufferHandle buffer, RHIBufferKind kind );
        RHITextureHandle trackCreated( RHITextureHandle texture, const RHITextureDesc& desc ) const;
        /** @brief (개발 구성) 첫 내용 @p pContent 와 함께 만든 @p buffer 를 장치의 갱신 기록에 적고 그대로 돌려줍니다. @p pContent 가 nullptr 이면 적지 않는다. */
        RHIBufferHandle recordContent( RHIBufferHandle buffer, const void* pContent );
        /** @brief 만든 PSO 의 셰이더 사실을 적습니다(핸들 0 은 적지 않는다). */
        void recordPipelineShaderInfo( RHIPipelineStateHandle pso, const RHIPipelineShaderInfo& info );

    private:
        /** @brief 렌더 스레드 밖에서 낸 버퍼 갱신 하나입니다. 원본은 복사해 들고 조각의 `_srcOffset` 은 그 사본 안의 자리다. */
        struct QueuedBufferUpload
        {
            RHIBufferHandle             _buffer{ 0 };
            vector<uint8>               _bytes;
            vector<RHIBufferCopyRegion> _listRegion;
        };

        mutex                                        _queuedUploadMutex;               ///< 갱신을 넣는 스레드들과 비우는 렌더 스레드가 함께 본다
        vector<QueuedBufferUpload>                   _listQueuedUpload;                ///< 다음 `beginFrame` 이 낼 갱신(넣은 순서)
        mutex                                        _uploadedTextureMutex;            ///< 전송을 내는 스레드들과 놓는 스레드가 함께 본다
        unordered_set<RHITextureHandle>              _setUploadedTexture;              ///< 받아들인 전송이 있는 산 텍스처(배포 구성에서도 다시 쓰기를 가린다)
        mutable shared_mutex                         _pipelineShaderInfoMutex;         ///< 만드는 스레드(PSO 워커)와 기록 스레드들이 함께 본다(기록은 읽기만 한다)
        unordered_map<uint64, RHIPipelineShaderInfo> _mapPipelineShaderInfo;           ///< PSO 핸들(packed) → 셰이더 사실
        mutable shared_mutex                         _bufferKindMutex;                 ///< 만드는 스레드와 기록 워커(복사 · 간접 인자 입구)가 함께 본다
        unordered_map<uint64, RHIBufferKind>         _mapBufferKind;                   ///< 산 버퍼 핸들(packed) → 만든 입구의 종류
        IRHIDevice*                                  _pUploadDevice{ nullptr };        ///< 버퍼 갱신 순서를 보는 장치(`bindDevice`) — 장치가 팩토리를 소유한다
        const RHICapabilities*                       _pStartupCapabilities{ nullptr }; ///< 장치가 기동 때 채운 능력(`bindDevice`) — null 이면 아직 묶지 않았다
        ShaderTargetFormat                           _shaderTargetFormat{};            ///< 기동 때 묶은 셰이더 형식
    };
} // namespace sw
