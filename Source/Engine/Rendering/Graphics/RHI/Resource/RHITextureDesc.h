/**
 * @file RHITextureDesc.h
 * @brief 텍스처 서술체와 업로드 서술체, 업로드 검사 · 깊이 되읽기 배치입니다.
 */
#pragma once
#include "Core/Math/BitUtil.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/Core/RHIFormat.h"
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"

namespace sw
{
    struct RHIFormatBlockInfo;

    /** @brief 큐브 텍스처의 면 수입니다. */
    inline constexpr uint32 kCubeFaceCount = 6;

    /**
     * @brief 멀티샘플 첨부의 샘플 수입니다. 샘플 수는 1 아니면 이 값이다.
     * @details WebGPU 가 1 과 4 만 받고(https://www.w3.org/TR/webgpu/ GPUTextureDescriptor.sampleCount) 나머지 네 백엔드도 색 · 깊이 형식의 4x 를 보장해, 2x · 8x 능력 질의를 두지 않는다.
     */
    inline constexpr uint32 kMultisampleCount = 4;

    /**
     * @struct RHITextureDesc
     * @brief 텍스처를 만들 때 쓰는 서술체입니다.
     */
    struct SW_API RHITextureDesc
    {
        /**
         * @struct Placement
         * @brief 텍스처를 겹쳐 놓을 힙과 그 안의 오프셋입니다(`IRHIDevice::createTransientHeap`). 힙이 0 이면 텍스처가 자기 메모리를 잡는다.
         * @details 만드는 입구를 `createTexture` 하나로 두려고 서술 칸으로 받는다(D3D12 `CreatePlacedResource` 도 힙 · 오프셋 · 서술을 함께 받는다). 따로 입구를 두면 서술 검사 · 뷰 · 추적 규칙이 두 벌로 갈린다.
         */
        struct Placement
        {
            RHITransientHeapHandle _heap{};           ///< 놓을 힙. 0 이면 자기 메모리
            uint64                 _offsetBytes{ 0 }; ///< 힙 안의 바이트 오프셋(`getTextureAllocationInfo` 의 정렬을 맞춘다)
        };

        float4 _clearColor; ///< 초기화 색상 (16 bytes)
        uint32 _width;      ///< 너비 (4 bytes)
        uint32 _height;     ///< 높이 (4 bytes)
        uint32 _arraySize;  ///< 면 수 (4 bytes). Texture2D 는 1, TextureCube 는 6(`kCubeFaceCount`), Texture2DArray 는 1 이상
        /**
         * @brief 밉 레벨 수 (4 bytes)입니다. 1 부터 전체 밉 체인까지입니다(`isShapeValid` 가 0 을 거절한다).
         * @details 아래 `RHITextureUploadDesc::_mipLevels` 는 0 을 "텍스처가 가진 밉 전부" 로 정의하지만 이쪽에는 그런 약속이 없다.
         */
        uint32    _mipLevels;
        RHIFormat _format;                 ///< 텍스처 포맷 (4 bytes)
        float32   _clearDepth;             ///< 초기화 깊이 (4 bytes)
        uint8     _clearStencil;           ///< 초기화 스텐실 (1 byte)
        uint8     _bIsRenderTarget    : 1; ///< 렌더 타깃 지원 여부 (1 byte)
        uint8     _bIsDepthStencil    : 1; ///< 깊이/스텐실 지원 여부
        uint8     _bIsShaderResource  : 1; ///< 셰이더 리소스 지원 여부
        uint8     _bIsUnorderedAccess : 1; ///< UAV 지원 여부
        uint8     _bIsTransient       : 1; ///< 트랜지언트 첨부 풀이 만든 것이다. 만드는 방법은 같고 GPU 메모리 추적기의 항목만 구분한다(`RHIMemoryTracker::classifyTexture`).
        /**
         * @brief 한 렌더 패스 안에서만 쓰는 첨부다. 타일 메모리에만 두고 셰이더 읽기 · 복사를 받지 않는다(Vulkan TRANSIENT_ATTACHMENT + LAZILY_ALLOCATED, 언리얼 TexCreate_Memoryless).
         * @details 능력 `RHICapabilities::_bLazilyAllocatedMemory` 가 있는 장치에서만 켠다(`TransientAttachmentPool::allocateMemoryless`). 다른 백엔드는 이 칸을 보지 않는다.
         */
        uint8                  _bIsMemoryless : 1;
        [[maybe_unused]] uint8 _reservedFlags : 2;
        RHITextureDimension    _dimension;   ///< 형태 (1 byte)
        uint8                  _sampleCount; ///< 텍셀 하나의 샘플 수 (1 byte). 1 또는 `kMultisampleCount`(첨부로만 쓰고 셰이더가 읽지 않는다 — `isShapeValid`)
        /** @brief 힙에 겹쳐 놓을 자리입니다(16 bytes). 능력 `RHICapabilities::_bPlacedTextures` 가 있는 장치에서만 채운다(`TransientAttachmentPool::allocatePlaced`). */
        Placement _placement;

        /** @brief 기본 크기, 포맷, 클리어 값으로 만듭니다(Texture2D, 면 하나). */
        RHITextureDesc() noexcept;

        /** @brief 렌더 타깃과 셰이더 읽기를 받는 2D 컬러 텍스처(밉 하나)입니다. UAV 가 필요한 곳은 받은 뒤 `_bIsUnorderedAccess` 를 켠다. */
        [[nodiscard]] static RHITextureDesc makeColorTarget( uint32 width, uint32 height, RHIFormat format ) noexcept;

        /** @brief 칸이 모두 같으면 true 입니다. 칸을 더하면 정의 옆 `static_assert( sizeof )` 가 비교를 고치라고 멈춘다. */
        [[nodiscard]] bool operator==( const RHITextureDesc& other ) const noexcept;
        [[nodiscard]] bool operator!=( const RHITextureDesc& other ) const noexcept { return ( *this == other ) == false; }

        /**
         * @brief 크기 · 밉 수 · 면 수가 맞는지 확인합니다. 크기는 1 이상, 밉은 1 부터 전체 체인까지, Texture2D 는 면 1, TextureCube 는 6 이면서 정사각형, Texture2DArray 는 1 이상이어야 합니다. 샘플 수는 `isSampleCountValid` 가 본다.
         * @details 생성의 공통 입구(`IRHIDevice::createTexture`)가 이 판정 하나로 거부한다. 맞지 않는 값을 그대로 두면 백엔드마다 다르게 깨진다(밉 0 을 D3D11 은 전체 체인, GL 은 1 로 읽는다).
         */
        [[nodiscard]] constexpr bool isShapeValid() const
        {
            const uint32 fullMipLevels = BitUtil::getBitWidth( _width > _height ? _width : _height );
            const bool   bSized        = _width != 0 && _height != 0 && _mipLevels != 0 && _mipLevels <= fullMipLevels;
            if ( bSized == false || isSampleCountValid() == false )
                return false;
            switch ( _dimension )
            {
                case RHITextureDimension::Texture2D:
                    return _arraySize == 1;
                case RHITextureDimension::Texture2DArray:
                    return _arraySize >= 1;
                case RHITextureDimension::TextureCube:
                    return _arraySize == kCubeFaceCount && _width == _height;
            }
            return false;
        }

    private:
        /**
         * @brief 샘플 수가 1 이거나, 멀티샘플을 받는 모양(밉 하나 · 면 하나의 Texture2D 첨부, 셰이더 읽기 · UAV 없음)이면 true 입니다.
         * @details 셰이더가 샘플을 직접 읽는 길(Texture2DMS)은 두지 않는다 — 단일 샘플 첨부에 푼 뒤(`IRHIPassCommandList::blitTexture`) 읽는다. WebGPU 는 밉 · 면 하나와 RENDER_ATTACHMENT 를 요구한다.
         */
        [[nodiscard]] constexpr bool isSampleCountValid() const
        {
            if ( _sampleCount == 1 )
                return true;
            const bool bSingleSurface  = _dimension == RHITextureDimension::Texture2D && _arraySize == 1 && _mipLevels == 1;
            const bool bAttachment     = _bIsRenderTarget != SW_FALSE || _bIsDepthStencil != SW_FALSE;
            const bool bAttachmentOnly = bAttachment && _bIsShaderResource == SW_FALSE && _bIsUnorderedAccess == SW_FALSE;
            return _sampleCount == kMultisampleCount && bSingleSurface && bAttachmentOnly;
        }
    };

    /**
     * @brief 산 텍스처의 모양과 용도입니다(`IRHIDevice::describeTexture` · GPU 메모리 추적기의 자원 줄). 공용 입구(bindless 등록 · 블릿 · 업로드 검사)는 백엔드를 묻지 않고 이 값으로 판정한다.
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
        uint8                  _sampleCount{ 1 };         ///< 텍셀 하나의 샘플 수(`RHITextureDesc::_sampleCount`)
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

        /** @brief 서술 @p desc 로 만든 텍스처의 값입니다. 첫 업로드 깃발은 끈 채다(전송 상태는 장치가 안다). */
        [[nodiscard]] SW_API static RHITextureInfo fromDesc( const RHITextureDesc& desc );
    };

    /**
     * @struct RHITextureUploadDesc
     * @brief IRHIDevice::submitTextureUpload 의 입력입니다. 밉 0 부터 차례로, 각 밉의 행이 빈틈없이 이어진 바이트 블록입니다.
     * @details DDS 파일의 픽셀 배치와 같다(DDSImageData::_bytes 를 그대로 넘길 수 있다). 행 패딩은
     *          백엔드가 필요하면 스스로 맞춘다(DX12 는 256 정렬 풋프린트로 다시 배치하고, GL 은 UNPACK_ALIGNMENT 1 을 쓴다).
     */
    struct SW_API RHITextureUploadDesc
    {
        const void* _pData;      ///< 밉 0 첫 행부터 (8 bytes)
        uint32      _sizeBytes;  ///< _pData 전체 길이 (4 bytes)
        uint32      _mipLevels;  ///< 업로드할 밉 수. 0 이면 텍스처가 가진 밉 전부 (4 bytes)
        uint32      _arraySlice; ///< 업로드할 면(배열 원소, 큐브 면). 한 번에 면 하나다. (4 bytes)

        /** @brief 빈 업로드(데이터 없음, 밉 전부)로 만듭니다. */
        RHITextureUploadDesc() noexcept;
    };

    /**
     * @struct RHITextureRegionUploadDesc
     * @brief `IRHIDevice::submitTextureRegionUpload` 의 입력입니다. 밉 하나와 면 하나 안의 사각형 구간이며, 행은 빈틈없이(`_width × 픽셀 바이트`) 이어집니다.
     */
    struct RHITextureRegionUploadDesc
    {
        const void* _pData{ nullptr }; ///< 구간 첫 행부터
        uint32      _sizeBytes{ 0 };   ///< _pData 전체 길이. 행 바이트 × _height 이상이어야 한다.
        uint32      _x{ 0 };           ///< 밉 안의 왼쪽 위 X (px)
        uint32      _y{ 0 };           ///< 밉 안의 왼쪽 위 Y (px)
        uint32      _width{ 0 };       ///< 구간 너비 (px)
        uint32      _height{ 0 };      ///< 구간 높이 (px)
        uint32      _mip{ 0 };         ///< 업로드할 밉
        uint32      _arraySlice{ 0 };  ///< 업로드할 면(배열 원소, 큐브 면)
    };

    /**
     * @struct RHITextureMipSpan
     * @brief 밉 하나의 위치와 크기입니다(업로드 `RHICheckedTextureUpload` · 되읽기 배치 `tryComputeLayout`).
     */
    struct RHITextureMipSpan
    {
        const uint8* _pData{ nullptr }; ///< 이 밉의 첫 바이트
        uint32       _offsetBytes{ 0 }; ///< RHITextureUploadDesc::_pData 기준 오프셋
        uint32       _sizeBytes{ 0 };   ///< _rowBytes * _height
        uint32       _rowBytes{ 0 };    ///< 빈틈없는 한 행의 바이트
        uint32       _width{ 0 };
        uint32       _height{ 0 };
        uint32       _mip{ 0 };

        /**
         * @brief 텍스처 밉 하나의 크기와 행 바이트를 계산합니다. 업로드(빈틈없는 행)와 읽기(readback)가 같은 배치를 씁니다.
         * @details BC 는 행 하나가 블록 한 줄(ceil(w/4) 블록)이고, 밉 크기가 4 미만이어도 블록 하나를 차지한다.
         *          포맷 블록 표(`RHIFormatInfo.h`)를 읽으므로 몸통은 RHI.cpp 에 둔다. 이 헤더는 서술체 묶음이라 그 표를 끌어오지 않는다.
         * @return 포맷이 대상이 아니거나 크기가 0 이거나 밉 크기가 32 비트를 넘으면 false 입니다.
         */
        [[nodiscard]] SW_API static bool tryComputeLayout( RHIFormat format, uint32 width, uint32 height, uint32 mip, RHITextureMipSpan& outSpan );
        /**
         * @brief 블록 서술 @p block 로 밉 하나의 배치를 계산합니다. 행 바이트 · 크기를 넘침 없이 센다(`ByteReader::tryMultiplyCounts`). 밉 크기 계산은 이 함수 하나다.
         * @details 포맷 표 밖의 블록을 쓰는 쪽(메모리 추적의 D24S8 깊이 첨부)이 부른다. 업로드 검사 · 되읽기 · 메모리 추적이 같은 식을 쓴다.
         */
        [[nodiscard]] SW_API static bool tryComputeBlockLayout( const RHIFormatBlockInfo& block, uint32 width, uint32 height, uint32 mip, RHITextureMipSpan& outSpan );
    };

    /**
     * @brief 깊이 텍스처를 `submitTextureReadback` 으로 읽을 때 채우는 배치의 포맷입니다. 텍셀마다 0..1 깊이 float32 하나이고 스텐실은 버립니다.
     * @details 다섯 백엔드가 같은 배치를 내야 읽는 쪽(에디터 렌더 타깃 창)이 백엔드를 묻지 않는다. Vulkan 이 D32 계열 깊이를 골라도 같다.
     */
    inline constexpr RHIFormat kRHIDepthReadbackFormat = RHIFormat::R32_FLOAT;

    /** @brief 깊이 되읽기의 텍셀 바꾸기입니다. */
    struct RHIDepthTexelUtil
    {
        /**
         * @brief D24 깊이 텍셀(32비트, 아래 24비트가 깊이) @p count 개를 제자리에서 0..1 float32 로 바꿉니다. 위 8비트(스텐실 또는 미정)는 버립니다.
         * @details D3D11 과 D3D12 의 깊이 평면 복사, Vulkan `D24_UNORM_S8_UINT` 의 깊이 aspect 복사가 이 배치를 낸다.
         */
        static void convertDepth24ToFloat( uint8* pTexel, uint32 count )
        {
            constexpr uint32  kDepth24Mask = 0x00FFFFFFu;
            constexpr float32 kDepth24Max  = static_cast<float32>( kDepth24Mask );
            for ( uint32 texelIndex = 0; texelIndex < count; ++texelIndex )
            {
                uint32 packed = 0;
                Memory::copy( &packed, pTexel + static_cast<size_t>( texelIndex ) * 4u, sizeof( packed ) );
                const float32 depth = static_cast<float32>( packed & kDepth24Mask ) / kDepth24Max;
                Memory::copy( pTexel + static_cast<size_t>( texelIndex ) * 4u, &depth, sizeof( depth ) );
            }
        }
    };

} // namespace sw
