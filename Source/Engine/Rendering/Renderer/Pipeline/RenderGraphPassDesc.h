/**
 * @file RenderGraphPassDesc.h
 * @brief 파이프라인 XML 과 렌더 패스 XML 이 함께 쓰는 패스 종류 · 첨부 · 패스 노드 서술을 정의합니다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/BitUtil.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Base/EngineSharedPCH.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Rendering/Graphics/Core/RenderState.h"
#include "Engine/Rendering/Graphics/Material/MaterialPermutation.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/View/PostProcessSettings.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraph.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct RHIAttachmentOps;
    struct RHICapabilities;
    struct ShaderSourceAsset;
    struct EngineDefaultAssets;
    struct RenderPassShaderSelection;
    struct ShaderVariableInfo;
    enum class RenderPassEngineResource : uint8;

    /**
     * @enum RenderPassExecutionMode
     * @brief 일반 풀스크린 패스의 실행 방식입니다. 파이프라인 XML 의 `_implementation` 이 적는다(블룸 다운샘플 · 피사계 심도 — 표의 실행 종류 `RenderPassExecution::GraphicsOrCompute`).
     * @details Pixel 은 풀스크린 삼각형, Compute 는 같은 셰이더 파일의 `CSMain`(그룹 공유 타일)을 출력 크기로 디스패치한다. 어느 쪽이 나은지는 측정이 정하고 XML 한 줄로 바꾼다.
     *          Compute 는 네이티브 bindless(DX12 · Vulkan)에서만 돌고, 에뮬 백엔드는 Pixel 이 돈다(능력이 정한 길).
     */
    ENUM()
    enum class RenderPassExecutionMode : uint8
    {
        Pixel,   ///< 풀스크린 삼각형(기본)
        Compute, ///< 컴퓨트 디스패치
    };

    /**
     * @enum RenderPassInputBinding
     * @brief 컴퓨트 패스(`_type="Compute"`)와 풀스크린 패스(`_type="Fullscreen"`)가 첨부를 셰이더에 거는 방식입니다. 파이프라인 XML 의 `_inputBinding` 이 적는다.
     * @details Role 은 RW 칸 셋(출력 + 입력 둘, `compute_pass.hlsli` 의 `g_ComputeInput0Index`)이고 모든 백엔드에서 돈다. Name 은 셰이더의 루트 상수를 선언 차례로 채운다 —
     *          `g_ComputeWidth` · `g_ComputeHeight` · `g_<출력>Index`(RW) · 출력이 기록 첨부면 `g_<출력>HistoryIndex`(지난 프레임, 셰이더 읽기) · 입력마다 `g_<입력>Index`(셰이더 읽기) ·
     *          `_listValue` 마다 `g_<이름>`(실수). 입력 수는 루트 상수 칸(`SW_ROOT_DWORD_COUNT`)이 정하고 깊이 형식도 읽는다. 셰이더 읽기를 번호로 하므로 네이티브 bindless(DX12 · Vulkan)에서만 돈다
     *          (유니티 Fullscreen Pass · Godot Compositor Effect 가 셰이더 프로퍼티 이름으로 텍스처를 거는 자리).
     *          풀스크린 패스는 Name 만 받는다. 크기 · 출력 칸이 없고 같은 이름들(기록 · 입력 · 값)이 루트 상수 대신 PassCB 끝 칸으로 간다 — 차례가 아니라 이름으로 맞춘다.
     */
    ENUM()
    enum class RenderPassInputBinding : uint8
    {
        Role, ///< RW 칸(출력 하나 · 입력 둘) — 모든 백엔드
        Name, ///< 선언 차례의 루트 상수(`g_<첨부 이름>Index`) — 네이티브 bindless
    };

    /**
     * @enum RenderPassCapability
     * @brief 패스가 장치에 요구하는 능력입니다. 비트 하나가 `RHICapabilities` 칸 하나이고, 파이프라인이 요구를 모두 밝힌다(`RenderPipelineDesc::_requiredCapabilities`).
     * @details 유니티 `#pragma require` · 언리얼 `ShouldCompilePermutation` 자리다. 없는 장치에서는 패스 하나를 빼고 그리지 않고 렌더러가 그 파이프라인을 고르지 않는다(`FrameRenderer`).
     *          멀티 드로우 · 그래픽스 UAV 쓰기는 엔진이 능력에 따라 길을 바꾸고(하나씩 그리기 · 메시지 채널 초기화 오류), 패스 서술이 고르는 능력이 아니라 여기 두지 않는다.
     *          네이티브 bindless 도 같은 까닭으로 없다. 이름 바인딩 패스는 에뮬에서 머티리얼 칸 띠를 빌린다. 비트 0 은 그 능력이 쓰던 자리라 비워 둔다(구운 파이프라인의 비트 값이 그대로다).
     */
    ENUM( Flags )
    enum class RenderPassCapability : uint8
    {
        None               = 0,
        GeometryStage      = BitUtil::bit( 1 ), ///< `_bGeometryStage` — `_geometryEntryPoint`
        TessellationStages = BitUtil::bit( 2 ), ///< `_bTessellationStages` — `_hullEntryPoint`
    };

    /**
     * @enum RenderPassValueSpace
     * @brief 패스 값을 적은 공간입니다. 색 채널을 적는 값은 `SRGB` 로 두고 로드가 한 번 풀어 셰이더는 늘 선형 값을 받는다(유니티 셰이더 프로퍼티 `[Gamma]` 와 같은 자리).
     */
    ENUM()
    enum class RenderPassValueSpace : uint8
    {
        Linear, ///< 적은 값 그대로(세기 · 비율 · 알파 · HDR 색)
        SRGB,   ///< 적는 색의 채널 하나(Color.h 의 적는 색 규칙)
    };

    /**
     * @struct RenderPassValue
     * @brief 이름 바인딩 패스의 이름 있는 실수 값 하나입니다(`_listValue`). 컴퓨트는 루트 상수, 풀스크린은 PassCB 의 `g_<이름>` 으로 간다(언리얼 RDG 패스 파라미터 · 유니티 머티리얼 프로퍼티 자리).
     * @details 실행은 `_resolvedValue` 만 읽는다. 적은 값 `_value` 를 셰이더에 바로 넘기면 sRGB 로 적은 색이 풀리지 않은 채 간다.
     */
    REFLECT()
    struct RenderPassValue
    {
        REFLECT_BODY();
        PROPERTY( Required, InheritKey )
        string _name;

        PROPERTY()
        float32 _value{ 0.0f };

        PROPERTY()
        RenderPassValueSpace _space{ RenderPassValueSpace::Linear };

        /** @brief PassCB 칸 이름 `g_<이름>` 입니다 — 로드가 한 번 intern 한다(풀스크린 실행이 프레임마다 이 열쇠로 값을 건다). */
        hashed_string _resolvedConstant;
        /** @brief 셰이더에 넘기는 선형 값입니다. 로드가 `_space` 에 따라 한 번 푼다. */
        float32 _resolvedValue{ 0.0f };
    };

    /**
     * @struct RenderPassInputRoleOverride
     * @brief 패스 입력 하나를 이 패스에서 어느 역할(셰이더 칸 `g_<역할>Index` · `SW_EMULATION_SLOT_<역할>`)로 걸지 적습니다(`RenderGraphPassDesc::_listInputRole`).
     * @details 첨부의 `_role` 은 기본값이고 이 칸이 그 패스에서만 덮는다. 같은 텍스처를 앞 패스는 출력으로, 다음 패스는 원본(SourceColor)으로 읽는 다단 체인(블룸 피라미드)이 쓴다.
     *          언리얼 RDG 는 패스 파라미터 구조체의 멤버가, 유니티 RenderGraph 는 `SetTexture` 의 셰이더 프로퍼티 이름이 이 자리다. 텍스처 이름은 바인딩을 정하지 않는다.
     *          파생 값(`g_SourceTexel`)은 걸린 역할을 따라 그 첨부의 크기로 채워진다(`FrameGraphExecutor::registerPassTexture`).
     */
    REFLECT()
    struct RenderPassInputRoleOverride
    {
        REFLECT_BODY();
        /// 덮을 입력 이름입니다. 같은 패스의 `_listInput` 에 있어야 한다(검증).
        PROPERTY( Required, InheritKey )
        hashed_string _input;

        /// 이 패스에서 걸 역할 이름입니다(`RenderPassInputSignature::tryParseAttachmentRole` 이 아는 글).
        PROPERTY( Required )
        string _role;
    };

    /**
     * @enum RenderResolutionSpace
     * @brief 첨부가 사는 해상도 공간입니다 — 시간 업스케일(TAAU) 앞의 렌더 해상도와 뒤의 출력 해상도(언리얼 1 차 · 2 차 화면 배율, `ScreenPercentage` 앞 · 뒤).
     * @details 파이프라인 XML 이 첨부마다 선언한다(`RenderPassAttachment::_resolutionSpace`). 렌더 공간은 장면(G버퍼 · 깊이 · 속도 · 조명), 출력 공간은 TAA 가 키운 색과 그 뒤 후처리다.
     *          시간 업스케일을 쓰지 않으면(`RenderSettings::_temporalUpscaleRenderScale` 1 · TAA 없는 파이프라인) 두 공간이 같은 크기라 지금까지와 같은 그림이다.
     *          출력 공간 패스가 렌더 공간 첨부(깊이 · 속도)를 읽는 것은 UV 로 읽어 된다 — 두 공간의 사각형 비율이 같다(`FrameViewTarget::updateViewRect`).
     */
    ENUM()
    enum class RenderResolutionSpace : uint8
    {
        Render, ///< 렌더 해상도(장면 패스 · TAA 의 입력) — 기본
        Output, ///< 출력 해상도(TAA 출력과 그 뒤 후처리 · 톤맵)
    };

    /**
     * @brief 파이프라인 출력에 쓰는 예약어입니다. 디바이스가 주는 백버퍼를 가리킵니다.
     * @details `_listAttachment` 에 선언되지 않는 유일한 출력이라 검증에서 예외로 다룬다.
     */
    inline constexpr const utf8* kSwapchainOutputName = "Swapchain";

    /**
     * @enum RenderHistoryBlend
     * @brief 기록 첨부(`RenderPassAttachment::_history`)를 쓰는 패스가 지난 기록을 섞는 방식입니다. 사진 앞 정착이 어느 조건으로 그 기록을 기다리는지가 이것으로 정해진다.
     * @details 언리얼은 기법마다(TAA · 볼륨 구름) 기록 비율과 컷 처리를 따로 두고, 렌더 정착은 이 저장소의 자동화 몫이라 기록마다 조건을 고르게 했다.
     */
    ENUM()
    enum class RenderHistoryBlend : uint8
    {
        None = 0, ///< 기록 없음
        /// 패스가 정한 고정 비율로 지난 기록을 섞는다(볼륨 구름 · 볼륨 안개). 패스가 비율을 적고(`FrameGraphExecutor::declarePassHistoryWeight`) 정착 조건 `RenderHistoryConvergence` 가 첫 표본의 남은 몫을 기다린다
        FixedWeight,
        /// 비율이 픽셀마다 바뀐다(TAA, 이웃 범위로 자른다). 정착은 지터 패스의 조건 `RenderTemporalAccumulation`(정지 프레임 · 지터 위상)이 보므로 쓰는 패스가 `_bTemporalJitter` 여야 한다(검증)
        Adaptive,
        /// 일부러 남기는 잔상(피드백 효과)이다. 다다를 그림이 없어 정착이 기다리지 않는다
        Feedback,
    };

    /// @brief 렌더 패스 어태치먼트 하나(이름, 포맷, 첫 사용의 로드 · 저장 동작, 초기값)입니다.

    REFLECT()
    struct RenderPassAttachment
    {
        REFLECT_BODY();

        /// 첨부 이름입니다. 실행이 그래프 자원을 찾는 열쇠와 같은 형식(대소문자 무시)이라 검증 · 실행의 비교가 한 규칙이다.
        PROPERTY( Required, InheritKey )
        hashed_string _name;

        PROPERTY()
        RHIFormat _format{ RHIFormat::R8G8B8A8_UNORM };

        /**
         * @brief 사용자 설정 `graphics.compactColorBuffers` 를 켜면 `_format` 대신 쓰는 좁은 형식입니다. Unknown(기본)이면 늘 `_format` 입니다.
         * @details 타일 GPU 는 색 첨부의 바이트가 곧 대역 · 전력이다(HDR 장면 색 RGBA16F 8 바이트 → R11G11B10 4 바이트. 유니티 URP 의 HDR 정밀도 32 비트 · Godot Mobile 의 10 비트 버퍼).
         *          화질이 달라지므로 플랫폼 분기가 아니라 설정이고 플랫폼 차이는 그 설정의 기본값에만 있다. 로드가 이 형식으로 쓴 판을 함께 짓고 검사한다
         *          (`RenderPipelineAsset::getCompactColorVariant`) — 한 패스의 MRT · 리졸브처럼 형식이 같아야 하는 짝이 어긋나면 로드 오류다.
         */
        PROPERTY()
        RHIFormat _compactFormat{ RHIFormat::Unknown };

        PROPERTY( Color )
        float4 _clearColor = { 0.1f, 0.2f, 0.3f, 1.0f };

        PROPERTY()
        float32 _clearDepth{ 1.0f }; ///< 깊이 첨부를 지우는 값

        /**
         * @brief 프레임에 이 첨부를 처음 여는 패스의 로드 동작입니다. 그 뒤의 패스는 앞 패스가 쓴 것을 읽는다(`Load`).
         * @details `DontCare` 는 패스가 모든 픽셀을 다시 쓸 때, `Load` 는 지난 프레임 내용을 이어 쓸 때 고른다(언리얼 RDG 의 ERenderTargetLoadAction, 유니티 RenderBufferLoadAction).
         */
        PROPERTY()
        RHIRenderPassLoadOp _loadOp{ RHIRenderPassLoadOp::Clear };

        /** @brief 이 첨부를 여는 패스의 저장 동작입니다. `DontCare` 는 이 첨부를 쓰는 패스가 하나이고 읽는 패스가 없을 때만 받습니다(검증). */
        PROPERTY()
        RHIRenderPassStoreOp _storeOp{ RHIRenderPassStoreOp::Store };

        /**
         * @brief 이 첨부가 패스에 바인딩될 때의 역할입니다(`RenderPassInputSignature::tryParseAttachmentRole` 이 아는 `EngineTextureRole` 이름). 모든 첨부가 적고, 가공 중간 색(톤맵 · 블룸 단계)은 `SourceColor` 다.
         * @details 역할을 이름 · 포맷으로 짐작하면 첨부 이름을 바꿀 때 입력 계약이 말없이 깨진다(역할을 적지 않은 깊이는 장면 깊이로 걸렸다).
         *          언리얼 RDG 는 패스 파라미터 구조체의 멤버로, 유니티 RenderGraph 는 셰이더 프로퍼티 이름으로 텍스처를 바인딩해 텍스처 이름이 바인딩을 정하지 않는다.
         *          여기서는 첨부가 역할을 선언하고 이름은 파이프라인이 짓는다. 로드가 `_resolvedRole` 로 한 번 푼다.
         */
        PROPERTY( Required )
        string _role;

        /**
         * @brief 첨부 크기는 프레임 크기를 이 값으로 나눈 값(올림)입니다. 1(기본)부터 `kMaxResolutionDivisor` 까지의 2 의 거듭제곱만 받습니다(`RenderPipelineAsset::validate`).
         * @details 반해상도 후처리(블룸, SSAO)처럼 프레임보다 작게 그려도 되는 타깃용이다(언리얼 RDG 에서 텍스처 Extent 를 뷰 크기의
         *          분수로 잡는 것에 해당한다). 한 패스의 출력(컬러, 깊이)은 모두 같은 나눗수여야 한다. 렌더 패스의 타깃은 크기가 같아야 하기 때문이다.
         *          패스는 출력 첨부의 크기로 뷰포트를 잡고, 입력은 UV 로 읽으므로 크기가 달라도 된다(선형 샘플러가 늘리고 줄인다).
         */
        PROPERTY()
        uint32 _resolutionDivisor{ 1 };
        PROPERTY()
        uint8 _clearStencil{ 0 }; ///< 깊이 · 스텐실 첨부를 지우는 스텐실 값

        /**
         * @brief 이 첨부가 사는 해상도 공간입니다(기본 렌더). TAA 출력과 그 뒤 후처리 색은 `Output` 으로 적는다 — 시간 업스케일이 켜지면 출력 해상도로 만들어진다.
         * @details 검증(`RenderPipelineAsset::validate`): 한 패스의 출력은 같은 공간이고, 원본(SourceColor)을 읽는 패스는 원본과 같은 공간에 쓴다 — 렌더 → 출력으로 넘기는 것은
         *          시간 누적의 기준 패스(`RenderGraphPassDesc::_bTemporalJitter` — TAA)만이다. 나눗수는 그 공간의 크기를 나눈다.
         */
        PROPERTY()
        RenderResolutionSpace _resolutionSpace{ RenderResolutionSpace::Render };

        /**
         * @brief 고정 픽셀 크기입니다(가로 · 세로를 함께 적는다). 0 이면 프레임 크기를 `_resolutionDivisor` 로 나눈 크기다.
         * @details 화면과 상관없는 타깃(LUT · 작은 분석 타깃)용이다(언리얼 `FRDGTextureDesc::Extent` · 유니티 `TextureDesc` 의 고정 크기). 고정 크기 첨부는 나눗수 · 해상도 공간을 받지 않고
         *          (렌더 배율 · 동적 해상도가 바꾸지 않는다) 앨리어싱에 들지 않는다. 그림자 맵(ShadowMap · LocalShadowMap 역할)은 크기를 렌더 설정이 정해 적을 수 없다(검증).
         */
        PROPERTY()
        uint32 _width{ 0 };

        PROPERTY()
        uint32 _height{ 0 };

        /**
         * @brief 텍셀 하나의 샘플 수입니다(기본 1). `kMultisampleCount`(4)를 적으면 멀티샘플 첨부(MSAA)다. 한 패스가 여는 첨부는 샘플 수가 모두 같아야 하고 PSO 도 이 값을 따른다.
         * @details 셰이더는 멀티샘플 첨부를 읽지 못한다. `SceneColorCopy` 패스로 단일 샘플 첨부에 푼 뒤 읽는다. 기록 · 그림자 맵 · RW 로 쓰는 첨부에는 적을 수 없다(검증).
         *          언리얼 포워드 셰이딩의 `r.MSAACount` · 유니티 URP 의 Anti Aliasing(MSAA) 자리다.
         */
        PROPERTY()
        uint32 _sampleCount{ 1 };

        /**
         * @brief 프레임을 넘어 지난 프레임 내용의 복사본(기록)을 뷰마다 두고, 패스가 그 기록을 섞는 방식을 고른다(언리얼 `FTemporalAAHistory` · 유니티 `RTHandle` 기록 자리). None(기본)이면 기록이 없다.
         *        시간 누적 패스(TAA · VolumetricClouds)의 출력은 None 이 아니어야 한다(검증).
         * @details 기록은 출력과 같은 크기 · 형식의 텍스처 하나를 더 잡는다. 메모리 예산에 든다는 것을 데이터가 말한다. 이 첨부를 쓰는 패스는 하나이고(검증) 그 패스가 끝에 출력을 기록으로 복사한다.
         *          패스 종류와 상관없이 칸 하나로 붙는다(`FrameViewTarget::_listAttachmentHistory`, 그래프 자원 `<첨부>History`).
         *          기록을 두려면 섞는 방식을 함께 골라야 하므로, 새 기록이 사진 앞 정착 조건에서 말없이 빠지지 않는다.
         */
        PROPERTY()
        RenderHistoryBlend _history{ RenderHistoryBlend::None };

        /** @brief `_role` 을 푼 역할입니다. XML 로드 시 RenderPipelineAsset 가 채운다(직렬화 대상이 아니다). 모르는 글이면 Invalid 이고 로드가 거절한다. */
        EngineTextureRole _resolvedRole{ EngineTextureRole::Invalid };

        /**
         * @brief `_clearColor` 를 sRGB 로 적은 배경색으로 보고, 선형 장면 색을 담는 첨부(톤맵 · 화면 부호화 앞)를 지울 때 선형으로 풀어 쓴다(`getOps`).
         * @details 적는 색 규칙(`Color`)의 파이프라인 쪽 경계다. 유니티 URP 가 카메라 배경색(sRGB)을 선형 색 타깃을 지울 때 푸는 자리다.
         *          끈 첨부는 적은 값 그대로 지운다: 데이터 첨부(노멀 · 속도 · 마스크)와 이미 화면 신호(sRGB)를 담는 톤맵 뒤 첨부(TonemapColor 류)다.
         *          백버퍼 클리어 색은 첨부가 아니라 파이프라인 칸 `RenderPipelineDesc::_backBufferClearColor` 다(화면 신호라 풀지 않는다).
         */
        PROPERTY()
        uint8 _bClearColorSRGB : 1;
        /**
         * @brief 한 렌더 패스 묶음 안에서만 사는 첨부입니다. 여는 패스가 모두 이어 그리는 사슬(`RenderGraphPassDesc::_bSuspendRenderPass`)이고 뒤에 읽는 쪽이 없다. XML 로드 시 RenderPipelineAsset 가 채운다(직렬화 대상이 아니다).
         * @details 타일 GPU 는 이 첨부를 타일 메모리에만 둔다(`isMemoryless`, Vulkan TRANSIENT_ATTACHMENT + LAZILY_ALLOCATED, 언리얼 TexCreate_Memoryless · 유니티 RenderTextureMemoryless).
         */
        uint8                  _bRenderPassLocal : 1;
        [[maybe_unused]] uint8 _reservedFlags    : 6;

        /** @brief 기록 없는 첨부로 만듭니다(깃발 칸은 비트필드라 생성자가 정한다). */
        RenderPassAttachment() noexcept
            : _bClearColorSRGB{ SW_FALSE }
            , _bRenderPassLocal{ SW_FALSE }
            , _reservedFlags{ 0 }
        {
        }

        /** @brief 첨부를 만들고 여는 데 쓰는 값들입니다. `_bClearColorSRGB` 면 클리어 색을 선형으로 풀어 담는다. */
        [[nodiscard]] SW_API RHIAttachmentOps getOps() const;

        /** @brief 기록을 두는 첨부(`_history` 가 None 이 아님)면 true 입니다. */
        [[nodiscard]] bool hasHistory() const { return _history != RenderHistoryBlend::None; }
        /** @brief 깊이 형식 첨부면 true 입니다. */
        [[nodiscard]] bool isDepth() const;
        /** @brief 고정 크기 첨부(`_width` · `_height`)면 true 입니다. */
        [[nodiscard]] bool isFixedSize() const { return _width != 0 || _height != 0; }
        /** @brief 멀티샘플 첨부(`_sampleCount` 가 1 보다 큼)면 true 입니다. 셰이더 읽기 · 기록 · 나눠 쓰기를 받지 않는다. */
        [[nodiscard]] bool isMultisample() const { return _sampleCount > 1; }
        /** @brief 그림자 아틀라스(방향광 · 점광 스폿 — 깊이와 모멘트 맵)면 true 입니다. 크기는 화면이 아니라 그림자 맵 해상도 설정이 정한다. */
        [[nodiscard]] bool isShadowAtlas() const { return _resolvedRole == EngineTextureRole::ShadowMap || _resolvedRole == EngineTextureRole::LocalShadowMap || _resolvedRole == EngineTextureRole::ShadowMoment; }
        /**
         * @brief 이 첨부를 메모리 없는 텍스처(타일 메모리만, 셰이더 읽기 · 복사 없음)로 만들면 true 입니다. 한 묶음 안에서만 살고(`_bRenderPassLocal`) 장치에 지연 할당 메모리가 있을 때다.
         * @details 그 밖의 장치는 보통 텍스처다. 묶음이 기록에서 끊겨도 앞 패스의 저장 동작(Store)이 내용을 지켜 그림은 같다. 그때만 드라이버가 메모리를 잡는다.
         */
        [[nodiscard]] bool isMemoryless( bool bLazilyAllocatedMemory ) const { return bLazilyAllocatedMemory && _bRenderPassLocal != SW_FALSE; }

        /** @brief 나눗수(`_resolutionDivisor`)가 받는 값인지 반환합니다(상한 `kMaxResolutionDivisor` 안의 2 의 거듭제곱). */
        [[nodiscard]] static constexpr bool isSupportedResolutionDivisor( uint32 divisor );
    };

    /**
     * @brief 프레임 그래프의 자원 하나(이름, 수명 종류)입니다. 파이프라인 XML 의 `_listResource` 원소입니다.
     * @details 첨부가 아닌 자원, 곧 서브시스템이 가진 버퍼(인스턴스 · 라이트 · 컬링 결과)와 프레임을 넘는 히스토리(깊이 히스토리 · 가림 타일 · 입자 상태 · 프로브)의 이름이다.
     *          프레임 패스가 이 이름으로 읽기 · 쓰기를 선언하면 그래프가 순서를 정한다. 그래프는 버퍼를 만들지 않는다(주인은 서브시스템이다 — 언리얼 RDG 의 외부 버퍼 등록과 같다).
     *          `_type` 는 Persistent 또는 External 이다(Transient 는 첨부의 몫이라 검증이 막는다).
     *          `_viewable` 은 버퍼(기본) · 텍스처다 — 패스의 입력 · 출력이 그것과 함께 접근을 정한다(`RenderPipelineAsset::makeFramePassAccesses`, 언리얼 RDG 의 버퍼 · 텍스처 등록이 나뉜 것과 같다).
     */
    REFLECT()
    struct RenderGraphResourceDesc
    {
        REFLECT_BODY();
        /// 그래프가 자원을 찾는 열쇠와 같은 형식이다(대소문자 무시). 패스의 입력 · 출력 · 규칙 밖 접근 목록과 해시로 견준다.
        PROPERTY( InheritKey )
        hashed_string _name;

        PROPERTY()
        RenderGraphResourceType _type{ RenderGraphResourceType::External };

        PROPERTY()
        RHIViewableType _viewable{ RHIViewableType::Buffer };
    };

    /** @brief 첨부 나눗수의 상한입니다. 가장 큰 쓰임은 블룸 피라미드의 여섯째 단계(1/64, 언리얼 블룸 6 단계 · Godot Glow 깊이)다. */
    inline constexpr uint32 kMaxResolutionDivisor = 64u;

    constexpr bool RenderPassAttachment::isSupportedResolutionDivisor( uint32 divisor )
    {
        return 1u <= divisor && divisor <= kMaxResolutionDivisor && ( divisor & ( divisor - 1u ) ) == 0u;
    }

    /**
     * @brief 렌더 파이프라인 그래프 안의 패스 노드 하나입니다.
     * @details 그래프 연결(입력과 출력)과 PSO 설정(셰이더, 진입점, 렌더 상태, 퍼뮤테이션)을 담는다. 렌더 상태의 칸은 기반 `FixedRenderState` 이고 머티리얼과 같은 형식이다.
     *          여기 적힌 값이 곧 실행되는 값이다(`FramePSOManager::applyPassRenderState`) —
     *          코드를 고치지 않고 데이터로 패스를 바꾼다. 패스 실행이 받아 줄 수 없는 조합(깊이를 붙이지 않는 패스의 깊이 테스트 등)은 무시하지 않고 읽기 오류다(`RenderPipelineAsset::validate`).
     */
    REFLECT()
    struct SW_API RenderGraphPassDesc : public FixedRenderState
    {
        REFLECT_BODY();

        /** @brief `kSwapchainOutputName` 의 첨부 이름 형식입니다. 출력 목록(`RenderGraphPassDesc::_listOutput`)과 같은 규칙(대소문자 무시)으로 견주고, 프레임마다 intern 하지 않는다. */
        static const hashed_string& getSwapchainOutputName()
        {
            static const hashed_string s_name{ kSwapchainOutputName };
            return s_name;
        }

        /// 패스 이름입니다. 그래프 노드 · PSO 의 열쇠와 같은 형식이라(대소문자 무시) 프레임마다 intern 하지 않고, 로그 · GPU 표지 · 프로파일 구간은 적은 철자(`c_str` · `view`)를 그대로 쓴다.
        PROPERTY( Required, InheritKey )
        hashed_string _name;

        /**
         * @brief 패스 종류의 이름입니다(종류 표 `RenderPassTypeTable` 의 줄 이름, 대소문자 무시). 디스패치와 PSO 생성이 같은 이름으로 그 줄을 찾는다(`RenderPassTypeInfo::find`).
         * @details 열거가 아니라 이름이라 종류를 더할 때 고치는 곳이 표의 줄 하나다. 표에 없는 이름 · 빈 이름은 로드 오류다(`RenderPipelineAsset::validate`).
         */
        PROPERTY()
        hashed_string _type;

        /// 입력 · 출력 · 깊이 첨부 이름은 실행 열쇠와 같은 `hashed_string`(대소문자 무시)이다. `string` 이면 검사마다 `==` 와 대소문자 무시가 섞여 검증을 지난 `Foo` · `foo` 가 실행에서 한 첨부가 된다.
        PROPERTY()
        vector<hashed_string> _listInput;

        /** @brief 이 패스에서 입력의 역할을 덮는 목록입니다(`RenderPassInputRoleOverride`). 적지 않은 입력은 첨부 선언의 역할로 걸린다. 역할 바인딩 뷰 패스만 받는다(검증). */
        PROPERTY()
        vector<RenderPassInputRoleOverride> _listInputRole;

        PROPERTY()
        vector<hashed_string> _listOutput;

        /**
         * @brief 입력 · 출력 규칙(버퍼 입력 = SRV, 출력 = UAV, `RenderPipelineAsset::makeFramePassAccesses`) 밖의 접근입니다. 프레임 패스만 적는다(검증). 이름은 `_listResource` 의 버퍼다.
         * @details 간접 인자(그리기 · 디스패치가 읽는 인자 버퍼), 복사 원본, 복사 대상. 한 이름은 한 패스에서 한 접근이다(입출력과 겹치면 로드 오류 — 언리얼 RDG 패스 파라미터의 접근 하나).
         */
        PROPERTY( Alias = "_listIndirectArgs" ) // keep-old-name
        vector<hashed_string> _listIndirectArgument;

        PROPERTY()
        vector<hashed_string> _listCopySource;

        PROPERTY()
        vector<hashed_string> _listCopyDestination;

        /**
         * @brief 이 패스가 바인딩할 뎁스 첨부 이름입니다. 비어 있으면 뎁스 없이 엽니다.
         * @details 패스 타입마다 코드에 박으면("GBuffer 면 SceneDepth") "이 패스는 일부러 뎁스를 쓰지 않는다" 를
         *          표현할 방법이 없어, DepthPrepass 를 넣거나 빼는 구성을 바꾸려면 엔진 코드를 고쳐야 한다.
         *          선언으로 두면 파이프라인 XML 만으로 바뀐다.
         * @note 읽기와 쓰기 여부는 `_listInput` 과 `_listOutput` 이 따로 말해 준다. Transparent 는 SceneDepth 를
         *       입력으로 읽으면서 뎁스로 바인딩한다(테스트만 하고 쓰지 않는다). 그래서 출력에서
         *       유추하지 않고 별도 필드로 둔다.
         */
        PROPERTY()
        hashed_string _depthAttachment;

        /** @brief `_depthAttachment` 가 선언한 첨부의 번호(`RenderPipelineDesc::_listAttachment` 자리)입니다. 깊이 첨부가 없으면 비어 있다. XML 로드 시 RenderPipelineAsset 가 채웁니다. */
        optional<uint32> _resolvedDepthIndex{};

        /**
         * @brief `_listOutput` 가운데 선언한 첨부(컬러 · 깊이)의 번호입니다(선언 밖 이름 — 스왑체인 — 은 빠진다). XML 로드 시 RenderPipelineAsset 가 채웁니다.
         * @details 뷰마다 프레임마다 도는 패스 고르기(`FrameViewResources::applyViewPassSelection`)가 이름으로 선언 목록을 훑지 않고 번호로 칸을 읽는다.
         */
        vector<uint32> _listResolvedOutputIndex;

        /**
         * @brief 해석한 첨부 하나(이름, 역할)입니다. 입력 목록과 컬러 출력 목록이 같은 구조를 씁니다.
         * @details 역할은 입력이면 패스의 `_listInputRole`, 없으면 첨부가 선언한 역할(`RenderPassAttachment::_resolvedRole`)이다.
         */
        struct ResolvedAttachment
        {
            hashed_string _attachment;
            /// @brief 첨부가 기록을 둘 때(`RenderPassAttachment::_history`) 그 기록의 그래프 자원 이름(`<첨부>History`)입니다. 비면 기록이 없다. 출력이면 이 패스가 끝에 기록으로 복사한다.
            hashed_string _historyResource;
            /// @brief 그 기록의 섞는 방식입니다(`RenderPassAttachment::_history` 그대로, 기록이 없으면 None). 뷰 기록이 옮겨 사진 앞 정착이 읽는다.
            RenderHistoryBlend _historyBlend{ RenderHistoryBlend::None };
            EngineTextureRole  _role{ EngineTextureRole::Invalid };
            /// @brief 이름 바인딩 풀스크린 패스가 이 첨부의 번호를 적는 PassCB 칸(입력 `g_<첨부>Index`, 기록 있는 출력 `g_<첨부>HistoryIndex`)입니다. 다른 패스는 비어 있다.
            hashed_string _indexConstant;
            /// @brief 선언한 첨부의 번호(`RenderPipelineDesc::_listAttachment` 자리)입니다. 선언 밖 이름이면 비어 있다(컬러 출력은 늘 선언한 첨부다).
            optional<uint32> _declaredIndex{};
        };

        /**
         * @brief `_listInput` 하나하나의 (첨부 이름, 역할)입니다. XML 로드 시 RenderPipelineAsset 가 채웁니다.
         * @details 직렬화 대상이 아니다. 실행은 이 목록을 그대로 바인딩하고(역할 이름이 곧 셰이더의 `g_<Role>Index` 다),
         *          검증은 패스 타입의 계약(RenderPassInputSignature)과 대조한다. 둘이 같은 해석을 본다.
         */
        vector<ResolvedAttachment> _listResolvedInput;

        /**
         * @brief `_listOutput` 중 컬러 첨부만 선언 순서대로 모은 목록입니다(뎁스 포맷, 스왑체인, 선언되지 않은 이름은 빠집니다). 역할도 함께 가집니다.
         *        XML 로드 시 RenderPipelineAsset 가 채웁니다.
         * @details 지오메트리 패스(ForwardOpaque, GBuffer, Transparent)는 이 목록에서 컬러 타깃을 고른다. GBuffer 는 역할(GBufferAlbedo,
         *          GBufferNormal, GBufferMaterial)로 고르고, 역할이 없으면 선언 순서([0] 알베도, [1] 노멀, [2] 머티리얼)로 고른다. 주의: 첨부 이름(SceneColor, GBufferAlbedo 등)을 코드에
         *          박으면 다른 이름을 쓰는 파이프라인에서 없는 첨부를 열고, 없는 첨부의 핸들 0 은 무효라 그 패스가 빠진다.
         */
        vector<ResolvedAttachment> _listResolvedColorOutput;

        /** @brief HLSL 경로(engine/... 또는 common/...)입니다. 비면 FrameRenderer 가 패스 타입의 기본 셰이더를 씁니다. */
        PROPERTY()
        AssetRef<ShaderSourceAsset> _shaderPath;

        /** @brief 정점 셰이더 진입점입니다. 비면 스테이지 기본값을 씁니다(`ShaderStageInfo::resolveEntryPoint`, ShaderStageInfo::find 테이블). */
        PROPERTY()
        string _vertexEntryPoint;

        /** @brief 픽셀 셰이더 진입점입니다. 비면 스테이지 기본값입니다. */
        PROPERTY()
        string _pixelEntryPoint;

        /** @brief 컴퓨트 진입점입니다(`Compute` 패스만 적는다). 비면 스테이지 기본값입니다. */
        PROPERTY()
        string _computeEntryPoint;

        /** @brief 지오메트리 진입점입니다. 적으면 이 패스에 그 스테이지가 붙습니다(소스는 패스 셰이더). 머티리얼 셰이더로 그리는 패스 · 컴퓨트 패스는 쓸 수 없습니다(검증). */
        PROPERTY()
        string _geometryEntryPoint;

        /** @brief 헐 진입점입니다. 도메인과 함께 적고, 제어점 셋의 패치로 그립니다(검증). */
        PROPERTY()
        string _hullEntryPoint;

        /** @brief 도메인 진입점입니다. */
        PROPERTY()
        string _domainEntryPoint;

        /**
         * @brief 셰이더 매크로(퍼뮤테이션)입니다. "NAME" 또는 "NAME=VALUE" 형태로 적습니다. 한 이름은 한 번만 적는다(검증).
         * @details 열쇠는 원소의 글이다(`_base` 자식은 하나씩 더하고 `<item _op="Remove">NAME=VALUE</item>` 로 지운다 — DataInheritance 글 목록).
         *          값만 바꾸려면 옛 글을 지우고 새 글을 더한다.
         */
        PROPERTY( InheritKey )
        vector<string> _listPermutation;

        /**
         * @brief 이 패스가 그리는 배치의 머티리얼에 있어야 하는 define 입니다(유니티 Pass Tag `LightMode` 자리 — 예: 외곽선 패스의 `MATERIAL_TAG_OUTLINE`). 씬 메시 패스만 적는다(검증).
         * @details 비면 패스 종류 표의 기본값이다(`RenderPassTypeInfo::getDefaultMaterialFilter`). 표 기본값을 지우는 표기는 두지 않는다. 유니티도 `LightMode` 가 없는 패스를 기본 태그로 그리고, 모든 배치를 그릴 패스는 그 종류의 표 기본값을 비운다.
         */
        PROPERTY()
        string _requiredMaterialDefine;

        /** @brief 이 패스가 빼는 배치의 머티리얼 define 입니다(G버퍼의 `MATERIAL_FORWARD_ONLY`). 비면 표의 기본값이다. 씬 메시 패스만 적는다(검증). */
        PROPERTY()
        string _excludedMaterialDefine;

        /** @brief 서술 칸이 표 기본값을 덮은 머티리얼 거르기입니다. XML 로드 시 RenderPipelineAsset 가 채웁니다(직렬화 대상이 아니다). 드로우 · PSO 변형 · 쿠커가 이 값 하나를 본다. */
        MaterialPassFilter _resolvedMaterialFilter;

        /**
         * @brief 모든 렌더 타깃의 블렌드 프리셋 이름입니다(`engine/render/blend_presets/default.blendpresets.xml`). 비면 불투명입니다. `_listBlendTarget` 과 함께 적을 수 없습니다(검증).
         * @details 셰이더의 출력 규약(알파를 곱했는가)에 맞춰 고른다 — 캔버스 · 안개는 `Premultiplied` 다.
         */
        PROPERTY()
        string _blendPreset;

        /** @brief 렌더 타깃마다 따로 적는 블렌드입니다. 하나면 모든 타깃에 같은 값이고, 둘 이상이면 컬러 출력 수와 같아야 합니다(검증). */
        PROPERTY()
        vector<BlendTargetState> _listBlendTarget;

        /** @brief `FixedRenderState` 칸과 블렌드를 합친 PSO 값입니다. XML 로드 시 RenderPipelineAsset 가 채웁니다(직렬화 대상이 아니다). */
        RenderState _resolvedRenderState;

        /**
         * @brief 이 패스가 도는 최소 후처리 품질(`gv_postQuality`, 사용자 설정 graphics.postQuality 의 선택지 순번 0 낮음 ~ 3 최고)입니다. 0 이면 늘 돕니다.
         * @details 품질이 이보다 낮으면 후처리를 끈 뷰와 같이 건너뛴다(원본을 넘기거나 기본 클리어 — SSAO 는 가림 없음). 그래서 건너뛸 수 있는 타입
         *          (`RenderPassTypeInfo::shouldSkipWithoutPostProcess`)만 0 보다 큰 값을 받는다(검증이 막는다). 언리얼 sg.PostProcessQuality 에 해당한다.
         */
        PROPERTY()
        int32 _minPostQuality{ 0 };
        /**
         * @brief `_depthAttachment` 의 역할입니다(깊이 첨부가 없으면 Invalid). XML 로드 시 RenderPipelineAsset 가 채웁니다.
         * @details 그림자 패스는 이 값으로 그릴 타일을 고른다 — ShadowMap 이면 방향광 캐스케이드, LocalShadowMap 이면 점광 · 스폿 타일(아틀라스 둘, 감사 RN-4).
         */
        EngineTextureRole _resolvedDepthRole{ EngineTextureRole::Invalid };

        /**
         * @brief 이 패스가 도는 큐입니다. `AsyncCompute` 는 프레임 패스 중 컴퓨트 종류만 받는다(검증) — 뷰 패스 · 그래픽스 드로우(깊이 히스토리)는 그래픽스 큐다.
         * @details 능력 `RHICapabilities::_bAsyncCompute` 가 있는 백엔드(DX12 · 큐가 둘인 Vulkan 장치)는 컴퓨트 큐에서 뷰 그래프의 드로우와 겹쳐 돈다. 없으면(DX11 · GL · WebGPU)
         *          그래픽스 큐에서 같은 순서로 돈다 — 능력 표가 정한 길이다. 프레임 그래프의 뒤 그래픽스 패스와 자원을 나누는 패스도 그래픽스 큐로 계획한다(`RenderGraph::QueueStep`).
         *          언리얼 `ERDGPassFlags::AsyncCompute` 자리.
         */
        PROPERTY()
        RHIQueueType _queue{ RHIQueueType::Graphics };

        /** @brief 일반 풀스크린 패스의 실행 방식입니다(`RenderPassExecutionMode`). Compute 는 표가 컴퓨트 구현을 가진 종류만 받는다(검증). */
        PROPERTY()
        RenderPassExecutionMode _implementation{ RenderPassExecutionMode::Pixel };

        /** @brief 컴퓨트 · 풀스크린 패스가 첨부를 거는 방식입니다(`RenderPassInputBinding`). Name 은 Compute · Fullscreen 패스만 적고, Fullscreen 은 Name 이어야 한다(검증). */
        PROPERTY()
        RenderPassInputBinding _inputBinding{ RenderPassInputBinding::Role };

        /** @brief 이름 바인딩 패스의 값입니다 — 컴퓨트는 선언 차례로 입력 번호 뒤의 루트 상수, 풀스크린은 PassCB 칸 `g_<이름>` 이 된다. 이름이 열쇠라 `_base` 자식은 값 하나씩 고친다. 이름 바인딩 패스만 적는다(검증). */
        PROPERTY()
        vector<RenderPassValue> _listValue;

        /**
         * @brief 첫 컬러 출력의 지난 프레임 기록을 걸 엔진 역할 칸입니다(`EngineTextureRole` 이름. TAA · 볼륨 구름은 `GBufferAlbedo`). 비면 종류 표의 기본값(`RenderPassTypeInfo::_defaultHistoryRole`)이다.
         * @details 실행의 공통 단계가 건다(`FrameGraphExecutor::bindOutputHistory`). 기록을 버리는 프레임은 그 칸에 이번 원본(SourceColor 입력)을 걸고, 원본 입력이 없으면 걸지 않는다.
         *          첫 출력이 기록 첨부(`_history`)여야 하고 역할 바인딩으로 그리는 그래픽스 패스만 적는다(검증). 이름 바인딩 패스는 `g_<출력>HistoryIndex` 로 받는다.
         */
        PROPERTY()
        string _historyRole;

        /**
         * @brief 이 패스가 마지막으로 여는 첨부 가운데 뒤에 읽는 쪽이 없는 것입니다. 패스 끝 저장 동작이 DontCare 다. XML 로드 시 RenderPipelineAsset 가 채운다(직렬화 대상이 아니다).
         * @details 선언된 텍스처 읽기, 기록, 지난 프레임 잇기(`Load`), 엔진 읽기(장면 깊이 · 그림자 맵 역할)가 없을 때만 든다(`RenderPipelineAsset::validate` 의 `resolveDiscardedAttachments`).
         *          그 프레임에 추출을 건 첨부(`FrameGraphExecutor::isAttachmentExtracted`: gpu.show · NaN 감시 · 장면 캡처)는 저장한다. 언리얼 RDG 가 추출 없는 텍스처의 마지막 쓰기를 버리는 자리다.
         */
        vector<hashed_string> _listDiscardedAttachment;
        /** @brief `_historyRole`(비면 표 기본값)을 해석한 역할(없으면 Invalid)입니다. XML 로드 시 RenderPipelineAsset 가 채웁니다(직렬화 대상이 아니다). */
        EngineTextureRole _resolvedHistoryRole{ EngineTextureRole::Invalid };

        /**
         * @brief 이 패스가 시간 누적의 기준이다. 첫 출력의 기록이 이어지는 동안 뷰-투영에 서브픽셀 지터를 싣는다(`FrameGraphExecutor::applyViewProjection`).
         * @details 첫 출력이 기록 첨부여야 하고 파이프라인에 하나만 둔다. TAA 는 적어야 한다(검증). 패스 종류를 보지 않으므로 새 시간 누적 패스(Fullscreen)도 이 칸만 적으면 지터를 받는다.
         */
        PROPERTY()
        uint8 _bTemporalJitter : 1;
        /**
         * @brief 이 패스의 렌더 패스를 닫지 않고 열어 둔다(`IRHIPassCommandList::suspendRenderPass`). 다음에 같은 첨부를 여는 패스가 이어 그린다. XML 로드 시 RenderPipelineAsset 가 채운다(직렬화 대상이 아니다).
         * @details 다음 오프너(이 패스의 첨부를 쓰는 다음 패스)가 같은 첨부 집합 · 차례로 열고 그 첨부를 텍스처로 읽지 않을 때만 켠다(`RenderPipelineAsset::resolveRenderPassGroups`). 예측일 뿐이다 —
         *          사이에 돈 패스 · 전이가 있으면 기록이 그 앞에서 닫으므로 틀려도 그림은 같다(언리얼 RDG 가 컴파일 때 정하는 렌더 패스 병합 자리).
         */
        uint8 _bSuspendRenderPass : 1;
        /**
         * @brief 뷰에서 빠질 수 있는 패스다 — 컬러 출력을 모두 혼자 쓰고 출력 밖에 남는 일이 없다. XML 로드 시 RenderPipelineAsset 가 한 번 구한다(직렬화 대상이 아니다).
         * @details 출력을 혼자 써야 그 이름을 원본에 잇거나 비워도 다른 쓰기와 섞이지 않는다(꺼질 수 있는 효과는 로드 검증 3-6 · 3-7 이 그것을 요구한다).
         *          출력 밖에 남는 일은 표의 칸(`HasSideEffects` — 바깥 UAV · 되읽기)과 주 출력 쓰기 · 깊이 쓰기 · 기록 첨부 쓰기다(다음 프레임 · 뒤 패스가 읽는다).
         *          일반 풀스크린 · 원본 잇기 · 읽는 쪽 없으면 빠지는 종류는 기록 첨부를 써도 고른다. 서술은 로드 뒤 바뀌지 않아 뷰 · 프레임마다 다시 세지 않는다(`FrameViewResources::applyViewPassSelection`).
         */
        uint8 _bSelectable : 1;
        /** @brief 파이프라인의 다른 패스가 이 패스의 컬러 출력을 읽는다. 없으면(디버그 · 스크린샷용 출력) 읽는 쪽이 없다고 빼지 않는다. XML 로드 시 RenderPipelineAsset 가 한 번 구한다(직렬화 대상이 아니다). */
        uint8 _bConsumed : 1;
        /**
         * @brief 이 패스가 쓰는 첨부(선언한 출력 · 깊이 첨부)를 모두, 앞의 늘 도는 패스(`RenderPassTypeInfo::isEnabledInEveryView`)가 먼저 쓴다. XML 로드 시 RenderPipelineAsset 가 한 번 구한다(직렬화 대상이 아니다).
         * @details 그릴 것이 없는 프레임에 빼도 그림이 같은 패스의 전제다(`RenderPassViewCondition::TransparentQueue` · `OutlineBatches`). 내려 있으면 이 패스가 어느 첨부의 첫 쓰기일 수 있다 —
         *          타깃을 여는 원형은 그릴 것이 없어도 첫 쓰기의 지우기(반투명은 원본 복사까지)를 맡으므로 그런 패스는 고르기가 남긴다. 쓰는 첨부가 없는 패스는 올라 있다.
         *          앞 패스가 조건으로 꺼질 수 있으면 세지 않는다(멀티샘플 파이프라인의 단일 샘플 깊이는 프리패스만 쓴다 — 그 깊이를 쥔 반투명은 늘 남는다).
         */
        uint8                  _bDrawsOverEarlierPass : 1;
        [[maybe_unused]] uint8 _reservedPassFlags     : 3;

        /**
         * @brief 첨부 @p attachmentName 을 어느 패스가 RW 로 쓰거나 읽으면 true 입니다. 그 첨부는 UAV 용도로 만들어야 합니다(첨부 생성 · 나눠 쓰기 키).
         * @details 그래프 접근(`FrameGraphExecutor` 의 패스 선언)과 같은 판정(`usesUAVOutputs` · `usesUAVInputs`)이라 컴퓨트 구현으로 도는 풀스크린 패스의 출력도 든다.
         */
        [[nodiscard]] static bool isUnorderedAccessAttachment( const vector<RenderGraphPassDesc>& listPass, const hashed_string& attachmentName, bool bNativeBindless );

        /** @brief 풀스크린 패스가 PassCB 끝에 덧붙이는 칸의 상한입니다(4 바이트 칸). PassCB 는 엔진 상수 링 슬롯(`EngineConstantRing::kSlotBytes`) 하나에 든다 — 엔진 칸 뒤에 남은 자리보다 작게 둔다. */
        static constexpr uint32 kMaxNamedPassCBParams = 16;

        /**
         * @brief `PostProcessMaterial` 패스가 맡는 블렌더블 자리입니다. 그 패스는 None 이 아니어야 하고 다른 패스는 None 이어야 한다(검증). 자리마다 패스는 하나다.
         * @details 톤맵 앞은 HDR 사이(모션 블러와 톤맵 사이), 톤맵 뒤는 LDR 사이(톤맵과 Present 사이), 톤맵 대신은 톤맵 바로 뒤에 HDR 원본을 읽어 톤맵 출력에 쓴다(언리얼 Blendable Location).
         */
        PROPERTY()
        PostProcessBlendableLocation _blendableLocation{ PostProcessBlendableLocation::None };

        RenderGraphPassDesc(); // 셰이더 종류(`ShaderSourceAsset`)가 완전한 자리(.cpp)에서 짓는다(깃발 칸은 비트필드라 생성자가 정한다)

        /** @brief 이 패스 끝에서 @p name 의 내용을 버려도 되면(`_listDiscardedAttachment`) true 입니다. 그 프레임의 추출은 부르는 쪽이 본다. */
        [[nodiscard]] bool canDiscardAttachment( const hashed_string& name ) const;

        /** @brief 이 패스가 @p name 을 컬러 출력이나 깊이 첨부로 열면 true 입니다. 여는 첨부는 입력에 적혀 있어도 차례 선언일 뿐 셰이더가 읽지 못한다(`FrameGraphExecutor::registerDeclaredInputs`). */
        [[nodiscard]] bool usesAttachmentAsTarget( const hashed_string& name ) const;

        /** @brief 이 패스가 첨부로 여는 이름을 @p outListAttachment 에 새로 채웁니다 — 컬러 출력(선언 차례) 뒤에 깊이. 렌더 패스 하나의 첨부 집합이다. */
        void collectOpenedAttachments( vector<hashed_string>& outListAttachment ) const;

        /** @brief 선언한 입력(`_listResolvedInput`) 중 @p role 인 첫 첨부입니다. 그 역할이 없으면 nullptr 입니다. */
        [[nodiscard]] const ResolvedAttachment* findInputByRole( EngineTextureRole role ) const;

        /**
         * @brief 이름 바인딩 컴퓨트 패스가 쓰는 루트 상수 칸 수입니다(크기 둘 + 출력 + 이름 칸). 로드 검증과 실행이 같은 차례를 이 값 하나로 본다.
         */
        [[nodiscard]] uint32 countNamedRootConstants() const { return 3u + countNamedParams(); }

        /**
         * @brief 이름으로 거는 칸 수입니다(출력 기록 + 입력 + 값). 풀스크린 패스는 이만큼을 PassCB 끝에 덧붙인다 — 상한은 `kMaxNamedPassCBParams`(로드 검증).
         * @details 출력 기록 칸은 해석한 첫 컬러 출력이 기록 첨부일 때만 든다(`ResolvedAttachment::_historyResource` — 로드가 채운 뒤에 부른다).
         */
        [[nodiscard]] uint32 countNamedParams() const
        {
            const bool bOutputHistory = _listResolvedColorOutput.empty() == false && _listResolvedColorOutput[0]._historyResource.empty() == false;
            return ( bOutputHistory ? 1u : 0u ) + static_cast<uint32>( _listResolvedInput.size() + _listValue.size() );
        }

        /**
         * @brief 풀스크린 패스가 이름으로 채우는 칸(입력 · 출력 기록 · 값)이 셰이더 PassCB 의 덧붙인 칸(`shaderslot::kPassUserParamsBegin` 뒤)과 같은 이름 집합인지 봅니다. 어긋나면 알리고 false 입니다.
         * @details PSO 를 만들 때 한 번 부른다(`FramePSOManager`). 실행은 이름으로 값을 넣기만 해서, 셰이더에 없는 이름은 조용히 버려지고 패스가 채우지 않는 칸은 늘 0 이다.
         *          유니티 Full Screen Pass 가 머티리얼 프로퍼티 이름으로 거는 자리인데, 여기는 이름이 패스 데이터라 굽기가 아니라 PSO 리플렉션과 견준다.
         * @param listPassCbMember 그 PSO 리플렉션의 PassCB 멤버(`ShaderBindingSlot::_listCbMember`)
         */
        [[nodiscard]] bool validateNamedPassCBParams( const vector<ShaderVariableInfo>& listPassCbMember ) const;

        /**
         * @brief `_listOutput` 의 컬러 첨부 포맷을 차례대로 모읍니다. 반환값은 컬러 RT 수입니다.
         * @details PSO 의 RT 포맷(`FramePSOManager::tryMakePassPSODesc`)과 패스의 셰이더 단계(`RenderPassTypeInfo::enumerateShaderStages` — 컬러가 없으면 픽셀 단계가 없다)가 같은 답을 본다.
         *          출력 선언이 아예 없으면 알 수 없으므로 @p fallbackCount 를 돌려준다(부르는 쪽이 종류 표로 정한 값). Swapchain 출력은 컬러 하나로 세고 포맷은 Unknown 이다
         *          (대상 포맷은 출력 패스가 정한다). 첨부에 없는 다른 이름은 파이프라인 로드가 이미 거절했으므로 세지 않는다 — 선언이 있으면 넘긴 수로 물러나지 않는다.
         * @param pOutFormat 컬러 포맷을 받을 배열입니다. nullptr 이면 개수만 셉니다.
         * @param capacity   @p pOutFormat 의 크기입니다. 그보다 많은 컬러 출력은 버립니다.
         */
        [[nodiscard]] uint32 collectColorOutputFormats( const vector<RenderPassAttachment>& listAttachment, RHIFormat* pOutFormat, uint32 capacity, uint32 fallbackCount ) const;

        // 아래 판정은 종류 표(`RenderPassTypeInfo`)를 읽는다. 표 헤더가 이 헤더를 포함하므로 몸통은 RenderPassTypeInfo.cpp 에 둔다(패스마다 한 번이라 인라인을 잃어도 된다).
        /**
         * @brief 이 패스가 이 장치에서 컴퓨트 구현(`_implementation="Compute"`)으로 도는지 반환합니다. 네이티브 bindless(DX12 · Vulkan)에서만 돌고 에뮬 백엔드는 픽셀 구현이다.
         * @details PSO 생성(`FramePSOManager`) · 실행(`FrameGraphExecutor::prepareGenericFullscreenPass`) · 그래프 접근 · 첨부 RW 생성이 이 답 하나를 본다. 하나만 컴퓨트로 보면 UAV 용도 없는 첨부를 RW 로 묶는다.
         */
        [[nodiscard]] bool usesComputeImplementation( bool bNativeBindless ) const;
        /** @brief 지오메트리 · 헐 · 도메인 진입점이 하나라도 있는지 반환합니다. 그런 패스의 그림은 풀스크린 삼각형 하나라고 볼 수 없다. */
        [[nodiscard]] bool hasOptionalStage() const;
        /** @brief 이 패스가 컬러 출력을 컴퓨트로 쓰는지(그래프 접근 UAV · 첨부를 RW 로 만든다) 반환합니다. 컴퓨트 종류이거나 컴퓨트 구현으로 도는 패스다. */
        [[nodiscard]] bool usesUAVOutputs( bool bNativeBindless ) const;
        /**
         * @brief 이 패스가 엔진 자원 @p resource 를 이번에 쓰는지 반환합니다. 종류 표가 고르고, 종류가 같아도 서술이 고르는 자원만 서술을 본다.
         * @details 그림자 캐시 층은 점광 · 스폿 아틀라스 패스(LocalShadowMap 깊이 역할)만, 후처리 자리 사본은 그 자리(`_blendableLocation`)의 패스만 쓴다.
         */
        [[nodiscard]] bool usesEngineResource( RenderPassEngineResource resource ) const;
        /** @brief 이 패스가 입력을 RW 텍스처로 읽는지(UAV 읽기) 반환합니다. RW 칸 바인딩(`_inputBinding="Role"`)의 파이프라인 컴퓨트 패스다. 이름 바인딩은 셰이더 읽기 번호로 읽는다. */
        [[nodiscard]] bool usesUAVInputs() const;
        /** @brief 이 패스가 장치에 요구하는 능력입니다. 로드 검증이 파이프라인이 밝힌 능력과 맞대고, 렌더러는 밝힌 능력을 장치와 맞댄다. */
        [[nodiscard]] RenderPassCapability computeRequiredCapabilities() const;
        /** @brief 장치 능력 @p caps 가 받는 패스 능력입니다. 능력과 장치 칸의 대응은 `computeRequiredCapabilities` 와 같은 표 한 곳이다. */
        [[nodiscard]] static RenderPassCapability computeSupportedCapabilities( const RHICapabilities& caps );
        /** @brief 이 패스가 HDR 색을 톤맵하는지 반환합니다. 표시 부호화만 하는 것(`kPostDisplayEncodeDefine`)이 아닌 Tonemap 이거나, 퍼뮤테이션 `kPostTonemapDefine` 을 켠 Present(후처리 체인)입니다. */
        [[nodiscard]] bool usesTonemap() const;
        /**
         * @brief 이 패스가 보기 모드의 화면 버퍼를 출력 대신 낼 수 있는지 반환합니다(post_grade.hlsli `CameraGrade::applyScreenBuffer` 를 부르는 패스).
         * @details 톤맵하는 패스와, 톤맵 없이 퍼뮤테이션 `kPostDisplayEncodeDefine` 으로 표시 부호화만 하는 Tonemap(2D · 툰) · Present 다.
         */
        [[nodiscard]] bool supportsScreenBufferView() const;
        /**
         * @brief 이 패스의 컴퓨트 구현(`_implementation="Compute"`)이 컴파일할 셰이더 경로와 define 입니다. 픽셀 구현과 같은 파일 · define 에 `kPassComputeImplementationDefine` 을 더한다.
         * @details 런타임 PSO(`FramePSOManager`)와 쿠커가 함께 부른다. 진입점은 컴퓨트 스테이지 기본값(`CSMain`)이다.
         */
        [[nodiscard]] RenderPassShaderSelection selectComputeShader( const EngineDefaultAssets& engineDefaultAssets ) const;
        /**
         * @brief 이 조명 패스의 타일 종류 @p tileClass 변형이 컴파일할 셰이더 경로와 define 입니다. 조명 패스의 것에 `SW_DEFERRED_TILE_CLASS=<종류>` 를 더한다.
         * @details 런타임 PSO(`FramePSOManager` 의 타일 PSO)와 쿠커가 함께 부른다. 정점 진입점은 `kDeferredTileVertexEntryPoint` 다.
         */
        [[nodiscard]] RenderPassShaderSelection selectDeferredTileShader( uint32 tileClass, const EngineDefaultAssets& engineDefaultAssets ) const;

    private:
        /** @brief 퍼뮤테이션 목록에 @p define 이 켜져 있는지입니다("이름" 또는 "이름=값"의 이름 부분을 견준다 — 셰이더는 `defined()` 로 본다). */
        [[nodiscard]] bool hasPermutationDefine( string_view define ) const;
    };
} // namespace sw
