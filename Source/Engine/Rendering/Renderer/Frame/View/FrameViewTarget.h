/**
 * @file FrameViewTarget.h
 * @brief 뷰 하나가 프레임을 넘어 유지하는 렌더 상태(`FrameViewTarget`)입니다. 렌더러와 그 협력 객체(트랜지언트 · 후처리 · 가림)가 뷰를 인자로 받아 씁니다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Graphics/Core/RHIFormat.h"
#include "Engine/Rendering/Graphics/Core/RHISurfaceExtent.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIGeometryBuffer.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureSlot.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHITransferTicket.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/Rendering/Renderer/Frame/Resource/TransientAttachmentPool.h"
#include "Engine/Rendering/Renderer/Frame/View/FrameViewHistory.h"
#include "Engine/Rendering/Renderer/Frame/View/HZBLayout.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderView.h"
#include "Engine/Rendering/Renderer/Frame/View/TemporalJitterSequence.h"
#include "Engine/Rendering/Renderer/Lighting/FrameShadowData.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"

namespace sw
{
    class IRHICommandList;
    class Texture2D;
    struct FrameSkyState;
    class Duration;

    /**
     * @struct FrameAttachmentHistory
     * @brief 기록 첨부(`RenderPassAttachment::_history`) 하나의 뷰 기록입니다 — 그 첨부를 쓰는 패스가 끝에 출력을 복사한 지난 프레임 내용이다.
     * @details 패스 종류가 아니라 첨부 칸이 기록을 정한다(XML 에 시간 누적 패스를 더하면 코드 없이 붙는다). 언리얼 `FTemporalAAHistory` · 유니티 `RTHandle` 기록 자리.
     */
    struct FrameAttachmentHistory
    {
        hashed_string      _attachment; ///< 기록 첨부 이름
        hashed_string      _resource;   ///< 그래프 자원 이름(`RenderGraphPassDesc::ResolvedAttachment::_historyResource` — `<첨부>History`)
        FrameViewHistory   _history{ FrameViewHistoryLayout::Copy, FrameViewHistoryIdleRule::Discard };
        RenderHistoryBlend _blend{ RenderHistoryBlend::None }; ///< 첨부가 고른 섞는 방식(`RenderPassAttachment::_history`). `FrameViewResources::syncAttachmentHistories` 가 옮긴다
        /// 기록을 못 읽은 프레임부터 쌓은 프레임 수(그 프레임이 1, 아직 쓰지 않았으면 0). 지터 위상(`TemporalJitterSequence`)은 바퀴로 돌고 주 시점에서만 처음으로 돌아가므로 기록마다의 수로 쓸 수 없다
        uint32 _accumulatedFrames{ 0 };
        /// 고정 비율 기록(`RenderHistoryBlend::FixedWeight`)에 패스가 적은 비율(`FrameRecorder::declarePassHistoryWeight`). 음수면 아직 적지 않았다
        float32 _historyWeight{ kUndeclaredHistoryWeight };

        static constexpr float32 kUndeclaredHistoryWeight = -1.0f;

        /** @brief 패스가 이 기록의 고정 비율을 적었으면 true 입니다. */
        bool hasDeclaredHistoryWeight() const { return _historyWeight >= 0.0f; }
        /**
         * @brief 기록을 새로 시작한 첫 표본이 지금 값에 남은 몫입니다(비율^(쌓은 프레임 − 1), 1 이면 막 시작했다). 사진 앞 정착 조건 `RenderHistoryConvergence` 가 기다린다.
         * @details 지수 이동 평균이라 비율 0.93 이면 TAA 정지 프레임 16 뒤에도 첫 표본이 31 % 남는다. 비율을 적지 않았으면 1 이라 정착이 끝나지 않는다.
         */
        float32 computeFirstSampleShare() const
        {
            if ( hasDeclaredHistoryWeight() == false || _accumulatedFrames == 0 )
                return 1.0f;
            return MathUtil::pow( MathUtil::clamp( _historyWeight, 0.0f, 1.0f ), static_cast<float32>( _accumulatedFrames - 1u ) );
        }
    };

    /**
     * @struct SkyLUTInputs
     * @brief 대기 LUT 넷(sky.hlsl)이 읽는 프레임 값입니다. 지난번 구운 값과 같으면 LUT 를 다시 굽지 않는다(`FrameViewResources::applyViewPassSelection`).
     * @details 전달률 · 다중 산란은 대기 칸(`_arrAtmosphere`)만, 하늘 보기는 해 방향까지, 공중 원근은 뷰-투영까지 읽는다.
     *          언리얼은 네 LUT 를 프레임마다 굽는다(`RenderSkyAtmosphereLookUpTables`). 여기서는 값이 그대로인 프레임을 건너뛴다(모바일 타일 GPU 의 패스 수 · 대역폭).
     */
    struct SkyLUTInputs
    {
        float4 _arrAtmosphere[4]{}; ///< 레일리 · 미 · 기하 · 땅 색(`FrameSkyState` 의 g_SkyAtmosphere* · g_SkyGround)
        float4 _toLight{};          ///< 키 라이트가 나아가는 방향(xyz, w 는 0 — 세기는 LUT 가 읽지 않는다)
    };

    /**
     * @struct CloudFarInputs
     * @brief 먼 구름 맵(volumetric_clouds.hlsl 의 `SW_PASS_CLOUD_FAR_BAKE`)이 읽는 프레임 값입니다. 지난번 구운 값과 같으면 맵을 다시 굽지 않는다.
     * @details 시선 · 카메라 · 기록 비율 · 지터는 읽지 않는다(층이 카메라를 따라온다). 바람은 흘린 거리를 맵 텍셀 폭의 칸 번호로 바꿔 담아, 칸이 바뀔 때만 다시 굽는다.
     */
    struct CloudFarInputs
    {
        /// @brief 값이 바뀌면 맵을 이 수의 열 묶음으로 나눠 한 프레임에 하나씩 굽는다(언리얼 실시간 스카이 캡처의 시간 분할). 맵이 없던 프레임은 통째로 굽는다.
        static constexpr uint32 kColumnSliceCount = 8;

        float4 _shape{};           ///< g_SkyCloudShape
        float4 _wind{};            ///< g_SkyCloudWind
        float4 _color{};           ///< g_SkyCloudColor
        float4 _volume{};          ///< g_SkyCloudVolume(z 기록 비율은 0 — 맵이 읽지 않는다)
        float4 _sun{};             ///< g_SkyCloudSun
        float4 _ambient{};         ///< g_SkyCloudAmbient
        float4 _ground{};          ///< g_SkyCloudGround
        float4 _keyLightColor{};   ///< g_KeyLightColor
        float4 _keyLight{};        ///< g_KeyLightDirIntensity
        float4 _windStepAndMode{}; ///< x 바람이 흘린 칸 번호, y 대기 모드 값(g_SkyAtmosphereRayleigh.w), zw 0

        /**
         * @brief 이 프레임의 값을 모읍니다. @p materialClock 은 셰이더의 `g_SwMaterialTime` 과 같은 머티리얼 시계입니다.
         * @param mapWidth 파이프라인 XML 이 정한 맵 첨부의 폭입니다(방위 텍셀 하나의 폭이 바람의 다시 굽기 칸이다). 맵이 없는 파이프라인은 0 입니다.
         */
        [[nodiscard]] static SW_API CloudFarInputs make( const FrameSkyState& sky, const float4& keyLightColor, const float4& keyLight, Duration materialClock, uint32 mapWidth );
    };

    /**
     * @struct ViewRectConstants
     * @brief 뷰 사각형 상수 둘입니다(PassCB `g_ViewRectScale` · `g_ViewRectSize`, binding.hlsli 1 절).
     */
    struct ViewRectConstants
    {
        float4 _scale; ///< xy 이번 사각형 / 풀 배율, zw 지난 프레임의 그 배율(지난 프레임 첨부 — TAA 히스토리)
        float4 _size;  ///< xy 사각형 픽셀, zw 1 / 풀 픽셀(셰이더가 가장자리 반 텍셀 안쪽 상한을 구한다)

        /**
         * @brief 첨부 풀(@p poolWidth × @p poolHeight) 안에서 뷰가 그리는 사각형(원점 0,0)의 셰이더 상수를 냅니다. 사각형이 풀을 다 덮으면 배율이 정확히 1 이라 그림이 같습니다.
         * @details 언리얼 `FViewInfo::ViewRect` 와 `BufferUVMax`, 유니티 HDRP `_RTHandleScale` 자리다. 자동 렌더 배율은 풀을 다시 만들지 않고 이 사각형만 줄인다.
         *          사각형은 풀보다 클 수 없다(풀은 최대 크기로 잡는다) — 넘으면 풀 크기로 자른다. 풀이 비었으면 배율 1, 크기 0 이다.
         */
        static ViewRectConstants make( uint32 rectWidth, uint32 rectHeight, uint32 poolWidth, uint32 poolHeight, const float2& previousScale )
        {
            ViewRectConstants constants{};
            const uint32      width  = MathUtil::min( rectWidth, poolWidth );
            const uint32      height = MathUtil::min( rectHeight, poolHeight );
            const float32     scaleX = poolWidth > 0 ? static_cast<float32>( width ) / static_cast<float32>( poolWidth ) : 1.0f;
            const float32     scaleY = poolHeight > 0 ? static_cast<float32>( height ) / static_cast<float32>( poolHeight ) : 1.0f;
            constants._scale         = float4{ scaleX, scaleY, previousScale._x, previousScale._y };
            constants._size          = float4{ static_cast<float32>( width ), static_cast<float32>( height ), poolWidth > 0 ? 1.0f / static_cast<float32>( poolWidth ) : 0.0f,
                                               poolHeight > 0 ? 1.0f / static_cast<float32>( poolHeight ) : 0.0f };
            return constants;
        }
    };

    /**
     * @brief 뷰 하나가 프레임을 넘어 유지하는 상태 가운데 트랜지언트 풀을 뺀 전부입니다. 추가 뷰의 컬링 입력, TAA 히스토리, 직렬 커맨드 리스트, 출력 텍스처가 들어 있습니다.
     * @details 풀은 뮤텍스를 들어 옮길 수 없으므로 `FrameViewTarget` 이 따로 든다. 이 부분은 옮길 수 있어 통째로 새 값으로 바꾼다(`FrameViewTarget::resetState`).
     *          멤버를 하나씩 되돌리는 목록은 새 기록 멤버를 빠뜨린다(지터 순번이 그랬다 — 골든이 체인 위치에 따라 1.8 % 갈렸다).
     */
    struct FrameViewState
    {
        /** @brief 이번 프레임 이 뷰가 그릴 후처리 머티리얼 하나(PSO · 원소 버퍼 · 텍스처 번호 · 무게 · 자리)입니다. 셋업(`FramePostProcessMaterials::prepareView`)이 정한다. */
        struct PostProcessMaterialPass
        {
            RHIPipelineStateHandle       _pso{ 0 }; ///< 0 이면 PSO 를 만들지 못했다(그 그리기만 빠진다)
            RHIBufferHandle              _buffer{ 0 };
            RHIBufferSRVIndex            _srv{ kInvalidDescriptorIndex };
            const RHITextureSRVIndex*    _pTextureSRV{ nullptr }; ///< 에뮬 백엔드의 머티리얼 텍스처 칸(t16..t31) — 뷰 설정의 사본이 프레임 동안 쥔다
            float32                      _weight{ 0.0f };
            PostProcessBlendableLocation _location{ PostProcessBlendableLocation::None };
            const RHITextureSlot*        _pChainSource{ nullptr }; ///< 같은 자리의 앞 머티리얼 결과 사본 — 있으면 원본 대신 읽는다(둘째부터). 뷰가 가진다
        };

        RenderView                  _cullInput;   ///< 이 뷰의 컬링 입력(행렬, 절두체, 자기 컬링 · 정렬 상수 버퍼)
        unique_ptr<IRHICommandList> _commandList; ///< 이 뷰를 직렬로 기록하는 리스트(주 시점은 병렬 경로가 아닐 때만 쓴다)
        RenderViewSettings          _settings;
        hashed_string               _outputPath;                ///< 렌더 텍스처 경로
        TextureHandle               _outputLoad{};              ///< 렌더 텍스처 요청(`TextureCache` — 참조를 쥐고, 놓으면 캐시에 돌려준다)
        Texture2D*                  _pOutputTexture{ nullptr }; ///< 준비된 렌더 텍스처(`_outputLoad` 가 쥐는 동안 유효). 만드는 중이면 nullptr — 그 뷰는 그리지 않는다
        RHITextureHandle            _viewportTarget{ 0 };       ///< 호스트 타깃 뷰의 출력(호스트가 소유한다)
        uint64                      _viewID{ 0 };
        /// @brief 기록 첨부마다의 기록입니다(파이프라인의 `_history` 첨부 차례 — `FrameViewResources::syncAttachmentHistories` 가 맞춘다). TAA · 볼륨 구름도 여기 하나다.
        vector<FrameAttachmentHistory> _listAttachmentHistory;
        /**
         * @brief 깊이 히스토리 — 지난 프레임에 이 뷰가 남긴 장면 깊이의 R32 실수 사본(RT · RW 텍스처)입니다. GPU 입자의 깊이 충돌이 읽는다(`recordDepthHistories`).
         * @details 깊이 텍스처는 RW 텍스처가 될 수 없고 에뮬 백엔드의 컴퓨트는 샘플 텍스처를 못 읽어서, 프레임 처음에 풀스크린으로 옮겨 둔다.
         *          장면 깊이 첨부는 프레임 사이에 그대로 남아 있으므로 옮기는 때는 다음 프레임의 프레임 그래프다(복사본을 프레임 끝에 따로 만들지 않는다).
         */
        RHITextureSlot _depthHistory;
        float4x4       _depthHistoryViewProj{};           ///< 장면 깊이를 그린 프레임의 뷰-투영(그 프레임 끝에 적는다)
        float3         _depthHistoryEye{};                ///< 그 프레임의 눈 위치
        uint8          _bLastFrameDepthValid{ SW_FALSE }; ///< 장면 깊이 첨부에 이 뷰가 그린 깊이가 남아 있다(풀을 새로 만들면 내린다)
        /**
         * @brief HZB 피라미드 — 깊이 사본에서 지은 최소 · 최대 깊이 밉 사슬의 구조 버퍼(float2, SRV + UAV, 배치는 `HZBLayout`)입니다. 컬링의 가림 판정(t2)과 화면 공간 반사(t11)가 읽는다.
         * @details 깊이 히스토리와 수명이 같고 풀(텍스처) 크기의 배치로 만든다(`FrameViewResources::ensureHZB`). 한 프레임에 여러 번 덮어 짓는다(`HZBOcclusion` 머리말) —
         *          `_hzbLayout` · `_hzbViewProj` 는 지금 버퍼의 것(지은 깊이 사각형 · 그 깊이를 그린 뷰-투영)이고, `_bHZBValid` 는 이번 프레임에 지어 읽을 수 있는지다.
         */
        RHIStructuredBuffer                       _hzb;
        HZBLayout                                 _hzbLayout{};
        float4x4                                  _hzbViewProj{};
        uint8                                     _bHZBValid{ SW_FALSE };
        RHIRejectedRequestCache<RHILogicalExtent> _hzbCreate; ///< HZB · 가림 타일을 못 만든 깊이 크기. 같은 크기로는 다시 만들지 않는다(장치를 놓으면 지운다)
        /**
         * @brief 가림 타일 — HZB 의 16 px 밉(`HZBLayout::kTileMip`)의 최대 깊이를 타일 격자(`HZBLayout::kOcclusionTileSize` px, 텍스처 크기 기준)로 옮긴 구조 버퍼(float, SRV + UAV)입니다.
         * @details 주 시점의 것을 게임 스레드가 몇 프레임 늦게 되읽는다(`HZBOcclusion::requestReadback`). HZB 와 수명이 같다. `_bOcclusionTilesThisFrame` 은 이번 프레임 처음 짓기에서 타일을 썼는지다.
         */
        RHIStructuredBuffer _occlusionTiles;
        uint32              _occlusionColumns{ 0 };
        uint32              _occlusionRows{ 0 };
        uint8               _bOcclusionTilesThisFrame{ SW_FALSE };
        /**
         * @brief 디퍼드 조명 타일 목록의 종류 하나 칸 수입니다 — 풀 크기(G버퍼 알베도)의 타일 수(`FrameViewResources::updateDeferredTileCapacity`).
         * @details 목록(종류 c 는 c × 이 값부터)과 종류마다의 간접 그리기 인자는 뷰 그래프가 만든다(`RenderGraph::createBuffer`). 네이티브 bindless · 간접 인자 능력이 없거나 조명 패스가 없으면 0 이고 조명은 풀스크린이다.
         */
        uint32              _deferredTileCapacity{ 0 };
        RHIStructuredBuffer _transparentRank;           ///< 이 뷰의 투명 순번 테이블(정렬 디스패치 t2). GPU 정렬 백엔드에서 쓴다.
        vector<uint32>      _listTransparentBatchOrder; ///< 이번 프레임 이 뷰의 투명 배치 순서(비면 주 순서를 쓴다)
        /// @brief 이번 프레임 이 뷰의 입자 그리기 순서와 자리(`_listTransparentBatchOrder` 안의 자리)입니다. `_bHasParticleOrder` 가 0 이면 주 시점의 것을 쓴다.
        vector<GPUTransparentParticleSlot> _listParticleSlot;
        uint8                              _bHasParticleOrder{ SW_FALSE }; ///< `_listParticleSlot` 이 이 뷰의 배치 순서와 짝인지
        vector<uint32>                     _listInstanceSlot;              ///< 지금 `_instanceSlotStream` 에 들어 있는 내용(같으면 다시 만들지 않는다)
        RHIGeometryBuffer                  _instanceSlotStream;            ///< 이 뷰의 인스턴스 슬롯 스트림(꼬리만 뷰 순서). 컬링이 없는 백엔드(DX11)에서 쓴다.
        uint32                             _transparentTailBase{ 0 };      ///< 순번 테이블 0번의 인스턴스 번호
        /**
         * @brief 이 뷰의 방향광 그림자(셰이더 상수 · 캐스케이드 타일 · 컬링 절두체)입니다. 주 시점은 프레임의 것, 추가 뷰는 자기 카메라에 맞춘 것이다.
         * @details 추가 뷰가 주 시점 볼륨을 쓰면 다른 곳을 보는 CCTV · 분할 화면은 그림자가 빠진다(언리얼의 뷰별 그림자 뷰).
         */
        ViewShadowData _shadow;
        /// @brief 이 뷰의 그림자 패스 컬링 입력(행렬 · 절두체 · 자기 컬링 상수 버퍼 — 깊이만 쓰므로 정렬은 없다)입니다.
        RenderView _shadowCullInput;
        uint32     _cullSlot{ kMainCullSlot };
        uint32     _shadowCullSlot{ kMainCullSlot + 1u }; ///< 그림자 패스가 쓰는 컬링 슬롯(`kCullSlotsPerView`)
        uint32     _cascadeTileView{ 0 };                 ///< 그림자 타일 표(`FrameRenderState::_shadowTileViewBuffer`)에서 이 뷰의 캐스케이드 0 이 든 원소. 표를 올릴 때 정한다
        uint32     _outputWidth{ 0 };                     ///< 출력 크기(렌더 텍스처, 화면 사각형)
        uint32     _outputHeight{ 0 };
        uint32     _shadowMapResolution{ 0 };                          ///< 풀이 가진 그림자 맵 한 변(0이면 아직 없음). 품질이 바뀌면 풀을 다시 만든다.
        uint32     _skyCloudResolutionDivisor{ 0 };                    ///< 풀이 가진 볼륨 구름 첨부의 나눗수(`SkyCloudSettings::_resolutionDivisor`, 0이면 아직 없음). 품질이 바뀌면 풀을 다시 만든다.
        uint32     _transientAliasGeneration{ 0 };                     ///< 풀을 만들 때 따른 앨리어싱 계획의 세대(`FrameRenderState::_transientAliasGeneration`). 다르면 풀을 다시 만든다.
        uint32     _lightGridIndex{ constant::InvalidIndex::kUint32 }; ///< 이번 프레임 이 뷰의 라이트 그리드 번호(`GPULightBuffer::getGridBase`). 없으면 셰이더는 목록 전체를 돈다
        /// @brief 지난번 이 뷰를 그린 뷰-투영입니다(모션 블러의 `g_PreviousViewProj`). 지터 없는 것이다. 기록을 버리는 프레임(`_bHistoryReset`)은 이번 것으로 둔다(속도 0).
        float4x4 _previousViewProj{};
        /// @brief 지난번 이 뷰를 그린 눈의 월드 위치입니다(`g_PreviousViewPosition`). `_previousViewProj` 와 같은 때 바뀐다.
        float3 _previousViewPosition{};
        /**
         * @brief 자동 노출의 적응 EV 기록 둘(1x1 R32 실수 RT — 히스토그램 컴퓨트가 도는 백엔드는 RW 도)입니다. 프레임마다 번갈아 한쪽을 읽고 다른 쪽에 씁니다.
         * @details 풀과 수명이 같다 — `updateViewTransients` 가 만들고 `releaseViewTransients` 가 놓는다. 새로 만든 기록은 값이 없으므로 그 프레임은 기록을 버린다.
         */
        FrameViewHistory _autoExposureHistory{ FrameViewHistoryLayout::PingPong, FrameViewHistoryIdleRule::Keep };
        /// @brief 이번 프레임의 측정 상수(최소 EV, 최대 EV, 밝아질 때 · 어두워질 때 목표로 다가가는 비율)입니다. 셋업(`prepareAutoExposure`)이 정하고 톤맵 패스는 읽기만 합니다.
        float4  _autoExposureParams{};
        float32 _autoExposureClock{ 0.0f };  ///< 지난번 이 뷰의 노출을 측정한 게임 시각(초, `GPUScene::getVertexAnimationTime`)
        float32 _exposureErrorEv{ 0.0f };    ///< 노출 적응의 남은 오차 상한(EV, `RenderConvergenceSample::advanceExposureError`) — 사진 앞 정착 조건(`RenderAutoExposure`)
        uint32  _stillFrameCount{ 0 };       ///< TAA 기록을 버리지 않고 카메라 · 물체가 서 있던 이어진 프레임 수(`RenderConvergenceSample::advanceStillFrames`)
        uint32  _cameraStillFrameCount{ 0 }; ///< TAA 기록을 버리지 않고 카메라만 서 있던 이어진 프레임 수 — 물체 움직임은 보지 않는다(끝없이 움직이는 캐릭터 장면의 정착)
        /// @brief 되읽은 지금 EV 와 목표 EV 의 차(절댓값) — 감시 값 `Render.ExposureAdaptation`(`FrameAutoExposure::readBackAdaptation`). 지금 기록에서 아직 잰 값이 없으면 비고,
        /// 자동 노출을 걸지 않는 뷰는 0 이다.
        optional<float32> _exposureAdaptationEv{};
        /// 자동 노출 기록(지금 EV · 목표 EV)을 되읽는 중인 티켓입니다. 무효면 읽는 중이 아니다. 렌더 스레드가 프레임을 넘어 쥐므로 `PendingReadback`(쥔 동안 대기 전송 단언)이 아니라
        /// 날 티켓으로 둔다 — 놓기는 `FrameAutoExposure::releaseAutoExposureHistory`.
        RHITransferTicket _exposureReadbackTicket{};
        /// @brief 이번 프레임 이 뷰가 읽는 컬러 그레이딩 LUT 입니다(읽힌 것만, 없으면 nullptr). 셋업(`applyViewEngineConstants`)이 정하고 패스가 역할 이름으로 건다 — 수명은 `PathTextureSet` 가 쥔다.
        const Texture2D* _pColorGradingLUT{ nullptr };
        /// @brief 이번 프레임 이 뷰가 섞는 둘째 LUT 입니다(두 LUT 가 다 읽혔을 때만, 아니면 nullptr — 섞는 무게는 `g_GradeLUT.z`). LUT 와 같은 규칙이다.
        const Texture2D* _pColorGradingLUTBlend{ nullptr };
        /// @brief 이번 프레임 이 뷰가 읽는 블룸 먼지 마스크입니다(읽힌 것만, 없으면 nullptr). LUT 와 같은 규칙이다.
        const Texture2D* _pBloomDirtMask{ nullptr };
        /// @brief 이번 프레임 이 뷰가 그릴 후처리 머티리얼입니다(설정 `_listPostProcessMaterial` 차례 — 그 자리의 패스가 없는 것은 빠진다). PostProcessMaterial 패스가 자기 자리의 것을 그린다.
        vector<PostProcessMaterialPass> _listPostProcessMaterialPass;
        /// @brief 톤맵 앞 · 뒤 자리의 이어 읽기 사본입니다(그 자리에 머티리얼이 둘 이상일 때만 있다 — `FramePostProcessMaterials::prepareView`). 풀과 수명이 같다.
        RHITextureSlot _postProcessChainBeforeTonemap;
        RHITextureSlot _postProcessChainAfterTonemap;
        /// @brief 파이프라인 패스(`RenderPipelineDesc::_listPass` 순서)마다 이번 프레임 이 뷰에서 비활성이면 1(꺼진 효과 · 그릴 것 없는 덧그리기 · 읽는 쪽이 없는 패스) — 뷰 패스 고르기(`applyViewPassSelection`)가 정하고, 기록 때에야 아는 두 패스는 `applyRecordPassSelection` 이 더한다. 실행 입구(`FrameRecorder::executePass`)가 그대로 따른다.
        vector<uint8> _listPassDisabled;
        /// @brief 남은 출력을 다시 읽는 패스(`RenderPassTypeInfo::getCacheInputs`)가 마지막으로 구운 값(`SkyLUTInputs` · 뷰-투영)과, 파이프라인 패스마다 그 값으로 구운 출력이 첨부에 남았으면 1 인 표입니다.
        ///        풀을 새로 만들거나 패스가 한 프레임이라도 빠지면 그 칸이 내린다. 나눠 쓰는 풀(추가 뷰)은 늘 0 이다.
        SkyLUTInputs _skyLUTInputs{};
        float4x4     _skyLUTViewProj{};
        /// @brief 먼 구름 맵을 마지막으로 구운 값입니다(`_listPassCacheValid` 와 함께 본다).
        CloudFarInputs _cloudFarInputs{};
        /// @brief 이번 프레임에 구울 열 묶음입니다. `CloudFarInputs::kColumnSliceCount` 면 통째로 굽는다.
        uint32 _cloudFarDrawSlice{ CloudFarInputs::kColumnSliceCount };
        /// @brief 다음에 구울 열 묶음(돌려 가며 굽는다)과, 값이 바뀐 뒤 아직 굽지 않은 묶음 수입니다.
        uint32        _cloudFarSliceCursor{ 0 };
        uint32        _cloudFarPendingSlices{ 0 };
        vector<uint8> _listPassCacheValid;
        /**
         * @brief FSR 1 의 중간 RT(EASU 출력 = Present 뷰포트 크기, RGB10A2)입니다. 이 뷰가 FSR 로 키울 때만 있다(`prepareUpscale`).
         * @details 크기는 Present 뷰포트(화면 사각형 · 자기 출력)다 — 풀(배율 크기)과 다르고 출력이 바뀌면 다시 만든다.
         */
        RHITextureSlot       _upscaleIntermediate;
        uint64               _captureSerial{ 0 }; ///< 찍는 뷰의 그림 번호(`RenderViewRequest::_captureSerial`). 0 이면 보통 뷰다
        RenderViewOutputType _outputType{ RenderViewOutputType::ScreenRect };
        uint8                _bRenderThisFrame{ SW_FALSE };
        uint8                _bSeenThisFrame{ SW_FALSE };
        uint8                _bHasTransparentRank{ SW_FALSE }; ///< 이번 프레임에 `_transparentRank` 로 정렬한다.
        uint8                _bUsesViewSlotStream{ SW_FALSE }; ///< 이번 프레임에 `_instanceSlotStream` 으로 그린다.
        /**
         * @brief 지금 풀로 이 뷰를 한 번 이상 그렸다 — 시간 누적 기록(TAA 히스토리 · `_previousViewProj` · 자동 노출 EV)에 지난 프레임 값이 있다.
         * @details 풀을 새로 만들면(`updateViewTransients`) 기록도 새것이라 내린다.
         */
        uint8 _bHasHistory{ SW_FALSE };
        /**
         * @brief 이번 프레임은 시간 누적 기록을 버린다 — 처음 그리는 프레임이거나 컷(`RenderViewSettings::_bCut`)이다(언리얼 `bCameraCut`).
         * @details `applyViewProjection` 이 프레임마다 한 번 정하고 TAA(이번 원본만) · 모션 블러(지난 뷰-투영 = 이번 것) · 자동 노출(측정값을 그대로)이 모두 이것 하나를 본다.
         *          기능마다 컷을 따로 읽으면 한 기능만 컷을 빠뜨린다. 기록마다의 버림(`FrameViewHistory::isReset`)도 이것을 포함한다.
         */
        uint8 _bHistoryReset{ SW_TRUE };
        uint8 _bFrameSkipped{ SW_FALSE };     ///< 지난번 그린 뒤 그리지 않은 프레임이 있었다(`markFrameSkipped`) — 다음 `beginViewHistory` 가 기록을 버린다
        uint8 _bResumedAfterSkip{ SW_FALSE }; ///< 이번에 그린 프레임은 건너뛴 프레임 뒤라 기록을 버렸다
        uint8 _bPeriodicDraw{ SW_FALSE };     ///< 지난번과 이번에 그린 프레임이 모두 건너뛴 프레임 뒤다(갱신 주기를 낮춘 뷰). 누적이 쌓이지 않아 사진 앞 정착이 기다리지 않는다
        uint8 _bUpscaleThisFrame{ SW_FALSE }; ///< 이번 프레임에 Present 가 FSR 1(EASU + RCAS)로 키운다(`prepareUpscale`)
        uint8 _bDrawPending{ SW_FALSE };      ///< 스케줄러가 그리라고 한 뒤 아직 그리지 못했다(렌더 텍스처 · 컬링 버퍼 대기) — `acceptDrawRequest` · `isDrawPending`
        uint8 _bTonemapToOutput{ SW_FALSE };  ///< 이번 프레임은 Tonemap 패스가 주 출력에 바로 그리고 Present 는 복사하지 않는다(`FrameRecorder::canDrawTonemapToOutput`)
        /// @brief 자동 렌더 배율이 줄이는 사각형 배율의 하한입니다. 카메라 풀 배율(`CameraRenderOutput::kMinResolutionScale`)과는 따로 정하는 값이다.
        static constexpr float32 kMinRectScale = 0.1f;
        /// @brief 이번 프레임 첨부 풀 안에서 그리는 사각형의 크기입니다(원점 0,0, `updateViewRect`, 언리얼 `FViewInfo::ViewRect` 자리) — 렌더 공간(장면 패스). 풀이 없으면 0 이다.
        RHILogicalExtent _rect{};
        /// @brief 출력 공간(TAA 뒤 후처리 · Present 원본)에서 이번 프레임 그리는 사각형입니다. 렌더 사각형과 같은 배율이라 두 공간의 UV 변환이 같다. 시간 업스케일이 없으면 `_rect` 와 같다.
        RHILogicalExtent _outputRect{};
        /// @brief 지난 프레임의 사각형 / 풀 배율입니다 — TAA 히스토리처럼 지난 프레임 첨부를 읽는 셰이더가 쓴다.
        float2 _previousRectScale{ 1.0f, 1.0f };
        /// @brief 지난 프레임에 실제로 그린 사각형(픽셀)입니다 — 깊이 히스토리를 읽는 쪽이 그대로 쓴다(`scaleToPreviousRect`).
        RHILogicalExtent _previousRect{};
    };

    /**
     * @brief 뷰 하나가 프레임을 넘어 유지하는 상태입니다. 트랜지언트 풀과 나머지 상태(`FrameViewState`)를 가집니다.
     * @details 주 시점은 뷰 목록의 0 번이고(`FrameRenderState::getMainView`), 추가 뷰는 카메라 id(`_viewID`)로 찾는다. 패스 코드는 지금 그리는 뷰
     *          (`FrameRecorder::_pActiveView`)의 것만 본다. 뷰가 바뀌면 트랜지언트 이름(SceneColor 등)이 다른 텍스처를 가리키기 때문이다.
     */
    struct FrameViewTarget : FrameViewState
    {
        TransientAttachmentPool _transientPool;

        /**
         * @brief 풀 밖의 상태를 갓 만든 값으로 되돌립니다. 주소는 그대로라 협력 객체(캡처의 풀 참조 · `FrameRecorder::_pActiveView`)가 쥔 포인터가 산다.
         * @details GPU 자원은 놓지 않는다. 부르는 쪽이 먼저 놓는다(`FrameRenderer::resetViewTargets`). 풀도 그쪽이 비운다.
         */
        void resetState();
        /** @brief 이 뷰의 장면 깊이 첨부(`AttachmentNames::_sceneDepth`)입니다. 파이프라인이 두지 않았으면 텍스처가 빈 값입니다. */
        const TransientAttachmentPool::Attachment& findSceneDepth() const;
        /** @brief 이번 프레임의 뷰 투명 순서(배치 순서 · 입자 자리 · 순번 표 · 슬롯 스트림 깃발)를 비웁니다. 버퍼는 놓지 않는다(`FrameRenderer::releaseViewTransparentOrder`). */
        void clearTransparentOrder();

        /**
         * @brief 이번 프레임 시간 누적 기록을 시작합니다 — 기록을 버릴지(`_bHistoryReset`)를 정하고 그렸다고 표시합니다.
         * @details 버리는 때: 이 풀로 처음 그린다 · 컷 · 지난번 그린 뒤 건너뛴 프레임이 있다(갱신 주기를 낮춘 CCTV — 뷰의 지난 뷰-투영은 몇 프레임 전인데 물체의 지난 행렬은
         *          한 프레임 전이라 속도가 어긋난다. 언리얼 SceneCapture 처럼 매 프레임 그리지 않는 뷰는 시간 누적을 쓰지 않는다). 셋업에서 그리는 뷰마다 프레임에 한 번 부른다
         *          (주 시점은 `FrameRenderer::updateEngineConstants`, 추가 뷰는 `prepareExtraView`). 컬링(가림)이 기록 전에 돌므로 그리기 때(`applyViewProjection`)가 아니라 여기서 정한다.
         *          기록마다 쉬던 프레임 뒤의 버림도 여기서 정한다(`FrameViewHistory::beginFrame` — 지난 프레임의 쓰기 표시는 그 프레임의 패스 고르기 결과다).
         */
        void beginViewHistory()
        {
            _bHistoryReset = ( _bHasHistory == SW_FALSE || _settings._bCut == SW_TRUE || _bFrameSkipped == SW_TRUE ) ? SW_TRUE : SW_FALSE;
            // 한 번 건너뛰고 다시 매 프레임 그리는 뷰(렌더 텍스처를 기다린 프레임)는 정착이 기다리고, 두 번 잇달아 건너뛴 뒤에 그린 뷰만 뺀다.
            const uint8 bResumed = _bHasHistory == SW_TRUE ? _bFrameSkipped : SW_FALSE;
            _bPeriodicDraw       = ( bResumed == SW_TRUE && _bResumedAfterSkip == SW_TRUE ) ? SW_TRUE : SW_FALSE;
            _bResumedAfterSkip   = bResumed;
            _bHasHistory         = SW_TRUE;
            _bFrameSkipped       = SW_FALSE;
            for ( FrameAttachmentHistory& attachmentHistory : _listAttachmentHistory )
            {
                attachmentHistory._history.beginFrame( _bHistoryReset == SW_TRUE );
            }
            _autoExposureHistory.beginFrame( _bHistoryReset == SW_TRUE || _settings._bInstantExposure == SW_TRUE );
            if ( _autoExposureHistory.isReset() )
                _exposureAdaptationEv.reset(); // 버린 기록의 측정값은 새 기록의 것이 아니다 — 다시 잴 때까지 값이 없다
        }
        /** @brief 기록 첨부 @p attachment 의 기록입니다. 그 첨부가 기록을 두지 않으면 nullptr 입니다. */
        FrameViewHistory* findAttachmentHistory( const hashed_string& attachment )
        {
            for ( FrameAttachmentHistory& attachmentHistory : _listAttachmentHistory )
            {
                if ( attachmentHistory._attachment == attachment )
                    return &attachmentHistory._history;
            }
            return nullptr;
        }
        const FrameViewHistory* findAttachmentHistory( const hashed_string& attachment ) const
        {
            for ( const FrameAttachmentHistory& attachmentHistory : _listAttachmentHistory )
            {
                if ( attachmentHistory._attachment == attachment )
                    return &attachmentHistory._history;
            }
            return nullptr;
        }
        /** @brief 기록 첨부 하나라도 이번 프레임에 쌓였으면 true 입니다(시간 누적 — 사진 앞 정착이 기다린다). */
        bool hasWrittenAttachmentHistory() const
        {
            return ContainerUtil::containsIf( _listAttachmentHistory, []( const FrameAttachmentHistory& attachmentHistory )
            { return attachmentHistory._history.isWritten(); } );
        }
        /**
         * @brief 기록 첨부 하나라도 이번 프레임에 버린 채 새로 쌓이면 true 입니다(처음 · 컷 · 쉬던 패스를 다시 켬). 주 시점이면 렌더러의 지터 위상을 처음으로 돌린다(`FrameRecorder::applyViewProjection`).
         * @details TAA 만 보면 TAA 없이 볼륨 구름만 쌓는 주 시점(Forward)의 표본 위상이 앞 씬이 흘린 프레임 수를 따라간다.
         */
        bool hasRestartedAttachmentHistory() const
        {
            return ContainerUtil::containsIf( _listAttachmentHistory, []( const FrameAttachmentHistory& attachmentHistory )
            { return attachmentHistory._history.isWritten() && attachmentHistory._history.isReset(); } );
        }
        /** @brief 이번 프레임에 이 뷰를 그리지 않습니다 — 다음에 그리는 프레임은 시간 누적 기록을 버립니다. */
        void markFrameSkipped() { _bFrameSkipped = SW_TRUE; }
        /**
         * @brief 이번 프레임의 그리기 요청(@p bRequested — 스케줄러의 `RenderViewRequest::_bRender`)을 받습니다. `_bRenderThisFrame` 을 이번 요청으로 덮기 전에 부릅니다.
         * @details 지난 프레임에 그렸으면 밀린 요청이 풀린다. 요청을 받으면 이번 프레임에 실제로 그릴 때까지 밀린다 — 갱신 주기를 낮춘 뷰는 요청한 프레임에 렌더 텍스처가
         *          아직 없으면 다음 주기까지 그리지 않으므로, 사진 앞 정착이 그 뷰가 버린 뒤 한 번은 그려졌는지 본다(`isDrawPending`).
         */
        void acceptDrawRequest( uint8 bRequested )
        {
            if ( _bRenderThisFrame == SW_TRUE )
                _bDrawPending = SW_FALSE;
            if ( bRequested == SW_TRUE )
                _bDrawPending = SW_TRUE;
        }
        /** @brief 그리라는 요청을 받고 아직 그리지 못했으면 true 입니다(이번 프레임의 그리기가 끝난 뒤 — `FrameRenderer::getConvergenceSample` 이 읽는다). */
        bool isDrawPending() const { return _bDrawPending == SW_TRUE && _bRenderThisFrame == SW_FALSE; }
        /**
         * @brief 이번 프레임 그린 시간 누적을 사진 앞 정착이 기다려야 하면 true 입니다. 기록 첨부가 쌓였고, 갱신 주기를 낮춰 그릴 때마다 기록을 버리는 뷰가 아니다.
         *        정착은 이런 뷰 모두의 정지 프레임 · 지터 위상을 기다린다(`FrameRenderer::getConvergenceSample`).
         */
        bool hasTemporalAccumulation() const { return _bRenderThisFrame == SW_TRUE && _bPeriodicDraw == SW_FALSE && hasWrittenAttachmentHistory(); }
        /** @brief 이 뷰의 지터 한 바퀴 표본 수입니다. 렌더 크기(풀) / 출력 크기 배율로 정한다(`TemporalJitterSequence::computePhaseCount` — 시간 업스케일이면 늘어난다). */
        uint32 computeTemporalJitterPhaseCount() const
        {
            const uint32 outputWidth = _transientPool.getOutputWidth();
            return TemporalJitterSequence::computePhaseCount( outputWidth > 0 ? static_cast<float32>( _transientPool.getWidth() ) / static_cast<float32>( outputWidth ) : 1.0f );
        }

        /**
         * @brief 풀 크기는 그대로 두고 그리는 사각형만 @p rectScale 로 정합니다(자동 렌더 배율). 지난 사각형 배율은 `_previousRectScale` 로 옮깁니다.
         * @details 풀(첨부 · TAA · 깊이 히스토리)은 다시 만들지 않는다 — 할당이 0 이고 히스토리가 남는다. 지난 프레임 첨부는 지난 배율로 읽는다(PassCB g_ViewRectScale.zw).
         *          풀을 만든 뒤(`FrameViewResources::updateViewTransients`) 셋업에서 프레임마다 한 번 부른다.
         */
        void updateViewRect( float32 rectScale )
        {
            _previousRect       = _rect;
            _previousRectScale  = computeRectScale();
            const float32 scale = MathUtil::clamp( rectScale, kMinRectScale, 1.0f );
            _rect._width        = scaleExtentToRect( _transientPool.getWidth(), scale );
            _rect._height       = scaleExtentToRect( _transientPool.getHeight(), scale );
            // 출력 공간도 같은 배율로 줄인다 — 자동 렌더 배율이 두 공간에 같은 비율로 들어 렌더 공간 첨부(깊이 · 속도)를 출력 공간 패스가 같은 UV 로 읽는다.
            _outputRect._width  = scaleExtentToRect( _transientPool.getOutputWidth(), scale );
            _outputRect._height = scaleExtentToRect( _transientPool.getOutputHeight(), scale );
        }
        /**
         * @brief 지난 프레임 첨부 한 축(@p attachmentExtent, 깊이 히스토리)에서 지난 프레임이 실제로 그린 사각형 픽셀 수입니다(`_previousRect` 그대로. 배율로 다시 셈하지 않아 1 픽셀도 어긋나지 않는다).
         * @details 깊이 히스토리를 읽는 쪽(가림 타일 · 컬링의 가림 판정 · GPU 입자 깊이 충돌)은 화면 UV 에 이 크기를 곱해 텍셀을 고른다 — 사각형 밖 옛 깊이를 읽지 않는다.
         *          지난 사각형이 없으면(처음 그리는 프레임) 첨부 전체이고, 첨부보다 크지 않다.
         */
        uint32 scaleToPreviousRect( uint32 attachmentExtent, bool bHorizontal ) const
        {
            const uint32 previous = bHorizontal ? _previousRect._width : _previousRect._height;
            return previous == 0 || previous > attachmentExtent ? attachmentExtent : previous;
        }
        /**
         * @brief 첨부 한 축(@p attachmentExtent)에서 사각형이 덮는 픽셀 수입니다. 풀 크기를 따르지 않는 첨부(그림자 맵)나 사각형이 풀 전체면 그대로입니다.
         * @details 나눗수 첨부(반해상도)는 비율로 올림한다 — 사각형 가장자리 픽셀이 빠지지 않게.
         */
        uint32 scaleToRect( uint32 attachmentExtent, bool bViewSized, RenderResolutionSpace space, bool bHorizontal ) const
        {
            const RHILogicalExtent& spaceRect  = space == RenderResolutionSpace::Output ? _outputRect : _rect;
            const uint32            pool       = _transientPool.getExtent( space, bHorizontal );
            const uint32            rect       = bHorizontal ? spaceRect._width : spaceRect._height;
            const bool              bWholePool = pool == 0 || rect == 0 || rect >= pool;
            if ( bViewSized == false || bWholePool )
                return attachmentExtent;
            const uint64 scaled = MathUtil::divideAndRoundUp<uint64>( static_cast<uint64>( attachmentExtent ) * rect, pool );
            return scaled < 1u ? 1u : static_cast<uint32>( scaled );
        }
        /** @brief 첨부 @p attachment 한 축에서 사각형이 덮는 픽셀 수입니다 — 첨부의 크기 · 크기 따름 · 공간으로 위 함수를 부른다. */
        uint32 scaleToRect( const TransientAttachmentPool::Attachment& attachment, bool bHorizontal ) const
        {
            return scaleToRect( bHorizontal ? attachment._width : attachment._height, attachment._bViewSized != 0, attachment._space, bHorizontal );
        }

    private:
        /** @brief 풀 한 축 @p poolExtent 를 사각형 배율 @p scale 로 줄인 픽셀 수입니다(반올림, 1 이상 풀 이하). 풀이 없으면 0 입니다. */
        static uint32 scaleExtentToRect( uint32 poolExtent, float32 scale )
        {
            const uint32 scaled = MathUtil::roundToInt<uint32>( static_cast<float32>( poolExtent ) * scale );
            return poolExtent == 0 ? 0u : MathUtil::clamp( scaled, 1u, poolExtent );
        }

        /** @brief 이번 사각형 / 풀 배율입니다. 풀이나 사각형이 없으면 1 입니다. */
        float2 computeRectScale() const
        {
            const uint32 poolW   = _transientPool.getWidth();
            const uint32 poolH   = _transientPool.getHeight();
            const bool   bNoPool = poolW == 0 || poolH == 0;
            const bool   bNoRect = _rect._width == 0 || _rect._height == 0;
            if ( bNoPool || bNoRect )
                return float2::UnitScale;
            return float2{ static_cast<float32>( _rect._width ) / static_cast<float32>( poolW ), static_cast<float32>( _rect._height ) / static_cast<float32>( poolH ) };
        }
    };
} // namespace sw
