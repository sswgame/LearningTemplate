/**
 * @file RHIFormat.h
 * @brief RHI 열거형입니다: 픽셀 포맷, 버퍼 용도와 상태, 파이프라인 상태, 텍스처 형태, 전송 결과와 그 재시도 칸(`RHIRejectedRequestCache`).
 */
#pragma once
#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/EnumUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/BitUtil.h"

#include "Engine/Rendering/Graphics/Core/RenderState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @enum RHIFormat
     * @brief 텍스처, 렌더 타깃, 픽셀 데이터의 포맷입니다.
     */
    ENUM()
    enum class RHIFormat : uint32
    {
        R8G8B8A8_UNORM     = 0, ///< 8비트 RGBA 정규화
        B8G8R8A8_UNORM     = 1, ///< 8비트 BGRA 정규화 (EngineConfig `_rhi._backBufferFormat` 이 `BGRA8` 이면 고르는 백버퍼 포맷)
        R16G16B16A16_FLOAT = 2, ///< 16비트 부동소수점 RGBA (HDR)
        D24_UNORM_S8_UINT  = 3, ///< 24비트 깊이 + 8비트 스텐실
        R32G32B32_FLOAT    = 4, ///< 32비트 부동소수점 RGB (위치/노멀)
        R32G32_FLOAT       = 5, ///< 32비트 부동소수점 RG (UV)
        R32_FLOAT          = 6, ///< 32비트 단일 부동소수점
        /// @brief 첨부 없음입니다. 뎁스를 쓰지 않는 패스의 PSO 가 "DSV 없음" 을 선언할 때 씁니다.
        ///        DX12 는 PSO 뎁스 포맷이 UNKNOWN 일 때만 null DSV 를 허용합니다.
        ///        기존 값의 번호는 바꾸지 않습니다. 새 포맷은 아래처럼 뒤에 이어서 추가합니다.
        Unknown = 7,
        // 블록 압축(4x4 블록). 렌더 타깃으로 쓸 수 없고, 샘플링, 업로드, 읽기만 가능하다. DDS 의 DXT1/3/5, BC4/5/6H/7 과 1:1 로 대응한다.
        BC1_UNORM = 8,  ///< 8 B/블록, RGB + 1비트 알파
        BC2_UNORM = 9,  ///< 16 B/블록, 명시 알파
        BC3_UNORM = 10, ///< 16 B/블록, 보간 알파
        BC4_UNORM = 11, ///< 8 B/블록, 단일 채널
        BC5_UNORM = 12, ///< 16 B/블록, 2채널(노멀맵)
        BC7_UNORM = 13, ///< 16 B/블록, 고품질 RGBA
        BC6H_UF16 = 14, ///< 16 B/블록, 부호 없는 HDR RGB(반정밀도) — `.hdr` 원본 임포트(하늘 · 환경광)
        R8_UNORM  = 15, ///< 8비트 단일 채널 정규화(글리프 SDF 아틀라스 · 마스크). 셰이더는 `.r` 로 읽는다
        /// @brief 16비트 부호 있는 정규화 RG(4 B) — G버퍼 법선의 옥타헤드럴 좌표. 셰이더는 `.rg` 가 [-1, 1] 실수다.
        ///        컬러 첨부 지원은 Vulkan 필수 포맷이 아니라 장치 생성 때 조회한다.
        R16G16_SNORM = 16,
        // 모바일 · 웹 블록 압축(4x4 블록). 쿠킹한 형식 변형(`TextureFormatFamily`)만 쓴다. 장치 지원은 `IRHIDevice::supportsTextureFormat` 이 답한다 — DX11 · DX12 에는 없다.
        ASTC_4x4_UNORM   = 17, ///< 16 B/블록, LDR RGBA
        ETC2_RGBA8_UNORM = 18, ///< 16 B/블록, ETC2 RGB + EAC 알파
        EAC_R11_UNORM    = 19, ///< 8 B/블록, 단일 채널
        EAC_RG11_UNORM   = 20, ///< 16 B/블록, 2채널(노멀맵)
        /// @brief 32비트 부동소수점 RGBA(16 B). `R32G32B32_FLOAT` 텍스처를 그 형식이 없는 장치(모바일 Vulkan · WebGPU)에 올릴 때 펴는 형식이다(`Texture2D::expandToFourChannels`).
        R32G32B32A32_FLOAT = 21,
        /// @brief 16비트 부동소수점 RG(4 B) — 화면 속도(SceneVelocity) · 화면 왜곡 오프셋(SceneDistortion). 셰이더는 `.rg` 가 실수다.
        R16G16_FLOAT = 22,
        /// @brief 10비트 RGB + 2비트 알파 정규화(4 B) — HDR10 스왑체인 백버퍼(`RHIColorSpace::HDR10ST2084`). 비트 배치는 R 이 낮은 자리다(DXGI R10G10B10A2 · Vulkan A2B10G10R10_PACK32 · GL RGB10_A2 · WebGPU RGB10A2Unorm).
        R10G10B10A2_UNORM, // 23 — 앞 열거자 다음 번호(번호 리터럴은 린트 기준선이 늘리지 않게 막는다)
        // sRGB 짝(24 ~ 31). 바이트는 짝과 같고, 샘플러가 sRGB 에서 선형으로 풀어 읽는다. 짝과 판정은 `RHIFormatInfo::toLinear` · `toSRGB` · `isSRGB` 가 표에서 읽는다.
        // 색 공간은 텍스처마다 다른 값이라 형식이 나른다(임포트 규칙 `_bSRGB` 가 DDS 에 _SRGB 번호를 쓴다). DXGI · Vulkan · WebGPU 의 형식별 sRGB 짝과 같은 모양이다.
        R8G8B8A8_UNORM_SRGB,   ///< 8비트 RGBA, sRGB 부호화
        B8G8R8A8_UNORM_SRGB,   ///< 8비트 BGRA, sRGB 부호화
        BC1_UNORM_SRGB,        ///< BC1, sRGB 색
        BC2_UNORM_SRGB,        ///< BC2, sRGB 색
        BC3_UNORM_SRGB,        ///< BC3, sRGB 색
        BC7_UNORM_SRGB,        ///< BC7, sRGB 색
        ASTC_4x4_UNORM_SRGB,   ///< ASTC 4x4 LDR, sRGB 색
        ETC2_RGBA8_UNORM_SRGB, ///< ETC2 RGB + EAC 알파, sRGB 색
        Count,                 ///< 형식 수. 공통 · 백엔드 형식 표(`EnumArray::makeKeyed`)의 크기다. 새 형식은 이 앞에 잇는다
    };

    /**
     * @enum RHIColorSpace
     * @brief 스왑체인이 화면에 내는 색 공간입니다. 백버퍼 포맷은 이 값에서 정한다(`RHISwapChainDesc::getFormatFor` — 둘을 따로 받지 않아 맞지 않는 짝을 만들 수 없다).
     * @details 화면 출력 설정(`DisplayOutputDesc::_colorSpace` · `-gv_displayOutput`)도 이 값을 그대로 든다. 능력 비트는 `makeColorSpaceBit` 다.
     *          DXGI `DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709` · `G2084_NONE_P2020` · `G10_NONE_P709`, Vulkan `VK_COLOR_SPACE_SRGB_NONLINEAR_KHR` · `HDR10_ST2084_EXT` · `EXTENDED_SRGB_LINEAR_EXT` 자리다.
     */
    ENUM()
    enum class RHIColorSpace : uint8
    {
        SRGBNonLinear,      ///< sRGB 비선형(지금 그림) — 백버퍼는 EngineConfig `_rhi._backBufferFormat`(RGBA8 · BGRA8)
        HDR10ST2084,        ///< BT.2020 원색 + PQ(ST 2084) — 백버퍼 R10G10B10A2_UNORM
        ExtendedSRGBLinear, ///< scRGB(선형 Rec.709, 1.0 = 80 nits) — 백버퍼 R16G16B16A16_FLOAT
        Count,              ///< 색 공간 수(백엔드 변환 표의 크기)
    };

    /** @brief 색 공간 @p colorSpace 의 능력 비트입니다(`RHICapabilities::_displayOutputSupport`). */
    constexpr uint8 makeColorSpaceBit( RHIColorSpace colorSpace )
    {
        return EnumUtil::bit<uint8>( colorSpace );
    }

    /**
     * @enum RHIQueueKind
     * @brief 패스가 도는 GPU 큐입니다. 파이프라인 XML 의 `_queue` 가 이 이름을 적습니다(언리얼 `ERDGPassFlags::AsyncCompute` 자리).
     * @details AsyncCompute 는 능력 `RHICapabilities::_bAsyncCompute` 가 있는 백엔드에서만 따로 돈다. 없으면 그래픽스 큐에서 같은 순서로 돈다(능력 표가 정한 길).
     */
    ENUM()
    enum class RHIQueueKind : uint8
    {
        Graphics,     ///< 그래픽스(DIRECT) 큐입니다. 기본값입니다.
        AsyncCompute, ///< 비동기 컴퓨트 큐입니다. 컴퓨트만 기록할 수 있습니다(드로우 · 렌더 타깃 상태 없음).
    };

    /**
     * @enum RHIBufferUsage
     * @brief 범용 GPU 버퍼의 용도 플래그입니다(createBuffer).
     */
    ENUM( Flags )
    enum class RHIBufferUsage : uint8
    {
        None            = 0,
        Vertex          = BitUtil::bit( 0 ),
        Index           = BitUtil::bit( 1 ),
        Constant        = BitUtil::bit( 2 ),
        Structured      = BitUtil::bit( 3 ),
        UnorderedAccess = BitUtil::bit( 4 ),
        ShaderResource  = BitUtil::bit( 5 ),
        IndirectArgs    = BitUtil::bit( 6 ),
        Raw             = BitUtil::bit( 7 ), ///< 바이트 주소 / RAW UAV (DX11 DRAWINDIRECT_ARGS 호환)
    };

    /**
     * @enum RHIBufferState
     * @brief transitionBuffer 배리어에 쓰는 논리 버퍼 상태입니다.
     */
    ENUM()
    enum class RHIBufferState : uint32
    {
        Common           = 0,
        ShaderResource   = 1,
        UnorderedAccess  = 2,
        IndirectArgument = 3,
        CopyDestination  = 4,
        VertexOrConstant = 5,
        Index            = 6,
        CopySource       = 7, ///< `IRHICommandList::copyBufferToReadback` 의 원본. 복사가 끝나면 쓰던 상태로 되돌린다
        Count,                ///< 상태 수. 백엔드의 상태 표(`EnumArray::makeKeyed`) 크기를 맞춘다
    };

    /**
     * @enum RHITextureState
     * @brief `IRHICommandList::transitionTextures` 가 텍스처를 옮길 논리 상태입니다. 뜻은 같은 이름의 단일 함수(`prepareTextureFor*`)와 같다.
     */
    ENUM()
    enum class RHITextureState : uint8
    {
        ShaderResource  = 0, ///< 샘플링(`transitionTextureToShaderRead`) — 깊이면 깊이 읽기 전용
        RenderTarget    = 1, ///< 컬러 또는 깊이 첨부(`transitionTextureToRenderTarget`) — `kRHIBackBufferTexture` 는 스왑체인, 핸들 0 은 오류
        UnorderedAccess = 2, ///< 컴퓨트 RW 텍스처(`transitionTextureToUnorderedAccess`)
        Count,               ///< 상태 수. 백엔드의 상태 표(`EnumArray::makeKeyed`) 크기를 맞춘다
    };

    /**
     * @enum RHIPrimitiveTopology
     * @brief 프리미티브 토폴로지입니다.
     */
    ENUM()
    enum class RHIPrimitiveTopology
    {
        TriangleList, ///< 삼각형 리스트
        LineList,     ///< 선 리스트
        PointList,    ///< 점 리스트
        PatchList3,   ///< 제어점 셋의 패치 리스트(헐 · 도메인 스테이지가 있는 파이프라인)
        Count,        ///< 토폴로지 수(백엔드 변환 표의 크기)
    };

    /**
     * @enum RHIRenderPassLoadOp
     * @brief 렌더 패스를 시작할 때 첨부를 어떻게 읽을지 정합니다.
     */
    ENUM()
    enum class RHIRenderPassLoadOp : uint32
    {
        Clear,    ///< 기존 데이터를 지운다.
        Load,     ///< 기존 데이터를 유지한다.
        DontCare, ///< 이전 내용을 무시한다(최적화).
        Count,    ///< 동작 수(백엔드 변환 표의 크기)
    };

    /**
     * @enum RHIRenderPassStoreOp
     * @brief 렌더 패스를 마칠 때 첨부를 어떻게 저장할지 정합니다.
     * @details `DontCare` 는 내용을 보장하지 않겠다는 약속이다. DX12 · Vulkan 은 실제로 버리고, DX11 · GL 은 할 일이 없어 그대로 둔다 — 읽는 패스가 없을 때만 적을 수 있다(`RenderPipelineAsset::validate`).
     */
    ENUM()
    enum class RHIRenderPassStoreOp : uint32
    {
        Store,    ///< 최종 결과를 메모리에 저장한다.
        DontCare, ///< 결과를 보존하지 않는다.
        Count,    ///< 동작 수(백엔드 변환 표의 크기)
    };

    /**
     * @enum RHITextureDimension
     * @brief 텍스처의 형태입니다. 세 가지 모두 2D 면(slice)을 겹친 것이고, 면 수와 셰이더가 보는 뷰만 다릅니다.
     *        D3D 의 Texture2D + ArraySize, TEXTURECUBE 와 같으며, 그래서 텍스처를 만드는 함수는 `createTexture` 하나입니다.
     * @details 면 하나는 렌더 패스의 타깃(`RHIRenderPassInfo::_arrColorTargetSlice`, `_depthTargetSlice`)이 될 수 있고, 업로드와
     *          읽기도 면 단위로 한다(`RHITextureUploadDesc::_arraySlice`, `submitTextureReadback` 의 slice). 셰이더에 바인딩하는
     *          bindless 등록은 아직 Texture2D 만 받는다. 배열이나 큐브 뷰를 읽는 셰이더 테이블이 생기면 넓힌다(점광 그림자).
     */
    ENUM()
    enum class RHITextureDimension : uint8
    {
        Texture2D = 0,  ///< 면 하나
        Texture2DArray, ///< 면 `_arraySize` 개
        TextureCube,    ///< 면 6개(+X, −X, +Y, −Y, +Z, −Z 순서이며 D3D, Vulkan, GL 과 같다)
    };

    /**
     * @enum RHISubmitResult
     * @brief 전송 제출 함수의 결과입니다.
     */
    ENUM()
    enum class RHISubmitResult : uint8
    {
        /// 검사에 걸렸거나 이 요청은 어떤 상황에서도 받을 수 없다(포맷, 범위, 데이터 크기, 잘못된 핸들, 스테이징 링과 단독 버퍼 총량 상한보다 큰 요청, 장치 손실). 이유는 로그에 있다. 다시 시도하지 않는다.
        Rejected = 0,
        Accepted = 1, ///< 받았다. 소스 메모리는 이미 복사됐다. 티켓이 유효하다.
                      /// 지금은 스테이징이 모자라지만 GPU 가 진행하면 받을 수 있다. 기다리지 않고 돌아왔으니 호출자가 다음 프레임에 다시 제출한다. 티켓은 무효다. 다시 시도해도 영원히 안 되는 요청은 `Rejected` 다.
        Busy     = 2,
    };

    /**
     * @brief 결과 여럿을 한 결과로 모읍니다. 하나라도 거절이면 `Rejected`, 아니면 하나라도 `Busy` 면 `Busy` 입니다.
     * @details 열거 값(Rejected 0 · Accepted 1 · Busy 2)의 차례는 나쁜 정도가 아니라서 크기로 견주지 않는다.
     */
    [[nodiscard]] constexpr RHISubmitResult mergeSubmitResults( RHISubmitResult lhs, RHISubmitResult rhs )
    {
        if ( lhs == RHISubmitResult::Rejected || rhs == RHISubmitResult::Rejected )
            return RHISubmitResult::Rejected;
        if ( lhs == RHISubmitResult::Busy || rhs == RHISubmitResult::Busy )
            return RHISubmitResult::Busy;
        return RHISubmitResult::Accepted;
    }

    /** @brief 열쇠가 없는 `RHIRejectedRequestCache` 의 열쇠입니다. 거절은 `reset`(장치를 놓을 때)까지 남습니다. */
    struct RHIRejectedRequestNoKey
    {
        constexpr bool operator==( const RHIRejectedRequestNoKey& ) const { return true; }
    };

    /**
     * @class RHIRejectedRequestCache
     * @brief 자원 만들기 결과(`RHISubmitResult`)의 거절을 열쇠와 함께 기억해, 같은 열쇠로 다시 만들지 않게 합니다. @p TKey 는 `==` 로 견주는 열쇠(크기 등)입니다.
     * @details 같은 요청은 다시 내도 거절된다. 만들기 실패(`ensureCapacity` 가 false)도 `Rejected` 로 적는다. 프레임마다 스스로 다시 부르는 쪽(HZB · 쿠키 아틀라스)이
     *          `canAttempt` 로 같은 열쇠의 거절을 건너뛴다. `Busy` 를 다시 내는 일은 `RHIBusyRetry` 몫이다(한 형식에 두 일을 두면 한쪽 기록을 아무도 읽지 않는다).
     *          상용 엔진은 자원 만들기 실패를 대개 치명 오류로 멈춰 같은 형식을 따로 두지 않는다. 헤더 포함 상한 때문에 결과 열거 곁(이 헤더)에 둔다.
     */
    template <typename TKey = RHIRejectedRequestNoKey>
    class RHIRejectedRequestCache
    {
    public:
        /** @brief 결과 하나를 적습니다. `Rejected` 만 기억하고, `Accepted` 는 앞서 적은 거절을 지우지 않습니다. */
        void record( RHISubmitResult result, const TKey& key = TKey{} )
        {
            if ( result != RHISubmitResult::Rejected )
                return;
            _rejectedKey = key;
            _bRejected   = SW_TRUE;
        }
        /** @brief @p key 로 시도해도 되면 true 입니다. 같은 열쇠로 거절됐으면 false 입니다. */
        [[nodiscard]] bool canAttempt( const TKey& key = TKey{} ) const { return _bRejected == SW_FALSE || ( _rejectedKey == key ) == false; }
        /** @brief 모두 지웁니다(장치를 놓을 때). */
        void reset() { *this = RHIRejectedRequestCache{}; }

    private:
        TKey  _rejectedKey{};
        uint8 _bRejected{ SW_FALSE };
    };

    /**
     * @class RHIBusyRetry
     * @brief 업로드 결과(`RHISubmitResult`)의 `Busy` 를 기억해 다음 갱신에 다시 내게 합니다. 집합이 바뀔 때만 올리는 쪽(구간 풀)이 갱신 머리에서 `consumeRetry` 로 묻는다.
     * @details `Rejected` 는 기억하지 않는다 — 다시 내도 거절되고, 다시 꾸리면 프레임마다 버퍼를 새로 만든다.
     */
    class RHIBusyRetry
    {
    public:
        /** @brief 결과 하나를 적습니다. `Busy` 만 기억합니다(갱신 한 번이 결과를 여럿 낸다). */
        void record( RHISubmitResult result )
        {
            if ( result == RHISubmitResult::Busy )
                _bRetryPending = SW_TRUE;
        }
        /** @brief `Busy` 로 미룬 일이 있으면 true 를 돌려주고 표시를 지웁니다. */
        [[nodiscard]] bool consumeRetry()
        {
            const bool bPending = _bRetryPending != SW_FALSE;
            _bRetryPending      = SW_FALSE;
            return bPending;
        }
        /** @brief 표시를 지웁니다(장치를 놓을 때). */
        void reset() { _bRetryPending = SW_FALSE; }

    private:
        uint8 _bRetryPending{ SW_FALSE };
    };
} // namespace sw
