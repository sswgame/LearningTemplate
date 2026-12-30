/**
 * @file RenderPipelineAsset.h
 * @brief 프레임 렌더 파이프라인 디스크립터(패스 그래프 + 임시 어태치먼트)입니다.
 *
 * RenderFeatureDesc 와의 차이:
 * - RenderFeature = 여러 파이프라인이 함께 쓰는 묶음(첨부 · 프레임 자원 · 프레임 패스)
 * - Pipeline   = 프레임 그래프 + 패스별 PSO(셰이더, 진입점, 블렌드 · 깊이 · 컬, 퍼뮤테이션)
 */
#pragma once
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Base/EngineSharedPCH.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"
#include "Engine/Data/Serialization/Serializer/SerializePurpose.h"
#include "Engine/Rendering/Graphics/Core/ShaderSourceAsset.h"
#include "Engine/Rendering/Graphics/View/RenderViewMode.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderGraphPassDesc.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"
#include "Engine/System/Config/Pack/PackEngineSettings.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct RHICapabilities;

    /** @brief 파이프라인의 셰이딩 방식입니다(유니티 Rendering Path 자리). 패스 구성과 맞아야 합니다 — Deferred 는 GBuffer · Lighting 패스가 있고, Forward 는 GBuffer 패스가 없다(검증). */
    ENUM()
    enum class RenderPipelineShadingModel : uint8
    {
        Forward,
        Deferred,
        Custom, ///< 패스 구성을 검사하지 않는다
    };

    /// @brief RenderPipeline XML 의 디스크립터(패스 + 어태치먼트)입니다.
    REFLECT()
    struct SW_API RenderPipelineDesc
    {
        REFLECT_BODY();
        PROPERTY( Required )
        string _name;

        /** @brief 셰이딩 방식입니다. 모르는 이름은 읽기에서 진다(열거). */
        PROPERTY()
        RenderPipelineShadingModel _shadingModel{ RenderPipelineShadingModel::Forward };

        /**
         * @brief 패스들이 장치에 요구하는 능력입니다(`A | B`, 유니티 `#pragma require` 자리). 패스의 요구(`RenderGraphPassDesc::computeRequiredCapabilities`)와 같아야 하고, 빠지거나 남으면 로드 오류다.
         * @details 모든 백엔드에서 돌지 않는 파이프라인은 작성자가 알고 적게 한다. 쿠킹도 파이프라인을 모두 읽으므로 DX12 장비에서 만든 파이프라인의 DX11 · GL · WebGPU 공백이 쿠킹 오류로 나온다.
         *          렌더러는 장치에 없는 능력을 밝힌 파이프라인을 고르지 않는다(`FrameRenderer.PipelineNeedsCapability`). 패스 하나를 빼고 그리면 그 효과가 그 백엔드에서만 사라진다.
         */
        PROPERTY()
        RenderPassCapability _requiredCapabilities{ RenderPassCapability::None };

        /**
         * @brief 백버퍼를 지우는 색입니다(화면 사각형 바깥 · 풀에 없는 출력, `FrameRenderState::_clearColor`). 화면 신호라 적은 값 그대로 쓴다(sRGB 를 풀지 않는다).
         * @details 어느 첨부의 클리어 색을 빌리지 않는다 — 그 첨부 이름이 없는 파이프라인이 앞 파이프라인의 색을 들었다(유니티 카메라 배경색 자리).
         */
        PROPERTY()
        float4 _backBufferClearColor{ 0.12f, 0.15f, 0.18f, 1.0f };

        /** @brief 그래프가 쓰는 임시 어태치먼트와 논리 어태치먼트입니다. */
        PROPERTY()
        vector<RenderPassAttachment> _listAttachment;

        /** @brief 뷰 그래프 노드(이름, 타입, 입력, 출력)입니다. 뷰(주 시점 · 추가 뷰)마다 다시 돈다. 타입은 `RenderPassTypeInfo::isViewPass` 이다. */
        PROPERTY()
        vector<RenderGraphPassDesc> _listPass;

        /**
         * @brief 프레임 그래프의 자원(서브시스템의 버퍼 · 히스토리)입니다. 프레임 패스의 입출력은 이 이름이다(첨부가 아니다).
         * @details `_listRenderFeatureRef` 의 자원이 읽을 때 앞에 합쳐진다. 이름은 첨부와 겹칠 수 없다(검증).
         */
        PROPERTY()
        vector<RenderGraphResourceDesc> _listResource;

        /**
         * @brief 프레임 그래프 노드입니다. 프레임에 한 번, 뷰 그래프보다 먼저 돌며 모든 뷰의 몫을 기록한다(컬링 · 라이트 그리드 · 깊이 히스토리 · 스키닝 등 — `RenderPassTypeInfo::isFramePass`).
         * @details 순서는 `_listResource` 이름의 읽기 · 쓰기가 정한다(뷰 그래프와 같은 규칙). 선언하지 않은 종류는 PSO 도 없고 돌지 않는다.
         *          `_listRenderFeatureRef` 의 프레임 패스가 읽을 때 앞에 합쳐진다(여러 파이프라인이 `engine/render/features/frame_compute.renderfeature.xml` 한 벌을 쓴다).
         */
        PROPERTY()
        vector<RenderGraphPassDesc> _listFramePass;

        /**
         * @brief 첨부 · 프레임 자원 · 프레임 패스를 가져올 RenderFeature XML 경로입니다(선택, 예: engine/render/features/default.renderfeature.xml).
         * @details 읽을 때 적은 순서대로 그 파일의 첨부 · 자원 · 프레임 패스를 이 파이프라인 목록 앞에 합친다(`RenderPipelineAsset::mergeRenderPassRefs`) — 렌더러는 합친 목록만 본다.
         *          읽지 못하면 로드 실패이고, 이름이 겹치면 검증 오류다. 열쇠는 원소의 글이다(`_base` 자식은 하나씩 더하고 `_op="Remove"` 로 지운다).
         */
        PROPERTY( InheritKey )
        vector<DataPath> _listRenderFeatureRef;

        /**
         * @brief 모듈 확장이 패스 프로그램(`ExtensionProgramDesc::_shaderPath`)으로 쓸 수 있는 셰이더 경로입니다(ExtensionRenderPass).
         * @details 모듈이 런타임에 고르는 셰이더는 쿠커가 미리 구워 두어야 하므로(Shipping 은 PSO 를 컴파일하지 못한다) 데이터로 선언한다. 쿠커는 각 경로의 VS · PS 를 define 없이
         *          굽고, 런타임은 여기 없는 경로를 요청한 모듈 패스를 오류로 막는다.
         */
        PROPERTY()
        vector<AssetRef<ShaderSourceAsset>> _listExtensionShader;

        /**
         * @brief 이 파이프라인이 일부러 그리지 않는 기능입니다(포워드의 SSR, 모바일의 AO처럼 패스를 두지 않은 것).
         * @details 기능(`RenderPipelineFeature`)마다 그 패스가 있거나 여기 적혀야 한다. 둘 다 없으면 쿠킹 오류이고(`RenderPipelineAsset::findUndeclaredFeature`), 패스가 있는데 적혀 있으면 로드 오류다.
         *          그래서 새 효과를 디퍼드에만 넣으면 다른 파일이 모두 답할 때까지 쿠킹이 멈춘다. `_base` 자식은 하나씩 더하고 `_op="Remove"` 로 지운다.
         *          유니티 URP 렌더러 에셋의 Renderer Feature 목록, 언리얼 모바일 렌더러의 기능별 지원 표(r.Mobile.*)를 파일마다 한 칸에 적는 자리다.
         */
        PROPERTY( InheritKey )
        vector<RenderPipelineFeature> _listUnsupportedFeature;

        /** @brief 이름이 @p name 인 첨부입니다. 없으면 nullptr 입니다. 첨부 번호가 필요하면 `findAttachmentIndex` 를 쓴다. */
        [[nodiscard]] const RenderPassAttachment* findAttachment( const hashed_string& name ) const;
        /** @brief 이름이 @p name 인 첨부의 번호(`_listAttachment` 자리)입니다. 선언하지 않은 이름(스왑체인)이면 비어 있습니다. */
        [[nodiscard]] optional<uint32> findAttachmentIndex( const hashed_string& name ) const;
    };

    /**
     * @class RenderPipelineAsset
     * @brief RenderPipelineDesc XML 을 읽고 쓰며 FrameRenderer 에 그래프 패스를 제공합니다.
     */
    class SW_API RenderPipelineAsset
    {
    public:
        /**
         * @brief 이 에셋 종류입니다 — `pipelines/` 폴더의 XML(접미사로 가르지 않는 데이터 파일). 공유 캐시(`SharedAssetCache<RenderPipelineAsset>`)가 경로마다 한 벌을 나눈다.
         * @details 캐시에 있으므로 에디터 핫 리로드(데이터 XML 의 "쥔 캐시가 다시 읽기" 길)가 고친 파일과 `_base` 자식을 다시 읽고, 렌더러는 다시 읽기 횟수를 보고 다시 고른다
         *          (`FrameRendererSubsystem::refreshReloadedPipeline`). 유니티 Render Pipeline Asset 이 에디터에서 바로 반영되는 자리다.
         */
        static constexpr AssetTypeDesc kAssetType = AssetTypeDesc::makeDataFile( "RenderPipeline", AssetTypeDesc::PathRule{ {}, "/pipelines/", ".xml" }, {} );

        /** @brief 빈 파이프라인 서술로 만듭니다. */
        RenderPipelineAsset() = default;

        /** @brief 복사를 금지합니다. */
        RenderPipelineAsset( const RenderPipelineAsset& ) = delete;
        /** @brief 대입을 금지합니다. */
        RenderPipelineAsset& operator=( const RenderPipelineAsset& ) = delete;

        /** @brief 에셋 id 에서 파이프라인을 로드합니다. 지금 읽는 형식은 XML 뿐이라 다른 @p format 은 오류입니다. 실패하면 서술은 부르기 전 그대로입니다(새 에셋에서 읽고 검사까지 끝낸 뒤에만 옮긴다). */
        [[nodiscard]] bool load( const AssetID& assetID, SerializeFormat format );
        /**
         * @brief 디스크 파일에서 파이프라인 XML 을 로드합니다. 팩을 보지 않습니다(`ReflectedXMLFile::loadDescFromDiskFile`).
         * @details 소스 트리를 디스크로 훑은 쿠커 · 테스트용입니다 — 콘텐츠 루트 안 절대 경로를 `load` 에 넣으면 팩 전용 구성이 거절합니다.
         */
        [[nodiscard]] bool loadFromFile( const AbsolutePath& diskPath );
        /** @brief 파이프라인 디스크립터를 반환합니다. */
        const RenderPipelineDesc& getDesc() const { return _desc; }
        /**
         * @brief 서술을 @p desc 로 바꾸고 종류 조회 표(`findUniquePass` · `hasPass` · `hasFramePass` · `findTonemapPass` · `findTemporalJitterPass` · `findDeferredTilePass`)를 다시 짓습니다.
         * @details 서술을 밖에서 고치는 길은 이것 하나다 — 고칠 수 있는 참조를 내주면 패스 목록이 바뀌어도 조회 표가 옛 번호를 가리킨다.
         */
        void replaceDesc( RenderPipelineDesc desc );

        /**
         * @brief 로드한 서술의 해석 값(`_resolved*`)을 채우고, 스스로 모순이 없는지 검사해 문제 수를 반환합니다.
         * @details 셰이딩 방식과 패스 구성, 패스의 렌더 상태 조합, 패스의 첨부 해석, 입출력이 선언된 첨부를
         *          가리키는지, 첨부 포맷 표기가 RHIFormat 으로 읽히는지, 뎁스 첨부가 실재하는 뎁스 포맷인지,
         *          컬러 출력 개수가 한계 안인지, 지오메트리 패스에 컬러 출력이 있는지, 풀스크린 패스의 입력이 타입의 계약(`RenderPassInputSignature`)과
         *          맞는지를 봅니다. 여기서 못 잡은 불일치는 런타임에 조용히 어긋나거나 GPU 를 죽입니다.
         * @return 발견한 문제 수 (0 이면 정상). 파일에서 읽을 때(`load` · `loadFromFile`)는 하나라도 있으면 로드가 실패한다 —
         *         그래서 렌더러는 선언하지 않은 첨부를 만나지 않는다(코드가 이름 · 포맷을 짐작하지 않는다).
         */
        [[nodiscard]] uint32 validate( string_view sourcePath );

        /**
         * @brief 능력 @p caps 의 장치에 없는, 이 파이프라인이 밝힌(`RenderPipelineDesc::_requiredCapabilities`) 능력입니다. None 이면 이 장치에서 모든 패스가 돈다.
         * @details 렌더러는 장치 값으로, 테스트는 백엔드 정적 표(`RHIBackendInfoTable`)로 부른다.
         */
        [[nodiscard]] RenderPassCapability findUnsupportedCapabilities( const RHICapabilities& caps ) const;

        /**
         * @brief 이 파이프라인이 프레임 패스 @p type 을 선언했는지입니다(조회 표 한 칸을 읽는다 — 프레임마다 패스마다 부른다). 선언하지 않은 종류의 일(컬링이 채울 간접 인자 · GPU 라이트 그리드 · 스킨 결과 · 볼륨 안개 등)은
         *        준비 단계부터 하지 않는다 — 채우는 패스가 없는 버퍼를 읽게 두지 않는다.
         */
        bool hasFramePass( RenderPassTypeKey type ) const;
        /** @brief 이 파이프라인이 종류 @p type 의 뷰 패스를 하나라도 선언했는지입니다(있는지만 묻는다 — 여러 번 둘 수 있는 종류도 된다). */
        bool hasPass( RenderPassTypeKey type ) const;
        /** @brief 이 파이프라인이 게임이 요구한 기능 @p feature 를 받는지입니다. 기능마다 그것을 그리는 패스가 있는지로 답한다(따로 적는 선언이 없어 패스 구성과 어긋나지 않는다). */
        bool supportsFeature( RenderPipelineFeature feature ) const;
        /// @brief `findMissingMaterialPass` 가 "장면 색을 그리는 패스가 없다" 를 알리는 글입니다(define 이름과 겹치지 않는다).
        static constexpr const utf8* kMissingSceneColorPass = "scene color pass";
        /**
         * @brief 이 파이프라인이 define 목록 @p listMaterialDefine 의 머티리얼에서 그리지 못하는 것입니다. 모두 그리면 nullptr 입니다.
         * @details 장면 색 패스(뷰 모드를 받는 메시 패스: 불투명 · 반투명 · 포워드 전용) 가운데 이 머티리얼의 블렌드 목록을 그리고 거르기가 받는 것이 없으면 `kMissingSceneColorPass` 다.
         *          디퍼드 G버퍼가 뺀 포워드 전용 머티리얼, 반투명 패스가 없는 파이프라인의 유리가 그렇다. 기능 패스(장면 색 패스가 아니면서 define 을 요구하는 메시 패스 종류: 외곽선 · 왜곡)의
         *          define 이 있는데 그 define 을 요구하는 패스가 없으면 그 define 을 돌려준다. 런타임은 그 기능을 조용히 빼고 그리므로 쿠커가 배포 계열 파이프라인마다 묻는다.
         *          판정은 드로우 루프와 같은 거르기(`RenderGraphPassDesc::_resolvedMaterialFilter`)다. 언리얼은 머티리얼 사용 깃발로 셰이더 맵을 거를 뿐 파이프라인에 그 패스가 있는지는 묻지 않는다.
         */
        [[nodiscard]] const utf8* findMissingMaterialPass( const vector<string>& listMaterialDefine ) const;
        /**
         * @brief 패스도 없고 `_listUnsupportedFeature` 에도 적히지 않은 첫 기능입니다. 모든 기능에 답했으면 비어 있습니다.
         * @details 셰이더 쿠커가 콘텐츠의 파이프라인 파일마다 묻고 하나라도 있으면 쿠킹을 멈춘다. 로드 검증에 넣지 않은 까닭은 테스트 · 도구가 패스 몇 개짜리 파일을 읽기 때문이다.
         *          셰이딩 방식 Custom 은 패스 구성을 검사하지 않으므로 묻지 않는다(빈 값).
         */
        [[nodiscard]] optional<RenderPipelineFeature> findUndeclaredFeature() const;
        /** @brief 이 파일이 기능 @p feature 를 일부러 뺐다고 적었는지입니다(`RenderPipelineDesc::_listUnsupportedFeature`). 씬 쿠킹은 층에 켜고 끄는 칸이 없는 기능을 이 선언으로 통과시킨다. */
        [[nodiscard]] bool isDeclaredUnsupported( RenderPipelineFeature feature ) const;
        /**
         * @brief 이 파이프라인이 보기 모드 @p viewMode 를 그릴 수 있는지입니다. 보기 모드 표의 요구 패스(`RenderViewModeInfo::_requiredPass`)가 화면 버퍼(`_screenBuffer`)의 첨부를 입력으로 거는지로 답한다.
         * @details 장치 능력(와이어프레임 채우기)은 보지 않는다(`FrameRenderer::supportsViewMode` 가 더한다). 에디터 콤보가 이 답으로 항목을 끈다.
         */
        bool supportsViewMode( RenderViewMode viewMode ) const;
        /**
         * @brief 종류 @p type 의 뷰 패스 하나입니다. 없으면 nullptr 입니다. 여러 번 둘 수 있는 종류(`RenderPassTypeInfo::isRepeatableViewPass`)는 오류를 남기고 nullptr 이다 — 그 종류는 패스 서술 · 이름으로 고른다.
         * @details 종류 하나의 상태를 쥐는 실행(조명 타일 · 톤맵 · 입자 원본 · 출력 PSO)이 쓴다. 로드 검증의 차례에 기대지 않는다 — 같은 종류가 둘이면 여기서도 오류를 남기고 nullptr 이다.
         *          표에 없는 종류 이름은 오류로 멈춘다(`RenderPassTypeInfo::find`).
         */
        const RenderGraphPassDesc* findUniquePass( RenderPassTypeKey type ) const;
        /**
         * @brief 내부 슬롯 @p slotInfo 가 대신 그리는 패스(`RenderPassTypeInfo::getTargetSourceType`)의 서술입니다. 대신 그리는 슬롯이 아니거나 이 파이프라인이 그 패스를 선언하지 않았으면 nullptr 입니다.
         * @details 슬롯의 PSO(`FramePSOManager`)와 그 위의 머티리얼 변형(`MaterialPSOVariantManager`)이 같은 서술을 쓴다.
         */
        const RenderGraphPassDesc* findReplacedPass( const RenderPassTypeInfo& slotInfo ) const;
        /**
         * @brief 그림자 패스(`Shadow`) 가운데 깊이 첨부의 역할이 @p depthRole(`RenderGraphPassDesc::_resolvedDepthRole`)인 패스 하나입니다(방향광 = ShadowMap, 점광 · 스폿 = LocalShadowMap).
         *        없으면 nullptr 이고, 둘이면 오류를 남기고 nullptr 이다. 그림자는 여러 번 둘 수 있는 종류라 종류로 찾지 않고 이 역할 칸으로 고른다.
         */
        const RenderGraphPassDesc* findShadowPassByDepthRole( EngineTextureRole depthRole ) const;
        /** @brief 출력 해상도 공간 첨부가 하나라도 있으면 true 입니다(없는 파이프라인 · 2D 는 렌더 공간과 출력 공간이 늘 같다). 서술이 바뀔 때 한 번 센다. */
        bool hasOutputSpaceAttachment() const { return _lookup._bHasOutputSpaceAttachment; }
        /** @brief 자리 @p location 을 맡는 후처리 머티리얼 패스 하나입니다(자리마다 패스는 하나 — 검증 3-8). 없으면 nullptr 이고, 둘이면 오류를 남기고 nullptr 이다. */
        const RenderGraphPassDesc* findPostProcessMaterialPass( PostProcessBlendableLocation location ) const;
        /**
         * @brief 톤맵하는 뷰 패스(`RenderGraphPassDesc::usesTonemap` — 톤맵하는 Tonemap 또는 후처리 체인 Present) 하나입니다. 없으면 nullptr 이다. 둘이면 로드 오류(`PassTonemapsTwice`)이고 여기서도 nullptr 이다.
         * @details 자동 노출 기록을 읽고 쓰는 패스 · 업스케일 자리가 이 답 하나를 본다.
         */
        const RenderGraphPassDesc* findTonemapPass() const;
        /**
         * @brief 시간 누적의 기준 패스(`RenderGraphPassDesc::_bTemporalJitter`) 하나입니다. 없으면 nullptr 이다. 둘이면 로드 오류(`PassTemporalJitterTwice`)이고 여기서도 nullptr 이다.
         * @details 투영 지터와 TAA 기록 질의가 이 답을 본다(패스 종류를 보지 않는다).
         */
        const RenderGraphPassDesc* findTemporalJitterPass() const;
        /**
         * @brief 디퍼드 조명을 타일 분류로 그리는 뷰 패스(`RenderPassTypeInfo::usesDeferredTiles` — 종류의 줄이 타일 목록 자원을 쓴다) 하나입니다. 없으면 nullptr 이고, 둘이면 오류를 남기고 nullptr 이다.
         * @details 타일 PSO 표 · 타일 버퍼 등록 · 타일 수 산정이 이 답 하나를 본다(종류 이름을 견주지 않는다). 쿠커는 같은 칸으로 타일 변형을 굽는다.
         */
        const RenderGraphPassDesc* findDeferredTilePass() const;
        /**
         * @brief 후처리가 시작하는 뷰 패스의 번호입니다 — 씬 메시를 그리는 마지막 패스 뒤에서 처음 나오는 끌 수 있는 효과 또는 출력 패스다. 없으면 패스 수입니다.
         * @details 모듈 확장 패스의 `ExtensionInjectionPoint::PrePostProcess` 자리다. 끌 수 있는 효과만 보면 조명 앞의 SSAO · 접촉 그림자(깊이 프리패스 포워드 · 디퍼드)가 먼저 걸려,
         *          모듈이 장면 색에 그린 것을 뒤의 조명 · 불투명 패스가 덮는다.
         */
        [[nodiscard]] size_t findPostProcessStart() const;
        /**
         * @brief 프레임 패스 @p pass 의 접근 목록입니다(`RenderGraph::addPass` 의 접근 판). 규칙: 입력 = 읽기(SRV), 출력 = 버퍼면 UAV · 텍스처(`_viewable`)면 렌더 타깃,
         *        `_listIndirectArgument` · `_listCopySource` · `_listCopyDestination` = 간접 인자 · 복사 원본 · 복사 대상. 한 이름이 두 번 오지 않음은 로드 검증이 보증한다.
         */
        vector<RenderGraphResourceAccess> makeFramePassAccesses( const RenderGraphPassDesc& pass ) const;

    private:
        /** @brief `_listRenderFeatureRef` 의 첨부 · 자원 · 프레임 패스를 이 파이프라인 목록 앞에 합칩니다. 렌더 패스 파일을 읽지 못하면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool mergeRenderPassRefs( string_view sourcePath );
        /**
         * @brief 읽기 입구 둘(에셋 id · 디스크 파일)이 같이 쓰는 끝 처리입니다(첨부 합치기 · 검사 · 로그). 문제가 있으면 false 입니다.
         * @details 입구는 임시 에셋에서 읽고 이 처리까지 마친 뒤에만 `_desc` 를 옮긴다. 합치기 · 검사가 서술을 고치므로 실패한 읽기가 반쯤 고친 서술을 남기지 않게 한다.
         *          `ReflectedXMLFile::loadAsset` 에 올리지 않는 까닭: 읽는 것은 이 에셋이 아니라 칸 `_desc`(에셋 종류가 아닌 desc)이고, 이 에셋은 복사 · 대입을 막아
         *          `loadAsset` 의 비우기(`TAsset{}` 대입)를 받지 못한다. 저장 · 자식 저장(`saveDescAsChild`)이 desc 를 글 그대로 읽어야 하므로 desc 에도 `postLoad` 를 두지 않는다.
         */
        [[nodiscard]] bool finishLoad( string_view sourcePath );
        /** @brief 임시 에셋 @p staged 의 서술과 조회 표를 옮겨 받습니다(`load` · `loadFromFile`의 끝). */
        void applyStaged( RenderPipelineAsset& staged );

        /** @brief 패스 목록에서 같은 조건을 만족하는 패스의 수와 첫 번호입니다. 조회가 목록을 훑지 않고 이 칸 하나를 읽는다. */
        struct PassSlot
        {
            uint32 _count{ 0 };
            uint32 _firstIndex{ 0 };

            void add( size_t passIndex )
            {
                if ( _count == 0 )
                    _firstIndex = static_cast<uint32>( passIndex );
                ++_count;
            }
        };
        /** @brief 패스 목록으로 짓는 조회 표 묶음입니다. 서술이 바뀔 때 통째로 새로 지어(`rebuildPassSlots`) 표 하나만 옛 번호를 쥐는 일이 없다. */
        struct PassLookup
        {
            vector<PassSlot>                                  _listTypeSlot;                                                              ///< 뷰 패스 종류마다(번호는 종류 표의 줄 번호 `RenderPassTypeInfo::getIndex`, `_listPass`). 길이는 표의 줄 수다(`rebuildPassSlots`)
            vector<PassSlot>                                  _listFrameTypeSlot;                                                         ///< 프레임 패스 종류마다(`_listFramePass`). 종류는 한 번만 선언할 수 있다(검증 `FramePassTypeDuplicated`)
            PassSlot                                          _arrShadowDepthRoleSlot[static_cast<size_t>( EngineTextureRole::Count )]{}; ///< 그림자 패스를 깊이 첨부의 역할(`_resolvedDepthRole`)마다. 해석 값이라 `validate` 가 해석 뒤에 다시 짓는다
            EnumArray<PostProcessBlendableLocation, PassSlot> _arrBlendableSlot;                                                          ///< 후처리 머티리얼 패스(`PostProcessMaterial`)를 자리(`_blendableLocation`)마다
            bool                                              _bHasOutputSpaceAttachment{ false };                                        ///< 출력 해상도 공간(`RenderResolutionSpace::Output`) 첨부가 하나라도 있다
            PassSlot                                          _tonemapSlot;                                                               ///< `RenderGraphPassDesc::usesTonemap` 인 뷰 패스
            PassSlot                                          _temporalJitterSlot;                                                        ///< `RenderGraphPassDesc::_bTemporalJitter` 인 뷰 패스
            PassSlot                                          _deferredTileSlot;                                                          ///< 종류가 `RenderPassTypeInfo::usesDeferredTiles` 인 뷰 패스

            /** @brief 종류 @p type 의 칸입니다. 표를 아직 짓지 않은 에셋(읽기 전)은 빈 칸입니다. */
            static PassSlot getTypeSlot( const vector<PassSlot>& listSlot, const RenderPassTypeInfo& type )
            {
                return type.getIndex() < listSlot.size() ? listSlot[type.getIndex()] : PassSlot{};
            }
        };
        /** @brief @p slot 의 패스 하나입니다. 없으면 nullptr 이고, 둘 이상이면 오류를 남기고 nullptr 입니다(로드 검증의 차례에 기대지 않는다). @p pWhat 은 오류 글의 패스 설명입니다. */
        const RenderGraphPassDesc* findSlotPass( const PassSlot& slot, const utf8* pWhat ) const;
        /** @brief `_desc` 의 패스 목록으로 조회 표를 짓습니다. 서술이 바뀌는 자리(`validate` · `replaceDesc`)가 부른다. */
        void rebuildPassSlots();

        // 규칙 검사 단계(RenderPipelineAssetRules.cpp)입니다. `validate` 가 해석 사이사이에 이 차례로 부르고, 저마다 찾은 문제를 오류 로그로 남기고 그 수를 돌려준다. 서술은 해석 단계만 고친다.
        /** @brief 0) 패스가 적은 종류 이름이 종류 표에 있는지 봅니다. 하나라도 없으면 `validate` 가 뒤 단계를 돌리지 않는다. */
        [[nodiscard]] uint32 validatePassTypesKnown( string_view sourcePath ) const;
        /** @brief 1) 패스 해석 앞의 규칙입니다(첨부 역할만 풀려 있다) — 첨부 · 셰이딩 방식 · 패스 이름 · 종류 · 퍼뮤테이션. */
        [[nodiscard]] uint32 validateDeclarations( string_view sourcePath ) const;
        /** @brief 2 ~ 3) 패스 해석 값(`_resolved*`)을 읽는 규칙입니다. */
        [[nodiscard]] uint32 validateResolvedPasses( string_view sourcePath ) const;
        /** @brief 4) 뷰 그래프 · 프레임 그래프를 서술만으로 한 번 컴파일해 봅니다. 앞 단계의 문제가 없을 때만 부른다. */
        [[nodiscard]] uint32 validateGraphsCompile( string_view sourcePath ) const;
        /** @brief 2-0a) 뷰 패스 종류 · 톤맵하는 패스가 한 번인지 봅니다. 첫 패스 번호는 조회 표가 쥔 것을 쓴다(`validate` 가 표를 먼저 짓는다). 문제 수를 돌려줍니다. */
        [[nodiscard]] uint32 validatePassTypesUnique( string_view sourcePath ) const;

    private:
        RenderPipelineDesc _desc;
        PassLookup         _lookup;
    };

    SW_DECLARE_SHARED_ASSET_CACHE( SW_API_EXTERN_TEMPLATE, RenderPipelineAsset );

    // ------------------------------------------------------------------------------
    // RenderFeatureDesc — 렌더 기능 XML(여러 파이프라인이 함께 쓰는 묶음)의 서술입니다. 읽기는 `RenderPipelineAsset::mergeRenderPassRefs` 한 곳이다.
    // ------------------------------------------------------------------------------
} // namespace sw
