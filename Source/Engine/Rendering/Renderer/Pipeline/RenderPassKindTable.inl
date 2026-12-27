/**
 * @file RenderPassKindTable.inl
 * @brief 패스 종류 표의 줄과 표를 읽는 `RenderPassKindInfo::find` 의 몸통입니다. RenderPassKindInfo.h 끝에서만 포함한다.
 * @details 표가 헤더에 있어 종류 분류(`RenderPassKindInfo::isViewPass` · `RenderPassKindInfo::isRepeatableViewPass`)와 표 조회가 컴파일 때 답한다 — 실행기의 원형 표(`PassExecutorTable`)가 그것을 본다.
 *          줄은 빌더 식 하나씩이다(`Row`)이고 줄의 이름이 종류의 정체다 — 종류를 더할 때 고치는 곳은 이 표의 줄 하나다. 이름이 겹치지 않는지와 줄 사이 규칙(`isTableConsistent`)은
 *          RenderPassKindInfo.cpp 의 static_assert 가 한 번 본다.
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
         * @details 줄은 종류의 이름(파이프라인 XML 의 `_type` 철자)으로 시작한다. 정하지 않은 칸은 `RenderPassKindInfo` 의 기본값이다(컬러 RT 하나 · 그래픽스).
         */
        struct Row
        {
            RenderPassKindInfo _info;

            template <size_t N>
            constexpr explicit Row( const utf8 ( &name )[N] )
                : _info{}
            {
                _info._pName    = name;
                _info._nameHash = RenderPassKindKey{ name }._hash;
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
            /** @brief 이 내부 슬롯이 대신 그리는 파이프라인 패스 종류의 이름입니다(표에 있는 이름인지는 `isTableConsistent` 가 본다). */
            constexpr Row& targetSource( const utf8* pKindName )
            {
                _info._pTargetSourceKind = pKindName;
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

        /** @brief 줄 수 @p N 의 표입니다(항목 번호 = 줄 차례 = `RenderPassKindInfo::getIndex`). 줄 수는 `makeTable` 의 줄 목록이 정한다 — 따로 적는 개수가 없다. */
        template <size_t N>
        struct InfoTable
        {
            RenderPassKindInfo _arrRow[N];
        };

        /**
         * @brief 이름 해시로 줄을 찾는 색인입니다(해시 오름차순). 줄 전체를 훑지 않고 해시 배열만 이분 탐색한다 — 실행이 패스마다 프레임마다 묻는다.
         */
        template <size_t N>
        struct NameIndex
        {
            NameHash _arrHash[N]{};
            uint16   _arrRow[N]{};
        };

        /**
         * @brief 표를 짓습니다. 줄 하나가 종류 하나의 사실이고 줄의 이름이 종류의 정체다 — 종류를 더할 때 고치는 곳은 여기 한 줄이다. 줄 주석은 종류가 하는 일과 칸 값을 고른 까닭을 적는다.
         * @details 줄 차례는 읽기 좋은 차례다(번호는 저장하지 않는다). Invalid 줄만 첫 줄이어야 한다(`isTableConsistent`).
         */
        static constexpr auto makeTable()
        {
            // 줄마다 칸 하나씩 아래로 적는다 — clang-format 은 주석이 낀 초기화 목록을 들쑥날쑥하게 민다.
            // clang-format off
            const Row arrRow[] = {
                // 종류를 적지 않은 패스의 줄이다(빈 이름의 열쇠). 검증이 오류로 보고한다.
                Row( "Invalid" )
                    .scope( Scope::Internal ),
                // 패스 define 은 머티리얼 셰이더로 그리는 배치(알파 컷오프 · 정점 변형)가 빛 행렬 퍼뮤테이션을 고르는 데 쓴다.
                Row( "Shadow" )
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
                Row( "DepthPrepass" )
                    .scope( Scope::View )
                    .executor( "DepthPrepass" )
                    .viewCondition( RenderPassViewCondition::FilledSurfaces )
                    .shader( &EngineDefaultAssets::_shaderShadowDepth )
                    .passDefine( kPassDepthPrepassDefine )
                    .colorTargets( 0 )
                    .flags( Flag::kDepthTest | Flag::kDepthWrite | Flag::kDepthOnly | Flag::kDrawsSceneMeshes | Flag::kOverlapsAsyncCompute ),
                // 입력은 그림자 맵 둘(방향광 · 점광 스폿) · 방향광 모멘트 맵(ShadowMoment 패스) · 접촉 그림자(깊이 프리패스 뒤의 ContactShadow 패스) · DBuffer 셋(깊이 프리패스 뒤의 Decal 패스) · 구름 그림자 맵 ·
                // AO(깊이 프리패스 뒤의 SSAO 패스)이고 모두 선택이다. 모멘트 · 접촉 그림자 · DBuffer · 구름 그림자 · AO 는 꺼지면 출력이 없다.
                Row( "ForwardOpaque" )
                    .scope( Scope::View )
                    .executor( "ForwardOpaque" )
                    .shader( &EngineDefaultAssets::_shaderForwardLit )
                    .contract( makeContract( {}, { Role::ShadowMap, Role::ShadowMoment, Role::LocalShadowMap, Role::ContactShadow, Role::DBufferA, Role::DBufferB, Role::DBufferC, Role::CloudShadow, Role::AmbientOcclusion } ) )
                    .flags( Flag::kDepthTest | Flag::kDepthWrite | Flag::kMaterialFixedState | Flag::kMaterialBlend | Flag::kWritesVelocity | kSceneColorPassFlags ),
                // define 은 이 PSO 를 물려받는 머티리얼 변형까지 MRT 서명으로 컴파일되게 한다. 입력은 DBuffer 셋(Decal 패스 — 데칼이 없는 뷰는 출력이 없다)뿐이고 선택이다.
                Row( "GBuffer" )
                    .scope( Scope::View )
                    .executor( "GBuffer" )
                    .shader( &EngineDefaultAssets::_shaderGBuffer )
                    .passDefine( kPassGBufferDefine )
                    .excludedMaterialDefine( kMaterialForwardOnlyDefine )
                    .colorFormats( GBufferColorFormats::kArr )
                    .contract( makeContract( {}, { Role::DBufferA, Role::DBufferB, Role::DBufferC } ) )
                    .flags( Flag::kDepthTest | Flag::kDepthWrite | Flag::kMaterialFixedState | Flag::kWritesVelocity | kSceneColorPassFlags ),
                // AO 는 조명의 입력이다 — 앰비언트 · 프로브 빛에만 곱한다(deferred_lighting.hlsl). 후처리(Bloom · Present)는 AO 를 받지 않는다(최종 색 전체에 곱하면 자체 발광 · 반투명까지 어두워진다).
                Row( "Lighting" )
                    .scope( Scope::View )
                    .executor( "Lighting" )
                    .shader( &EngineDefaultAssets::_shaderDeferredLighting )
                    .contract( makeContract( { Role::GBufferAlbedo, Role::GBufferNormal, Role::GBufferMaterial, Role::GBufferCustomData, Role::SceneDepth }, { Role::ShadowMap, Role::ShadowMoment, Role::LocalShadowMap, Role::ContactShadow, Role::AmbientOcclusion, Role::CloudShadow } ) )
                    .flags( Flag::kGenericFullscreen )
                    .engineResources( { RenderPassEngineResource::DeferredTileArgs, RenderPassEngineResource::DeferredTileList } ),
                // 블렌드를 켜고 깊이 쓰기를 끄는 것까지가 패스의 몫이다. 어떤 퍼뮤테이션으로 그릴지는 머티리얼이 정한다.
                Row( "Transparent" )
                    .scope( Scope::View )
                    .executor( "Transparent" )
                    .shader( &EngineDefaultAssets::_shaderForwardLit )
                    .blend( RenderPassBlend::Straight )
                    .flags( Flag::kDepthTest | Flag::kDrawsTransparentBatch | Flag::kMaterialFixedState | Flag::kMaterialBlend | kSceneColorPassFlags ),
                /**
                 * @brief 순서 무관 반투명(가중 혼합, McGuire · Bavoil 2013)의 누적입니다. 머티리얼에 `MATERIAL_ORDER_INDEPENDENT` 가 있는 반투명 배치만 정렬 없이 두 컬러 출력에 더한다:
                 *        첫째는 rgb 에 무게를 곱한 색의 합 · a 에 투과율의 곱, 둘째는 무게의 합이다. 깊이는 테스트만 한다.
                 * @details 두 출력의 블렌드가 같아(색은 더하고 알파는 곱한다) 타깃마다 다른 블렌드가 없는 GPU 에서도 돈다. 평균 색을 장면 색에 섞는 것은 뒤의 `Fullscreen` 패스(weighted_transparent_resolve.hlsl)다.
                 *        이 패스가 있는 파이프라인의 정렬 반투명 패스는 `_excludedMaterialDefine` 으로 같은 배치를 뺀다(로드 검증). 그런 배치가 없는 씬은 기록하지 않는다. 언리얼 Order Independent Transparency 와 같은 자리다.
                 */
                // 누적식이 곧 블렌드라 머티리얼이 블렌드 · 깊이 쓰기를 덮지 못한다(kMaterialFixedState · kMaterialBlend 없음). 정렬 반투명이 빼는 배치라 보기 모드를 받는다(값 보기에서도 이 패스가 그린다).
                // 무게의 거리 · 상한은 XML 퍼뮤테이션이 준다(kRequiresPassDesc — 이 패스가 없는 파이프라인은 PSO 도 쿠킹 요청도 없다).
                Row( "WeightedTransparent" )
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
                Row( "SSAO" )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderSSAO )
                    .contract( makeContract( { Role::SceneDepth }, { Role::GBufferNormal } ) )
                    .flags( Flag::kGenericFullscreen | Flag::kOmittedWhenOff ),
                /**
                 * @brief 접촉 그림자입니다(contact_shadow.hlsl). 장면 깊이에서 복원한 점마다 접촉 그림자를 켠 빛(`LightShadowSettings::_contactShadowLength`, 넷까지) 쪽으로 화면 공간에서 짧게 걸어
                 *        깊이 버퍼에 가리는 것이 있으면 그 빛의 채널을 0 으로 쓴다(언리얼 Contact Shadows · 유니티 HDRP Contact Shadows 와 같은 자리). 그림자 맵 텍셀보다 작은 가림(발치 · 틈)을 잡는다.
                 *        출력은 RGBA 첨부 하나(채널 = 빛, `FrameShadowData::populateContactShadows`)이고 조명(Lighting) · 포워드 불투명이 선택 입력(`ContactShadow` 역할)으로 읽는다.
                 *        켠 빛이 없거나 후처리를 끈 뷰는 패스를 기록하지 않고 출력이 없다(`kOmittedWhenOff` — 읽는 쪽은 1). 장면 깊이를 다 쓴 뒤(디퍼드 G버퍼 · 포워드 깊이 프리패스) 조명 앞에 둔다.
                 */
                Row( "ContactShadow" )
                    .scope( Scope::View )
                    .viewCondition( RenderPassViewCondition::ContactShadows )
                    .shader( &EngineDefaultAssets::_shaderContactShadow )
                    .contract( makeContract( { Role::SceneDepth }, {} ) )
                    .flags( Flag::kGenericFullscreen | Flag::kOmittedWhenOff ),
                // BloomBright(반해상도 밝은 부분)를 선언하면 그것을 업샘플해 더하고, 없으면 원본에서 밝은 부분을 직접 구한다.
                // 꺼지면 출력이 원본을 가리킨다(AO 적용도 함께 빠진다). 그때 BloomBright · AO 를 읽는 패스가 없으면 그 패스들도 돌지 않는다(applyViewPassSelection).
                Row( "Bloom" )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderPostBloom )
                    .contract( makeContract( { Role::SourceColor }, { Role::BloomBright } ) )
                    .flags( Flag::kGenericFullscreen | Flag::kBypassesToSource ),
                /**
                 * @brief 블룸 피라미드의 다운 단계입니다(post_bloom.hlsl 의 `SW_PASS_BLOOM_DOWNSAMPLE`). 첫 단계는 원본에서 밝은 부분(문턱 · 무릎 · 세기)을 `BloomBright` 에 구한다.
                 *        XML 퍼뮤테이션 `SW_BLOOM_PYRAMID_DOWN=1` 단계는 앞 단계를 13 탭 필터(Jimenez 2014)로 반씩 줄인다. 앞 단계는 원본 역할로 걸린다(둘째 단계의 `BloomBright` 는 `_listInputRole` 로).
                 */
                // 출력은 낮춘 해상도 첨부다(파이프라인이 `_resolutionDivisor` 로 정한다). 읽는 블룸이 꺼진 뷰에서는 읽는 패스가 없어 돌지 않는다(applyViewPassSelection).
                // 피라미드 단계마다 패스 하나라 여러 번 둔다(언리얼 · URP 블룸 체인도 단계가 패스다). PSO 와 실행은 패스 서술로 고른다(`getPassPSO` · 이름의 컴퓨트 PSO).
                Row( "BloomDownsample" )
                    .scope( Scope::RepeatableView )
                    .shader( &EngineDefaultAssets::_shaderPostBloom )
                    .passDefine( kPassBloomDownsampleDefine )
                    .contract( makeContract( { Role::SourceColor }, {} ) )
                    .execution( Execution::GraphicsOrCompute )
                    .flags( Flag::kGenericFullscreen ),
                /**
                 * @brief 블룸 피라미드의 업 단계입니다(post_bloom.hlsl 의 `SW_PASS_BLOOM_UPSAMPLE`). 아래 단계(원본 역할)를 9 탭 텐트로 키워 이 단계에 산란(`g_BloomParams.w`)만큼 섞는다.
                 * @details 섞기는 출력 블렌드(XML `_blendPreset="Premultiplied"`)가 한다. 셰이더가 (텐트 × 산란, 산란)을 내면 블렌드 결과가 lerp(이 단계, 텐트, 산란)이다(유니티 URP 블룸 Scatter 와 같은 식).
                 *        그래서 업 단계는 다운 단계가 쓴 첨부에 제자리로 쓰고 입력은 하나다. 마지막 업 단계가 `BloomBright` 에 쓰고 합성(Bloom · Present)이 그것을 읽는다.
                 */
                // 블렌드는 XML 의 `_blendPreset="Premultiplied"` 다(RenderGraphPassDesc.h BloomUpsample). 다운 단계처럼 읽는 합성이 없으면 돌지 않는다.
                Row( "BloomUpsample" )
                    .scope( Scope::RepeatableView )
                    .shader( &EngineDefaultAssets::_shaderPostBloom )
                    .passDefine( kPassBloomUpsampleDefine )
                    .contract( makeContract( { Role::SourceColor }, {} ) )
                    .flags( Flag::kGenericFullscreen ),
                // 꺼지면(후처리를 끈 뷰 · 품질) 출력이 원본을 가리킨다(kBypassesToSource) — 출력은 원본과 같은 HDR 형식이어야 한다(검증 3-6).
                Row( "Outline" )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderPostOutline )
                    .contract( makeContract( { Role::SourceColor, Role::SceneDepth }, {} ) )
                    .flags( Flag::kGenericFullscreen | Flag::kBypassesToSource ),
                // 기록은 화면 속도(물체 움직임 포함)로 지난 프레임 자리를 찾고 이번 원본의 이웃 범위로 자른다(taa.hlsl). 속도는 3x3 에서 가장 가까운 깊이의 것을 쓴다.
                // 하늘(깊이 1)은 속도 출력이 없어 깊이 · 지난 뷰-투영으로 카메라 재투영만 한다.
                // 후처리를 끈 뷰(CCTV)에서는 패스를 기록하지 않고 출력이 원본을 가리킨다(kBypassesToSource, 출력은 원본과 같은 형식 — 검증 3-6).
                // 일반 풀스크린 패스가 아니라 실행은 executeOverOutputPass 이고, 기록은 셋업이 출력 형식으로 만든다(FrameViewResources::updateOutputHistory).
                // 기록(지난 출력)을 거는 칸. 실행의 공통 단계가 건다(FrameRecorder::bindOutputHistory)
                Row( "TAA" )
                    .scope( Scope::View )
                    .executor( "FullscreenOverOutput" )
                    .viewCondition( RenderPassViewCondition::TemporalAntiAliasing )
                    .shader( &EngineDefaultAssets::_shaderTAA )
                    .contract( makeContract( { Role::SourceColor, Role::SceneDepth, Role::Velocity }, {} ) )
                    .historyRole( Role::GBufferAlbedo )
                    .flags(Flag::kDrawsDeclaredColor | Flag::kBypassesToSource ),
                Row( "Tonemap" )
                    .scope( Scope::View )
                    .executor( "Tonemap" )
                    .shader( &EngineDefaultAssets::_shaderTonemap )
                    // 가림 · 속도는 보기 모드의 화면 버퍼 보기만 읽는다(post_grade.hlsli CameraGrade::applyScreenBuffer). 걸리지 않으면 흰색 · 회색이다.
                    // 깊이 · BloomBright 는 이 자리를 후처리 체인(post_chain.hlsl — 포워드 계열의 블룸 · 외곽선 · 톤맵 한 패스)으로 둘 때 읽는다.
                    .contract( makeContract( { Role::SourceColor }, { Role::SceneDepth, Role::BloomBright, Role::AmbientOcclusion, Role::Velocity } ) )
                    .flags( Flag::kGenericFullscreen ),
                // 화면에 낼 색(SourceColor)은 필수 입력이다 — 옛 코드는 선언이 없으면 "가장 나중 컬러" 를 이름 후보로 짐작했다(resolvePresentSource).
                // 후처리 체인(post_chain.hlsl)을 겸하면 깊이를 읽는다. BloomBright(BloomDownsample 출력)를 선언하면 체인의 블룸이 그것을 업샘플한다(모바일 파이프라인의 1/4 블룸).
                Row( "Present" )
                    .scope( Scope::View )
                    .executor( "Present" )
                    .shader( &EngineDefaultAssets::_shaderFullscreenBlit )
                    .passDefine( kPassPresentDefine )
                    // 깊이 · BloomBright · 가림 · 속도는 톤맵을 겸한 체인(개발 파이프라인)만 읽는다(Tonemap 과 같은 계약).
                    .contract( makeContract( { Role::SourceColor }, { Role::SceneDepth, Role::BloomBright, Role::AmbientOcclusion, Role::Velocity } ) )
                    .flags( Flag::kOutputPass )
                    .engineResources( { RenderPassEngineResource::UpscaleIntermediate } ),
                /// @brief 인버티드 헐(inverted hull, 뒤집은 껍질) 외곽선입니다. 씬 메시 중 퍼뮤테이션에 `MATERIAL_OUTLINE` 이 있는 배치만 노멀 방향으로 부풀려 앞면을 컬링해 그립니다(toon.hlsl).
                // 깊이는 테스트 · 쓰기 모두 한다(뒤에 오는 반투명이 외곽선에 가려진다). 뷰 모드는 받지 않는다(와이어프레임에서는 패스가 빠진다).
                Row( "MeshOutline" )
                    .scope( Scope::View )
                    .executor( "MeshOutline" )
                    .shader( &EngineDefaultAssets::_shaderToon )
                    .passDefine( kPassMeshOutlineDefine )
                    .requiredMaterialDefine( kMaterialOutlineDefine )
                    .flags( Flag::kDepthTest | Flag::kDepthWrite | Flag::kDrawsSceneMeshes | Flag::kUsesMaterialShader | Flag::kCullFront | Flag::kDrawsDeclaredColor ),
                /**
                 * @brief 메시 외곽선 껍질의 깊이만 단일 샘플 장면 깊이에 씁니다. 외곽선을 멀티샘플에 그리는 파이프라인이 `MeshOutline` 뒤에 선언합니다.
                 * @details 멀티샘플 깊이는 셰이더가 읽지 못하고 푸는 길도 없다. 이 패스가 없으면 안개 · 피사계 심도 · 후처리 머티리얼 · 반투명이 외곽선 자리에서 배경의 깊이를 본다.
                 */
                // 외곽선을 멀티샘플에 그리는 파이프라인만 선언한다(kRequiresPassDesc — 나머지는 PSO 도 쿠킹 요청도 없다).
                Row( "MeshOutlineDepth" )
                    .scope( Scope::View )
                    .executor( "MeshOutlineDepth" )
                    .shader( &EngineDefaultAssets::_shaderToon )
                    .passDefine( kPassMeshOutlineDepthDefine )
                    .requiredMaterialDefine( kMaterialOutlineDefine )
                    .colorTargets( 0 )
                    .flags( Flag::kDepthTest | Flag::kDepthWrite | Flag::kDepthOnly | Flag::kDrawsSceneMeshes | Flag::kUsesMaterialShader | Flag::kCullFront | Flag::kRequiresPassDesc ),
                /**
                 * @brief 하늘(`SkyComponent`)입니다. 불투명 패스 뒤 · 반투명 앞에 풀스크린 삼각형을 깊이 1 에 그려, 아무것도 그리지 않은 곳(깊이 클리어 1)만 칠합니다(sky.hlsl).
                 *        깊이는 테스트만 하고(LessEqual) 쓰지 않으므로 `_depthAttachment` 가 있어야 합니다(검증). 씬에 하늘이 없으면 그리지 않습니다(배경은 클리어 색).
                 */
                // 하늘 값은 엔진 상수(g_Sky*)로 받는다. 입력은 그려 둔 장면 색 · 깊이 뒤에 서게 하는 순서 선언이라 둘 다 선택이다(셰이더는 읽지 않는다).
                // 볼륨 구름(VolumetricClouds 출력)과 대기 LUT 둘(하늘 보기 · 전달률)만 읽는다 — 그 패스가 돌지 않은 뷰는 걸지 않는다.
                Row( "Sky" )
                    .scope( Scope::View )
                    .executor( "Sky" )
                    .shader( &EngineDefaultAssets::_shaderSky )
                    .contract( makeContract( {}, { Role::SourceColor, Role::SceneDepth, Role::SkyClouds, Role::SkyTransmittance, Role::SkyView } ) )
                    .flags( Flag::kDepthTest | Flag::kDrawsDeclaredColor ),
                /**
                 * @brief 화면 2D(UI, 월드 글자)를 주 시점 출력(백버퍼, 게임 뷰 RT, 스크린샷 캡처)에 기존 내용을 유지한 채(Load) 그립니다. Present(톤맵) 뒤에 두고,
                 *        Swapchain 을 쓰는 마지막 패스여야 합니다(검증). 추가 뷰에서는 그리지 않습니다(UI 는 주 시점에만 있습니다).
                 */
                // 입력 계약은 비어 있다 — 첨부를 읽지 않으므로 선언한 입력은 검증 오류다.
                Row( "Canvas" )
                    .scope( Scope::View )
                    .executor( "Canvas" )
                    .shader( &EngineDefaultAssets::_shaderCanvas )
                    .contract( makeContract( {}, {} ) )
                    .blend( RenderPassBlend::Premultiplied )
                    .flags(Flag::kOutputPass ),
                /**
                 * @brief 디퍼드에서 G버퍼로 나타낼 수 없는 머티리얼(퍼뮤테이션에 `MATERIAL_FORWARD_ONLY` — 툰의 계단 · 림 · 맷캡)만 포워드 셰이딩으로 그리는 불투명 패스입니다.
                 *        G버퍼 패스는 그 배치를 빼므로 조명 패스 뒤에 두고 같은 장면 깊이를 테스트 · 쓰기 합니다(유니티 URP 디퍼드의 `UniversalForwardOnly` 패스와 같은 자리).
                 */
                Row( "ForwardOnlyOpaque" )
                    .scope( Scope::View )
                    .executor( "ForwardOpaque" )
                    .shader( &EngineDefaultAssets::_shaderForwardLit )
                    .requiredMaterialDefine( kMaterialForwardOnlyDefine )
                    .flags( Flag::kDepthTest | Flag::kDepthWrite | Flag::kMaterialFixedState | Flag::kMaterialBlend | Flag::kWritesVelocity | kSceneColorPassFlags ),
                /**
                 * @brief 피사계 심도입니다. HDR 색(`SourceColor`)과 장면 깊이(`SceneDepth`)를 읽어 초점면에서 먼 픽셀을 착란원 반지름만큼 흐린 같은 형식의 색을 냅니다(depth_of_field.hlsl).
                 *        렌즈 값은 뷰 카메라의 `DepthOfFieldSettings` 이고 엔진 상수 `g_CameraLens` 로 받습니다. 조리개 0 · 직교 · 후처리를 끈 뷰는 패스를 기록하지 않고
                 *        출력 이름이 원본을 가리킵니다(`RenderPassTraitFlag::kBypassesToSource` — 출력 타깃도 처음 켜질 때 만듭니다). 디퍼드는 TAA 와 Tonemap 사이, 포워드는 후처리 체인(Present) 앞에 둡니다.
                 */
                Row( "DepthOfField" )
                    .scope( Scope::View )
                    .viewCondition( RenderPassViewCondition::DepthOfField )
                    .shader( &EngineDefaultAssets::_shaderDepthOfField )
                    .contract( makeContract( { Role::SourceColor, Role::SceneDepth }, {} ) )
                    .execution( Execution::GraphicsOrCompute )
                    .flags( Flag::kGenericFullscreen | Flag::kBypassesToSource ),
                /**
                 * @brief 인스턴스 강조 외곽선입니다(highlight_outline.hlsl). 강조 방식이 Outline 인 인스턴스(`GPUInstance::_highlight`)만 뒤집은 껍질로 깊이 테스트해 그립니다.
                 *        상호작용 대상의 외곽선(언리얼 CustomDepth + 외곽선 후처리, 유니티 Render Objects 의 자리)이며 불투명 패스 뒤에 둡니다.
                 */
                // 강조 외곽선 — 머티리얼과 무관한 엔진 셰이더로 Outline 인스턴스가 있는 불투명 배치만 그리고(`highlightStyles`), 그 안에서도 Outline 인스턴스만 정점이 남는다.
                // 깊이는 테스트만 한다(쓰면 뒤의 반투명이 껍질에 가려진다). 앞면을 컬링한 껍질이라 몸 둘레만 보인다. 타깃은 선언한 컬러 출력이다.
                Row( "HighlightOutline" )
                    .scope( Scope::View )
                    .executor( "Highlight" )
                    .shader( &EngineDefaultAssets::_shaderHighlightOutline )
                    .highlightStyles( { InstanceHighlightStyle::Outline } )
                    .flags( Flag::kDepthTest | Flag::kDrawsSceneMeshes | Flag::kCullFront | Flag::kDrawsDeclaredColor | Flag::kRequiresPassDesc ),
                /** @brief 감각 모드 외곽선입니다. 강조 방식이 Sense 인 인스턴스만 깊이 테스트 없이 그려 벽 너머에서도 보입니다(반투명 뒤, 톤맵 앞에 둡니다). */
                Row( "HighlightSense" )
                    .scope( Scope::View )
                    .executor( "Highlight" )
                    .shader( &EngineDefaultAssets::_shaderHighlightOutline )
                    .passDefine( kPassHighlightSenseDefine )
                    .highlightStyles( { InstanceHighlightStyle::Sense } )
                    .flags( Flag::kDrawsSceneMeshes | Flag::kCullFront | Flag::kDrawsDeclaredColor | Flag::kRequiresPassDesc ),
                /**
                 * @brief 가려진 실루엣의 마스크입니다. 실루엣(OccludedFill · OccludedOutline) 인스턴스가 보이는 픽셀에 장면 깊이의 스텐실 비트를 세운다(색은 쓰지 않는다).
                 *        언리얼 CustomDepth 의 자기 가림 판정 자리이고 `HighlightOccluded` 바로 앞에 둔다.
                 */
                // 실루엣 두 패스 — 같은 셰이더의 퍼뮤테이션이다. 깊이 비교 · 스텐실 · 블렌드는 패스 서술(XML)이 정한다. 스텐실을 쓰므로 깊이 첨부가 있어야 한다.
                Row( "HighlightOccludedMask" )
                    .scope( Scope::View )
                    .executor( "Highlight" )
                    .shader( &EngineDefaultAssets::_shaderHighlightOutline )
                    .passDefine( kPassHighlightOccludedMaskDefine )
                    .highlightStyles( { InstanceHighlightStyle::OccludedFill, InstanceHighlightStyle::OccludedOutline } )
                    .flags( Flag::kDepthTest | Flag::kDrawsSceneMeshes | Flag::kDrawsDeclaredColor | Flag::kRequiresPassDesc ),
                /** @brief 가려진 실루엣입니다. 장면 깊이보다 뒤(깊이 비교 Greater)이면서 마스크 비트가 없는 픽셀만 단색 · 외곽선으로 칠한다(유니티 URP Render Objects 의 ZTest Greater 자리). */
                Row( "HighlightOccluded" )
                    .scope( Scope::View )
                    .executor( "Highlight" )
                    .shader( &EngineDefaultAssets::_shaderHighlightOutline )
                    .passDefine( kPassHighlightOccludedDefine )
                    .highlightStyles( { InstanceHighlightStyle::OccludedFill, InstanceHighlightStyle::OccludedOutline } )
                    .flags( Flag::kDepthTest | Flag::kDrawsSceneMeshes | Flag::kDrawsDeclaredColor | Flag::kRequiresPassDesc ),
                /**
                 * @brief 높이 · 거리 지수 안개입니다(fog.hlsl). 장면 깊이로 시선 위 광학 두께를 구해 선언한 컬러 출력 위에 블렌드(프리멀티플라이: 안개색 × 불투명도 + 장면 × (1 - 불투명도))합니다 —
                 *        그래서 입력은 장면 깊이뿐이고 출력은 앞 패스가 칠한 색 첨부입니다(복사 첨부를 따로 두지 않는다). 불투명 · 하늘 · 반투명 뒤, 후처리 앞에 둡니다.
                 *        씬에 안개(`FogComponent` · 물속)가 없거나 후처리를 끈 뷰 · 표면 값 보기에서는 그리지 않습니다(전용 실행: `FrameRecorder::executeFogPass`).
                 *        볼륨 안개를 켠 씬은 볼륨(froxel 누적, `VolumetricFogIntegrate` 출력)의 산란과 투과율을 같은 블렌드로 더합니다.
                 */
                // 색 첨부를 읽지 않으므로 입력은 장면 깊이와 공중 원근 LUT 다 — 읽으면서 쓰는 첨부가 없다.
                // 볼륨 안개(VolumetricFogIntegrate 출력)는 선택이다. 그 패스가 돌지 않은 뷰는 걸지 않아 평범한 안개다.
                Row( "Fog" )
                    .scope( Scope::View )
                    .executor( "Fog" )
                    .shader( &EngineDefaultAssets::_shaderFog )
                    .contract( makeContract( { Role::SceneDepth }, { Role::SkyAerialPerspective, Role::FogVolume } ) )
                    .blend( RenderPassBlend::Premultiplied )
                    .flags(Flag::kDrawsDeclaredColor ),
                /**
                 * @brief 장면 색 사본입니다. 원본 색(`SourceColor`)을 선언한 컬러 출력(`SceneColorCopy` 역할)으로 그대로 복사합니다 — 셰이더 · PSO 가 없습니다(`FrameRecorder::executeSceneColorCopyPass`).
                 *        반투명 패스는 장면 색에 섞으며 쓰므로 그 색을 읽을 수 없다. 반투명 패스가 이 출력을 같은 역할의 입력으로 선언하면 물의 굴절이 읽습니다(`g_SceneColorCopyIndex`).
                 *        하늘 뒤 · 반투명 앞에 둡니다(언리얼의 Scene Color 사본 · 유니티 URP 의 Opaque Texture 와 같은 자리).
                 *        원본이 멀티샘플 첨부(`RenderPassAttachment::_sampleCount`)면 같은 복사가 샘플을 평균 내 단일 샘플 출력에 풉니다(리졸브). 멀티샘플을 읽는 길은 이 패스뿐이라 한 파이프라인에 여럿 둘 수 있습니다.
                 */
                // 멀티샘플을 푸는 패스와 굴절이 읽을 사본을 뜨는 패스가 한 파이프라인에 함께 있을 수 있다. PSO · 종류 상태가 없어 서술만으로 돈다.
                Row( "SceneColorCopy" )
                    .scope( Scope::RepeatableView )
                    .executor( "Copy" )
                    .contract( makeContract( { Role::SourceColor }, {} ) )
                    .flags(Flag::kDrawsDeclaredColor | Flag::kCullWhenUnconsumed ),
                /**
                 * @brief 장면 깊이 사본입니다. 장면 깊이(`SceneDepth`)를 선언한 R32 실수 컬러 출력(`SceneDepthCopy` 역할)으로 풀스크린 셰이더(scene_depth_copy.hlsl)가 텍셀 그대로 옮깁니다.
                 *        반투명 패스는 장면 깊이를 깊이 붙임으로 쥐고 있어 읽을 수 없다(백엔드마다 읽기 전용 깊이 + SRV 상태를 보장하지 못한다). 반투명 패스가 이 출력을 같은 역할의 입력으로 선언하면
                 *        물의 화면 공간 두께(`g_SceneDepthCopyIndex`)가 읽습니다. 반투명 앞에 둡니다(언리얼의 Scene Depth 사본 · 유니티 URP 의 Depth Texture 와 같은 자리).
                 */
                // 꺼지는 조건이 없다 — 반투명이 읽는 입력이라 늘 돈다.
                Row( "SceneDepthCopy" )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderSceneDepthCopy )
                    .contract( makeContract( { Role::SceneDepth }, {} ) )
                    .flags( Flag::kGenericFullscreen ),
                /**
                 * @brief 화면 왜곡 누적입니다. 반투명 배치 중 머티리얼에 `MATERIAL_DISTORTION` 이 있는 것만 머티리얼 셰이더의 왜곡 훅(`computeMaterialDistortion`)으로 그려
                 *        화면 UV 오프셋을 선언한 R16G16 실수 출력(`Distortion` 역할, 클리어 0)에 더한다(가산 블렌드 — 겹친 왜곡이 합쳐진다). 장면 깊이로 테스트만 한다(가려진 왜곡은 없다).
                 *        씬에 왜곡 배치가 없으면 기록하지 않는다(`GPUScene::hasDistortionBatches` — 쓰지 않을 때 비용이 없다). 언리얼 Distortion 패스 · 유니티 왜곡과 같은 자리다.
                 */
                // 가산 블렌드는 파이프라인 XML 이 적는다. 뷰 모드는 받지 않는다(값 보기에서는 왜곡이 없다).
                Row( "Distortion" )
                    .scope( Scope::View )
                    .executor( "Distortion" )
                    .viewCondition( RenderPassViewCondition::DistortionBatches )
                    .shader( &EngineDefaultAssets::_shaderDistortion )
                    .passDefine( kPassDistortionDefine )
                    .requiredMaterialDefine( kMaterialDistortionDefine )
                    .blend( RenderPassBlend::Straight )
                    .requiredVisibleBatches( RenderPassVisibility::Distortion ) // 왜곡 배치가 주 시점에 보이지 않으면 빠진다(뒤의 적용 패스도)
                    .flags( Flag::kDepthTest | Flag::kDrawsSceneMeshes | Flag::kUsesMaterialShader | Flag::kDrawsTransparentBatch | Flag::kDrawsDeclaredColor ),
                /**
                 * @brief 화면 왜곡 적용입니다. 장면 색 사본(`SceneColorCopy` 역할)을 왜곡 오프셋(`Distortion` 역할)만큼 비껴 읽어 선언한 컬러 출력(장면 색)에 쓴다(distortion_apply.hlsl).
                 *        비껴 읽은 자리의 깊이가 이 픽셀보다 가까우면(앞의 물체) 끌어오지 않는다. 왜곡 누적과 같은 조건으로 돌지 않는다 — 출력이 곧 왜곡 없는 장면 색이라 그대로 둔다(안개와 같은 전용 실행).
                 */
                Row( "DistortionApply" )
                    .scope( Scope::View )
                    .executor( "FullscreenOverOutput" )
                    .viewCondition( RenderPassViewCondition::DistortionBatches )
                    .shader( &EngineDefaultAssets::_shaderDistortionApply )
                    .contract( makeContract( { Role::SceneColorCopy, Role::Distortion, Role::SceneDepth }, {} ) )
                    .requiredVisibleBatches( RenderPassVisibility::Distortion )
                    .flags(Flag::kDrawsDeclaredColor ),
                /**
                 * @brief 화면 공간 반사입니다(screen_space_reflection.hlsl). G버퍼 노멀로 반사한 광선을 장면 깊이에 대고 나아가 맞은 자리의 장면 색 사본(`SceneColorCopy`)을 읽어
                 *        선언한 컬러 출력(장면 색) 위에 프리멀티플라이 블렌드합니다 — 안개와 같은 모양이라 출력이 장면 색 그대로이고 반투명이 그 위에 그린다. 디퍼드에서 하늘 · 사본 뒤, 반투명 앞에 둡니다.
                 *        뷰의 후처리 값 `_screenSpaceReflectionIntensity` 가 0 이거나 후처리를 끈 뷰 · 표면 값 보기에서는 그리지 않습니다(전용 실행: `FrameRecorder::executeScreenSpaceReflectionPass`).
                 *        끄는 길이 "원본을 가리킴"(`kBypassesToSource`)이 아닌 까닭: 그 길은 출력을 그 패스만 써야 하는데(로드 검증 3-6), 반투명이 같은 장면 색에 그려야 한다.
                 */
                // 알베도 알파 = 셰이딩 모델(그려짐 판정)
                Row( "ScreenSpaceReflection" )
                    .scope( Scope::View )
                    .executor( "ScreenSpaceReflection" )
                    .viewCondition( RenderPassViewCondition::ScreenSpaceReflection )
                    .shader( &EngineDefaultAssets::_shaderScreenSpaceReflection )
                    .contract( makeContract( { Role::SceneColorCopy, Role::SceneDepth, Role::GBufferNormal, Role::GBufferAlbedo }, { Role::GBufferMaterial } ) )
                    .blend( RenderPassBlend::Premultiplied )
                    .flags(Flag::kDrawsDeclaredColor )
                    .engineResources( { RenderPassEngineResource::DepthHistory, RenderPassEngineResource::HZB, RenderPassEngineResource::HZBTiles } ),
                /**
                 * @brief 모션 블러입니다. 불투명 지오메트리 패스가 쓴 화면 속도(Velocity 역할 입력 — 물체마다 지난 월드 행렬 · 스킨 위치)를 따라 원본을 섞습니다(motion_blur.hlsl).
                 *        그리지 않은 픽셀(하늘)은 깊이로 복원한 월드 위치를 지난 프레임 뷰-투영(`g_PreviousViewProj`)으로 다시 투영한 카메라 속도다.
                 *        사용자 설정 `graphics.motionBlur`(`gv_motionBlur`)를 끄거나 후처리를 끈 뷰, 컷, 카메라와 물체가 모두 서 있는 프레임(속도가 모두 0)은
                 *        피사계 심도와 같이 패스를 기록하지 않고 출력 이름이 원본을 가리킵니다(`kBypassesToSource`).
                 *        디퍼드는 피사계 심도와 Tonemap 사이에, 포워드는 피사계 심도와 후처리 체인(Present) 사이에 둡니다.
                 */
                Row( "MotionBlur" )
                    .scope( Scope::View )
                    .viewCondition( RenderPassViewCondition::MotionBlur )
                    .shader( &EngineDefaultAssets::_shaderMotionBlur )
                    .contract( makeContract( { Role::SourceColor, Role::SceneDepth, Role::Velocity, Role::VelocityNeighborMax }, {} ) )
                    .flags( Flag::kGenericFullscreen | Flag::kBypassesToSource ),
                /**
                 * @brief 모션 블러 타일 최대 속도입니다(motion_blur_tile_max.hlsl — McGuire 2012 TileMax, 언리얼 VelocityFlatten 자리). 화면 속도 · 장면 깊이(하늘의 카메라 재투영)를 읽어
                 *        16² 픽셀 타일마다 가장 긴 속도를 1/16 첨부(VelocityTileMax)에 쓴다. 읽는 패스(NeighborMax → MotionBlur)가 꺼진 뷰에서는 돌지 않는다.
                 */
                // 화면 속도 · 장면 깊이를 읽어 1/16 첨부에 타일 최대 속도를 쓴다. 출력 형식이 원본과 달라 원본을 가리키는 끄기(kBypassesToSource)는 없다 —
                // 모션 블러가 꺼진 뷰에서는 읽는 패스(모션 블러 · NeighborMax)가 원본을 가리켜 빠지므로 읽는 쪽이 없는 이 패스도 기록하지 않는다(kCullWhenUnconsumed — 데칼과 같다).
                Row( "MotionBlurTileMax" )
                    .scope( Scope::View )
                    .viewCondition( RenderPassViewCondition::MotionBlur )
                    .shader( &EngineDefaultAssets::_shaderMotionBlurTileMax )
                    .contract( makeContract( { Role::SceneDepth, Role::Velocity }, {} ) )
                    .flags( Flag::kGenericFullscreen | Flag::kCullWhenUnconsumed ),
                /**
                 * @brief 모션 블러 이웃 최대 속도입니다(motion_blur_neighbor_max.hlsl — McGuire 2012 NeighborMax). 타일 최대 속도(원본 역할)의 3x3 이웃 중 가장 긴 것을 같은 크기 첨부
                 *        (VelocityNeighborMax — 역할 VelocityNeighborMax)에 쓴다. 모션 블러가 그 방향으로 흐려 빠른 물체의 흐림이 윤곽 밖으로 번진다.
                 */
                // 타일 최대 속도(원본 역할)를 읽어 같은 크기 첨부에 3x3 이웃 최대를 쓴다. 끄기는 TileMax 와 같다.
                Row( "MotionBlurNeighborMax" )
                    .scope( Scope::View )
                    .viewCondition( RenderPassViewCondition::MotionBlur )
                    .shader( &EngineDefaultAssets::_shaderMotionBlurNeighborMax )
                    .contract( makeContract( { Role::SourceColor }, {} ) )
                    .flags( Flag::kGenericFullscreen | Flag::kCullWhenUnconsumed ),
                /**
                 * @brief 화면 공간 간접 확산광(SSGI)입니다(ssgi.hlsl). 반투명 앞에 떠 둔 장면 색(`SceneColorCopy`)을 깊이 · G버퍼 노멀로 반구에서 걸어 가까운 면이 튕긴 빛을 모으고,
                 *        G버퍼 알베도를 곱해 선언한 컬러 출력(조명 첨부)에 더한다(XML `_blendPreset="Additive"`). 프로브 GI(먼 빛)는 조명 패스가 이미 그렸고 이 패스는 가까운 튐만 더한다
                 *        (언리얼 UE4 의 화면 공간 GI 가 라이트맵 · 스카이 위에 더하는 것과 같은 자리). 세기 · 반경 · 걸음 수는 XML 퍼뮤테이션 값이다(셰이더에 기본값이 없다 — `kRequiresPassDesc`).
                 *        출력(조명 첨부)을 여러 패스가 쓰므로 뷰마다 건너뛰는 효과가 아니다 — 켜고 끄는 것은 파이프라인 XML 이다(engine/pipelines/deferred/deferred_pipeline_gi.xml). SceneColorCopy 뒤 · 반투명 앞에 둔다.
                 */
                // 조명 첨부에 더하는 효과다 — 그 첨부를 읽을 수 없어 장면 색 사본을 읽는다. 알베도는 계약상 필수다(튄 빛을 받는 면의 색).
                Row( "ScreenSpaceGI" )
                    .scope( Scope::View )
                    .shader( &EngineDefaultAssets::_shaderScreenSpaceGI )
                    .contract( makeContract( { Role::SceneColorCopy, Role::SceneDepth, Role::GBufferNormal, Role::GBufferAlbedo }, {} ) )
                    .flags( Flag::kGenericFullscreen | Flag::kRequiresPassDesc ),
                /**
                 * @brief 빛마다의 렌즈 플레어 스프라이트입니다(lens_flare.hlsl). 플레어를 단 빛(`LightComponent::_lensFlarePath`)을 주 시점에 투영해 데이터(`LensFlareAsset`)의 원소를
                 *        빛 → 화면 가운데 축 위에 그리고, 빛 자리 둘레의 장면 깊이로 가림을, 화면 가장자리로 감쇠를 곱한다(`LensFlareSpriteBuffer`). 선언한 HDR 컬러 출력에 가산 블렌드로 더한다
                 *        (XML `_blendPreset="Additive"`) — 톤맵 · 블룸 앞에 둔다. 블룸에서 고스트를 뽑는 화면 효과와 별개다. 플레어를 단 빛이 없으면 그리지 않는다(출력 그대로). 주 시점만 그린다.
                 */
                // 가림은 장면 깊이를 읽는다.
                Row( "LensFlare" )
                    .scope( Scope::View )
                    .executor( "LensFlare" )
                    .shader( &EngineDefaultAssets::_shaderLensFlare )
                    .contract( makeContract( { Role::SceneDepth }, {} ) )
                    .blend( RenderPassBlend::Straight )
                    .flags(Flag::kDrawsDeclaredColor | Flag::kRequiresPassDesc ),
                /**
                 * @brief DBuffer 데칼입니다(decal.hlsl — 언리얼 DBuffer Decal · 유니티 HDRP DBuffer). 씬의 데칼(`DecalComponent`)마다 상자 볼륨(뒷면 삼각형, `kDrawsBoxVolume`)을 그려
                 *        깊이 프리패스가 쓴 장면 깊이에서 위치를 복원하고, 상자 안의 픽셀만 DBufferA · B · C(색 · 노멀 · 거칠기 금속도 — 선언한 컬러 출력 셋, 이 차례)에 프리멀티플라이로 쌓는다.
                 *        베이스 패스(G버퍼 · 포워드 불투명)가 그 셋을 읽어 표면을 셰이딩 전에 바꾼다 — 그래서 디퍼드 · 포워드가 같은 데칼을 받는다. 깊이 프리패스 뒤 · 베이스 패스 앞에 둔다.
                 *        이번 뷰에 데칼이 없거나 표면 값 보기면 기록하지 않고 출력이 없다(`kCullWhenUnconsumed` 고르기 — 베이스 패스는 걸지 않아 "덮지 않음"). 전용 실행 `executeDecalPass`.
                 */
                // 깊이 붙임 없이 장면 깊이를 입력으로 읽는다(깊이 프리패스가 쓴 깊이). 블렌드는 XML 이 적는다(프리멀티플라이).
                Row( "Decal" )
                    .scope( Scope::View )
                    .executor( "Decal" )
                    .viewCondition( RenderPassViewCondition::Decals )
                    .shader( &EngineDefaultAssets::_shaderDecal )
                    .contract( makeContract( { Role::SceneDepth }, {} ) )
                    .blend( RenderPassBlend::Straight )
                    .flags(Flag::kDrawsDeclaredColor | Flag::kCullWhenUnconsumed | Flag::kDrawsBoxVolume ),
                /**
                 * @brief 후처리 머티리얼입니다(언리얼 Post Process Material · 유니티 Full Screen Pass). 뷰의 블렌더블(`PostProcessSettings::_listBlendable`) 가운데 이 패스의 자리(`_blendableLocation`)의 것을
                 *        목록 차례로 원본 위에 그린다. 머티리얼마다 풀스크린 삼각형 하나, 머티리얼 셰이더(PostProcess 영역, post_process_material.hlsli)와 원소 버퍼 하나(`FramePostProcessMaterials`).
                 *        톤맵 앞 · 뒤 자리는 원본(SourceColor)을 출력에 복사한 뒤 무게만큼 프리멀티플라이 블렌드하고, 그릴 머티리얼이 없는 뷰는 출력이 원본을 가리킨다(`kBypassesToSource`).
                 *        톤맵 대신 자리는 HDR 원본을 읽어 톤맵 출력(다른 패스와 함께 쓰는 출력) 위에 무게만큼 덮는다 — 복사도 고르기도 없다(전용 실행 `FrameRecorder::executePostProcessMaterialPass`).
                 */
                // 셰이더는 블렌더블의 머티리얼 것이라 표의 기본값이 없다 — 전용 실행(`executePostProcessMaterialPass`)이 머티리얼마다 확장 프로그램 PSO 로 그린다.
                // 입력은 원본 말고 모두 선택이다(머티리얼 그래프 "Post Process" 노드가 읽는 것).
                // 블렌더블 자리마다 패스 하나다(자리는 패스 서술의 `_blendableLocation` — 검증이 자리 하나에 패스 하나를 본다).
                Row( "PostProcessMaterial" )
                    .scope( Scope::RepeatableView )
                    .executor( "PostProcessMaterial" )
                    .viewCondition( RenderPassViewCondition::PostProcessMaterials )
                    .contract( makeContract( { Role::SourceColor }, { Role::SceneDepth, Role::GBufferAlbedo, Role::GBufferNormal, Role::GBufferMaterial, Role::GBufferCustomData } ) )
                    .flags( Flag::kDrawsDeclaredColor | Flag::kBypassesToSource )
                    .engineResources( { RenderPassEngineResource::PostProcessChainBeforeTonemap, RenderPassEngineResource::PostProcessChainAfterTonemap } ),
                /**
                 * @brief 볼륨 구름입니다(volumetric_clouds.hlsl — 언리얼 Volumetric Cloud · 유니티 HDRP Volumetric Clouds 자리). 씬의 하늘이 볼륨 구름(`SkyCloudMode::Volumetric`)이면 저해상도 첨부(SkyCloudColor)에
                 *        층을 걷고 뷰의 구름 기록과 섞는다. 스카이 패스(`Sky`)가 그 출력을 하늘 위에 얹으므로 장면 깊이를 쓴 뒤 · 하늘 앞에 둔다.
                 *        구름이 없거나 품질이 껐거나(`SkyCloudSettings::_bVolumetric`) 표면 값 보기면 기록하지 않고 출력도 기록 텍스처도 없다(`kCullWhenUnconsumed` 고르기 — 스카이 패스는 걸지 않는다).
                 */
                // 저해상도 레이마치 + 시간 누적. 기록은 실행의 공통 단계가 걸고(`FrameRecorder::bindOutputHistory`) 패스 끝에 출력을 기록에 복사한다.
                // TAA 와 같은 기록 칸
                Row( "VolumetricClouds" )
                    .scope( Scope::View )
                    .executor( "VolumetricClouds" )
                    .viewCondition( RenderPassViewCondition::VolumetricClouds )
                    .shader( &EngineDefaultAssets::_shaderVolumetricClouds )
                    // 먼 구름 맵(CloudFarBake 출력)은 원본 역할로 읽는다. 구름 패스 둘만 읽어 엔진 칸을 따로 두지 않는다.
                    .contract( makeContract( { Role::SceneDepth }, { Role::SourceColor } ) )
                    .historyRole( Role::GBufferAlbedo )
                    .flags( Flag::kGenericFullscreen | Flag::kCullWhenUnconsumed ),
                /**
                 * @brief 먼 구름 맵입니다(volumetric_clouds.hlsl 의 `SW_PASS_CLOUD_FAR_BAKE`). 층까지의 거리가 `SW_CLOUD_FAR_START_KM` 보다 먼 낮은 시선의 구름을 방위 × 높이 맵(CloudFarMap)에 굽는다.
                 *        볼륨 구름 패스가 선택 입력으로 읽어 그 시선을 걷지 않는다. 구름 · 빛 값과 바람이 흘린 칸이 그대로면 남은 맵을 다시 읽는다(`CloudFarInputs`). `gv_cloudFarBake` 가 끄면(기본) 돌지 않는다.
                 */
                // 입력 없이 구름 상수로 굽는다. 값(`CloudFarInputs`)이 그대로면 남은 맵을 읽힌다.
                Row( "CloudFarBake" )
                    .scope( Scope::View )
                    .executor( "CloudFarBake" )
                    .viewCondition( RenderPassViewCondition::CloudFarBake )
                    .shader( &EngineDefaultAssets::_shaderVolumetricClouds )
                    .passDefine( kPassCloudFarBakeDefine )
                    .contract( makeContract( {}, {} ) )
                    .cacheInputs( RenderPassCacheInputs::CloudLayer )
                    .flags( Flag::kGenericFullscreen | Flag::kCullWhenUnconsumed ),
                /**
                 * @brief 대기 전달률 LUT 입니다(sky.hlsl 의 `SW_PASS_SKY_TRANSMITTANCE_LUT` — Hillaire 2020, 언리얼 SkyAtmosphere 의 TransmittanceLUT 자리). 고정 크기 첨부(SkyTransmittanceLUT, 256x64)에
                 *        텍셀마다 (반지름, 천정 코사인)에서 대기 끝까지의 전달률을 쓴다. 대기 모드가 아닌 뷰 · 표면 값 보기는 기록하지 않고 출력이 없다(`kCullWhenUnconsumed` 고르기). C++ 거울은 `SkyAtmosphere::createTables`.
                 */
                // 대기 LUT 넷은 하늘 셰이더의 퍼뮤테이션이고 고정 크기 첨부에 쓰는 일반 풀스크린 패스다. 컴퓨트가 아닌 까닭: 텍셀마다 따로 적분해 그룹 공유가 얻을 것이 없고,
                // 에뮬 백엔드(DX11 · GL)의 컴퓨트는 샘플 텍스처를 읽지 못해 앞 LUT 를 읽는 셋이 돌 수 없다. 픽셀 패스는 다섯 백엔드 · 웹에서 같은 길이다.
                // 읽는 값(`cacheInputs`)이 지난번과 같은 프레임은 굽지 않고 남은 출력을 읽힌다. 셰이더가 읽는 값이 종류마다 정해져 있어 XML 이 아니라 이 표에 둔다.
                Row( "SkyTransmittanceLUT" )
                    .scope( Scope::View )
                    .viewCondition( RenderPassViewCondition::SkyAtmosphere )
                    .shader( &EngineDefaultAssets::_shaderSky )
                    .passDefine( kPassSkyTransmittanceLUTDefine )
                    .contract( makeContract( {}, {} ) )
                    .cacheInputs( RenderPassCacheInputs::Atmosphere )
                    .flags( Flag::kGenericFullscreen | Flag::kCullWhenUnconsumed | Flag::kOverlapsAsyncCompute ),
                /** @brief 대기 다중 산란 LUT 입니다(`SW_PASS_SKY_MULTI_SCATTERING_LUT`, 32x32 — 구 64 방향의 2 차 산란 ÷ (1 − f_ms)). 전달률 LUT 를 읽는다. 켜지는 조건은 전달률 LUT 와 같다. */
                Row( "SkyMultiScatteringLUT" )
                    .scope( Scope::View )
                    .viewCondition( RenderPassViewCondition::SkyAtmosphere )
                    .shader( &EngineDefaultAssets::_shaderSky )
                    .passDefine( kPassSkyMultiScatteringLUTDefine )
                    .contract( makeContract( { Role::SkyTransmittance }, {} ) )
                    .cacheInputs( RenderPassCacheInputs::Atmosphere )
                    .flags( Flag::kGenericFullscreen | Flag::kCullWhenUnconsumed | Flag::kOverlapsAsyncCompute ),
                /** @brief 하늘 보기 LUT 입니다(`SW_PASS_SKY_VIEW_LUT`, 192x108 — 해 방위 기준 경도 · 지평선에 몰린 위도). 전달률 · 다중 산란을 읽고 스카이 패스가 하늘빛으로 읽는다. 켜지는 조건은 전달률 LUT 와 같다. */
                // 다중 산란 LUT 는 원본(SourceColor) 역할로 읽는다. LUT 패스끼리만 읽어 엔진 칸을 따로 두지 않는다.
                Row( "SkyViewLUT" )
                    .scope( Scope::View )
                    .viewCondition( RenderPassViewCondition::SkyAtmosphere )
                    .shader( &EngineDefaultAssets::_shaderSky )
                    .passDefine( kPassSkyViewLUTDefine )
                    .contract( makeContract( { Role::SkyTransmittance, Role::SourceColor }, {} ) )
                    .cacheInputs( RenderPassCacheInputs::AtmosphereLight )
                    .flags( Flag::kGenericFullscreen | Flag::kCullWhenUnconsumed | Flag::kOverlapsAsyncCompute ),
                /**
                 * @brief 공중 원근 LUT 입니다(`SW_PASS_SKY_AERIAL_PERSPECTIVE` — 언리얼 CameraAerialPerspectiveVolume 자리). 화면 32x32 칸 × 깊이 조각 32 개(1 km 씩)의 (산란 rgb, 평균 전달률)을
                 *        조각을 가로로 이은 2D 첨부(SkyAerialPerspectiveLUT, 1024x32)에 쓴다. 안개 패스가 장면 위에 덮는다. 켜지는 조건은 전달률 LUT 와 같다.
                 */
                Row( "SkyAerialPerspective" )
                    .scope( Scope::View )
                    .viewCondition( RenderPassViewCondition::SkyAtmosphere )
                    .shader( &EngineDefaultAssets::_shaderSky )
                    .passDefine( kPassSkyAerialPerspectiveDefine )
                    .contract( makeContract( { Role::SkyTransmittance, Role::SourceColor }, {} ) )
                    .cacheInputs( RenderPassCacheInputs::AtmosphereLightView )
                    .flags( Flag::kGenericFullscreen | Flag::kCullWhenUnconsumed | Flag::kOverlapsAsyncCompute ),
                /**
                 * @brief 구름 그림자 맵입니다(volumetric_clouds.hlsl 의 `SW_PASS_CLOUD_SHADOW` — 언리얼 Volumetric Cloud 의 Cloud Shadow 자리). 눈을 가운데 둔 구름 층 가운데 평면의 자리마다
                 *        해 쪽으로 층을 지나는 전달률을 고정 크기 첨부(CloudShadowMap)에 굽는다. 조명 · 포워드 불투명이 방향광에 곱한다. 볼륨 구름이 없거나 `gv_cloudShadows` 가 끄면 출력이 없다.
                 */
                // 입력 없이 구름 상수(g_SkyCloud*)로 굽는다.
                Row( "CloudShadow" )
                    .scope( Scope::View )
                    .viewCondition( RenderPassViewCondition::CloudShadows )
                    .shader( &EngineDefaultAssets::_shaderVolumetricClouds )
                    .passDefine( kPassCloudShadowDefine )
                    .contract( makeContract( {}, {} ) )
                    .flags( Flag::kGenericFullscreen | Flag::kCullWhenUnconsumed | Flag::kOverlapsAsyncCompute ),
                /**
                 * @brief 그림자 모멘트입니다(shadow_moment.hlsl — 지수 · 분산 그림자). 방향광 그림자 맵을 흐릴 수 있는 값으로 바꾸고 한 방향으로 흐려 같은 크기 첨부(ShadowMoment 역할, R32G32_FLOAT)에 쓴다.
                 *        두 번 둔다. 첫 패스는 깊이를 읽어 가로로, 둘째는 그 출력을 세로로 흐린다. 조명 · 포워드 불투명은 `ShadowMap` 과 둘째의 출력을 함께 적는다. 도는 뷰에서는 셰이더가
                 *        모멘트를 읽고, `gv_shadowFilter` 가 2 · 3 이 아니면 돌지 않아(`kCullWhenUnconsumed` 고르기) 칸이 비어 깊이를 읽는다.
                 */
                // 가로 · 세로 두 번 둔다. 첫 패스는 깊이, 둘째는 첫 패스의 출력을 읽는다 — 어느 단계인지는 ShadowMoment 칸이 걸렸는지로 셰이더가 안다.
                Row( "ShadowMoment" )
                    .scope( Scope::RepeatableView )
                    .viewCondition( RenderPassViewCondition::ShadowMomentFilter )
                    .shader( &EngineDefaultAssets::_shaderShadowMoment )
                    .contract( makeContract( {}, { Role::ShadowMap, Role::ShadowMoment } ) )
                    .flags( Flag::kGenericFullscreen | Flag::kCullWhenUnconsumed ),
                /**
                 * @brief 볼륨 안개의 froxel 주입입니다(volumetric_fog.hlsl — 언리얼 Volumetric Fog 의 Light Scattering 단계와 같은 자리). 고정 크기 첨부(froxel 아틀라스: 화면 칸 X × (Y × 깊이 조각))의
                 *        텍셀마다 지터한 자리의 안개 소멸 계수와 빛(앰비언트 + 해 × 그림자 맵 + 라이트 그리드의 점광 · 스폿)을 구해, 지난 froxel 을 재투영한 기록과 섞는다.
                 *        그림자 맵(`ShadowMap`)을 선택 입력으로 읽으므로 그림자 패스 뒤에 둔다. 주 시점이고 볼륨 안개를 켠 씬만 돈다(`kCullWhenUnconsumed` 고르기 — 출력 · 기록이 없다).
                 */
                // froxel 주입 + 시간 누적. 컴퓨트가 아니라 픽셀 패스인 까닭: 에뮬 백엔드(DX11 · GL · WebGPU)의 컴퓨트는 그림자 아틀라스(깊이 텍스처)를 읽지 못한다.
                // 기록 칸 · 표본은 공통 단계가 건다(`FrameRecorder::bindOutputHistory`).
                // TAA · 볼륨 구름과 같은 기록 칸
                Row( "VolumetricFog" )
                    .scope( Scope::View )
                    .executor( "VolumetricFog" )
                    .viewCondition( RenderPassViewCondition::VolumetricFog )
                    .shader( &EngineDefaultAssets::_shaderVolumetricFog )
                    .contract( makeContract( {}, { Role::ShadowMap, Role::ShadowMoment } ) )
                    .historyRole( Role::GBufferAlbedo )
                    .flags( Flag::kGenericFullscreen | Flag::kCullWhenUnconsumed ),
                /**
                 * @brief 볼륨 안개의 누적입니다(volumetric_fog.hlsl 의 `SW_PASS_VOLUMETRIC_FOG_INTEGRATE`). froxel 주입 결과(원본)를 칸마다 앞에서 뒤로 더해 조각 끝까지의 (산란 rgb, 투과율)을
                 *        같은 크기 첨부(`FogVolume` 역할)에 쓴다. 안개 패스(`Fog`)가 그것을 선택 입력으로 읽는다.
                 */
                // 주입과 같은 조건으로 돈다(읽는 안개 패스가 없거나 주입이 빠지면 함께 빠진다).
                Row( "VolumetricFogIntegrate" )
                    .scope( Scope::View )
                    .viewCondition( RenderPassViewCondition::VolumetricFog )
                    .shader( &EngineDefaultAssets::_shaderVolumetricFog )
                    .passDefine( kPassVolumetricFogIntegrateDefine )
                    .contract( makeContract( { Role::SourceColor }, {} ) )
                    .flags( Flag::kGenericFullscreen | Flag::kCullWhenUnconsumed ),
                /**
                 * @brief 2 단계 가림의 뒤 단계입니다 — 깊이 프리패스가 그린 이번 프레임 깊이로 HZB 를 다시 짓고, 앞 단계(프레임 패스 GPUCull)에서 가려져 빠진 차례만 다시 컬링해
                 *        이제 보이는 것을 주 시점 간접 인자에 더합니다(gpu_cull.hlsl 머리말 · `FramePassRecorder::recordLateOcclusion`). 셰이더 칸은 비워 둔다(엔진 PSO — HZB 짓기 · 컬링).
                 *        XML 에는 자리만 적는다 — 쓰는 자원(장면 깊이 · 깊이 사본 · HZB · 컬링 인자 · 가시 목록 · LOD 상태 · 차례 표시)은 종류가 선언한다(`ViewGraphResource`).
                 *        깊이 프리패스 뒤 · 깊이를 다시 쓰는 베이스 패스(G버퍼 · 포워드 불투명) 앞에 둔다. 주 시점에서 앞 단계가 차례를 적은 프레임에만 돈다(언리얼 `FDeferredShadingSceneRenderer` 의
                 *        프리패스 뒤 HZB · 가림 재판정 자리).
                 */
                // 셰이더 없이 엔진 PSO(HZB 짓기 · 컬링)로 도는 전용 실행이다(`FramePassRecorder::recordLateOcclusion`). 입력 · 출력 선언은 종류가 한다(`ViewGraphResource`).
                Row( "LateOcclusion" )
                    .scope( Scope::View )
                    .executor( "LateOcclusion" )
                    .engineResources( { RenderPassEngineResource::SceneDepthAttachment, RenderPassEngineResource::DepthHistory, RenderPassEngineResource::HZB, RenderPassEngineResource::HZBTiles, RenderPassEngineResource::CullArgs, RenderPassEngineResource::CullVisibleInstances, RenderPassEngineResource::CullLODState, RenderPassEngineResource::OccludedOrders } ),
                /**
                 * @brief 파이프라인 XML 이 고른 컴퓨트 셰이더(`_shaderPath` · `_computeEntryPoint`)를 돌립니다 — 코드 없이 데이터만으로 효과를 더하는 패스입니다(언리얼 RDG 의 컴퓨트 패스 자리).
                 *        선언한 컬러 출력 하나에 쓰고 입력(최대 둘, 깊이 형식 제외)을 읽습니다. 첨부는 RW 텍스처로 묶입니다(`compute_pass.hlsli` 의 루트 상수). 디스패치는 출력 크기만큼의 스레드다(그룹 크기는 셰이더 리플렉션).
                 */
                // 셰이더는 XML 이 고른다 — 표의 기본값이 없고, 첨부를 RW 텍스처로 묶는 전용 실행이다(`FrameRecorder::executeComputePass`).
                Row( "Compute" )
                    .scope( Scope::RepeatableView )
                    .executor( "Compute" )
                    .execution( Execution::PipelineCompute )
                    .flags( Flag::kDrawsDeclaredColor | Flag::kHasSideEffects ), // XML 셰이더가 첨부 밖 UAV 를 쓸 수 있다 — 읽는 쪽이 없어도 빼지 않는다
                /**
                 * @brief 파이프라인 XML 이 고른 픽셀 셰이더(`_shaderPath`)로 선언한 컬러 출력 하나에 풀스크린 삼각형을 그립니다 — 컴퓨트 패스의 픽셀 짝입니다(언리얼 AddDrawScreenPass · 유니티 Full Screen Pass 자리).
                 *        첨부는 이름으로만 건다(`_inputBinding="Name"`): 셰이더가 PassCB 끝 칸(`SW_PASS_CB_USER_PARAMS`)에 `g_<입력>Index` · `g_<출력>HistoryIndex` · `g_<값>` 을 적고 엔진이 이름으로 채운다.
                 *        입력을 번호로 읽으므로 네이티브 bindless(DX12 · Vulkan)에서만 PSO 를 만들고 돈다.
                 */
                // 셰이더는 XML 이 고르고 첨부는 이름으로 건다 — 입력 계약(역할)이 없는 전용 실행이다(`FrameRecorder::executeFullscreenPass`). 에뮬 백엔드는 입력을 머티리얼 칸 띠에 건다.
                Row( "Fullscreen" )
                    .scope( Scope::RepeatableView )
                    .executor( "NamedFullscreen" )
                    .flags( Flag::kDrawsDeclaredColor ),
                // 깊이 프리패스가 돈 프레임의 불투명 패스다. 깊이는 테스트만 하고, 그리는 대상은 ForwardOpaque 패스의 선언이다.
                Row( "ForwardOpaqueNoDepthWrite" )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderForwardLit )
                    .flags( Flag::kDepthTest | Flag::kMaterialFixedState | Flag::kMaterialBlend | Flag::kWritesVelocity | kSceneColorPassFlags )
                    .targetSource( "ForwardOpaque" ),
                Row( "GPUCull" )
                    .scope( Scope::Frame )
                    .executor( "GPUCull" )
                    .shader( &EngineDefaultAssets::_shaderGPUCull )
                    .compute<GPUCullShader>()
                    .flags( Flag::kRequiresGPUCulling | Flag::kUsesWaveOperations ),
                /// @brief GPUScene 인스턴스 애니메이션 컴퓨트(instance_animation.hlsl)입니다. 인스턴스마다 다른 각속도로 회전시킵니다.
                // 인스턴스 버퍼 UAV 하나만 쓰므로 컬링 능력(간접 인자 제약)과 무관하다.
                Row( "InstanceAnimation" )
                    .scope( Scope::Frame )
                    .executor( "InstanceAnimation" )
                    .shader( &EngineDefaultAssets::_shaderInstanceAnimation )
                    .compute<InstanceAnimationShader>(),
                /// @brief 배치 안의 가시 인스턴스를 CPU 정렬 순서(인스턴스 번호)로 되돌리는 컴퓨트(instance_sort.hlsl)입니다. 투명 블렌딩 순서를 맞춥니다.
                // 컬링이 압축한 가시 목록을 정렬하므로 컬링과 같은 조건이다.
                Row( "InstanceSort" )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderInstanceSort )
                    .compute<InstanceSortShader>()
                    .flags( Flag::kRequiresGPUCulling ),
                /// @brief 워크그룹 하나에 담기지 않는 투명 배치를 여러 디스패치로 정렬하는 커널(instance_sort.hlsl 의 `SW_SORT_MULTI_PASS`)입니다. 컬링 패스 안의 디스패치다.
                Row( "InstanceSortMultiPass" )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderInstanceSort )
                    .passDefine( kPassInstanceSortMultiPassDefine )
                    .compute<InstanceSortShader>()
                    .flags( Flag::kRequiresGPUCulling ),
                /// @brief 레스트 정점을 읽어 변형 결과를 쓰는 컴퓨트(mesh_morph.hlsl)입니다. 정점 셰이더가 그 결과를 풀링합니다.
                Row( "MeshMorph" )
                    .scope( Scope::Frame )
                    .executor( "MeshMorph" )
                    .shader( &EngineDefaultAssets::_shaderMeshMorph )
                    .compute<MeshMorphShader>(),
                /// @brief 스킨드 메시의 바인드 포즈 정점을 본 팔레트로 블렌딩해 모프 풀의 스킨 구간에 쓰는 컴퓨트(mesh_skin.hlsl)입니다.
                Row( "MeshSkin" )
                    .scope( Scope::Frame )
                    .executor( "MeshSkin" )
                    .shader( &EngineDefaultAssets::_shaderMeshSkin )
                    .compute<MeshSkinShader>(),
                /** @brief 가닥 머리카락 시뮬레이션 컴퓨트입니다(strand_hair_simulate.hlsl). 그룸 하나가 디스패치 하나이고 스레드 하나가 가닥 하나를 푼다(`StrandHairRenderer`). */
                // 가닥 머리카락 시뮬레이션 — 구조 버퍼 UAV 만 쓴다(DX11 도 돈다). 파이프라인 선언 없이 머리카락이 있는 프레임에 `StrandHairRenderer` 가 디스패치한다.
                Row( "StrandHairSimulate" )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderStrandHairSimulate )
                    .compute<StrandHairSimulateShader>(),
                /** @brief 물 잔물결 층(항적 · 물거품) 시뮬레이션 컴퓨트입니다(water/water_ripple_simulate.hlsl). 디스패치 하나가 시점을 따라가는 격자 전체의 한 걸음이다(`WaterRippleRenderer`). */
                // 물 잔물결 층 시뮬레이션 — 구조 버퍼 둘과 쓰기 전용 RW 텍스처 하나다. 파이프라인 선언 없이 항적 원천이 있는 프레임에 `WaterRippleRenderer` 가 디스패치한다.
                Row( "WaterRippleSimulate" )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderWaterRippleSimulate )
                    .compute<WaterRippleSimulateShader>(),
                /// @brief 뷰마다의 라이트 그리드(클러스터드 라이팅의 빛 목록)를 만드는 컴퓨트(light_grid.hlsl)입니다. 그룹 하나가 뷰 하나입니다.
                // 구조 버퍼 UAV 와 그룹 공유 메모리 원자 연산만 쓴다 — 간접 인자 능력과 무관하다(DX11 도 돈다).
                Row( "LightGrid" )
                    .scope( Scope::Frame )
                    .executor( "LightGrid" )
                    .shader( &EngineDefaultAssets::_shaderLightGrid )
                    .compute<LightGridShader>(),
                /// @brief GPU 방출기의 입자 시뮬레이션 컴퓨트(vfx_simulate.hlsl)입니다. 그룹 하나가 방출기 하나이고 간접 인자를 씁니다(`VFXGPUSimulation`).
                // 입자 상태 · 렌더 입력은 구조 버퍼 UAV, 간접 인자는 따로 둔 버퍼(DX11 은 RAW UAV)라 구조 버퍼와 간접 인자 겸용 능력이 필요 없다(DX11 도 돈다).
                Row( "VFXSimulation" )
                    .scope( Scope::Frame )
                    .executor( "VFXSimulation" )
                    .shader( &EngineDefaultAssets::_shaderVFXSimulation )
                    .compute<VFXSimulationShader>(),
                /// @brief GPU 메시 입자를 메시 인스턴스 배치의 인스턴스 칸에 쓰는 컴퓨트(vfx_mesh_instance.hlsl)입니다. 시뮬레이션 뒤 · 인스턴스 애니메이션 · 컬링 앞의 프레임 패스다.
                // 인스턴스 버퍼 UAV 에 쓰고 구조 버퍼만 읽는다 — 간접 인자 능력과 무관하다(컬링이 없는 DX11 은 CPU 개수로 모두 그린다).
                Row( "VFXMeshInstance" )
                    .scope( Scope::Frame )
                    .executor( "VFXMeshInstance" )
                    .shader( &EngineDefaultAssets::_shaderVFXMeshInstance )
                    .compute<VFXMeshInstanceShader>(),
                /// @brief GPU 방출기 안 입자의 그리는 순서를 만드는 컴퓨트(vfx_particle_sort.hlsl, `VFXSortMode`)입니다. 시뮬레이션 뒤의 프레임 패스다(워크그룹 하나가 정렬 일 하나).
                // 렌더 입력 · 인자를 구조 버퍼로 읽고 순서 버퍼 UAV 에 쓴다 — 그룹공유 바이토닉 정렬이라 간접 인자 능력과 무관하다(DX11 도 돈다).
                Row( "VFXParticleSort" )
                    .scope( Scope::Frame )
                    .executor( "VFXParticleSort" )
                    .shader( &EngineDefaultAssets::_shaderVFXParticleSort )
                    .compute<VFXParticleSortShader>(),
                /// @brief 뷰의 지난 프레임 장면 깊이를 R32 실수 RT(깊이 히스토리)로 옮기는 풀스크린(depth_history.hlsl)입니다. 프레임 그래프 리스트에서 그린다.
                // 깊이 없이 R32 실수 RT 하나에 풀스크린 삼각형을 그린다(입력은 C++ 가 직접 건다 — 파이프라인 패스가 아니라 입력 계약이 없다).
                Row( "DepthHistory" )
                    .scope( Scope::Frame )
                    .executor( "DepthHistory" )
                    .shader( &EngineDefaultAssets::_shaderDepthHistory )
                    .colorFormats( kArrDepthHistoryFormat ),
                /**
                 * @brief 자동 노출의 측정 · 적응 풀스크린(auto_exposure.hlsl)입니다. HDR 원본의 평균 로그 휘도를 재어 지난 EV 에서 목표 EV 로 다가간 값을 뷰의 1x1 R32 실수 RT 에 씁니다.
                 *        톤맵하는 패스(Tonemap, 후처리 체인 Present)가 자기 그리기 바로 앞에 같은 리스트로 기록한다(`FrameAutoExposure::recordAutoExposure`).
                 */
                // 1x1 R32G32 실수 RT 하나에 적응한 EV(R) · 목표 EV(G)를 쓴다. 입력(원본 · 지난 EV)은 C++ 가 루트 상수 · 엔진 슬롯으로 직접 건다(깊이 히스토리와 같은 모양).
                Row( "AutoExposure" )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderAutoExposure )
                    .colorFormats( kArrAutoExposureFormat ),
                /// @brief FSR 1 의 EASU(fsr1.hlsl) — Present 원본(배율 크기)을 뷰포트 크기 중간 RT 로 키웁니다. Present 가 렌더 패스를 열기 전에 기록한다(`FrameUpscale::recordUpscaleEasu`).
                // 뷰포트 크기 중간 RT(RGBA8 — 톤맵한 [0,1] 색) 하나에 그린다. 원본은 C++ 가 루트 상수 · 엔진 슬롯으로 건다.
                Row( "UpscaleEasu" )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderUpscale )
                    .colorFormats( kArrUpscaleIntermediateFormat ),
                /// @brief FSR 1 의 RCAS(fsr1.hlsl 의 `SW_PASS_FSR_RCAS`) — 중간 RT 를 선명하게 해 Present 대상에 그립니다. 대상 포맷마다 PSO 가 다른 출력 패스다(Present 와 같다).
                // Present 대상에 그리는 출력 패스다 — 포맷마다 PSO 를 만든다(collectOutputPSOJobs). 엔진 PSO 는 쓰지 않는다.
                Row( "UpscaleRcas" )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderUpscale )
                    .passDefine( kPassFSRRcasDefine )
                    .colorTargets( 1 )
                    .flags( Flag::kOutputPass ),
                /**
                 * @brief HZB 짓기 컴퓨트(hzb_build.hlsl)입니다. 뷰의 깊이 히스토리(지난 프레임 장면 깊이)를 최소 · 최대 깊이 밉 사슬(`HZBLayout`)로 줄여 구조 버퍼에 씁니다(밉마다 디스패치 하나).
                 *        컬링(gpu_cull.hlsl)이 경계 상자를 그 프레임의 뷰-투영으로 옮겨 사각형에 맞는 밉의 최대 깊이보다 멀면 가려졌다고 본다(`FramePassRecorder::recordFrameHZBs`).
                 *        같은 셰이더 · PSO 를 깊이 프리패스 뒤(2 단계 가림)와 화면 공간 반사 앞(hi-z trace)이 이번 프레임 깊이로 다시 쓴다 — 프레임 패스는 이 자리 하나만 선언한다.
                 */
                // 구조 버퍼 UAV 와 RW 텍스처 읽기만 쓴다 — 간접 인자 능력과 무관하다(DX11 도 화면 공간 반사의 hi-z trace 에 짓는다. 컬링용 짓기는 실행기가 컬링 능력으로 가린다).
                Row( "HZBBuild" )
                    .scope( Scope::Frame )
                    .executor( "HZBBuild" )
                    .shader( &EngineDefaultAssets::_shaderHZBBuild )
                    .compute<HZBBuildShader>(),
                /**
                 * @brief 화면 마커 투영 컴퓨트(canvas_marker.hlsl)입니다. 마커마다 월드 점을 게임 카메라로 투영해 가시 판정과 함께 캔버스 사각형 버퍼의 앵커 원소(x, y, 배율)에 씁니다(`CanvasRenderer::recordMarkerProjection`).
                 *        캔버스 업로드 뒤 · 캔버스 그리기 앞의 프레임 그래프에서 `gv_uiMarkerGpuProjection` 로 올린 마커가 있는 프레임에만 돈다.
                 */
                // 구조 버퍼 UAV 와 읽기 버퍼만 쓴다 — 간접 인자 능력과 무관하다(컴퓨트 능력이 없는 백엔드는 렌더러가 마커 입력을 오류로 거절한다).
                Row( "CanvasMarker" )
                    .scope( Scope::Frame )
                    .executor( "CanvasMarker" )
                    .shader( &EngineDefaultAssets::_shaderCanvasMarker )
                    .compute<CanvasMarkerShader>(),
                /**
                 * @brief 그림자 캐시 복원 풀스크린(shadow_cache_restore.hlsl)입니다. 점광 · 스폿 타일 칸을 뷰포트로 잡고 캐시 층(정적 메시의 깊이, `ShadowCache`)의 텍셀을
                 *        픽셀 깊이(SV_Depth)로 그림자 아틀라스에 옮긴다 — 그 위에 움직이는 메시만 그린다(`FrameRecorder::drawLocalShadowTiles`). 컬러 출력이 없고 픽셀 스테이지가 있다(`kWritesPixelDepth`).
                 */
                // 그림자 아틀라스(깊이만)에 그리는 풀스크린 — 깊이 테스트(지운 1 위라 늘 통과) · 쓰기를 하고 컬러 RT 는 없다. 입력(캐시 층)은 C++ 가 ShadowMap 역할 이름으로 직접 건다.
                Row( "ShadowCacheRestore" )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderShadowCacheRestore )
                    .colorTargets( 0 )
                    .flags( Flag::kDepthTest | Flag::kDepthWrite | Flag::kWritesPixelDepth ),
                /**
                 * @brief 가상 그림자 페이지의 칸 지우기 풀스크린(vsm_page_clear.hlsl)입니다. 페이지 칸을 뷰포트로 잡고 깊이 1 을 비교 없이 덮어쓴 뒤 그 페이지의 정적 메시를 그린다
                 *        (`FrameRecorder::drawVirtualShadowPages`). 컬러 출력이 없고 픽셀 스테이지가 있다(`kWritesPixelDepth`).
                 */
                // 가상 그림자 페이지 풀(깊이만)의 칸 하나를 1 로 지우는 풀스크린 — 비교 Always 로 덮어쓴다. 입력 · 컬러 RT 가 없다.
                Row( "VirtualShadowPageClear" )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderVirtualShadowPageClear )
                    .colorTargets( 0 )
                    .flags( Flag::kDepthTest | Flag::kDepthWrite | Flag::kDepthCompareAlways | Flag::kWritesPixelDepth ),
                /**
                 * @brief 간접 인자의 인스턴스 개수를 GPU 에서 되돌리는 컴퓨트(gpu_cull.hlsl 의 `SW_CULL_RESET_ARGS`)입니다. 컬링 묶음마다 컬링 앞에서 배치 × 슬롯마다 스레드 하나가
                 *        개수를 0 으로 쓴다 — CPU 가 프레임마다 인자 전체를 다시 올리던 일을 대신한다(`FramePassRecorder::dispatchCullGroup`).
                 *        컬링과 같은 조건(간접 인자 능력)이고 GPUCull 패스 안의 첫 디스패치라 따로 선언하지 않는다.
                 */
                // 컬링 셰이더의 다른 커널이다(같은 CullParams · 배치 표 · 간접 인자 바인딩). 컬링과 같은 조건(간접 인자 능력)이다.
                Row( "IndirectArgsReset" )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderGPUCull )
                    .passDefine( kPassIndirectArgsResetDefine )
                    .compute<GPUCullShader>()
                    .flags( Flag::kRequiresGPUCulling ),
                /**
                 * @brief 차례 보존 압축의 블록 시작 컴퓨트(gpu_cull.hlsl 의 `SW_CULL_BLOCK_OFFSETS`)입니다. 배치 × 슬롯마다 그룹 하나가 64 칸 블록의 보이는 수를 차례로 더해
                 *        블록마다 그리는 칸의 시작 자리와 배치의 인스턴스 개수를 쓴다(언리얼 FInstanceCullingContext 의 블록 접두 합 자리). 컬링 · 2 단계 가림의 뒤 단계 다음 디스패치다.
                 */
                // 컬링 셰이더의 다른 커널이다(되돌리기와 같은 바인딩). 웨이브 연산이 없어 백엔드마다 변형이 하나다.
                Row( "VisibleInstanceBlockOffsets" )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderGPUCull )
                    .passDefine( kPassVisibleInstanceBlockOffsetsDefine )
                    .compute<GPUCullShader>()
                    .flags( Flag::kRequiresGPUCulling ),
                /**
                 * @brief 차례 보존 압축의 흩뿌리기 컴퓨트(gpu_cull.hlsl 의 `SW_CULL_COMPACT_INSTANCES`)입니다. 블록 × 슬롯마다 그룹 하나가 성긴 칸의 항목을 칸 차례대로 그리는 칸에 옮긴다.
                 *        블록 시작 다음 · 투명 정렬 앞에 돈다.
                 */
                Row( "VisibleInstanceCompact" )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderGPUCull )
                    .passDefine( kPassVisibleInstanceCompactDefine )
                    .compute<GPUCullShader>()
                    .flags( Flag::kRequiresGPUCulling ),
                /**
                 * @brief 컬링 뒤 살아남은 간접 인자만 구간마다 앞으로 모으고 개수를 적는 컴퓨트(gpu_cull.hlsl 의 `SW_CULL_COMPACT_ARGS`)입니다. 컬링 · 2 단계 가림의 뒤 단계 다음 디스패치다.
                 */
                // 컬링 셰이더의 다른 커널이다(되돌리기와 같은 바인딩).
                Row( "IndirectArgsCompact" )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderGPUCull )
                    .passDefine( kPassIndirectArgsCompactDefine )
                    .compute<GPUCullShader>()
                    .flags( Flag::kRequiresGPUCulling ),
                /**
                 * @brief 메시렛 컬링 컴퓨트입니다(meshlet_cull.hlsl — 언리얼 Nanite 의 클러스터 컬링 · 유니티 GPU Resident Drawer 의 메시렛 컬링 자리). 컬링이 남긴 주 뷰 인스턴스마다
                 *        메시의 메시렛을 절두체 · 뒷면 원뿔로 걸러 메시렛 하나당 간접 인자 하나를 쓴다. 간접 인자 압축 다음 디스패치다.
                 */
                // 컬링이 압축한 가시 목록을 읽고 간접 인자를 쓴다 — 컬링과 같은 조건(간접 인자 능력)이다. 그리기는 개수 버퍼까지 있어야 한다(`GPUScene::setMeshletCulling`).
                Row( "MeshletCull" )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderMeshletCull )
                    .compute<MeshletCullShader>()
                    .flags( Flag::kRequiresGPUCulling ),
                /**
                 * @brief 패스 출력의 NaN · Inf 감시 컴퓨트(gpu_nan_check.hlsl)입니다. 부동소수 컬러 출력 텍스처를 텍셀마다 훑어 NaN · Inf 가 든 텍셀 수를 슬롯별 카운터에 더합니다(`GPUNanCheck`, 언리얼 r.CheckNaN 선).
                 *        `-gv_nanCheck=1` 일 때만 PSO 가 만들어지고, 그래프가 끝난 뒤 주 시점의 패스 출력마다 한 번 돈다(`FrameRecorder::scanPassOutputsForNan`). 네이티브 bindless(DX12 · Vulkan)만 쓴다.
                 */
                // 부동소수 출력 텍스처를 엔진 텍스처(bindless)로 읽는 컴퓨트 — 샘플 텍스처를 컴퓨트에서 읽을 수 없는 에뮬 백엔드(DX11 · GL)에는 만들지 않는다.
                Row( "NanCheck" )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderNanCheck )
                    .compute<GPUNanCheckShader>()
                    .diagnosticRequest( &RenderDiagnosticsPolicy::_bNanCheck ),
                /**
                 * @brief 자동 노출의 휘도 히스토그램 컴퓨트(auto_exposure.hlsl 의 `SW_PASS_AUTO_EXPOSURE_HISTOGRAM`)입니다. 한 그룹이 HDR 원본 표본을 그룹 공유 히스토그램(64 칸)에 모으고
                 *        백분위 컷 평균으로 목표 EV 를 정해 지난 EV 에서 다가간 값을 뷰의 노출 기록 칸에 RW 로 쓴다(언리얼 Histogram + Eye Adaptation, Adria). `AutoExposure` 풀스크린을 대신하는
                 *        자리라 같은 때(톤맵하는 패스 앞)에 기록한다(`FrameAutoExposure::recordAutoExposure`). 원본을 샘플해야 해 네이티브 bindless 에서만 돈다 — 에뮬은 풀스크린이 같은 식이다.
                 */
                // HDR 원본을 엔진 텍스처(SourceColor 칸)로 읽고 노출 기록 칸에 RW 로 쓴다. 컴퓨트가 없는 백엔드는 풀스크린 `AutoExposure` 가 돈다.
                Row( "AutoExposureHistogram" )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderAutoExposure )
                    .passDefine( kPassAutoExposureHistogramDefine )
                    .execution( Execution::EngineCompute ),
                /**
                 * @brief 디퍼드 조명 타일 분류 컴퓨트입니다(deferred_tile_classify.hlsl — 언리얼 Substrate 타일 분류 · 유니티 HDRP 디퍼드 타일). 조명 패스가 렌더 패스를 열기 전에
                 *        8² 픽셀 타일마다 G버퍼의 셰이딩 모델 번호를 모아 종류(deferred_tile_class.hlsli)를 고르고 종류마다 타일 목록과 간접 인자를 쓴다 — 조명은 종류마다 그 종류의 엽만
                 *        컴파일한 변형으로 타일 사각형을 간접 그리기 한다(`FrameRecorder::executeTiledLighting`). 컴퓨트가 G버퍼를 샘플해야 해 네이티브 bindless 에서만 돈다.
                 */
                // G버퍼 알베도를 엔진 텍스처(GBufferAlbedo 칸)로 읽고 간접 인자를 쓴다 — 간접 인자 능력(컬링과 같다)이 있어야 한다. 없으면 풀스크린 조명이다.
                Row( "DeferredTileClassify" )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderDeferredTileClassify )
                    .compute<DeferredTileClassifyShader>()
                    .flags( Flag::kRequiresGPUCulling ),
                /**
                 * @brief 실시간 프로브의 점유 복셀 칠하기 컴퓨트(scene_voxelize.hlsl)입니다. 장면(`SceneVoxelizeInput`)이 바뀐 프레임에 바뀐 구간의 칸을 지우고, 닿는 메시의 GPU 원본 정점을
                 *        삼각형마다 3 축 투영으로 칠한다(`RealtimeProbeUpdater::dispatchVoxelPass`). 프로브 갱신(`ProbeUpdate`)이 이어서 읽는다.
                 */
                // 구조 버퍼의 원자 쓰기만 쓴다 — 컴퓨트 능력 하나면 된다(DX11 도 돈다).
                Row( "SceneVoxelize" )
                    .scope( Scope::Frame )
                    .executor( "SceneVoxelize" )
                    .shader( &EngineDefaultAssets::_shaderSceneVoxelize )
                    .compute<SceneVoxelizeShader>(),
                /**
                 * @brief 실시간 라이트 프로브 갱신 컴퓨트(probe_update.hlsl)입니다. 프로브마다 점유 복셀(`SceneVoxelize` 가 칠한다)로 광선을 쏘아 SH9 기록을 갱신하고, 소비 셰이더의 프로브 원소로 바꿔
                 *        프로브 버퍼(t13)에 쓴다(`RealtimeProbeUpdater`). 라이트 업로드 뒤 · 조명 패스 앞에 한 번 돈다.
                 */
                // 구조 버퍼 UAV 와 읽기 버퍼만 쓴다 — 간접 인자 능력과 무관하다(DX11 도 돈다).
                Row( "ProbeUpdate" )
                    .scope( Scope::Frame )
                    .executor( "ProbeUpdate" )
                    .shader( &EngineDefaultAssets::_shaderProbeUpdate )
                    .compute<ProbeUpdateShader>(),
                /**
                 * @brief HDR10 인코딩 출력입니다(display_encode.hlsl, `SW_DISPLAY_OUTPUT=1`). HDR 출력이면 프레임 끝에 장면 출력 RT(UI 를 합성한 [0,1] 출력 신호)를 nits 로 풀어
                 *        BT.2020 + PQ 로 R10G10B10A2 백버퍼에 쓴다(`FrameDisplayEncode`). 백버퍼가 그 포맷일 때만 쓰는 고정 포맷 패스이고, 모니터가 HDR10 을 받을 때만 PSO 가 있다.
                 */
                // 백버퍼 포맷 하나에 그리는 고정 포맷 패스다(엔진 PSO) — 백버퍼 포맷이 색 공간에서 정해지므로 출력 패스처럼 포맷마다 만들 까닭이 없다. 원본은 C++ 가 루트 상수 · 엔진 슬롯으로 건다.
                Row( "DisplayEncodeHDR10" )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderDisplayEncode )
                    .passDefine( kPassDisplayOutputHDR10Define )
                    .colorFormats( kArrDisplayHDR10Format )
                    .flags( Flag::kDisplayOutput ),
                /** @brief scRGB 인코딩 출력입니다(display_encode.hlsl, `SW_DISPLAY_OUTPUT=2`) — 선형 Rec.709 × (nits / 80) 을 R16G16B16A16 실수 백버퍼에 쓴다. 나머지는 `DisplayEncodeHDR10` 과 같다. */
                Row( "DisplayEncodeScRGB" )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderDisplayEncode )
                    .passDefine( kPassDisplayOutputScRGBDefine )
                    .colorFormats( kArrDisplaySceneFormat )
                    .flags( Flag::kDisplayOutput ),
                /**
                 * @brief HDR 출력의 UI 합성입니다(display_encode.hlsl, `SW_DISPLAY_UI_COMPOSITE`). SDR UI RT(미리 곱한 알파 — Canvas · 개발 겹치기 · 렌더 스레드 UI 가 그린다)를
                 *        종이 흰색 휘도의 출력 신호로 옮겨 장면 출력 RT 위에 섞는다(언리얼 `r.HDR.UI.CompositeMode`). 인코딩 바로 앞에 돈다. 모니터가 HDR 을 받을 때만 PSO 가 있다.
                 */
                // 장면 출력 RT(R16G16B16A16 실수)에 미리 곱한 알파로 섞는 고정 포맷 패스다. 원본(UI RT)은 C++ 가 루트 상수 · 엔진 슬롯으로 건다.
                Row( "DisplayCompositeUI" )
                    .scope( Scope::Internal )
                    .shader( &EngineDefaultAssets::_shaderDisplayEncode )
                    .passDefine( kPassDisplayUICompositeDefine )
                    .colorFormats( kArrDisplaySceneFormat )
                    .flags( Flag::kDisplayOutput )
                    .blend( RenderPassBlend::Premultiplied ),
            };
            // clang-format on
            InfoTable<sizeof( arrRow ) / sizeof( Row )> table{};
            uint32                                      index = 0;
            for ( const Row& row : arrRow )
            {
                table._arrRow[index]        = row._info;
                table._arrRow[index]._index = index;
                ++index;
            }
            return table;
        }

        /** @brief @p table 의 이름 색인을 짓습니다(삽입 정렬 — 컴파일 때 한 번). */
        template <size_t N>
        static constexpr NameIndex<N> makeNameIndex( const InfoTable<N>& table )
        {
            NameIndex<N> nameIndex{};
            for ( size_t row = 0; row < N; ++row )
            {
                const NameHash hash = table._arrRow[row]._nameHash;
                size_t         slot = row;
                for ( ; slot > 0 && nameIndex._arrHash[slot - 1] > hash; --slot )
                {
                    nameIndex._arrHash[slot] = nameIndex._arrHash[slot - 1];
                    nameIndex._arrRow[slot]  = nameIndex._arrRow[slot - 1];
                }
                nameIndex._arrHash[slot] = hash;
                nameIndex._arrRow[slot]  = static_cast<uint16>( row );
            }
            return nameIndex;
        }

        /** @brief @p table 에 이름 해시가 @p nameHash 인 줄이 있으면 true 입니다(표 검사용 — 조회는 `RenderPassKindInfo::tryGet`). */
        template <size_t N>
        static constexpr bool hasName( const InfoTable<N>& table, NameHash nameHash )
        {
            for ( const RenderPassKindInfo& row : table._arrRow )
            {
                if ( row._nameHash == nameHash )
                    return true;
            }
            return false;
        }

        /** @brief 줄 사이의 규칙을 검사합니다. 하나라도 어기면 false 입니다(static_assert 가 봅니다). */
        template <size_t N>
        static constexpr bool isTableConsistent( const InfoTable<N>& table )
        {
            // 빈 이름의 열쇠가 첫 줄(Invalid)을 가리킨다 — 종류를 적지 않은 패스가 다른 종류의 줄을 읽지 않는다.
            if ( table._arrRow[0]._nameHash != RenderPassKindKey{ "Invalid" }._hash )
                return false;
            for ( uint32 index = 0; index < N; ++index )
            {
                const RenderPassKindInfo& row = table._arrRow[index];
                // 이름이 종류의 정체다 — 겹친 이름(대소문자만 다른 것 · 해시가 겹친 것 포함)은 뒤 줄을 조회에서 가린다.
                for ( uint32 earlierIndex = 0; earlierIndex < index; ++earlierIndex )
                {
                    if ( table._arrRow[earlierIndex]._nameHash == row._nameHash )
                        return false;
                }
                // 범위는 줄마다 적는다 — 줄 차례로 짐작하지 않으므로 줄을 어디에 끼워도 분류가 바뀌지 않는다. 여러 번 둘 수 있는 종류는 RepeatableView 다.
                if ( row._pName == nullptr || row._index != index || row._scope == Scope::Unset )
                    return false;
                // 내부 슬롯이 대신 그리는 종류는 표에 있는 이름이다(오타는 PSO 의 컬러 포맷을 조용히 기본값으로 만든다).
                if ( row._pTargetSourceKind != nullptr && hasName( table, hashed_string::computeHash( string_view{ row._pTargetSourceKind } ) ) == false )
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
                const bool bDepthOwner = row.hasFlag( Flag::kDepthWrite ) || row._pTargetSourceKind != nullptr;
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

    /** @brief 패스 종류 표입니다(항목 번호 = 줄 차례). `RenderPassKindInfo::find` 로 읽고, 모든 종류를 훑는 곳은 `_arrRow` 를 돈다. */
    inline constexpr auto kRenderPassKindTable = RenderPassKindTable::makeTable();
    /** @brief 패스 종류의 수(표의 줄 수, Invalid 줄 포함)입니다. 종류마다 칸 하나인 배열의 크기다. */
    inline constexpr uint32 kRenderPassKindCount = static_cast<uint32>( sizeof( kRenderPassKindTable._arrRow ) / sizeof( RenderPassKindInfo ) );
    /** @brief 이름 해시 → 줄 번호 색인입니다(`RenderPassKindInfo::tryGet`). */
    inline constexpr auto kRenderPassKindNameIndex = RenderPassKindTable::makeNameIndex( kRenderPassKindTable );

    constexpr const RenderPassKindInfo* RenderPassKindInfo::tryGet( RenderPassKindKey kind )
    {
        uint32 low  = 0;
        uint32 high = kRenderPassKindCount;
        while ( low < high )
        {
            const uint32 middle = low + ( high - low ) / 2;
            if ( kRenderPassKindNameIndex._arrHash[middle] < kind._hash )
                low = middle + 1;
            else
                high = middle;
        }
        const bool bFound = low < kRenderPassKindCount && kRenderPassKindNameIndex._arrHash[low] == kind._hash;
        return bFound ? &kRenderPassKindTable._arrRow[kRenderPassKindNameIndex._arrRow[low]] : nullptr;
    }

    constexpr const RenderPassKindInfo& RenderPassKindInfo::find( RenderPassKindKey kind )
    {
        const RenderPassKindInfo* const pInfo = RenderPassKindInfo::tryGet( kind );
        if ( pInfo == nullptr )
            RenderPassKindInfo::reportUnknownKind( kind._hash );
        return *pInfo;
    }

    constexpr ComputeShaderParameterTable RenderPassKindInfo::getComputeParameterTable() const
    {
        return ComputeShaderParameterTable{ _pComputeParameters, _computeParameterCount };
    }
} // namespace sw
