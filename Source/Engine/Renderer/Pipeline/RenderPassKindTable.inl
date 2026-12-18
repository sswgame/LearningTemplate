/**
 * @file RenderPassKindTable.inl
 * @brief 패스 종류 표의 줄입니다. RenderPassKindInfo.h 끝에서만 포함한다.
 * @details 표가 헤더에 있어 종류 분류(`RenderPassKindInfo::isViewPass` · `RenderPassKindInfo::isRepeatableViewPass`)와 표 조회가 컴파일 때 답한다 — `findUniquePass<kType>` 의 static_assert 가 그것을 본다.
 *          줄은 빌더 식 하나씩이다(`Row`). 종류마다 한 줄인지(`hasEveryKindOnce`)와 줄 사이 규칙(`isTableConsistent`)은 RenderPassKindInfo.cpp 의 static_assert 가 한 번 본다.
 */
#pragma once
#include "Core/Base/EnumUtil.h"

#include "Engine/Graphics/Shader/Binding/GPUCullShader.h"
#include "Engine/Renderer/Pipeline/GBufferLayout.h"

#include <initializer_list>

namespace sw
{
    /**
     * @struct RenderPassKindTable
     * @brief 종류마다 한 줄을 짓는 곳입니다. 표의 private 칸(실행 종류 · 범위)은 이 형식만 쓴다(`RenderPassKindInfo` 의 friend).
     */
    struct RenderPassKindTable
    {
        /// G버퍼 MRT 의 고정 포맷입니다. 명세 한 벌(`GBufferAttachmentDesc`: 알베도 · 노멀 · 머티리얼, 판 번호 있음)의 값을 옮긴다.
        /// 주소를 그대로 쥐지 않는다 — `GBufferLayout` 은 SW_API 라 다른 모듈(DevTools · 에디터)에서는 dllimport 이고, 그 주소는 상수식이 아니다.
        static constexpr RHIFormat kArrGBufferColorFormat[] = { GBufferLayout::kArrColorFormat[0], GBufferLayout::kArrColorFormat[1], GBufferLayout::kArrColorFormat[2],
                                                                GBufferLayout::kArrColorFormat[3], GBufferLayout::kArrColorFormat[4], GBufferLayout::kArrColorFormat[5] };
        static_assert( sizeof( kArrGBufferColorFormat ) / sizeof( RHIFormat ) == GBufferLayout::kAttachmentCount, "G버퍼 첨부 수가 바뀌면 위 목록을 고친다" );

        /// 깊이 히스토리의 고정 포맷입니다(깊이 하나 — 컴퓨트가 RW 텍스처로 읽는다. R32 실수는 네 백엔드 모두 형식 있는 UAV 읽기가 된다).
        static constexpr RHIFormat kArrDepthHistoryFormat[] = { RHIFormat::R32_FLOAT };

        /// 자동 노출 기록의 고정 포맷입니다 — R: 지금 EV(톤맵이 읽는다), G: 목표 EV(되읽어 적응이 남은 정도를 본다). 음수 EV 가 있어 UNORM 은 안 된다.
        /// 기록 텍스처도 이 값으로 만든다(`FrameAutoExposure::ensureAutoExposureHistory`) — PSO 와 텍스처 포맷이 갈라지면 DX12 · Vulkan 이 G 를 쓰지 않는다.
        static constexpr RHIFormat kArrAutoExposureFormat[] = { RHIFormat::R32G32_FLOAT };

        /// FSR 1 중간 RT 의 고정 포맷입니다(EASU 출력 — 톤맵한 [0,1] 색이라 AMD 권고대로 32 bpp).
        static constexpr RHIFormat kArrUpscaleIntermediateFormat[] = { RHIFormat::R8G8B8A8_UNORM };
        /// HDR 화면 출력의 고정 포맷 — HDR10 백버퍼, scRGB 백버퍼 · 장면 출력 RT(`FrameDisplayEncode`)는 R16G16B16A16 실수다.
        static constexpr RHIFormat kArrDisplayHDR10Format[] = { RHIFormat::R10G10B10A2_UNORM };
        static constexpr RHIFormat kArrDisplaySceneFormat[] = { RHIFormat::R16G16B16A16_FLOAT };

        using Role      = EngineTextureRole;
        using Flag      = RenderPassTraitFlag;
        using Execution = RenderPassExecution;
        using Scope     = RenderPassScope;

        /// 씬 메시를 그려 화면 색을 만드는 지오메트리 패스의 공통 플래그입니다.
        static constexpr uint32 kSceneColorPassFlags = Flag::kDrawsSceneMeshes | Flag::kUsesMaterialShader | Flag::kAppliesViewMode | Flag::kDrawsDeclaredColor;

        /** @brief 필수 · 선택 역할 목록으로 입력 계약을 만듭니다. */
        static constexpr RenderPassInputSignature makeContract( std::initializer_list<Role> listRequired, std::initializer_list<Role> listOptional )
        {
            RenderPassInputSignature contract{};
            for ( const Role role : listRequired )
            {
                contract._arrRequired[contract._requiredCount++] = role;
            }
            for ( const Role role : listOptional )
            {
                contract._arrOptional[contract._optionalCount++] = role;
            }
            return contract;
        }

        /**
         * @struct Row
         * @brief 표 한 줄을 짓는 빌더입니다. 칸마다 값을 정하는 함수가 자기를 돌려줘 줄 하나가 식 하나다 — switch 의 빠진 break 로 앞 줄이 다음 줄에 덮이는 길이 없다.
         * @details 기본 생성자가 없어 `RowList` 에 줄이 모자라면 컴파일이 멈춘다. 정하지 않은 칸은 `RenderPassKindInfo` 의 기본값이다(컬러 RT 하나 · 그래픽스).
         */
        struct Row
        {
            RenderPassKindInfo _info;

            constexpr explicit Row( RenderPassKind type )
                : _info{}
            {
                _info._type = type;
            }
            constexpr Row& scope( Scope value )
            {
                _info._scope = value;
                return *this;
            }
            constexpr Row& execution( Execution value )
            {
                _info._execution = value;
                return *this;
            }
            constexpr Row& shader( DataPath EngineDefaultAssets::* pShader )
            {
                _info._pDefaultShader = pShader;
                return *this;
            }
            constexpr Row& passDefine( const utf8* pDefine )
            {
                _info._pPassDefine = pDefine;
                return *this;
            }
            constexpr Row& requiredMaterialDefine( const utf8* pDefine )
            {
                _info._pRequiredMaterialDefine = pDefine;
                return *this;
            }
            constexpr Row& excludedMaterialDefine( const utf8* pDefine )
            {
                _info._pExcludedMaterialDefine = pDefine;
                return *this;
            }
            constexpr Row& colorFormat( const RHIFormat* pFormat )
            {
                _info._pColorFormat = pFormat;
                return *this;
            }
            constexpr Row& colorTargets( uint32 count )
            {
                _info._colorTargetCount = count;
                return *this;
            }
            constexpr Row& blend( RenderPassBlend value )
            {
                _info._blend = value;
                return *this;
            }
            constexpr Row& contract( const RenderPassInputSignature& value )
            {
                _info._inputContract = value;
                return *this;
            }
            constexpr Row& historyRole( Role value )
            {
                _info._defaultHistoryRole = value;
                return *this;
            }
            constexpr Row& targetSource( RenderPassKind value )
            {
                _info._targetSourceType = value;
                return *this;
            }
            constexpr Row& computeParameters( const ComputeShaderParameterInfo* pParameters, uint32 count )
            {
                _info._pComputeParameters    = pParameters;
                _info._computeParameterCount = count;
                return *this;
            }
            constexpr Row& engineResources( std::initializer_list<RenderPassEngineResource> listResource )
            {
                for ( const RenderPassEngineResource resource : listResource )
                {
                    _info._engineResourceMask |= EnumUtil::bit<uint32>( resource );
                }
                return *this;
            }
            constexpr Row& flags( uint32 value )
            {
                _info._flags = value;
                return *this;
            }
            constexpr Row& requiredVisibleBatches( RenderPassVisibility value )
            {
                _info._requiredVisibleBatches = value;
                return *this;
            }
            constexpr Row& cacheInputs( RenderPassCacheInputs value )
            {
                _info._cacheInputs = value;
                return *this;
            }
            constexpr Row& diagnosticRequest( uint8 RenderDiagnosticsPolicy::* pRequest )
            {
                _info._pDiagnosticRequest = pRequest;
                return *this;
            }
            constexpr Row& highlightStyles( std::initializer_list<InstanceHighlightStyle> listStyle )
            {
                for ( const InstanceHighlightStyle style : listStyle )
                {
                    _info._highlightStyleMask = static_cast<uint8>( _info._highlightStyleMask | EnumUtil::bit<uint32>( style ) );
                }
                return *this;
            }
        };

        /** @brief 종류마다 한 줄입니다(줄 차례는 읽기 좋은 차례이고 칸 번호는 `_type` 이 정한다). 넘치면 초기화 목록이 넘쳐 컴파일이 멈춘다. */
        struct RowList
        {
            Row _arrRow[kRenderPassKindCount];
        };

        /** @brief 표의 줄입니다. 줄 하나가 종류 하나의 사실이다. */
        static constexpr RowList makeRows()
        {
            // 줄마다 칸 하나씩 아래로 적는다 — clang-format 은 주석이 낀 초기화 목록을 들쑥날쑥하게 민다.
            // clang-format off
            return RowList{ {
                Row( RenderPassKind::Invalid )
                    .scope( Scope::Internal ),
                // 패스 define 은 머티리얼 셰이더로 그리는 배치(알파 컷오프 · 정점 변형)가 빛 행렬 퍼뮤테이션을 고르는 데 쓴다.
                Row( RenderPassKind::Shadow )
                    .scope( Scope::RepeatableView )
                    .shader( &EngineDefaultAssets::_shaderShadowDepth )
                    .passDefine( kPassShadowDefine )
                    .colorTargets( 0 )
                    .flags( Flag::kDepthTest | Flag::kDepthWrite | Flag::kDepthOnly | Flag::kDrawsSceneMeshes )
                    .engineResources( { RenderPassEngineResource::ShadowCacheLayer } ),
                // 그림자와 같은 셰이더 파일을 카메라 행렬로 그린다(패스 define 이 행렬을 고른다).
                Row( RenderPassKind::DepthPrepass )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderShadowDepth )
                    .passDefine( kPassDepthPrepassDefine )
                    .colorTargets( 0 )
                    .flags( Flag::kDepthTest | Flag::kDepthWrite | Flag::kDepthOnly | Flag::kDrawsSceneMeshes ),
                // 입력은 그림자 맵 둘(방향광 · 점광 스폿) · 접촉 그림자(깊이 프리패스 뒤의 ContactShadow 패스) · DBuffer 셋(깊이 프리패스 뒤의 Decal 패스) · 구름 그림자 맵 ·
                // AO(깊이 프리패스 뒤의 SSAO 패스)이고 모두 선택이다. 접촉 그림자 · DBuffer · 구름 그림자 · AO 는 꺼지면 출력이 없다.
                Row( RenderPassKind::ForwardOpaque )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderForwardLit )
                    .contract( makeContract( {}, { Role::ShadowMap, Role::LocalShadowMap, Role::ContactShadow, Role::DBufferA, Role::DBufferB, Role::DBufferC, Role::CloudShadow, Role::AmbientOcclusion } ) )
                    .flags( Flag::kDepthTest | Flag::kDepthWrite | Flag::kMaterialFixedState | Flag::kMaterialBlend | Flag::kWritesVelocity | Flag::kHasInputContract | kSceneColorPassFlags ),
                // define 은 이 PSO 를 물려받는 머티리얼 변형까지 MRT 서명으로 컴파일되게 한다. 입력은 DBuffer 셋(Decal 패스 — 데칼이 없는 뷰는 출력이 없다)뿐이고 선택이다.
                Row( RenderPassKind::GBuffer )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderGBuffer )
                    .passDefine( kPassGBufferDefine )
                    .excludedMaterialDefine( kMaterialForwardOnlyDefine )
                    .colorFormat( kArrGBufferColorFormat )
                    .colorTargets( GBufferLayout::kAttachmentCount )
                    .contract( makeContract( {}, { Role::DBufferA, Role::DBufferB, Role::DBufferC } ) )
                    .flags( Flag::kDepthTest | Flag::kDepthWrite | Flag::kMaterialFixedState | Flag::kWritesVelocity | Flag::kHasInputContract | kSceneColorPassFlags ),
                // AO 는 조명의 입력이다 — 앰비언트 · 프로브 빛에만 곱한다(deferred_lighting.hlsl). 후처리(Bloom · Present)는 AO 를 받지 않는다(최종 색 전체에 곱하면 자체 발광 · 반투명까지 어두워진다).
                Row( RenderPassKind::Lighting )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderDeferredLighting )
                    .contract( makeContract( { Role::GBufferAlbedo, Role::GBufferNormal, Role::GBufferMaterial, Role::GBufferCustomData, Role::SceneDepth }, { Role::ShadowMap, Role::LocalShadowMap, Role::ContactShadow, Role::AmbientOcclusion, Role::CloudShadow } ) )
                    .flags( Flag::kGenericFullscreen | Flag::kDrawsDeclaredColor | Flag::kHasInputContract )
                    .engineResources( { RenderPassEngineResource::DeferredTileArgs, RenderPassEngineResource::DeferredTileList } ),
                // 블렌드를 켜고 깊이 쓰기를 끄는 것까지가 패스의 몫이다. 어떤 퍼뮤테이션으로 그릴지는 머티리얼이 정한다.
                Row( RenderPassKind::Transparent )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderForwardLit )
                    .blend( RenderPassBlend::Straight )
                    .flags( Flag::kDepthTest | Flag::kDrawsTransparentBatch | Flag::kMaterialFixedState | Flag::kMaterialBlend | kSceneColorPassFlags ),
                // 꺼지면(후처리를 끈 뷰 · 품질) 기록하지 않고 출력이 없다 — 읽는 쪽은 AO 역할을 바인딩하지 않아 가림 없음(1)이다(kOmittedWhenOff).
                // G버퍼 노멀은 선택이다. 포워드는 노멀을 깊이에서 복원한다(kAmbientOcclusionNormalFromDepthDefine, 로드 검증이 둘 중 하나만 받는다).
                Row( RenderPassKind::SSAO )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderSSAO )
                    .contract( makeContract( { Role::SceneDepth }, { Role::GBufferNormal } ) )
                    .flags( Flag::kGenericFullscreen | Flag::kDrawsDeclaredColor | Flag::kHasInputContract | Flag::kSkipsWithoutPostProcess | Flag::kOmittedWhenOff ),
                // 켠 빛이 없거나 후처리를 끈 뷰는 기록하지 않고 출력이 없다 — 읽는 쪽은 접촉 그림자 역할을 바인딩하지 않아 1 이다(kOmittedWhenOff, FrameViewResources::applyViewPassSelection).
                Row( RenderPassKind::ContactShadow )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderContactShadow )
                    .contract( makeContract( { Role::SceneDepth }, {} ) )
                    .flags( Flag::kGenericFullscreen | Flag::kDrawsDeclaredColor | Flag::kHasInputContract | Flag::kSkipsWithoutPostProcess | Flag::kOmittedWhenOff ),
                // BloomBright(반해상도 밝은 부분)를 선언하면 그것을 업샘플해 더하고, 없으면 원본에서 밝은 부분을 직접 구한다.
                // 꺼지면 출력이 원본을 가리킨다(AO 적용도 함께 빠진다). 그때 BloomBright · AO 를 읽는 패스가 없으면 그 패스들도 돌지 않는다(applyViewPassSelection).
                Row( RenderPassKind::Bloom )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderPostBloom )
                    .contract( makeContract( { Role::SourceColor }, { Role::BloomBright } ) )
                    .flags( Flag::kGenericFullscreen | Flag::kDrawsDeclaredColor | Flag::kHasInputContract | Flag::kSkipsWithoutPostProcess | Flag::kBypassesToSource ),
                // 출력은 낮춘 해상도 첨부다(파이프라인이 `_resolutionDivisor` 로 정한다). 읽는 블룸이 꺼진 뷰에서는 읽는 패스가 없어 돌지 않는다(applyViewPassSelection).
                // 원본은 앞 단계다. 둘째 단계는 BloomBright 를 패스 입력 역할(`_listInputRole`)로 원본에 건다.
                // 피라미드 단계마다 패스 하나라 여러 번 둔다(언리얼 · URP 블룸 체인도 단계가 패스다). PSO 와 실행은 패스 서술로 고른다(`getPassPSO` · 이름의 컴퓨트 PSO).
                Row( RenderPassKind::BloomDownsample )
                    .scope( Scope::RepeatableView )
                    .shader( &EngineDefaultAssets::_shaderPostBloom )
                    .passDefine( kPassBloomDownsampleDefine )
                    .contract( makeContract( { Role::SourceColor }, {} ) )
                    .execution( Execution::GraphicsOrCompute )
                    .flags( Flag::kGenericFullscreen | Flag::kDrawsDeclaredColor | Flag::kHasInputContract ),
                // 블렌드는 XML 의 `_blendPreset="Premultiplied"` 다(RenderGraphPassDesc.h BloomUpsample). 다운 단계처럼 읽는 합성이 없으면 돌지 않는다.
                Row( RenderPassKind::BloomUpsample )
                    .scope( Scope::RepeatableView )
                    .shader( &EngineDefaultAssets::_shaderPostBloom )
                    .passDefine( kPassBloomUpsampleDefine )
                    .contract( makeContract( { Role::SourceColor }, {} ) )
                    .flags( Flag::kGenericFullscreen | Flag::kDrawsDeclaredColor | Flag::kHasInputContract ),
                // 꺼지면(후처리를 끈 뷰 · 품질) 출력이 원본을 가리킨다(kBypassesToSource) — 출력은 원본과 같은 HDR 형식이어야 한다(검증 3-6).
                Row( RenderPassKind::Outline )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderPostOutline )
                    .contract( makeContract( { Role::SourceColor, Role::SceneDepth }, {} ) )
                    .flags( Flag::kGenericFullscreen | Flag::kDrawsDeclaredColor | Flag::kHasInputContract | Flag::kSkipsWithoutPostProcess | Flag::kBypassesToSource ),
                // 기록은 화면 속도(물체 움직임 포함)로 지난 프레임 자리를 찾고 이번 원본의 이웃 범위로 자른다(taa.hlsl). 속도는 3x3 에서 가장 가까운 깊이의 것을 쓴다.
                // 하늘(깊이 1)은 속도 출력이 없어 깊이 · 지난 뷰-투영으로 카메라 재투영만 한다.
                // 후처리를 끈 뷰(CCTV)에서는 패스를 기록하지 않고 출력이 원본을 가리킨다(kBypassesToSource, 출력은 원본과 같은 형식 — 검증 3-6).
                // 일반 풀스크린 패스가 아니라 실행은 executeOverOutputPass 이고, 기록은 셋업이 출력 형식으로 만든다(FrameViewResources::updateOutputHistory).
                // 기록(지난 출력)을 거는 칸. 실행의 공통 단계가 건다(FrameRecorder::bindOutputHistory)
                Row( RenderPassKind::TAA )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderTAA )
                    .contract( makeContract( { Role::SourceColor, Role::SceneDepth, Role::Velocity }, {} ) )
                    .historyRole( Role::GBufferAlbedo )
                    .flags( Flag::kHasInputContract | Flag::kDrawsDeclaredColor | Flag::kSkipsWithoutPostProcess | Flag::kBypassesToSource ),
                Row( RenderPassKind::Tonemap )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderTonemap )
                    // 가림 · 속도는 보기 모드의 화면 버퍼 보기만 읽는다(post_grade.hlsli CameraGrade::applyScreenBuffer). 걸리지 않으면 흰색 · 회색이다.
                    .contract( makeContract( { Role::SourceColor }, { Role::AmbientOcclusion, Role::Velocity } ) )
                    .flags( Flag::kGenericFullscreen | Flag::kDrawsDeclaredColor | Flag::kHasInputContract ),
                // 화면에 낼 색(SourceColor)은 필수 입력이다 — 옛 코드는 선언이 없으면 "가장 나중 컬러" 를 이름 후보로 짐작했다(resolvePresentSource).
                // 후처리 체인(post_chain.hlsl)을 겸하면 깊이를 읽는다. BloomBright(BloomDownsample 출력)를 선언하면 체인의 블룸이 그것을 업샘플한다(모바일 파이프라인의 1/4 블룸).
                // 셰이더 메시지 대상이다(kGPUMessageTarget) — PresentOutput::write 의 SW_GPU_PRINT(고른 픽셀의 화면 색, 어느 Present 셰이더든).
                Row( RenderPassKind::Present )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderFullscreenBlit )
                    // 가림 · 속도는 톤맵을 겸한 체인의 화면 버퍼 보기만 읽는다(Tonemap 과 같은 계약).
                    .contract( makeContract( { Role::SourceColor }, { Role::SceneDepth, Role::BloomBright, Role::AmbientOcclusion, Role::Velocity } ) )
                    .flags( Flag::kHasInputContract | Flag::kOutputPass | Flag::kGPUMessageTarget )
                    .engineResources( { RenderPassEngineResource::UpscaleIntermediate } ),
                // 뒤집은 껍질 — 머티리얼 셰이더(toon.hlsl)의 외곽선 퍼뮤테이션으로, 외곽선을 켠 머티리얼의 배치만 앞면을 컬링해 그린다.
                // 깊이는 테스트 · 쓰기 모두 한다(뒤에 오는 반투명이 외곽선에 가려진다). 뷰 모드는 받지 않는다(와이어프레임에서는 패스가 빠진다).
                Row( RenderPassKind::MeshOutline )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderToon )
                    .passDefine( kPassMeshOutlineDefine )
                    .requiredMaterialDefine( kMaterialOutlineDefine )
                    .flags( Flag::kDepthTest | Flag::kDepthWrite | Flag::kDrawsSceneMeshes | Flag::kUsesMaterialShader | Flag::kCullFront | Flag::kDrawsDeclaredColor ),
                // 하늘 — 깊이 1 의 풀스크린 삼각형을 깊이 테스트(LessEqual)로 그려 빈 곳만 칠한다. 깊이는 쓰지 않는다(전용 실행: 하늘이 없거나 표면 값 보기면 건너뛴다).
                // 하늘 값은 엔진 상수(g_Sky*)로 받는다. 입력은 그려 둔 장면 색 · 깊이 뒤에 서게 하는 순서 선언이라 둘 다 선택이다(셰이더는 읽지 않는다).
                // 볼륨 구름(VolumetricClouds 출력)과 대기 LUT 둘(하늘 보기 · 전달률)만 읽는다 — 그 패스가 돌지 않은 뷰는 걸지 않는다.
                Row( RenderPassKind::Sky )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderSky )
                    .contract( makeContract( {}, { Role::SourceColor, Role::SceneDepth, Role::SkyClouds, Role::SkyTransmittance, Role::SkyView } ) )
                    .flags( Flag::kDepthTest | Flag::kHasInputContract | Flag::kDrawsDeclaredColor ),
                // 화면 2D — 사각형 구조버퍼(t11)를 인스턴스로 그린다(전용 실행: CanvasRenderer). 깊이 없음 · 프리멀티플라이 블렌드.
                // 입력 계약은 비어 있다 — 첨부를 읽지 않으므로 선언한 입력은 검증 오류다.
                Row( RenderPassKind::Canvas )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderCanvas )
                    .contract( makeContract( {}, {} ) )
                    .blend( RenderPassBlend::Premultiplied )
                    .flags( Flag::kHasInputContract | Flag::kOutputPass ),
                // 디퍼드의 G버퍼가 뺀 배치(MATERIAL_FORWARD_ONLY)만 조명 패스 뒤에 포워드로 그린다. 깊이는 G버퍼가 쓴 장면 깊이에 테스트 · 쓰기 한다.
                Row( RenderPassKind::ForwardOnlyOpaque )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderForwardLit )
                    .requiredMaterialDefine( kMaterialForwardOnlyDefine )
                    .flags( Flag::kDepthTest | Flag::kDepthWrite | Flag::kMaterialFixedState | Flag::kMaterialBlend | Flag::kWritesVelocity | kSceneColorPassFlags ),
                // 효과 패스다 — 렌즈가 핀홀(조리개 0) · 직교 · 후처리를 끈 뷰는 패스를 기록하지 않고 출력이 원본을 가리킨다(kBypassesToSource).
                Row( RenderPassKind::DepthOfField )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderDepthOfField )
                    .contract( makeContract( { Role::SourceColor, Role::SceneDepth }, {} ) )
                    .execution( Execution::GraphicsOrCompute )
                    .flags( Flag::kGenericFullscreen | Flag::kDrawsDeclaredColor | Flag::kHasInputContract | Flag::kSkipsWithoutPostProcess | Flag::kBypassesToSource ),
                // 강조 외곽선 — 머티리얼과 무관한 엔진 셰이더로 Outline 인스턴스가 있는 불투명 배치만 그리고(`highlightStyles`), 그 안에서도 Outline 인스턴스만 정점이 남는다.
                // 깊이는 테스트만 한다(쓰면 뒤의 반투명이 껍질에 가려진다). 앞면을 컬링한 껍질이라 몸 둘레만 보인다. 타깃은 선언한 컬러 출력이다.
                Row( RenderPassKind::HighlightOutline )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderHighlightOutline )
                    .highlightStyles( { InstanceHighlightStyle::Outline } )
                    .flags( Flag::kDepthTest | Flag::kDrawsSceneMeshes | Flag::kCullFront | Flag::kDrawsDeclaredColor | Flag::kRequiresPassDesc ),
                // 감각 모드 — 같은 셰이더의 Sense 퍼뮤테이션을 깊이 테스트 없이 그려 벽 너머의 대상도 보인다.
                Row( RenderPassKind::HighlightSense )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderHighlightOutline )
                    .passDefine( kPassHighlightSenseDefine )
                    .highlightStyles( { InstanceHighlightStyle::Sense } )
                    .flags( Flag::kDrawsSceneMeshes | Flag::kCullFront | Flag::kDrawsDeclaredColor | Flag::kRequiresPassDesc ),
                // 실루엣 두 패스 — 같은 셰이더의 퍼뮤테이션이다. 깊이 비교 · 스텐실 · 블렌드는 패스 서술(XML)이 정한다. 스텐실을 쓰므로 깊이 첨부가 있어야 한다.
                Row( RenderPassKind::HighlightOccludedMask )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderHighlightOutline )
                    .passDefine( kPassHighlightOccludedMaskDefine )
                    .highlightStyles( { InstanceHighlightStyle::OccludedFill, InstanceHighlightStyle::OccludedOutline } )
                    .flags( Flag::kDepthTest | Flag::kDrawsSceneMeshes | Flag::kDrawsDeclaredColor | Flag::kRequiresPassDesc ),
                Row( RenderPassKind::HighlightOccluded )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderHighlightOutline )
                    .passDefine( kPassHighlightOccludedDefine )
                    .highlightStyles( { InstanceHighlightStyle::OccludedFill, InstanceHighlightStyle::OccludedOutline } )
                    .flags( Flag::kDepthTest | Flag::kDrawsSceneMeshes | Flag::kDrawsDeclaredColor | Flag::kRequiresPassDesc ),
                // 안개 — 장면 깊이로 시선 위 광학 두께를 구해 선언한 컬러 출력(앞 패스가 칠한 색) 위에 프리멀티플라이 블렌드한다(색 = 안개색 × 불투명도, 알파 = 불투명도).
                // 색 첨부를 읽지 않으므로 입력은 장면 깊이와 공중 원근 LUT 다 — 읽으면서 쓰는 첨부가 없다. 전용 실행(안개도 공중 원근도 없는 뷰 · 표면 값 보기는 그리지 않는다).
                // 볼륨 안개(VolumetricFogIntegrate 출력)는 선택이다. 그 패스가 돌지 않은 뷰는 걸지 않아 평범한 안개다.
                Row( RenderPassKind::Fog )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderFog )
                    .contract( makeContract( { Role::SceneDepth }, { Role::SkyAerialPerspective, Role::FogVolume } ) )
                    .blend( RenderPassBlend::Premultiplied )
                    .flags( Flag::kHasInputContract | Flag::kDrawsDeclaredColor ),
                // 셰이더 · PSO 없이 원본을 선언한 출력으로 복사한다(전용 실행 executeSceneColorCopyPass). 입력은 원본 색 하나, 출력은 같은 형식의 첨부다.
                Row( RenderPassKind::SceneColorCopy )
                    .scope( Scope::View )
                    .contract( makeContract( { Role::SourceColor }, {} ) )
                    .flags( Flag::kHasInputContract | Flag::kDrawsDeclaredColor | Flag::kCullWhenUnconsumed ),
                // 장면 깊이를 선언한 R32 실수 출력으로 옮기는 일반 풀스크린 패스다(scene_depth_copy.hlsl). 꺼지는 조건이 없다 — 반투명이 읽는 입력이라 늘 돈다.
                Row( RenderPassKind::SceneDepthCopy )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderSceneDepthCopy )
                    .contract( makeContract( { Role::SceneDepth }, {} ) )
                    .flags( Flag::kGenericFullscreen | Flag::kDrawsDeclaredColor | Flag::kHasInputContract ),
                // 왜곡 머티리얼(MATERIAL_DISTORTION)의 반투명 배치만 그 머티리얼 셰이더의 왜곡 퍼뮤테이션으로 오프셋을 더한다(가산 블렌드는 파이프라인 XML 이 적는다).
                // 깊이는 테스트만 한다. 전용 실행(executeDistortionPass)이 씬에 왜곡 배치가 없으면 기록하지 않는다. 뷰 모드는 받지 않는다(값 보기에서는 왜곡이 없다).
                Row( RenderPassKind::Distortion )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderDistortion )
                    .passDefine( kPassDistortionDefine )
                    .requiredMaterialDefine( kMaterialDistortionDefine )
                    .blend( RenderPassBlend::Straight )
                    .requiredVisibleBatches( RenderPassVisibility::Distortion ) // 왜곡 배치가 주 시점에 보이지 않으면 빠진다(뒤의 적용 패스도)
                    .flags( Flag::kDepthTest | Flag::kDrawsSceneMeshes | Flag::kUsesMaterialShader | Flag::kDrawsTransparentBatch | Flag::kDrawsDeclaredColor ),
                // 장면 색 사본을 왜곡 오프셋만큼 비껴 읽어 장면 색에 쓴다. 깊이로 앞의 물체를 끌어오지 않는다. 전용 실행 — 왜곡이 없으면 출력(장면 색)이 이미 맞아 기록하지 않는다.
                Row( RenderPassKind::DistortionApply )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderDistortionApply )
                    .contract( makeContract( { Role::SceneColorCopy, Role::Distortion, Role::SceneDepth }, {} ) )
                    .requiredVisibleBatches( RenderPassVisibility::Distortion )
                    .flags( Flag::kHasInputContract | Flag::kDrawsDeclaredColor ),
                // 화면 공간 반사 — 장면 색 사본 · 깊이 · G버퍼 노멀(· 머티리얼)을 읽어 선언한 컬러 출력(장면 색) 위에 프리멀티플라이 블렌드한다(안개와 같은 모양).
                // 전용 실행이 세기 0 · 후처리를 끈 뷰 · 표면 값 보기에서 그리지 않는다. 출력이 장면 색이라 원본을 가리키는 끄기(kBypassesToSource)는 쓸 수 없다.
                // 알베도 알파 = 셰이딩 모델(그려짐 판정)
                Row( RenderPassKind::ScreenSpaceReflection )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderScreenSpaceReflection )
                    .contract( makeContract( { Role::SceneColorCopy, Role::SceneDepth, Role::GBufferNormal, Role::GBufferAlbedo }, { Role::GBufferMaterial } ) )
                    .blend( RenderPassBlend::Premultiplied )
                    .flags( Flag::kHasInputContract | Flag::kDrawsDeclaredColor )
                    .engineResources( { RenderPassEngineResource::DepthHistory, RenderPassEngineResource::HZB, RenderPassEngineResource::HZBTiles } ),
                // 원본 색 · 장면 깊이 · 화면 속도를 읽는 효과 패스다. 꺼지면(후처리를 끈 뷰 · 품질 · gv_motionBlur · 컷 · 카메라와 물체가 모두 서 있음) 패스를 기록하지 않고 출력이 원본을 가리킨다(kBypassesToSource).
                Row( RenderPassKind::MotionBlur )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderMotionBlur )
                    .contract( makeContract( { Role::SourceColor, Role::SceneDepth, Role::Velocity, Role::VelocityNeighborMax }, {} ) )
                    .flags( Flag::kGenericFullscreen | Flag::kDrawsDeclaredColor | Flag::kHasInputContract | Flag::kSkipsWithoutPostProcess | Flag::kBypassesToSource ),
                // 화면 속도 · 장면 깊이를 읽어 1/16 첨부에 타일 최대 속도를 쓴다. 출력 형식이 원본과 달라 원본을 가리키는 끄기(kBypassesToSource)는 없다 —
                // 모션 블러가 꺼진 뷰에서는 읽는 패스(모션 블러 · NeighborMax)가 원본을 가리켜 빠지므로 읽는 쪽이 없는 이 패스도 기록하지 않는다(kCullWhenUnconsumed — 데칼과 같다).
                Row( RenderPassKind::MotionBlurTileMax )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderMotionBlurTileMax )
                    .contract( makeContract( { Role::SceneDepth, Role::Velocity }, {} ) )
                    .flags( Flag::kGenericFullscreen | Flag::kDrawsDeclaredColor | Flag::kHasInputContract | Flag::kCullWhenUnconsumed ),
                // 타일 최대 속도(원본 역할)를 읽어 같은 크기 첨부에 3x3 이웃 최대를 쓴다. 끄기는 TileMax 와 같다.
                Row( RenderPassKind::MotionBlurNeighborMax )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderMotionBlurNeighborMax )
                    .contract( makeContract( { Role::SourceColor }, {} ) )
                    .flags( Flag::kGenericFullscreen | Flag::kDrawsDeclaredColor | Flag::kHasInputContract | Flag::kCullWhenUnconsumed ),
                // 조명 첨부에 더하는 효과다 — 그 첨부를 읽을 수 없어 장면 색 사본을 읽는다. 알베도는 계약상 필수다(튄 빛을 받는 면의 색).
                // 건너뛸 수 있는 효과(kSkipsWithoutPostProcess)가 아니다 — 출력(조명 첨부)을 여러 패스가 써서 출력을 원본에 잇거나 뺄 수 없다. 켜고 끄는 것은 파이프라인 XML 이다.
                Row( RenderPassKind::ScreenSpaceGI )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderScreenSpaceGI )
                    .contract( makeContract( { Role::SceneColorCopy, Role::SceneDepth, Role::GBufferNormal, Role::GBufferAlbedo }, {} ) )
                    .flags( Flag::kGenericFullscreen | Flag::kDrawsDeclaredColor | Flag::kHasInputContract | Flag::kRequiresPassDesc ),
                // 스프라이트 버퍼(패스 버퍼 슬롯)를 읽어 선언한 컬러 출력에 더한다 — 전용 실행(`FrameRecorder::executeLensFlarePass`). 가림은 장면 깊이를 읽는다.
                Row( RenderPassKind::LensFlare )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderLensFlare )
                    .contract( makeContract( { Role::SceneDepth }, {} ) )
                    .blend( RenderPassBlend::Straight )
                    .flags( Flag::kHasInputContract | Flag::kDrawsDeclaredColor | Flag::kRequiresPassDesc ),
                // 출력은 DBuffer 셋(색 · 노멀 · 거칠기 금속도) — 깊이 붙임 없이 장면 깊이를 입력으로 읽는다(깊이 프리패스가 쓴 깊이). 블렌드는 XML 이 적는다(프리멀티플라이).
                // 데칼이 없는 뷰는 기록하지 않고 출력이 없다(kCullWhenUnconsumed 고르기 — FrameViewResources 의 isPassEnabledInView).
                Row( RenderPassKind::Decal )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderDecal )
                    .contract( makeContract( { Role::SceneDepth }, {} ) )
                    .blend( RenderPassBlend::Straight )
                    .flags( Flag::kHasInputContract | Flag::kDrawsDeclaredColor | Flag::kCullWhenUnconsumed | Flag::kDrawsBoxVolume ),
                // 셰이더는 블렌더블의 머티리얼 것이라 표의 기본값이 없다 — 전용 실행(`executePostProcessMaterialPass`)이 머티리얼마다 확장 프로그램 PSO 로 그린다.
                // 톤맵 앞 · 뒤 자리는 그릴 머티리얼이 없는 뷰에서 출력이 원본을 가리킨다(kBypassesToSource). 입력은 원본 말고 모두 선택이다(머티리얼 그래프 "Post Process" 노드가 읽는 것).
                // 블렌더블 자리마다 패스 하나다(자리는 패스 서술의 `_blendableLocation` — 검증이 자리 하나에 패스 하나를 본다).
                Row( RenderPassKind::PostProcessMaterial )
                    .scope( Scope::RepeatableView )
                    .contract( makeContract( { Role::SourceColor }, { Role::SceneDepth, Role::GBufferAlbedo, Role::GBufferNormal, Role::GBufferMaterial, Role::GBufferCustomData } ) )
                    .flags( Flag::kDrawsDeclaredColor | Flag::kHasInputContract | Flag::kSkipsWithoutPostProcess | Flag::kBypassesToSource )
                    .engineResources( { RenderPassEngineResource::PostProcessChainBeforeTonemap, RenderPassEngineResource::PostProcessChainAfterTonemap } ),
                // 저해상도 레이마치 + 시간 누적. 기록은 실행의 공통 단계가 걸고(`FrameRecorder::bindOutputHistory`) 패스 끝에 출력을 기록에 복사한다.
                // 볼륨 구름이 없는 뷰는 기록하지 않고 출력이 없다(kCullWhenUnconsumed 고르기 — FrameViewResources 의 isPassEnabledInView).
                // TAA 와 같은 기록 칸
                Row( RenderPassKind::VolumetricClouds )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderVolumetricClouds )
                    .contract( makeContract( { Role::SceneDepth }, {} ) )
                    .historyRole( Role::GBufferAlbedo )
                    .flags( Flag::kGenericFullscreen | Flag::kDrawsDeclaredColor | Flag::kHasInputContract | Flag::kCullWhenUnconsumed ),
                // 대기 LUT 넷은 하늘 셰이더의 퍼뮤테이션이고 고정 크기 첨부에 쓰는 일반 풀스크린 패스다. 컴퓨트가 아닌 까닭: 텍셀마다 따로 적분해 그룹 공유가 얻을 것이 없고,
                // 에뮬 백엔드(DX11 · GL)의 컴퓨트는 샘플 텍스처를 읽지 못해 앞 LUT 를 읽는 셋이 돌 수 없다. 픽셀 패스는 다섯 백엔드 · 웹에서 같은 길이다.
                // 대기 모드가 아닌 뷰 · 표면 값 보기는 기록하지 않고 출력이 없다(kCullWhenUnconsumed 고르기 — FrameViewResources 의 isPassEnabledInView).
                // 읽는 값(`cacheInputs`)이 지난번과 같은 프레임은 굽지 않고 남은 출력을 읽힌다. 셰이더가 읽는 값이 종류마다 정해져 있어 XML 이 아니라 이 표에 둔다.
                Row( RenderPassKind::SkyTransmittanceLUT )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderSky )
                    .passDefine( kPassSkyTransmittanceLUTDefine )
                    .contract( makeContract( {}, {} ) )
                    .cacheInputs( RenderPassCacheInputs::Atmosphere )
                    .flags( Flag::kGenericFullscreen | Flag::kDrawsDeclaredColor | Flag::kHasInputContract | Flag::kCullWhenUnconsumed ),
                Row( RenderPassKind::SkyMultiScatteringLUT )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderSky )
                    .passDefine( kPassSkyMultiScatteringLUTDefine )
                    .contract( makeContract( { Role::SkyTransmittance }, {} ) )
                    .cacheInputs( RenderPassCacheInputs::Atmosphere )
                    .flags( Flag::kGenericFullscreen | Flag::kDrawsDeclaredColor | Flag::kHasInputContract | Flag::kCullWhenUnconsumed ),
                // 다중 산란 LUT 는 원본(SourceColor) 역할로 읽는다. LUT 패스끼리만 읽어 엔진 칸을 따로 두지 않는다.
                Row( RenderPassKind::SkyViewLUT )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderSky )
                    .passDefine( kPassSkyViewLUTDefine )
                    .contract( makeContract( { Role::SkyTransmittance, Role::SourceColor }, {} ) )
                    .cacheInputs( RenderPassCacheInputs::AtmosphereLight )
                    .flags( Flag::kGenericFullscreen | Flag::kDrawsDeclaredColor | Flag::kHasInputContract | Flag::kCullWhenUnconsumed ),
                Row( RenderPassKind::SkyAerialPerspective )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderSky )
                    .passDefine( kPassSkyAerialPerspectiveDefine )
                    .contract( makeContract( { Role::SkyTransmittance, Role::SourceColor }, {} ) )
                    .cacheInputs( RenderPassCacheInputs::AtmosphereLightView )
                    .flags( Flag::kGenericFullscreen | Flag::kDrawsDeclaredColor | Flag::kHasInputContract | Flag::kCullWhenUnconsumed ),
                // 볼륨 구름 셰이더의 퍼뮤테이션이다. 입력 없이 구름 상수(g_SkyCloud*)로 굽는다. 볼륨 구름이 없거나 gv_cloudShadows 가 끈 뷰는 기록하지 않고 출력이 없다(읽는 조명은 1).
                Row( RenderPassKind::CloudShadow )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderVolumetricClouds )
                    .passDefine( kPassCloudShadowDefine )
                    .contract( makeContract( {}, {} ) )
                    .flags( Flag::kGenericFullscreen | Flag::kDrawsDeclaredColor | Flag::kHasInputContract | Flag::kCullWhenUnconsumed ),
                // froxel 주입 + 시간 누적. 컴퓨트가 아니라 픽셀 패스인 까닭: 에뮬 백엔드(DX11 · GL · WebGPU)의 컴퓨트는 그림자 아틀라스(깊이 텍스처)를 읽지 못한다.
                // 기록 칸 · 표본은 공통 단계가 건다(`FrameRecorder::bindOutputHistory`). 볼륨 안개가 없는 뷰는 기록하지 않고 출력도 기록 텍스처도 없다.
                // TAA · 볼륨 구름과 같은 기록 칸
                Row( RenderPassKind::VolumetricFog )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderVolumetricFog )
                    .contract( makeContract( {}, { Role::ShadowMap } ) )
                    .historyRole( Role::GBufferAlbedo )
                    .flags( Flag::kGenericFullscreen | Flag::kDrawsDeclaredColor | Flag::kHasInputContract | Flag::kCullWhenUnconsumed ),
                // froxel 주입 결과(원본)를 칸마다 깊이 방향으로 더한다. 주입과 같은 조건으로 돈다(읽는 안개 패스가 없거나 주입이 빠지면 함께 빠진다).
                Row( RenderPassKind::VolumetricFogIntegrate )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderVolumetricFog )
                    .passDefine( kPassVolumetricFogIntegrateDefine )
                    .contract( makeContract( { Role::SourceColor }, {} ) )
                    .flags( Flag::kGenericFullscreen | Flag::kDrawsDeclaredColor | Flag::kHasInputContract | Flag::kCullWhenUnconsumed ),
                // 셰이더 없이 엔진 PSO(HZB 짓기 · 컬링)로 도는 전용 실행이다(`FramePassRecorder::recordLateOcclusion`). 입력 · 출력 선언은 종류가 한다(`ViewGraphResource`).
                Row( RenderPassKind::LateOcclusion )
                    .scope( Scope::View )
                    .flags( 0 )
                    .engineResources( { RenderPassEngineResource::SceneDepthAttachment, RenderPassEngineResource::DepthHistory, RenderPassEngineResource::HZB, RenderPassEngineResource::HZBTiles, RenderPassEngineResource::CullArgs, RenderPassEngineResource::CullVisibleInstances, RenderPassEngineResource::CullLODState, RenderPassEngineResource::OccludedOrders } ),
                // 셰이더는 XML 이 고른다 — 표의 기본값이 없고, 첨부를 RW 텍스처로 묶는 전용 실행이다(`FrameRecorder::executeComputePass`).
                Row( RenderPassKind::Compute )
                    .scope( Scope::RepeatableView )
                    .execution( Execution::PipelineCompute )
                    .flags( Flag::kDrawsDeclaredColor | Flag::kHasSideEffects ), // XML 셰이더가 첨부 밖 UAV 를 쓸 수 있다 — 읽는 쪽이 없어도 빼지 않는다
                // 셰이더는 XML 이 고르고 첨부는 이름으로 건다 — 입력 계약(역할)이 없는 전용 실행이다(`FrameRecorder::executeFullscreenPass`). 에뮬 백엔드는 입력을 머티리얼 칸 띠에 건다.
                Row( RenderPassKind::Fullscreen )
                    .scope( Scope::RepeatableView )
                    .flags( Flag::kDrawsDeclaredColor ),
                // 깊이 프리패스가 돈 프레임의 불투명 패스다. 깊이는 테스트만 하고, 그리는 대상은 ForwardOpaque 패스의 선언이다.
                Row( RenderPassKind::ForwardOpaqueNoDepthWrite )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderForwardLit )
                    .flags( Flag::kDepthTest | Flag::kMaterialFixedState | Flag::kMaterialBlend | Flag::kWritesVelocity | kSceneColorPassFlags )
                    .targetSource( RenderPassKind::ForwardOpaque ),
                Row( RenderPassKind::GPUCull )
                    .scope( Scope::Frame )
                    .shader( &EngineDefaultAssets::_shaderGPUCull )
                    .computeParameters( GPUCullShader::kParameters, GPUCullShader::Count )
                    .execution( Execution::EngineCompute )
                    .flags( Flag::kRequiresGPUCulling | Flag::kGPUMessageTarget | Flag::kUsesWaveOperations ),
                // 인스턴스 버퍼 UAV 하나만 쓰므로 컬링 능력(간접 인자 제약)과 무관하다.
                Row( RenderPassKind::InstanceAnimation )
                    .scope( Scope::Frame )
                    .shader( &EngineDefaultAssets::_shaderInstanceAnimation )
                    .computeParameters( InstanceAnimationShader::kParameters, InstanceAnimationShader::Count )
                    .execution( Execution::EngineCompute )
                    .flags( 0 ),
                // 컬링이 압축한 가시 목록을 정렬하므로 컬링과 같은 조건이다.
                Row( RenderPassKind::InstanceSort )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderInstanceSort )
                    .computeParameters( InstanceSortShader::kParameters, InstanceSortShader::Count )
                    .execution( Execution::EngineCompute )
                    .flags( Flag::kRequiresGPUCulling ),
                Row( RenderPassKind::InstanceSortMultiPass )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderInstanceSort )
                    .passDefine( kPassInstanceSortMultiPassDefine )
                    .computeParameters( InstanceSortShader::kParameters, InstanceSortShader::Count )
                    .execution( Execution::EngineCompute )
                    .flags( Flag::kRequiresGPUCulling ),
                Row( RenderPassKind::MeshMorph )
                    .scope( Scope::Frame )
                    .shader( &EngineDefaultAssets::_shaderMeshMorph )
                    .computeParameters( MeshMorphShader::kParameters, MeshMorphShader::Count )
                    .execution( Execution::EngineCompute )
                    .flags( Flag::kGPUMessageTarget ),
                Row( RenderPassKind::MeshSkin )
                    .scope( Scope::Frame )
                    .shader( &EngineDefaultAssets::_shaderMeshSkin )
                    .computeParameters( MeshSkinShader::kParameters, MeshSkinShader::Count )
                    .execution( Execution::EngineCompute )
                    .flags( 0 ),
                // 구조 버퍼 UAV 와 그룹 공유 메모리 원자 연산만 쓴다 — 간접 인자 능력과 무관하다(DX11 도 돈다).
                Row( RenderPassKind::LightGrid )
                    .scope( Scope::Frame )
                    .shader( &EngineDefaultAssets::_shaderLightGrid )
                    .computeParameters( LightGridShader::kParameters, LightGridShader::Count )
                    .execution( Execution::EngineCompute )
                    .flags( 0 ),
                // 입자 상태 · 렌더 입력은 구조 버퍼 UAV, 간접 인자는 따로 둔 버퍼(DX11 은 RAW UAV)라 구조 버퍼와 간접 인자 겸용 능력이 필요 없다(DX11 도 돈다).
                Row( RenderPassKind::VFXSimulation )
                    .scope( Scope::Frame )
                    .shader( &EngineDefaultAssets::_shaderVFXSimulation )
                    .computeParameters( VFXSimulationShader::kParameters, VFXSimulationShader::Count )
                    .execution( Execution::EngineCompute )
                    .flags( 0 ),
                // 인스턴스 버퍼 UAV 에 쓰고 구조 버퍼만 읽는다 — 간접 인자 능력과 무관하다(컬링이 없는 DX11 은 CPU 개수로 모두 그린다).
                Row( RenderPassKind::VFXMeshInstance )
                    .scope( Scope::Frame )
                    .shader( &EngineDefaultAssets::_shaderVFXMeshInstance )
                    .computeParameters( VFXMeshInstanceShader::kParameters, VFXMeshInstanceShader::Count )
                    .execution( Execution::EngineCompute )
                    .flags( 0 ),
                // 렌더 입력 · 인자를 구조 버퍼로 읽고 순서 버퍼 UAV 에 쓴다 — 그룹공유 바이토닉 정렬이라 간접 인자 능력과 무관하다(DX11 도 돈다).
                Row( RenderPassKind::VFXParticleSort )
                    .scope( Scope::Frame )
                    .shader( &EngineDefaultAssets::_shaderVFXParticleSort )
                    .computeParameters( VFXParticleSortShader::kParameters, VFXParticleSortShader::Count )
                    .execution( Execution::EngineCompute )
                    .flags( 0 ),
                // 깊이 없이 R32 실수 RT 하나에 풀스크린 삼각형을 그린다(입력은 C++ 가 직접 건다 — 파이프라인 패스가 아니라 입력 계약이 없다).
                Row( RenderPassKind::DepthHistory )
                    .scope( Scope::Frame )
                    .shader( &EngineDefaultAssets::_shaderDepthHistory )
                    .colorFormat( kArrDepthHistoryFormat )
                    .colorTargets( 1 ),
                // 1x1 R32G32 실수 RT 하나에 적응한 EV(R) · 목표 EV(G)를 쓴다. 입력(원본 · 지난 EV)은 C++ 가 루트 상수 · 엔진 슬롯으로 직접 건다(깊이 히스토리와 같은 모양).
                Row( RenderPassKind::AutoExposure )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderAutoExposure )
                    .colorFormat( kArrAutoExposureFormat )
                    .colorTargets( 1 ),
                // 뷰포트 크기 중간 RT(RGBA8 — 톤맵한 [0,1] 색) 하나에 그린다. 원본은 C++ 가 루트 상수 · 엔진 슬롯으로 건다.
                Row( RenderPassKind::UpscaleEasu )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderUpscale )
                    .colorFormat( kArrUpscaleIntermediateFormat )
                    .colorTargets( 1 ),
                // Present 대상에 그리는 출력 패스다 — 포맷마다 PSO 를 만든다(collectOutputPSOJobs). 엔진 PSO 는 쓰지 않는다.
                Row( RenderPassKind::UpscaleRcas )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderUpscale )
                    .passDefine( kPassFSRRcasDefine )
                    .colorTargets( 1 )
                    .flags( Flag::kOutputPass ),
                // 구조 버퍼 UAV 와 RW 텍스처 읽기만 쓴다 — 간접 인자 능력과 무관하다(DX11 도 화면 공간 반사의 hi-z trace 에 짓는다. 컬링용 짓기는 실행기가 컬링 능력으로 가린다).
                Row( RenderPassKind::HZBBuild )
                    .scope( Scope::Frame )
                    .shader( &EngineDefaultAssets::_shaderHZBBuild )
                    .computeParameters( HZBBuildShader::kParameters, HZBBuildShader::Count )
                    .execution( Execution::EngineCompute )
                    .flags( 0 ),
                // 구조 버퍼 UAV 와 읽기 버퍼만 쓴다 — 간접 인자 능력과 무관하다(컴퓨트 능력이 없는 백엔드는 렌더러가 마커 입력을 오류로 거절한다).
                Row( RenderPassKind::CanvasMarker )
                    .scope( Scope::Frame )
                    .shader( &EngineDefaultAssets::_shaderCanvasMarker )
                    .computeParameters( CanvasMarkerShader::kParameters, CanvasMarkerShader::Count )
                    .execution( Execution::EngineCompute )
                    .flags( Flag::kGPUMessageTarget ),
                // 그림자 아틀라스(깊이만)에 그리는 풀스크린 — 깊이 테스트(지운 1 위라 늘 통과) · 쓰기를 하고 컬러 RT 는 없다. 입력(캐시 층)은 C++ 가 ShadowMap 역할 이름으로 직접 건다.
                Row( RenderPassKind::ShadowCacheRestore )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderShadowCacheRestore )
                    .colorTargets( 0 )
                    .flags( Flag::kDepthTest | Flag::kDepthWrite | Flag::kWritesPixelDepth ),
                // 컬링 셰이더의 다른 커널이다(같은 CullParams · 배치 표 · 간접 인자 바인딩). 컬링과 같은 조건(간접 인자 능력)이다.
                Row( RenderPassKind::IndirectArgsReset )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderGPUCull )
                    .passDefine( kPassIndirectArgsResetDefine )
                    .computeParameters( GPUCullShader::kParameters, GPUCullShader::Count )
                    .execution( Execution::EngineCompute )
                    .flags( Flag::kRequiresGPUCulling ),
                // 컬링 셰이더의 다른 커널이다(되돌리기와 같은 바인딩). 웨이브 연산이 없어 백엔드마다 변형이 하나다.
                Row( RenderPassKind::VisibleInstanceBlockOffsets )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderGPUCull )
                    .passDefine( kPassVisibleInstanceBlockOffsetsDefine )
                    .computeParameters( GPUCullShader::kParameters, GPUCullShader::Count )
                    .execution( Execution::EngineCompute )
                    .flags( Flag::kRequiresGPUCulling ),
                Row( RenderPassKind::VisibleInstanceCompact )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderGPUCull )
                    .passDefine( kPassVisibleInstanceCompactDefine )
                    .computeParameters( GPUCullShader::kParameters, GPUCullShader::Count )
                    .execution( Execution::EngineCompute )
                    .flags( Flag::kRequiresGPUCulling ),
                // 컬링 셰이더의 다른 커널이다(되돌리기와 같은 바인딩).
                Row( RenderPassKind::IndirectArgsCompact )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderGPUCull )
                    .passDefine( kPassIndirectArgsCompactDefine )
                    .computeParameters( GPUCullShader::kParameters, GPUCullShader::Count )
                    .execution( Execution::EngineCompute )
                    .flags( Flag::kRequiresGPUCulling ),
                // 부동소수 출력 텍스처를 엔진 텍스처(bindless)로 읽는 컴퓨트 — 샘플 텍스처를 컴퓨트에서 읽을 수 없는 에뮬 백엔드(DX11 · GL)에는 만들지 않는다.
                Row( RenderPassKind::NanCheck )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderNanCheck )
                    .computeParameters( GPUNanCheckShader::kParameters, GPUNanCheckShader::Count )
                    .execution( Execution::EngineCompute )
                    .diagnosticRequest( &RenderDiagnosticsPolicy::_bNanCheck ),
                // HDR 원본을 엔진 텍스처(SourceColor 칸)로 읽고 노출 기록 칸에 RW 로 쓴다. 컴퓨트가 없는 백엔드는 풀스크린 `AutoExposure` 가 돈다.
                Row( RenderPassKind::AutoExposureHistogram )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderAutoExposure )
                    .passDefine( kPassAutoExposureHistogramDefine )
                    .execution( Execution::EngineCompute ),
                // G버퍼 알베도를 엔진 텍스처(GBufferAlbedo 칸)로 읽고 간접 인자를 쓴다 — 간접 인자 능력(컬링과 같다)이 있어야 한다. 없으면 풀스크린 조명이다.
                Row( RenderPassKind::DeferredTileClassify )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderDeferredTileClassify )
                    .computeParameters( DeferredTileClassifyShader::kParameters, DeferredTileClassifyShader::Count )
                    .execution( Execution::EngineCompute )
                    .flags( Flag::kRequiresGPUCulling ),
                // 구조 버퍼의 원자 쓰기만 쓴다 — 컴퓨트 능력 하나면 된다(DX11 도 돈다).
                Row( RenderPassKind::SceneVoxelize )
                    .scope( Scope::Frame )
                    .shader( &EngineDefaultAssets::_shaderSceneVoxelize )
                    .computeParameters( SceneVoxelizeShader::kParameters, SceneVoxelizeShader::Count )
                    .execution( Execution::EngineCompute )
                    .flags( 0 ),
                // 구조 버퍼 UAV 와 읽기 버퍼만 쓴다 — 간접 인자 능력과 무관하다(DX11 도 돈다).
                Row( RenderPassKind::ProbeUpdate )
                    .scope( Scope::Frame )
                    .shader( &EngineDefaultAssets::_shaderProbeUpdate )
                    .computeParameters( ProbeUpdateShader::kParameters, ProbeUpdateShader::Count )
                    .execution( Execution::EngineCompute )
                    .flags( 0 ),
                // 백버퍼 포맷 하나에 그리는 고정 포맷 패스다(엔진 PSO) — 백버퍼 포맷이 색 공간에서 정해지므로 출력 패스처럼 포맷마다 만들 까닭이 없다. 원본은 C++ 가 루트 상수 · 엔진 슬롯으로 건다.
                Row( RenderPassKind::DisplayEncodeHDR10 )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderDisplayEncode )
                    .passDefine( kPassDisplayOutputHDR10Define )
                    .colorFormat( kArrDisplayHDR10Format )
                    .colorTargets( 1 )
                    .flags( Flag::kDisplayOutput ),
                Row( RenderPassKind::DisplayEncodeScRGB )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderDisplayEncode )
                    .passDefine( kPassDisplayOutputScRGBDefine )
                    .colorFormat( kArrDisplaySceneFormat )
                    .colorTargets( 1 )
                    .flags( Flag::kDisplayOutput ),
                // 장면 출력 RT(R16G16B16A16 실수)에 미리 곱한 알파로 섞는 고정 포맷 패스다. 원본(UI RT)은 C++ 가 루트 상수 · 엔진 슬롯으로 건다.
                Row( RenderPassKind::DisplayCompositeUI )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderDisplayEncode )
                    .passDefine( kPassDisplayUICompositeDefine )
                    .colorFormat( kArrDisplaySceneFormat )
                    .colorTargets( 1 )
                    .flags( Flag::kDisplayOutput )
                    .blend( RenderPassBlend::Premultiplied ),
            } };
            // clang-format on
        }

        /** @brief 모든 종류가 정확히 한 줄씩 있으면 true 입니다 — 겹친 줄은 다른 종류 하나를 비운다(RenderPassKindInfo.cpp 의 static_assert 가 본다). */
        static constexpr bool hasEveryKindOnce( const RowList& rows )
        {
            uint32 arrRowCount[kRenderPassKindCount]{};
            for ( const Row& row : rows._arrRow )
            {
                const uint32 index = static_cast<uint32>( row._info._type );
                if ( index >= kRenderPassKindCount || arrRowCount[index] != 0 )
                    return false;
                ++arrRowCount[index];
            }
            return true;
        }

        struct InfoTable
        {
            RenderPassKindInfo _arrRow[kRenderPassKindCount];
        };

        /** @brief 줄마다 `_type` 칸에 놓습니다. */
        static constexpr InfoTable makeTable()
        {
            const RowList rows = makeRows();
            InfoTable     table{};
            for ( const Row& row : rows._arrRow )
            {
                table._arrRow[static_cast<uint32>( row._info._type )] = row._info;
            }
            return table;
        }

        /** @brief 줄 사이의 규칙을 검사합니다. 하나라도 어기면 false 입니다(static_assert 가 봅니다). */
        static constexpr bool isTableConsistent( const InfoTable& table )
        {
            for ( uint32 index = 0; index < kRenderPassKindCount; ++index )
            {
                const RenderPassKindInfo& row = table._arrRow[index];
                // 범위는 줄마다 적는다 — 열거 순서로 짐작하지 않으므로 열거자를 어디에 끼워도 분류가 바뀌지 않는다. 여러 번 둘 수 있는 종류는 RepeatableView 다.
                if ( static_cast<uint32>( row._type ) != index || row._scope == Scope::Unset )
                    return false;
                // 깊이만 쓰는 패스는 컬러 RT 가 없다. 고정 포맷은 RT 수만큼 있어야 한다.
                if ( row.hasFlag( Flag::kDepthOnly ) && row._colorTargetCount != 0 )
                    return false;
                if ( row._pColorFormat != nullptr && row._colorTargetCount == 0 )
                    return false;
                // 머티리얼 셰이더 · 뷰 모드 · 반투명 배치는 씬 메시를 그리는 패스의 성질이다.
                const uint32 kMeshOnlyFlags = Flag::kUsesMaterialShader | Flag::kAppliesViewMode | Flag::kDrawsTransparentBatch | Flag::kDepthOnly | Flag::kCullFront | Flag::kMaterialFixedState | Flag::kMaterialBlend |
                                              Flag::kWritesVelocity;
                if ( row.hasFlag( kMeshOnlyFlags ) && row.hasFlag( Flag::kDrawsSceneMeshes ) == false )
                    return false;
                // 머티리얼로 배치를 거르는 것도 씬 메시 패스의 성질이다.
                const bool bFiltersByMaterial = row._pRequiredMaterialDefine != nullptr || row._pExcludedMaterialDefine != nullptr;
                if ( bFiltersByMaterial && row.hasFlag( Flag::kDrawsSceneMeshes ) == false )
                    return false;
                // 일반 풀스크린 실행은 선언한 입력을 계약대로 건다.
                if ( row.hasFlag( Flag::kGenericFullscreen ) && row.hasFlag( Flag::kHasInputContract ) == false )
                    return false;
                // 꺼진 패스는 실행 계획에서 빠진다(`FrameRecorder::selectGraphPlan` — 실행 콜백이 단언한다). 실행 종류가 출력 이름의 연결을 볼 필요가 없어 종류로 가르는 조건을 두지 않는다.
                // 건너뛸 수 있는 효과는 빠지는 방법(원본을 가리킴 · 출력 없음)이 정확히 하나다. 그 방법이 있는 패스는 건너뛸 수 있는 효과다(`_minPostQuality` 를 받는다).
                const bool bBypasses = row.hasFlag( Flag::kBypassesToSource );
                const bool bOmitted  = row.hasFlag( Flag::kOmittedWhenOff );
                if ( row.hasFlag( Flag::kSkipsWithoutPostProcess ) != ( bBypasses || bOmitted ) || ( bBypasses && bOmitted ) )
                    return false;
                // 표의 컴퓨트 패스는 뷰 패스가 아니고(프레임 패스 · 내부 슬롯) 그래픽스 성질을 갖지 않는다. XML 이 셰이더를 고르는 컴퓨트는 뷰 패스이고 표의 셰이더가 없다.
                const uint32 kGraphicsOnlyFlags = Flag::kDrawsSceneMeshes | Flag::kGenericFullscreen;
                if ( row._execution == Execution::EngineCompute && ( row.isViewPass() || row.hasFlag( kGraphicsOnlyFlags ) || row._pDefaultShader == nullptr ) )
                    return false;
                if ( row._execution == Execution::PipelineCompute && ( row.isViewPass() == false || row.hasFlag( kGraphicsOnlyFlags ) || row._pDefaultShader != nullptr ) )
                    return false;
                // 프레임 패스는 표의 셰이더로 돈다(XML 이 셰이더 칸을 비운다 — 검증). 기본 셰이더가 없으면 PSO 도 실행도 없다.
                if ( row._scope == Scope::Frame && row._pDefaultShader == nullptr )
                    return false;
                // 웨이브 없는 변형은 엔진 컴퓨트 PSO 만 고른다(`FramePSOManager::createPassPSOs` · 쿠커의 표 단계) — 다른 실행에 붙이면 아무도 변형을 만들지 않는다.
                if ( row.hasFlag( Flag::kRequiresGPUCulling | Flag::kUsesWaveOperations ) && row._execution != Execution::EngineCompute )
                    return false;
                // 화면 속도는 깊이와 같은 픽셀의 값이다 — 깊이를 쓰는 불투명 패스(내부 슬롯은 대신 그리는 패스가 깊이를 쓴다)만 쓴다.
                const bool bDepthOwner = row.hasFlag( Flag::kDepthWrite ) || row._targetSourceType != RenderPassKind::Invalid;
                if ( row.hasFlag( Flag::kWritesVelocity ) && ( bDepthOwner == false || row.hasFlag( Flag::kDrawsTransparentBatch ) ) )
                    return false;
                // 컴퓨트 구현은 일반 풀스크린 패스의 다른 실행이다 — 같은 입력 계약 · 같은 셰이더 파일을 쓴다.
                if ( row._execution == Execution::GraphicsOrCompute && ( row.hasFlag( Flag::kGenericFullscreen ) == false || row._pDefaultShader == nullptr ) )
                    return false;
                // 남은 출력을 다시 읽는 판정은 뷰 패스 고르기 하나가 한다 — 다른 범위의 패스에 적으면 아무도 보지 않는다.
                if ( row._cacheInputs != RenderPassCacheInputs::None && row.isViewPass() == false )
                    return false;
            }
            return true;
        }
    };

    /** @brief 패스 종류 표입니다(항목 번호 = `RenderPassKind` 값). `RenderPassKindInfo::find` 로 읽는다. */
    inline constexpr RenderPassKindTable::InfoTable kRenderPassKindTable = RenderPassKindTable::makeTable();
} // namespace sw
