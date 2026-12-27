/**
 * @file RenderPassKindTable.inl
 * @brief 패스 종류 표의 줄과 표를 읽는 `RenderPassKindInfo::find` 의 몸통입니다. RenderPassKindInfo.h 끝에서만 포함한다.
 * @details 표가 헤더에 있어 종류 분류(`RenderPassKindInfo::isViewPass` · `RenderPassKindInfo::isRepeatableViewPass`)와 표 조회가 컴파일 때 답한다 — `findUniquePass<kType>` 의 static_assert 가 그것을 본다.
 *          줄은 빌더 식 하나씩이다(`Row`). 종류마다 한 줄인지(`hasEveryKindOnce`)와 줄 사이 규칙(`isTableConsistent`)은 RenderPassKindInfo.cpp 의 static_assert 가 한 번 본다.
 */
#pragma once
#include "Core/Base/EnumUtil.h"

#include "Engine/Rendering/Graphics/Shader/Binding/GPUCullShader.h"
#include "Engine/Rendering/Renderer/Pipeline/GBufferLayout.h"

#include <initializer_list>
#include <iterator>
#include <utility>

namespace sw
{
    /**
     * @struct RenderPassKindTable
     * @brief 종류마다 한 줄을 짓는 곳입니다. 표의 private 칸(실행 종류 · 범위)은 이 형식만 쓴다(`RenderPassKindInfo` 의 friend).
     */
    struct RenderPassKindTable
    {
        /**
         * @brief G버퍼 MRT 의 고정 포맷을 명세(`GBufferLayout::kArrAttachment`)에서 슬롯 차례로 뽑은 목록입니다. 첨부 수가 바뀌어도 고칠 목록이 없다.
         * @details 값은 명세에서 뽑아 이 형식이 쥔다 — `GBufferLayout` 은 SW_API 라 다른 모듈(DevTools · 에디터)에서는 dllimport 이고, 그 주소는 상수식이 아니다.
         */
        template <typename TIndexSequence>
        struct GBufferColorFormatList;
        template <size_t... Index>
        struct GBufferColorFormatList<std::index_sequence<Index...>>
        {
            static constexpr RHIFormat kArr[] = { GBufferLayout::kArrAttachment[Index]._format... };
        };
        using GBufferColorFormats = GBufferColorFormatList<std::make_index_sequence<GBufferLayout::kAttachmentCount>>;

        /// 깊이 히스토리의 고정 포맷입니다(깊이 하나 — 컴퓨트가 RW 텍스처로 읽는다. R32 실수는 네 백엔드 모두 형식 있는 UAV 읽기가 된다).
        static constexpr RHIFormat kArrDepthHistoryFormat[] = { RHIFormat::R32_FLOAT };

        /// 자동 노출 기록의 고정 포맷입니다 — R: 지금 EV(톤맵이 읽는다), G: 목표 EV(되읽어 적응이 남은 정도를 본다). 음수 EV 가 있어 UNORM 은 안 된다.
        /// 기록 텍스처도 이 값으로 만든다(`FrameAutoExposure::ensureAutoExposureHistory`) — PSO 와 텍스처 포맷이 갈라지면 DX12 · Vulkan 이 G 를 쓰지 않는다.
        static constexpr RHIFormat kArrAutoExposureFormat[] = { RHIFormat::R32G32_FLOAT };

        /// FSR 1 중간 RT 의 고정 포맷입니다(EASU 출력 — 톤맵한 [0,1] 색이라 AMD 권고대로 32 bpp).
        /// 채널 10 비트는 HDR 화면 출력의 신호가 8 비트로 뭉개지지 않게 한다.
        static constexpr RHIFormat kArrUpscaleIntermediateFormat[] = { RHIFormat::R10G10B10A2_UNORM };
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
            /** @brief 고정 컬러 포맷 목록(C 배열)입니다. 컬러 RT 수도 목록의 길이로 정한다 — 포맷과 수를 따로 적지 않는다. */
            template <typename TFormatList>
            constexpr Row& colorFormats( const TFormatList& listFormat )
            {
                _info._pColorFormat     = std::data( listFormat );
                _info._colorTargetCount = static_cast<uint32>( std::size( listFormat ) );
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
            /** @brief 입력 계약입니다. 계약이 비어 있어도(`makeContract( {}, {} )`) 적은 줄은 선언한 입력을 검사한다. */
            constexpr Row& contract( const RenderPassInputSignature& value )
            {
                _info._inputContract = value;
                _info._flags |= Flag::kHasInputContract;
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
            /** @brief 엔진 컴퓨트 실행과 그 셰이더의 매개변수 표(`TShader::kParameters`, 줄 수 `TShader::Count`)입니다. */
            template <typename TShader>
            constexpr Row& compute()
            {
                _info._execution             = Execution::EngineCompute;
                _info._pComputeParameters    = TShader::kParameters.data();
                _info._computeParameterCount = static_cast<uint32>( TShader::Count );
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
            /** @brief 깃발을 더합니다(`contract` 가 켠 깃발을 덮지 않는다). */
            constexpr Row& flags( uint32 value )
            {
                _info._flags |= value;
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
            /** @brief 이 종류를 그리는 실행 원형의 이름입니다. 이름과 함수의 짝은 실행기 쪽 표가 든다(`PassExecutorTable`). */
            constexpr Row& executor( const utf8* pName )
            {
                _info._pExecutor = pName;
                return *this;
            }
            constexpr Row& viewCondition( RenderPassViewCondition value )
            {
                _info._viewCondition = value;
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

        /** @brief 표의 줄입니다. 줄 하나가 종류 하나의 사실이다. 종류가 하는 일은 열거자(`RenderPassKind`)에 적고, 줄 주석은 칸 값을 고른 까닭만 적는다. */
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
                    .executor( "Shadow" )
                    .viewCondition( RenderPassViewCondition::ShadowTiles )
                    .shader( &EngineDefaultAssets::_shaderShadowDepth )
                    .passDefine( kPassShadowDefine )
                    .excludedMaterialDefine( kMaterialShadowCastOffDefine )
                    .colorTargets( 0 )
                    .flags( Flag::kDepthTest | Flag::kDepthWrite | Flag::kDepthOnly | Flag::kDrawsSceneMeshes | Flag::kOverlapsAsyncCompute )
                    .engineResources( { RenderPassEngineResource::ShadowCacheLayer } ),
                // 그림자와 같은 셰이더 파일을 카메라 행렬로 그린다(패스 define 이 행렬을 고른다).
                Row( RenderPassKind::DepthPrepass )
                    .scope( Scope::View )
                    .executor( "DepthPrepass" )
                    .viewCondition( RenderPassViewCondition::FilledSurfaces )
                    .shader( &EngineDefaultAssets::_shaderShadowDepth )
                    .passDefine( kPassDepthPrepassDefine )
                    .colorTargets( 0 )
                    .flags( Flag::kDepthTest | Flag::kDepthWrite | Flag::kDepthOnly | Flag::kDrawsSceneMeshes | Flag::kOverlapsAsyncCompute ),
                // 입력은 그림자 맵 둘(방향광 · 점광 스폿) · 방향광 모멘트 맵(ShadowMoment 패스) · 접촉 그림자(깊이 프리패스 뒤의 ContactShadow 패스) · DBuffer 셋(깊이 프리패스 뒤의 Decal 패스) · 구름 그림자 맵 ·
                // AO(깊이 프리패스 뒤의 SSAO 패스)이고 모두 선택이다. 모멘트 · 접촉 그림자 · DBuffer · 구름 그림자 · AO 는 꺼지면 출력이 없다.
                Row( RenderPassKind::ForwardOpaque )
                    .scope( Scope::View )
                    .executor( "ForwardOpaque" )
                    .shader( &EngineDefaultAssets::_shaderForwardLit )
                    .contract( makeContract( {}, { Role::ShadowMap, Role::ShadowMoment, Role::LocalShadowMap, Role::ContactShadow, Role::DBufferA, Role::DBufferB, Role::DBufferC, Role::CloudShadow, Role::AmbientOcclusion } ) )
                    .flags( Flag::kDepthTest | Flag::kDepthWrite | Flag::kMaterialFixedState | Flag::kMaterialBlend | Flag::kWritesVelocity | kSceneColorPassFlags ),
                // define 은 이 PSO 를 물려받는 머티리얼 변형까지 MRT 서명으로 컴파일되게 한다. 입력은 DBuffer 셋(Decal 패스 — 데칼이 없는 뷰는 출력이 없다)뿐이고 선택이다.
                Row( RenderPassKind::GBuffer )
                    .scope( Scope::View )
                    .executor( "GBuffer" )
                    .shader( &EngineDefaultAssets::_shaderGBuffer )
                    .passDefine( kPassGBufferDefine )
                    .excludedMaterialDefine( kMaterialForwardOnlyDefine )
                    .colorFormats( GBufferColorFormats::kArr )
                    .contract( makeContract( {}, { Role::DBufferA, Role::DBufferB, Role::DBufferC } ) )
                    .flags( Flag::kDepthTest | Flag::kDepthWrite | Flag::kMaterialFixedState | Flag::kWritesVelocity | kSceneColorPassFlags ),
                // AO 는 조명의 입력이다 — 앰비언트 · 프로브 빛에만 곱한다(deferred_lighting.hlsl). 후처리(Bloom · Present)는 AO 를 받지 않는다(최종 색 전체에 곱하면 자체 발광 · 반투명까지 어두워진다).
                Row( RenderPassKind::Lighting )
                    .scope( Scope::View )
                    .executor( "Lighting" )
                    .shader( &EngineDefaultAssets::_shaderDeferredLighting )
                    .contract( makeContract( { Role::GBufferAlbedo, Role::GBufferNormal, Role::GBufferMaterial, Role::GBufferCustomData, Role::SceneDepth }, { Role::ShadowMap, Role::ShadowMoment, Role::LocalShadowMap, Role::ContactShadow, Role::AmbientOcclusion, Role::CloudShadow } ) )
                    .flags( Flag::kGenericFullscreen )
                    .engineResources( { RenderPassEngineResource::DeferredTileArgs, RenderPassEngineResource::DeferredTileList } ),
                // 블렌드를 켜고 깊이 쓰기를 끄는 것까지가 패스의 몫이다. 어떤 퍼뮤테이션으로 그릴지는 머티리얼이 정한다.
                Row( RenderPassKind::Transparent )
                    .scope( Scope::View )
                    .executor( "Transparent" )
                    .shader( &EngineDefaultAssets::_shaderForwardLit )
                    .blend( RenderPassBlend::Straight )
                    .flags( Flag::kDepthTest | Flag::kDrawsTransparentBatch | Flag::kMaterialFixedState | Flag::kMaterialBlend | kSceneColorPassFlags ),
                // 누적식이 곧 블렌드라 머티리얼이 블렌드 · 깊이 쓰기를 덮지 못한다(kMaterialFixedState · kMaterialBlend 없음). 정렬 반투명이 빼는 배치라 보기 모드를 받는다(값 보기에서도 이 패스가 그린다).
                // 무게의 거리 · 상한은 XML 퍼뮤테이션이 준다(kRequiresPassDesc — 이 패스가 없는 파이프라인은 PSO 도 쿠킹 요청도 없다).
                Row( RenderPassKind::WeightedTransparent )
                    .scope( Scope::View )
                    .executor( "WeightedTransparent" )
                    .viewCondition( RenderPassViewCondition::OrderIndependentBatches )
                    .shader( &EngineDefaultAssets::_shaderForwardLit )
                    .passDefine( kPassWeightedTransparentDefine )
                    .requiredMaterialDefine( kMaterialOrderIndependentDefine )
                    .colorTargets( 2 )
                    .blend( RenderPassBlend::Straight )
                    .flags( Flag::kDepthTest | Flag::kDrawsTransparentBatch | Flag::kRequiresPassDesc | kSceneColorPassFlags ),
                // 꺼지면(후처리를 끈 뷰 · 품질) 기록하지 않고 출력이 없다 — 읽는 쪽은 AO 역할을 바인딩하지 않아 가림 없음(1)이다(kOmittedWhenOff).
                // G버퍼 노멀은 선택이다. 포워드는 노멀을 깊이에서 복원한다(kAmbientOcclusionNormalFromDepthDefine, 로드 검증이 둘 중 하나만 받는다).
                Row( RenderPassKind::SSAO )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderSSAO )
                    .contract( makeContract( { Role::SceneDepth }, { Role::GBufferNormal } ) )
                    .flags( Flag::kGenericFullscreen | Flag::kOmittedWhenOff ),
                Row( RenderPassKind::ContactShadow )
                    .scope( Scope::View )
                    .viewCondition( RenderPassViewCondition::ContactShadows )
                    .shader( &EngineDefaultAssets::_shaderContactShadow )
                    .contract( makeContract( { Role::SceneDepth }, {} ) )
                    .flags( Flag::kGenericFullscreen | Flag::kOmittedWhenOff ),
                // BloomBright(반해상도 밝은 부분)를 선언하면 그것을 업샘플해 더하고, 없으면 원본에서 밝은 부분을 직접 구한다.
                // 꺼지면 출력이 원본을 가리킨다(AO 적용도 함께 빠진다). 그때 BloomBright · AO 를 읽는 패스가 없으면 그 패스들도 돌지 않는다(applyViewPassSelection).
                Row( RenderPassKind::Bloom )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderPostBloom )
                    .contract( makeContract( { Role::SourceColor }, { Role::BloomBright } ) )
                    .flags( Flag::kGenericFullscreen | Flag::kBypassesToSource ),
                // 출력은 낮춘 해상도 첨부다(파이프라인이 `_resolutionDivisor` 로 정한다). 읽는 블룸이 꺼진 뷰에서는 읽는 패스가 없어 돌지 않는다(applyViewPassSelection).
                // 피라미드 단계마다 패스 하나라 여러 번 둔다(언리얼 · URP 블룸 체인도 단계가 패스다). PSO 와 실행은 패스 서술로 고른다(`getPassPSO` · 이름의 컴퓨트 PSO).
                Row( RenderPassKind::BloomDownsample )
                    .scope( Scope::RepeatableView )
                    .shader( &EngineDefaultAssets::_shaderPostBloom )
                    .passDefine( kPassBloomDownsampleDefine )
                    .contract( makeContract( { Role::SourceColor }, {} ) )
                    .execution( Execution::GraphicsOrCompute )
                    .flags( Flag::kGenericFullscreen ),
                // 블렌드는 XML 의 `_blendPreset="Premultiplied"` 다(RenderGraphPassDesc.h BloomUpsample). 다운 단계처럼 읽는 합성이 없으면 돌지 않는다.
                Row( RenderPassKind::BloomUpsample )
                    .scope( Scope::RepeatableView )
                    .shader( &EngineDefaultAssets::_shaderPostBloom )
                    .passDefine( kPassBloomUpsampleDefine )
                    .contract( makeContract( { Role::SourceColor }, {} ) )
                    .flags( Flag::kGenericFullscreen ),
                // 꺼지면(후처리를 끈 뷰 · 품질) 출력이 원본을 가리킨다(kBypassesToSource) — 출력은 원본과 같은 HDR 형식이어야 한다(검증 3-6).
                Row( RenderPassKind::Outline )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderPostOutline )
                    .contract( makeContract( { Role::SourceColor, Role::SceneDepth }, {} ) )
                    .flags( Flag::kGenericFullscreen | Flag::kBypassesToSource ),
                // 기록은 화면 속도(물체 움직임 포함)로 지난 프레임 자리를 찾고 이번 원본의 이웃 범위로 자른다(taa.hlsl). 속도는 3x3 에서 가장 가까운 깊이의 것을 쓴다.
                // 하늘(깊이 1)은 속도 출력이 없어 깊이 · 지난 뷰-투영으로 카메라 재투영만 한다.
                // 후처리를 끈 뷰(CCTV)에서는 패스를 기록하지 않고 출력이 원본을 가리킨다(kBypassesToSource, 출력은 원본과 같은 형식 — 검증 3-6).
                // 일반 풀스크린 패스가 아니라 실행은 executeOverOutputPass 이고, 기록은 셋업이 출력 형식으로 만든다(FrameViewResources::updateOutputHistory).
                // 기록(지난 출력)을 거는 칸. 실행의 공통 단계가 건다(FrameRecorder::bindOutputHistory)
                Row( RenderPassKind::TAA )
                    .scope( Scope::View )
                    .executor( "FullscreenOverOutput" )
                    .viewCondition( RenderPassViewCondition::TemporalAntiAliasing )
                    .shader( &EngineDefaultAssets::_shaderTAA )
                    .contract( makeContract( { Role::SourceColor, Role::SceneDepth, Role::Velocity }, {} ) )
                    .historyRole( Role::GBufferAlbedo )
                    .flags(Flag::kDrawsDeclaredColor | Flag::kBypassesToSource ),
                Row( RenderPassKind::Tonemap )
                    .scope( Scope::View )
                    .executor( "Tonemap" )
                    .shader( &EngineDefaultAssets::_shaderTonemap )
                    // 가림 · 속도는 보기 모드의 화면 버퍼 보기만 읽는다(post_grade.hlsli CameraGrade::applyScreenBuffer). 걸리지 않으면 흰색 · 회색이다.
                    // 깊이 · BloomBright 는 이 자리를 후처리 체인(post_chain.hlsl — 포워드 계열의 블룸 · 외곽선 · 톤맵 한 패스)으로 둘 때 읽는다.
                    .contract( makeContract( { Role::SourceColor }, { Role::SceneDepth, Role::BloomBright, Role::AmbientOcclusion, Role::Velocity } ) )
                    .flags( Flag::kGenericFullscreen ),
                // 화면에 낼 색(SourceColor)은 필수 입력이다 — 옛 코드는 선언이 없으면 "가장 나중 컬러" 를 이름 후보로 짐작했다(resolvePresentSource).
                // 후처리 체인(post_chain.hlsl)을 겸하면 깊이를 읽는다. BloomBright(BloomDownsample 출력)를 선언하면 체인의 블룸이 그것을 업샘플한다(모바일 파이프라인의 1/4 블룸).
                Row( RenderPassKind::Present )
                    .scope( Scope::View )
                    .executor( "Present" )
                    .shader( &EngineDefaultAssets::_shaderFullscreenBlit )
                    .passDefine( kPassPresentDefine )
                    // 깊이 · BloomBright · 가림 · 속도는 톤맵을 겸한 체인(개발 파이프라인)만 읽는다(Tonemap 과 같은 계약).
                    .contract( makeContract( { Role::SourceColor }, { Role::SceneDepth, Role::BloomBright, Role::AmbientOcclusion, Role::Velocity } ) )
                    .flags( Flag::kOutputPass )
                    .engineResources( { RenderPassEngineResource::UpscaleIntermediate } ),
                // 깊이는 테스트 · 쓰기 모두 한다(뒤에 오는 반투명이 외곽선에 가려진다). 뷰 모드는 받지 않는다(와이어프레임에서는 패스가 빠진다).
                Row( RenderPassKind::MeshOutline )
                    .scope( Scope::View )
                    .executor( "MeshOutline" )
                    .shader( &EngineDefaultAssets::_shaderToon )
                    .passDefine( kPassMeshOutlineDefine )
                    .requiredMaterialDefine( kMaterialOutlineDefine )
                    .flags( Flag::kDepthTest | Flag::kDepthWrite | Flag::kDrawsSceneMeshes | Flag::kUsesMaterialShader | Flag::kCullFront | Flag::kDrawsDeclaredColor ),
                // 외곽선을 멀티샘플에 그리는 파이프라인만 선언한다(kRequiresPassDesc — 나머지는 PSO 도 쿠킹 요청도 없다).
                Row( RenderPassKind::MeshOutlineDepth )
                    .scope( Scope::View )
                    .executor( "MeshOutlineDepth" )
                    .shader( &EngineDefaultAssets::_shaderToon )
                    .passDefine( kPassMeshOutlineDepthDefine )
                    .requiredMaterialDefine( kMaterialOutlineDefine )
                    .colorTargets( 0 )
                    .flags( Flag::kDepthTest | Flag::kDepthWrite | Flag::kDepthOnly | Flag::kDrawsSceneMeshes | Flag::kUsesMaterialShader | Flag::kCullFront | Flag::kRequiresPassDesc ),
                // 하늘 값은 엔진 상수(g_Sky*)로 받는다. 입력은 그려 둔 장면 색 · 깊이 뒤에 서게 하는 순서 선언이라 둘 다 선택이다(셰이더는 읽지 않는다).
                // 볼륨 구름(VolumetricClouds 출력)과 대기 LUT 둘(하늘 보기 · 전달률)만 읽는다 — 그 패스가 돌지 않은 뷰는 걸지 않는다.
                Row( RenderPassKind::Sky )
                    .scope( Scope::View )
                    .executor( "Sky" )
                    .shader( &EngineDefaultAssets::_shaderSky )
                    .contract( makeContract( {}, { Role::SourceColor, Role::SceneDepth, Role::SkyClouds, Role::SkyTransmittance, Role::SkyView } ) )
                    .flags( Flag::kDepthTest | Flag::kDrawsDeclaredColor ),
                // 입력 계약은 비어 있다 — 첨부를 읽지 않으므로 선언한 입력은 검증 오류다.
                Row( RenderPassKind::Canvas )
                    .scope( Scope::View )
                    .executor( "Canvas" )
                    .shader( &EngineDefaultAssets::_shaderCanvas )
                    .contract( makeContract( {}, {} ) )
                    .blend( RenderPassBlend::Premultiplied )
                    .flags(Flag::kOutputPass ),
                Row( RenderPassKind::ForwardOnlyOpaque )
                    .scope( Scope::View )
                    .executor( "ForwardOpaque" )
                    .shader( &EngineDefaultAssets::_shaderForwardLit )
                    .requiredMaterialDefine( kMaterialForwardOnlyDefine )
                    .flags( Flag::kDepthTest | Flag::kDepthWrite | Flag::kMaterialFixedState | Flag::kMaterialBlend | Flag::kWritesVelocity | kSceneColorPassFlags ),
                Row( RenderPassKind::DepthOfField )
                    .scope( Scope::View )
                    .viewCondition( RenderPassViewCondition::DepthOfField )
                    .shader( &EngineDefaultAssets::_shaderDepthOfField )
                    .contract( makeContract( { Role::SourceColor, Role::SceneDepth }, {} ) )
                    .execution( Execution::GraphicsOrCompute )
                    .flags( Flag::kGenericFullscreen | Flag::kBypassesToSource ),
                // 강조 외곽선 — 머티리얼과 무관한 엔진 셰이더로 Outline 인스턴스가 있는 불투명 배치만 그리고(`highlightStyles`), 그 안에서도 Outline 인스턴스만 정점이 남는다.
                // 깊이는 테스트만 한다(쓰면 뒤의 반투명이 껍질에 가려진다). 앞면을 컬링한 껍질이라 몸 둘레만 보인다. 타깃은 선언한 컬러 출력이다.
                Row( RenderPassKind::HighlightOutline )
                    .scope( Scope::View )
                    .executor( "Highlight" )
                    .shader( &EngineDefaultAssets::_shaderHighlightOutline )
                    .highlightStyles( { InstanceHighlightStyle::Outline } )
                    .flags( Flag::kDepthTest | Flag::kDrawsSceneMeshes | Flag::kCullFront | Flag::kDrawsDeclaredColor | Flag::kRequiresPassDesc ),
                Row( RenderPassKind::HighlightSense )
                    .scope( Scope::View )
                    .executor( "Highlight" )
                    .shader( &EngineDefaultAssets::_shaderHighlightOutline )
                    .passDefine( kPassHighlightSenseDefine )
                    .highlightStyles( { InstanceHighlightStyle::Sense } )
                    .flags( Flag::kDrawsSceneMeshes | Flag::kCullFront | Flag::kDrawsDeclaredColor | Flag::kRequiresPassDesc ),
                // 실루엣 두 패스 — 같은 셰이더의 퍼뮤테이션이다. 깊이 비교 · 스텐실 · 블렌드는 패스 서술(XML)이 정한다. 스텐실을 쓰므로 깊이 첨부가 있어야 한다.
                Row( RenderPassKind::HighlightOccludedMask )
                    .scope( Scope::View )
                    .executor( "Highlight" )
                    .shader( &EngineDefaultAssets::_shaderHighlightOutline )
                    .passDefine( kPassHighlightOccludedMaskDefine )
                    .highlightStyles( { InstanceHighlightStyle::OccludedFill, InstanceHighlightStyle::OccludedOutline } )
                    .flags( Flag::kDepthTest | Flag::kDrawsSceneMeshes | Flag::kDrawsDeclaredColor | Flag::kRequiresPassDesc ),
                Row( RenderPassKind::HighlightOccluded )
                    .scope( Scope::View )
                    .executor( "Highlight" )
                    .shader( &EngineDefaultAssets::_shaderHighlightOutline )
                    .passDefine( kPassHighlightOccludedDefine )
                    .highlightStyles( { InstanceHighlightStyle::OccludedFill, InstanceHighlightStyle::OccludedOutline } )
                    .flags( Flag::kDepthTest | Flag::kDrawsSceneMeshes | Flag::kDrawsDeclaredColor | Flag::kRequiresPassDesc ),
                // 색 첨부를 읽지 않으므로 입력은 장면 깊이와 공중 원근 LUT 다 — 읽으면서 쓰는 첨부가 없다.
                // 볼륨 안개(VolumetricFogIntegrate 출력)는 선택이다. 그 패스가 돌지 않은 뷰는 걸지 않아 평범한 안개다.
                Row( RenderPassKind::Fog )
                    .scope( Scope::View )
                    .executor( "Fog" )
                    .shader( &EngineDefaultAssets::_shaderFog )
                    .contract( makeContract( { Role::SceneDepth }, { Role::SkyAerialPerspective, Role::FogVolume } ) )
                    .blend( RenderPassBlend::Premultiplied )
                    .flags(Flag::kDrawsDeclaredColor ),
                // 멀티샘플을 푸는 패스와 굴절이 읽을 사본을 뜨는 패스가 한 파이프라인에 함께 있을 수 있다. PSO · 종류 상태가 없어 서술만으로 돈다.
                Row( RenderPassKind::SceneColorCopy )
                    .scope( Scope::RepeatableView )
                    .executor( "Copy" )
                    .contract( makeContract( { Role::SourceColor }, {} ) )
                    .flags(Flag::kDrawsDeclaredColor | Flag::kCullWhenUnconsumed ),
                // 꺼지는 조건이 없다 — 반투명이 읽는 입력이라 늘 돈다.
                Row( RenderPassKind::SceneDepthCopy )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderSceneDepthCopy )
                    .contract( makeContract( { Role::SceneDepth }, {} ) )
                    .flags( Flag::kGenericFullscreen ),
                // 가산 블렌드는 파이프라인 XML 이 적는다. 뷰 모드는 받지 않는다(값 보기에서는 왜곡이 없다).
                Row( RenderPassKind::Distortion )
                    .scope( Scope::View )
                    .executor( "Distortion" )
                    .viewCondition( RenderPassViewCondition::DistortionBatches )
                    .shader( &EngineDefaultAssets::_shaderDistortion )
                    .passDefine( kPassDistortionDefine )
                    .requiredMaterialDefine( kMaterialDistortionDefine )
                    .blend( RenderPassBlend::Straight )
                    .requiredVisibleBatches( RenderPassVisibility::Distortion ) // 왜곡 배치가 주 시점에 보이지 않으면 빠진다(뒤의 적용 패스도)
                    .flags( Flag::kDepthTest | Flag::kDrawsSceneMeshes | Flag::kUsesMaterialShader | Flag::kDrawsTransparentBatch | Flag::kDrawsDeclaredColor ),
                Row( RenderPassKind::DistortionApply )
                    .scope( Scope::View )
                    .executor( "FullscreenOverOutput" )
                    .viewCondition( RenderPassViewCondition::DistortionBatches )
                    .shader( &EngineDefaultAssets::_shaderDistortionApply )
                    .contract( makeContract( { Role::SceneColorCopy, Role::Distortion, Role::SceneDepth }, {} ) )
                    .requiredVisibleBatches( RenderPassVisibility::Distortion )
                    .flags(Flag::kDrawsDeclaredColor ),
                // 알베도 알파 = 셰이딩 모델(그려짐 판정)
                Row( RenderPassKind::ScreenSpaceReflection )
                    .scope( Scope::View )
                    .executor( "ScreenSpaceReflection" )
                    .viewCondition( RenderPassViewCondition::ScreenSpaceReflection )
                    .shader( &EngineDefaultAssets::_shaderScreenSpaceReflection )
                    .contract( makeContract( { Role::SceneColorCopy, Role::SceneDepth, Role::GBufferNormal, Role::GBufferAlbedo }, { Role::GBufferMaterial } ) )
                    .blend( RenderPassBlend::Premultiplied )
                    .flags(Flag::kDrawsDeclaredColor )
                    .engineResources( { RenderPassEngineResource::DepthHistory, RenderPassEngineResource::HZB, RenderPassEngineResource::HZBTiles } ),
                Row( RenderPassKind::MotionBlur )
                    .scope( Scope::View )
                    .viewCondition( RenderPassViewCondition::MotionBlur )
                    .shader( &EngineDefaultAssets::_shaderMotionBlur )
                    .contract( makeContract( { Role::SourceColor, Role::SceneDepth, Role::Velocity, Role::VelocityNeighborMax }, {} ) )
                    .flags( Flag::kGenericFullscreen | Flag::kBypassesToSource ),
                // 화면 속도 · 장면 깊이를 읽어 1/16 첨부에 타일 최대 속도를 쓴다. 출력 형식이 원본과 달라 원본을 가리키는 끄기(kBypassesToSource)는 없다 —
                // 모션 블러가 꺼진 뷰에서는 읽는 패스(모션 블러 · NeighborMax)가 원본을 가리켜 빠지므로 읽는 쪽이 없는 이 패스도 기록하지 않는다(kCullWhenUnconsumed — 데칼과 같다).
                Row( RenderPassKind::MotionBlurTileMax )
                    .scope( Scope::View )
                    .viewCondition( RenderPassViewCondition::MotionBlur )
                    .shader( &EngineDefaultAssets::_shaderMotionBlurTileMax )
                    .contract( makeContract( { Role::SceneDepth, Role::Velocity }, {} ) )
                    .flags( Flag::kGenericFullscreen | Flag::kCullWhenUnconsumed ),
                // 타일 최대 속도(원본 역할)를 읽어 같은 크기 첨부에 3x3 이웃 최대를 쓴다. 끄기는 TileMax 와 같다.
                Row( RenderPassKind::MotionBlurNeighborMax )
                    .scope( Scope::View )
                    .viewCondition( RenderPassViewCondition::MotionBlur )
                    .shader( &EngineDefaultAssets::_shaderMotionBlurNeighborMax )
                    .contract( makeContract( { Role::SourceColor }, {} ) )
                    .flags( Flag::kGenericFullscreen | Flag::kCullWhenUnconsumed ),
                // 조명 첨부에 더하는 효과다 — 그 첨부를 읽을 수 없어 장면 색 사본을 읽는다. 알베도는 계약상 필수다(튄 빛을 받는 면의 색).
                Row( RenderPassKind::ScreenSpaceGI )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderScreenSpaceGI )
                    .contract( makeContract( { Role::SceneColorCopy, Role::SceneDepth, Role::GBufferNormal, Role::GBufferAlbedo }, {} ) )
                    .flags( Flag::kGenericFullscreen | Flag::kRequiresPassDesc ),
                // 가림은 장면 깊이를 읽는다.
                Row( RenderPassKind::LensFlare )
                    .scope( Scope::View )
                    .executor( "LensFlare" )
                    .shader( &EngineDefaultAssets::_shaderLensFlare )
                    .contract( makeContract( { Role::SceneDepth }, {} ) )
                    .blend( RenderPassBlend::Straight )
                    .flags(Flag::kDrawsDeclaredColor | Flag::kRequiresPassDesc ),
                // 깊이 붙임 없이 장면 깊이를 입력으로 읽는다(깊이 프리패스가 쓴 깊이). 블렌드는 XML 이 적는다(프리멀티플라이).
                Row( RenderPassKind::Decal )
                    .scope( Scope::View )
                    .executor( "Decal" )
                    .viewCondition( RenderPassViewCondition::Decals )
                    .shader( &EngineDefaultAssets::_shaderDecal )
                    .contract( makeContract( { Role::SceneDepth }, {} ) )
                    .blend( RenderPassBlend::Straight )
                    .flags(Flag::kDrawsDeclaredColor | Flag::kCullWhenUnconsumed | Flag::kDrawsBoxVolume ),
                // 셰이더는 블렌더블의 머티리얼 것이라 표의 기본값이 없다 — 전용 실행(`executePostProcessMaterialPass`)이 머티리얼마다 확장 프로그램 PSO 로 그린다.
                // 입력은 원본 말고 모두 선택이다(머티리얼 그래프 "Post Process" 노드가 읽는 것).
                // 블렌더블 자리마다 패스 하나다(자리는 패스 서술의 `_blendableLocation` — 검증이 자리 하나에 패스 하나를 본다).
                Row( RenderPassKind::PostProcessMaterial )
                    .scope( Scope::RepeatableView )
                    .executor( "PostProcessMaterial" )
                    .viewCondition( RenderPassViewCondition::PostProcessMaterials )
                    .contract( makeContract( { Role::SourceColor }, { Role::SceneDepth, Role::GBufferAlbedo, Role::GBufferNormal, Role::GBufferMaterial, Role::GBufferCustomData } ) )
                    .flags( Flag::kDrawsDeclaredColor | Flag::kBypassesToSource )
                    .engineResources( { RenderPassEngineResource::PostProcessChainBeforeTonemap, RenderPassEngineResource::PostProcessChainAfterTonemap } ),
                // 저해상도 레이마치 + 시간 누적. 기록은 실행의 공통 단계가 걸고(`FrameRecorder::bindOutputHistory`) 패스 끝에 출력을 기록에 복사한다.
                // TAA 와 같은 기록 칸
                Row( RenderPassKind::VolumetricClouds )
                    .scope( Scope::View )
                    .executor( "VolumetricClouds" )
                    .viewCondition( RenderPassViewCondition::VolumetricClouds )
                    .shader( &EngineDefaultAssets::_shaderVolumetricClouds )
                    // 먼 구름 맵(CloudFarBake 출력)은 원본 역할로 읽는다. 구름 패스 둘만 읽어 엔진 칸을 따로 두지 않는다.
                    .contract( makeContract( { Role::SceneDepth }, { Role::SourceColor } ) )
                    .historyRole( Role::GBufferAlbedo )
                    .flags( Flag::kGenericFullscreen | Flag::kCullWhenUnconsumed ),
                // 입력 없이 구름 상수로 굽는다. 값(`CloudFarInputs`)이 그대로면 남은 맵을 읽힌다.
                Row( RenderPassKind::CloudFarBake )
                    .scope( Scope::View )
                    .executor( "CloudFarBake" )
                    .viewCondition( RenderPassViewCondition::CloudFarBake )
                    .shader( &EngineDefaultAssets::_shaderVolumetricClouds )
                    .passDefine( kPassCloudFarBakeDefine )
                    .contract( makeContract( {}, {} ) )
                    .cacheInputs( RenderPassCacheInputs::CloudLayer )
                    .flags( Flag::kGenericFullscreen | Flag::kCullWhenUnconsumed ),
                // 대기 LUT 넷은 하늘 셰이더의 퍼뮤테이션이고 고정 크기 첨부에 쓰는 일반 풀스크린 패스다. 컴퓨트가 아닌 까닭: 텍셀마다 따로 적분해 그룹 공유가 얻을 것이 없고,
                // 에뮬 백엔드(DX11 · GL)의 컴퓨트는 샘플 텍스처를 읽지 못해 앞 LUT 를 읽는 셋이 돌 수 없다. 픽셀 패스는 다섯 백엔드 · 웹에서 같은 길이다.
                // 읽는 값(`cacheInputs`)이 지난번과 같은 프레임은 굽지 않고 남은 출력을 읽힌다. 셰이더가 읽는 값이 종류마다 정해져 있어 XML 이 아니라 이 표에 둔다.
                Row( RenderPassKind::SkyTransmittanceLUT )
                    .scope( Scope::View )
                    .viewCondition( RenderPassViewCondition::SkyAtmosphere )
                    .shader( &EngineDefaultAssets::_shaderSky )
                    .passDefine( kPassSkyTransmittanceLUTDefine )
                    .contract( makeContract( {}, {} ) )
                    .cacheInputs( RenderPassCacheInputs::Atmosphere )
                    .flags( Flag::kGenericFullscreen | Flag::kCullWhenUnconsumed | Flag::kOverlapsAsyncCompute ),
                Row( RenderPassKind::SkyMultiScatteringLUT )
                    .scope( Scope::View )
                    .viewCondition( RenderPassViewCondition::SkyAtmosphere )
                    .shader( &EngineDefaultAssets::_shaderSky )
                    .passDefine( kPassSkyMultiScatteringLUTDefine )
                    .contract( makeContract( { Role::SkyTransmittance }, {} ) )
                    .cacheInputs( RenderPassCacheInputs::Atmosphere )
                    .flags( Flag::kGenericFullscreen | Flag::kCullWhenUnconsumed | Flag::kOverlapsAsyncCompute ),
                // 다중 산란 LUT 는 원본(SourceColor) 역할로 읽는다. LUT 패스끼리만 읽어 엔진 칸을 따로 두지 않는다.
                Row( RenderPassKind::SkyViewLUT )
                    .scope( Scope::View )
                    .viewCondition( RenderPassViewCondition::SkyAtmosphere )
                    .shader( &EngineDefaultAssets::_shaderSky )
                    .passDefine( kPassSkyViewLUTDefine )
                    .contract( makeContract( { Role::SkyTransmittance, Role::SourceColor }, {} ) )
                    .cacheInputs( RenderPassCacheInputs::AtmosphereLight )
                    .flags( Flag::kGenericFullscreen | Flag::kCullWhenUnconsumed | Flag::kOverlapsAsyncCompute ),
                Row( RenderPassKind::SkyAerialPerspective )
                    .scope( Scope::View )
                    .viewCondition( RenderPassViewCondition::SkyAtmosphere )
                    .shader( &EngineDefaultAssets::_shaderSky )
                    .passDefine( kPassSkyAerialPerspectiveDefine )
                    .contract( makeContract( { Role::SkyTransmittance, Role::SourceColor }, {} ) )
                    .cacheInputs( RenderPassCacheInputs::AtmosphereLightView )
                    .flags( Flag::kGenericFullscreen | Flag::kCullWhenUnconsumed | Flag::kOverlapsAsyncCompute ),
                // 입력 없이 구름 상수(g_SkyCloud*)로 굽는다.
                Row( RenderPassKind::CloudShadow )
                    .scope( Scope::View )
                    .viewCondition( RenderPassViewCondition::CloudShadows )
                    .shader( &EngineDefaultAssets::_shaderVolumetricClouds )
                    .passDefine( kPassCloudShadowDefine )
                    .contract( makeContract( {}, {} ) )
                    .flags( Flag::kGenericFullscreen | Flag::kCullWhenUnconsumed | Flag::kOverlapsAsyncCompute ),
                // 가로 · 세로 두 번 둔다. 첫 패스는 깊이, 둘째는 첫 패스의 출력을 읽는다 — 어느 단계인지는 ShadowMoment 칸이 걸렸는지로 셰이더가 안다.
                Row( RenderPassKind::ShadowMoment )
                    .scope( Scope::RepeatableView )
                    .viewCondition( RenderPassViewCondition::ShadowMomentFilter )
                    .shader( &EngineDefaultAssets::_shaderShadowMoment )
                    .contract( makeContract( {}, { Role::ShadowMap, Role::ShadowMoment } ) )
                    .flags( Flag::kGenericFullscreen | Flag::kCullWhenUnconsumed ),
                // froxel 주입 + 시간 누적. 컴퓨트가 아니라 픽셀 패스인 까닭: 에뮬 백엔드(DX11 · GL · WebGPU)의 컴퓨트는 그림자 아틀라스(깊이 텍스처)를 읽지 못한다.
                // 기록 칸 · 표본은 공통 단계가 건다(`FrameRecorder::bindOutputHistory`).
                // TAA · 볼륨 구름과 같은 기록 칸
                Row( RenderPassKind::VolumetricFog )
                    .scope( Scope::View )
                    .executor( "VolumetricFog" )
                    .viewCondition( RenderPassViewCondition::VolumetricFog )
                    .shader( &EngineDefaultAssets::_shaderVolumetricFog )
                    .contract( makeContract( {}, { Role::ShadowMap, Role::ShadowMoment } ) )
                    .historyRole( Role::GBufferAlbedo )
                    .flags( Flag::kGenericFullscreen | Flag::kCullWhenUnconsumed ),
                // 주입과 같은 조건으로 돈다(읽는 안개 패스가 없거나 주입이 빠지면 함께 빠진다).
                Row( RenderPassKind::VolumetricFogIntegrate )
                    .scope( Scope::View )
                    .viewCondition( RenderPassViewCondition::VolumetricFog )
                    .shader( &EngineDefaultAssets::_shaderVolumetricFog )
                    .passDefine( kPassVolumetricFogIntegrateDefine )
                    .contract( makeContract( { Role::SourceColor }, {} ) )
                    .flags( Flag::kGenericFullscreen | Flag::kCullWhenUnconsumed ),
                // 셰이더 없이 엔진 PSO(HZB 짓기 · 컬링)로 도는 전용 실행이다(`FramePassRecorder::recordLateOcclusion`). 입력 · 출력 선언은 종류가 한다(`ViewGraphResource`).
                Row( RenderPassKind::LateOcclusion )
                    .scope( Scope::View )
                    .executor( "LateOcclusion" )
                    .engineResources( { RenderPassEngineResource::SceneDepthAttachment, RenderPassEngineResource::DepthHistory, RenderPassEngineResource::HZB, RenderPassEngineResource::HZBTiles, RenderPassEngineResource::CullArgs, RenderPassEngineResource::CullVisibleInstances, RenderPassEngineResource::CullLODState, RenderPassEngineResource::OccludedOrders } ),
                // 셰이더는 XML 이 고른다 — 표의 기본값이 없고, 첨부를 RW 텍스처로 묶는 전용 실행이다(`FrameRecorder::executeComputePass`).
                Row( RenderPassKind::Compute )
                    .scope( Scope::RepeatableView )
                    .executor( "Compute" )
                    .execution( Execution::PipelineCompute )
                    .flags( Flag::kDrawsDeclaredColor | Flag::kHasSideEffects ), // XML 셰이더가 첨부 밖 UAV 를 쓸 수 있다 — 읽는 쪽이 없어도 빼지 않는다
                // 셰이더는 XML 이 고르고 첨부는 이름으로 건다 — 입력 계약(역할)이 없는 전용 실행이다(`FrameRecorder::executeFullscreenPass`). 에뮬 백엔드는 입력을 머티리얼 칸 띠에 건다.
                Row( RenderPassKind::Fullscreen )
                    .scope( Scope::RepeatableView )
                    .executor( "NamedFullscreen" )
                    .flags( Flag::kDrawsDeclaredColor ),
                // 깊이 프리패스가 돈 프레임의 불투명 패스다. 깊이는 테스트만 하고, 그리는 대상은 ForwardOpaque 패스의 선언이다.
                Row( RenderPassKind::ForwardOpaqueNoDepthWrite )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderForwardLit )
                    .flags( Flag::kDepthTest | Flag::kMaterialFixedState | Flag::kMaterialBlend | Flag::kWritesVelocity | kSceneColorPassFlags )
                    .targetSource( RenderPassKind::ForwardOpaque ),
                Row( RenderPassKind::GPUCull )
                    .scope( Scope::Frame )
                    .executor( "GPUCull" )
                    .shader( &EngineDefaultAssets::_shaderGPUCull )
                    .compute<GPUCullShader>()
                    .flags( Flag::kRequiresGPUCulling | Flag::kUsesWaveOperations ),
                // 인스턴스 버퍼 UAV 하나만 쓰므로 컬링 능력(간접 인자 제약)과 무관하다.
                Row( RenderPassKind::InstanceAnimation )
                    .scope( Scope::Frame )
                    .executor( "InstanceAnimation" )
                    .shader( &EngineDefaultAssets::_shaderInstanceAnimation )
                    .compute<InstanceAnimationShader>(),
                // 컬링이 압축한 가시 목록을 정렬하므로 컬링과 같은 조건이다.
                Row( RenderPassKind::InstanceSort )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderInstanceSort )
                    .compute<InstanceSortShader>()
                    .flags( Flag::kRequiresGPUCulling ),
                Row( RenderPassKind::InstanceSortMultiPass )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderInstanceSort )
                    .passDefine( kPassInstanceSortMultiPassDefine )
                    .compute<InstanceSortShader>()
                    .flags( Flag::kRequiresGPUCulling ),
                Row( RenderPassKind::MeshMorph )
                    .scope( Scope::Frame )
                    .executor( "MeshMorph" )
                    .shader( &EngineDefaultAssets::_shaderMeshMorph )
                    .compute<MeshMorphShader>(),
                Row( RenderPassKind::MeshSkin )
                    .scope( Scope::Frame )
                    .executor( "MeshSkin" )
                    .shader( &EngineDefaultAssets::_shaderMeshSkin )
                    .compute<MeshSkinShader>(),
                // 가닥 머리카락 시뮬레이션 — 구조 버퍼 UAV 만 쓴다(DX11 도 돈다). 파이프라인 선언 없이 머리카락이 있는 프레임에 `StrandHairRenderer` 가 디스패치한다.
                Row( RenderPassKind::StrandHairSimulate )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderStrandHairSimulate )
                    .compute<StrandHairSimulateShader>(),
                // 물 잔물결 층 시뮬레이션 — 구조 버퍼 둘과 쓰기 전용 RW 텍스처 하나다. 파이프라인 선언 없이 항적 원천이 있는 프레임에 `WaterRippleRenderer` 가 디스패치한다.
                Row( RenderPassKind::WaterRippleSimulate )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderWaterRippleSimulate )
                    .compute<WaterRippleSimulateShader>(),
                // 구조 버퍼 UAV 와 그룹 공유 메모리 원자 연산만 쓴다 — 간접 인자 능력과 무관하다(DX11 도 돈다).
                Row( RenderPassKind::LightGrid )
                    .scope( Scope::Frame )
                    .executor( "LightGrid" )
                    .shader( &EngineDefaultAssets::_shaderLightGrid )
                    .compute<LightGridShader>(),
                // 입자 상태 · 렌더 입력은 구조 버퍼 UAV, 간접 인자는 따로 둔 버퍼(DX11 은 RAW UAV)라 구조 버퍼와 간접 인자 겸용 능력이 필요 없다(DX11 도 돈다).
                Row( RenderPassKind::VFXSimulation )
                    .scope( Scope::Frame )
                    .executor( "VFXSimulation" )
                    .shader( &EngineDefaultAssets::_shaderVFXSimulation )
                    .compute<VFXSimulationShader>(),
                // 인스턴스 버퍼 UAV 에 쓰고 구조 버퍼만 읽는다 — 간접 인자 능력과 무관하다(컬링이 없는 DX11 은 CPU 개수로 모두 그린다).
                Row( RenderPassKind::VFXMeshInstance )
                    .scope( Scope::Frame )
                    .executor( "VFXMeshInstance" )
                    .shader( &EngineDefaultAssets::_shaderVFXMeshInstance )
                    .compute<VFXMeshInstanceShader>(),
                // 렌더 입력 · 인자를 구조 버퍼로 읽고 순서 버퍼 UAV 에 쓴다 — 그룹공유 바이토닉 정렬이라 간접 인자 능력과 무관하다(DX11 도 돈다).
                Row( RenderPassKind::VFXParticleSort )
                    .scope( Scope::Frame )
                    .executor( "VFXParticleSort" )
                    .shader( &EngineDefaultAssets::_shaderVFXParticleSort )
                    .compute<VFXParticleSortShader>(),
                // 깊이 없이 R32 실수 RT 하나에 풀스크린 삼각형을 그린다(입력은 C++ 가 직접 건다 — 파이프라인 패스가 아니라 입력 계약이 없다).
                Row( RenderPassKind::DepthHistory )
                    .scope( Scope::Frame )
                    .executor( "DepthHistory" )
                    .shader( &EngineDefaultAssets::_shaderDepthHistory )
                    .colorFormats( kArrDepthHistoryFormat ),
                // 1x1 R32G32 실수 RT 하나에 적응한 EV(R) · 목표 EV(G)를 쓴다. 입력(원본 · 지난 EV)은 C++ 가 루트 상수 · 엔진 슬롯으로 직접 건다(깊이 히스토리와 같은 모양).
                Row( RenderPassKind::AutoExposure )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderAutoExposure )
                    .colorFormats( kArrAutoExposureFormat ),
                // 뷰포트 크기 중간 RT(RGBA8 — 톤맵한 [0,1] 색) 하나에 그린다. 원본은 C++ 가 루트 상수 · 엔진 슬롯으로 건다.
                Row( RenderPassKind::UpscaleEasu )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderUpscale )
                    .colorFormats( kArrUpscaleIntermediateFormat ),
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
                    .executor( "HZBBuild" )
                    .shader( &EngineDefaultAssets::_shaderHZBBuild )
                    .compute<HZBBuildShader>(),
                // 구조 버퍼 UAV 와 읽기 버퍼만 쓴다 — 간접 인자 능력과 무관하다(컴퓨트 능력이 없는 백엔드는 렌더러가 마커 입력을 오류로 거절한다).
                Row( RenderPassKind::CanvasMarker )
                    .scope( Scope::Frame )
                    .executor( "CanvasMarker" )
                    .shader( &EngineDefaultAssets::_shaderCanvasMarker )
                    .compute<CanvasMarkerShader>(),
                // 그림자 아틀라스(깊이만)에 그리는 풀스크린 — 깊이 테스트(지운 1 위라 늘 통과) · 쓰기를 하고 컬러 RT 는 없다. 입력(캐시 층)은 C++ 가 ShadowMap 역할 이름으로 직접 건다.
                Row( RenderPassKind::ShadowCacheRestore )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderShadowCacheRestore )
                    .colorTargets( 0 )
                    .flags( Flag::kDepthTest | Flag::kDepthWrite | Flag::kWritesPixelDepth ),
                // 가상 그림자 페이지 풀(깊이만)의 칸 하나를 1 로 지우는 풀스크린 — 비교 Always 로 덮어쓴다. 입력 · 컬러 RT 가 없다.
                Row( RenderPassKind::VirtualShadowPageClear )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderVirtualShadowPageClear )
                    .colorTargets( 0 )
                    .flags( Flag::kDepthTest | Flag::kDepthWrite | Flag::kDepthCompareAlways | Flag::kWritesPixelDepth ),
                // 컬링 셰이더의 다른 커널이다(같은 CullParams · 배치 표 · 간접 인자 바인딩). 컬링과 같은 조건(간접 인자 능력)이다.
                Row( RenderPassKind::IndirectArgsReset )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderGPUCull )
                    .passDefine( kPassIndirectArgsResetDefine )
                    .compute<GPUCullShader>()
                    .flags( Flag::kRequiresGPUCulling ),
                // 컬링 셰이더의 다른 커널이다(되돌리기와 같은 바인딩). 웨이브 연산이 없어 백엔드마다 변형이 하나다.
                Row( RenderPassKind::VisibleInstanceBlockOffsets )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderGPUCull )
                    .passDefine( kPassVisibleInstanceBlockOffsetsDefine )
                    .compute<GPUCullShader>()
                    .flags( Flag::kRequiresGPUCulling ),
                Row( RenderPassKind::VisibleInstanceCompact )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderGPUCull )
                    .passDefine( kPassVisibleInstanceCompactDefine )
                    .compute<GPUCullShader>()
                    .flags( Flag::kRequiresGPUCulling ),
                // 컬링 셰이더의 다른 커널이다(되돌리기와 같은 바인딩).
                Row( RenderPassKind::IndirectArgsCompact )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderGPUCull )
                    .passDefine( kPassIndirectArgsCompactDefine )
                    .compute<GPUCullShader>()
                    .flags( Flag::kRequiresGPUCulling ),
                // 컬링이 압축한 가시 목록을 읽고 간접 인자를 쓴다 — 컬링과 같은 조건(간접 인자 능력)이다. 그리기는 개수 버퍼까지 있어야 한다(`GPUScene::setMeshletCulling`).
                Row( RenderPassKind::MeshletCull )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderMeshletCull )
                    .compute<MeshletCullShader>()
                    .flags( Flag::kRequiresGPUCulling ),
                // 부동소수 출력 텍스처를 엔진 텍스처(bindless)로 읽는 컴퓨트 — 샘플 텍스처를 컴퓨트에서 읽을 수 없는 에뮬 백엔드(DX11 · GL)에는 만들지 않는다.
                Row( RenderPassKind::NanCheck )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderNanCheck )
                    .compute<GPUNanCheckShader>()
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
                    .compute<DeferredTileClassifyShader>()
                    .flags( Flag::kRequiresGPUCulling ),
                // 구조 버퍼의 원자 쓰기만 쓴다 — 컴퓨트 능력 하나면 된다(DX11 도 돈다).
                Row( RenderPassKind::SceneVoxelize )
                    .scope( Scope::Frame )
                    .executor( "SceneVoxelize" )
                    .shader( &EngineDefaultAssets::_shaderSceneVoxelize )
                    .compute<SceneVoxelizeShader>(),
                // 구조 버퍼 UAV 와 읽기 버퍼만 쓴다 — 간접 인자 능력과 무관하다(DX11 도 돈다).
                Row( RenderPassKind::ProbeUpdate )
                    .scope( Scope::Frame )
                    .executor( "ProbeUpdate" )
                    .shader( &EngineDefaultAssets::_shaderProbeUpdate )
                    .compute<ProbeUpdateShader>(),
                // 백버퍼 포맷 하나에 그리는 고정 포맷 패스다(엔진 PSO) — 백버퍼 포맷이 색 공간에서 정해지므로 출력 패스처럼 포맷마다 만들 까닭이 없다. 원본은 C++ 가 루트 상수 · 엔진 슬롯으로 건다.
                Row( RenderPassKind::DisplayEncodeHDR10 )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderDisplayEncode )
                    .passDefine( kPassDisplayOutputHDR10Define )
                    .colorFormats( kArrDisplayHDR10Format )
                    .flags( Flag::kDisplayOutput ),
                Row( RenderPassKind::DisplayEncodeScRGB )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderDisplayEncode )
                    .passDefine( kPassDisplayOutputScRGBDefine )
                    .colorFormats( kArrDisplaySceneFormat )
                    .flags( Flag::kDisplayOutput ),
                // 장면 출력 RT(R16G16B16A16 실수)에 미리 곱한 알파로 섞는 고정 포맷 패스다. 원본(UI RT)은 C++ 가 루트 상수 · 엔진 슬롯으로 건다.
                Row( RenderPassKind::DisplayCompositeUI )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderDisplayEncode )
                    .passDefine( kPassDisplayUICompositeDefine )
                    .colorFormats( kArrDisplaySceneFormat )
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
                if ( row.hasFlag( Flag::kGenericFullscreen ) && row.hasInputContract() == false )
                    return false;
                // 꺼진 패스는 실행 계획에서 빠진다(`FrameRecorder::selectGraphPlan` — 실행 콜백이 단언한다). 실행 종류가 출력 이름의 연결을 볼 필요가 없어 종류로 가르는 조건을 두지 않는다.
                // 건너뛸 수 있는 효과(`shouldSkipWithoutPostProcess`)는 빠지는 방법(원본을 가리킴 · 출력 없음)이 정확히 하나다.
                if ( row.hasFlag( Flag::kBypassesToSource ) && row.hasFlag( Flag::kOmittedWhenOff ) )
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
                // 실행 원형은 파이프라인 패스만 고른다. 이름을 적지 않은 파이프라인 패스는 일반 풀스크린 깃발이 원형을 고른다 — 둘 다 없으면 실행할 함수가 없다.
                // 깃발이 있는 줄이 이름도 적으면 이름의 원형으로 돈다(볼륨 구름 · 볼륨 안개 주입 · 톤맵 · 조명 · 먼 구름 맵 — 풀스크린 한 장에 제 단계를 더한다).
                const bool bNamesExecutor   = row._pExecutor != nullptr;
                const bool bDefaultExecutor = row.hasFlag( Flag::kGenericFullscreen );
                if ( bNamesExecutor && row.isPipelinePass() == false )
                    return false;
                if ( row.isPipelinePass() && ( bNamesExecutor || bDefaultExecutor ) == false )
                    return false;
                // 뷰에서 켜지는 조건도 뷰 패스 고르기만 본다.
                if ( row._viewCondition != RenderPassViewCondition::Always && row.isViewPass() == false )
                    return false;
            }
            return true;
        }
    };

    /** @brief 패스 종류 표입니다(항목 번호 = `RenderPassKind` 값). `RenderPassKindInfo::find` 로 읽는다. */
    inline constexpr RenderPassKindTable::InfoTable kRenderPassKindTable = RenderPassKindTable::makeTable();

    constexpr const RenderPassKindInfo& RenderPassKindInfo::find( RenderPassKind type )
    {
        const uint32 index = static_cast<uint32>( type );
        if ( index >= kRenderPassKindCount )
            RenderPassKindInfo::reportOutOfRange( index );
        return kRenderPassKindTable._arrRow[index];
    }

    constexpr ComputeShaderParameterTable RenderPassKindInfo::getComputeParameterTable() const
    {
        return ComputeShaderParameterTable{ _pComputeParameters, _computeParameterCount };
    }
} // namespace sw
