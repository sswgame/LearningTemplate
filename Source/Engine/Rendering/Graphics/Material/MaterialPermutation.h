/**
 * @file MaterialPermutation.h
 * @brief 머티리얼 퍼뮤테이션입니다. 셰이더 define 이름, 정적 스위치 · 멀티 컴파일 · 용도의 서술(묶음 `MaterialPermutationDef` 는 MaterialDef.h), define 목록과 그 해시, 퍼뮤테이션이 바뀐 세대를 담당합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/BitUtil.h"

#include "Engine/Base/EngineMinimal.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct MaterialDef;
    struct MaterialProperty;
    enum class MaterialSurfaceModel : uint8;
    // 값으로 넘기는 선언만 쓴다. 패스 서술 · 프레임 헤더가 이 헤더를 끌어도 설정 열거 헤더는 따라오지 않는다(열거 값을 쓰는 `MaterialPermutationDef` 는 MaterialDef.h).
    enum class MaterialQualityLevel : uint8;

    /**
     * @brief 머티리얼 표지의 이름 머리입니다. 이 머리로 시작하는 define 은 패스 거르기(`MaterialPassFilter`)와 렌더러만 읽는 표지이고 셰이더 컴파일 define 에 들지 않습니다(`MaterialPermutation::isMaterialTag`).
     * @details 유니티의 패스 · 머티리얼 태그(`LightMode` · `Material.SetOverrideTag`)가 키워드와 따로인 것과 같다(기억에 의존한 비교). 표지도 머티리얼 define 목록에 실려 배치를 가른다
     *          (패스는 배치 단위로 거른다). 컴파일 요청과 PSO 키에는 없어 표지만 다른 머티리얼이 같은 셰이더 변형과 PSO 객체(`GPUShaderPermutation::_psoHash`)를 쓴다.
     *          셰이더는 표지를 볼 수 없다 — 셰이더가 읽는 값은 이 머리 없이 적는다. `.material` 은 표지를 define 과 같은 칸(`_alwaysDefines` · 스위치의 `keyword`)에 적는다.
     */
    inline constexpr const utf8* kMaterialTagPrefix = "MATERIAL_TAG_";

    /**
     * @brief G버퍼로 나타낼 수 없는 셰이딩의 머티리얼 define 입니다. G버퍼 패스가 그 배치를 빼고 `ForwardOnlyOpaque` 패스가 포워드로 그립니다.
     * @details 포워드 전용 표면 모델(`MaterialSurfaceModel` — 툰 · 머리카락 · 자체 조명)은 모델이 이 define 을 낸다. G버퍼에 담길 수 있는 모델이어도 칸이 모자라는
     *          갈래(겹친 엽 — appearance_lit.hlsl)는 `.material` 의 `_alwaysDefines` 에 직접 적는다. 유니티 URP 디퍼드의 `UniversalForwardOnly` 와 같다.
     */
    inline constexpr const utf8* kMaterialForwardOnlyDefine = "MATERIAL_FORWARD_ONLY";

    /** @brief `alphaMode="Mask"` 머티리얼의 define 입니다. 깊이 패스(그림자, 깊이 프리패스)도 머티리얼 셰이더로 그려 같은 형태로 오립니다(`RenderPassTypeInfo::usesMaterialShaderForDepth`). 머티리얼 XML 에 직접 적지 않습니다(읽기 오류). */
    inline constexpr const utf8* kMaterialAlphaCutoffDefine = "MATERIAL_ALPHA_CUTOFF";
    /// @brief 머티리얼 변형의 텍스처 칸 수 define 의 이름입니다(`MATERIAL_TEXTURE_COUNT=N`, `Material::getTextureSlotCount`). 에뮬(DX11 · GL · 웹) 셰이더가 이 칸만 읽는다.
    inline constexpr const utf8* kMaterialTextureCountDefine = "MATERIAL_TEXTURE_COUNT";
    /**
     * @brief 화면 왜곡을 그리는 머티리얼의 define 입니다(`.material` 의 `_alwaysDefines`). 왜곡 누적 패스는 이것이 있는 반투명 배치만 그린다(패스 종류 표의 `_requiredMaterialDefine` — `RenderPassTypeInfo::getDefaultMaterialFilter`).
     * @details 이 define 을 적는 머티리얼의 셰이더는 왜곡 훅을 정의한다(`SW_MATERIAL_CUSTOM_DISTORTION` — 없으면 material_shader.hlsli 의 `#error`). 본보기는 engine/shaders/surface/distortion.hlsl 이다.
     *          VFX 메시 입자는 방출기의 메시 머티리얼이 이 머티리얼이면 같은 길로 왜곡을 그린다.
     */
    inline constexpr const utf8* kMaterialDistortionDefine = "MATERIAL_DISTORTION";
    /**
     * @brief 그리는 순서와 무관하게 섞는 반투명 머티리얼의 표지입니다(`.material` 의 `_alwaysDefines`). 서로 겹치거나 뚫는 유리 · 연기처럼 정렬로 풀 수 없는 것에 쓴다.
     * @details `WeightedTransparent` 패스가 있는 파이프라인은 이 배치를 그 패스로 누적하고 정렬 반투명 패스에서 뺀다. 없는 파이프라인은 정렬 반투명으로 그린다.
     */
    inline constexpr const utf8* kMaterialOrderIndependentDefine = "MATERIAL_TAG_ORDER_INDEPENDENT";
    /**
     * @brief 메시 외곽선 패스가 그리는 불투명 배치의 머티리얼 표지입니다. 퍼뮤테이션에 이것이 없는 배치는 그 패스에서 빠집니다.
     * @details 머티리얼의 정적 스위치(`Outline`)가 켭니다. 외곽선을 아는 셰이더만 이 스위치를 가지므로 다른 셰이더가 외곽선 define 으로
     *          그려질 일이 없습니다(언리얼이 메시 패스 프로세서에서 머티리얼의 성질로 드로우를 거르는 것에 해당합니다).
     */
    inline constexpr const utf8* kMaterialOutlineDefine = "MATERIAL_TAG_OUTLINE";
    /** @brief 그림자를 드리우지 않는 머티리얼의 표지입니다. 그림자 패스의 머티리얼 거르기(`RenderPassTypeInfo::getDefaultMaterialFilter`)가 그 배치를 뺍니다. */
    inline constexpr const utf8* kMaterialShadowCastOffDefine = "MATERIAL_TAG_SHADOW_CAST_OFF";
    /** @brief 정점 셰이더가 정점을 옮기는 머티리얼(바람)의 define 입니다. 깊이 패스(그림자 · 깊이 프리패스)도 머티리얼 셰이더로 그린다(`RenderPassTypeInfo::usesMaterialShaderForDepth`). */
    inline constexpr const utf8* kMaterialVertexDeformDefine = "MATERIAL_VERTEX_DEFORM";
    /**
     * @brief 높이 맵으로 표면을 노멀 방향으로 옮기는 머티리얼(`material_displacement.hlsli`)의 define 입니다. 그 배치는 헐 · 도메인 스테이지가 붙은 변형 PSO 로 그린다.
     * @details 깊이 패스(그림자 · 깊이 프리패스)도 머티리얼 셰이더로 같은 변위를 그린다(`RenderPassTypeInfo::usesMaterialShaderForDepth`) — 패스 셰이더로 그리면 윤곽이 평면으로 남는다.
     *          테셀레이션이 없는 백엔드(`RHICapabilities::_bMaterialTessellation`)에서는 변형을 만들지 않고 오류를 남긴다 — 평면으로 대신 그리지 않는다.
     */
    inline constexpr const utf8* kMaterialDisplacementDefine = "MATERIAL_DISPLACEMENT";
    /// @brief 메시 표면 영역의 define 입니다. 후처리 영역과 함께 적지 않습니다(읽기 오류).
    inline constexpr const utf8* kMaterialDomainSurfaceDefine = "MATERIAL_DOMAIN_SURFACE";
    /**
     * @brief 후처리 머티리얼(PostProcess 영역)의 define 입니다(`.material` 의 `_alwaysDefines`). 메시에 붙이지 않고 블렌더블 목록에 넣는 머티리얼이다.
     * @details 게임 스레드가 블렌더블을 풀 때 이 define 이 없는 머티리얼은 오류로 거절하고(`PostProcessMaterialManager`), 쿠커는 메시 패스 변형을 굽지 않는다(풀스크린 VS · PS 한 벌만).
     *          메시 패스의 기능(왜곡 · 외곽선 · 변형 · 변위 · 굴절 · 반투명)과 함께 적지 않는다(읽기 오류 — 그려지지 않는 기능이다). 언리얼 Material Domain = Post Process 와 같다.
     */
    inline constexpr const utf8* kMaterialDomainPostProcessDefine = "MATERIAL_DOMAIN_POST_PROCESS";
    /// @brief 장면 색 사본을 굴절해 읽는 머티리얼의 define 입니다. 렌더러가 굴절 배치를 가른다(`GPUScene::hasRefractionBatches`, scene_refraction.hlsli 를 쓰는 셰이더: 물 · 외형 유리).
    inline constexpr const utf8* kMaterialRefractionDefine = "MATERIAL_REFRACTION";
    /// @brief 반투명 블렌드 define 입니다 — `alphaMode="Blend"` 와 함께 움직인다(하나만 있으면 알파가 새거나 불투명 목록에서 섞인다).
    inline constexpr const utf8* kMaterialTranslucentDefine = "MATERIAL_BLEND_TRANSLUCENT";
    /// @brief 변위 머티리얼이 높이를 읽는 텍스처 프로퍼티의 이름입니다(`MATERIAL_DISPLACEMENT` 의 필수 입력).
    inline constexpr const utf8* kMaterialDisplacementMapProperty = "_displacementMap";
    /** @brief `twoSidedLighting="true"` 머티리얼의 define 입니다. 셰이더가 뒷면 노멀을 뒤집습니다. 머티리얼 XML 에 직접 적지 않습니다(읽기 오류). */
    inline constexpr const utf8* kMaterialTwoSidedDefine = "MATERIAL_TWO_SIDED";
    /**
     * @brief 반투명의 블렌드 상태(`blendPreset` · `_listBlendTarget`)가 내는 define 셋입니다. 셰이더가 안개의 산란을 얼마나 더할지 고릅니다(`SceneFog::applyToSurface`, sky/scene_fog.hlsli).
     * @details 곧은 알파(기본)는 define 이 없습니다. 머티리얼 XML 에 직접 적지 않습니다(읽기 오류).
     */
    inline constexpr const utf8* kMaterialBlendAdditiveDefine      = "MATERIAL_BLEND_ADDITIVE";
    inline constexpr const utf8* kMaterialBlendMultiplyDefine      = "MATERIAL_BLEND_MULTIPLY";
    inline constexpr const utf8* kMaterialBlendPremultipliedDefine = "MATERIAL_BLEND_PREMULTIPLIED";
    /**
     * @brief 큰 정적 메시를 meshlet 단위로 컬링하는 머티리얼의 표지입니다(`GPUMeshletCulling`). `.material` 의 `_alwaysDefines` 에 적습니다.
     * @details 컬링은 정점 버퍼의 위치로 만든 경계 · 원뿔을 쓰므로 정점을 옮기거나 뒷면을 그리는 머티리얼에는 켤 수 없습니다(읽기 오류).
     */
    inline constexpr const utf8* kMaterialMeshletCullingDefine = "MATERIAL_TAG_MESHLET_CULLING";
    /**
     * @brief 셰이더가 머티리얼 품질(`MATERIAL_QUALITY`)로 갈래를 고르는 머티리얼의 define 입니다(`.material` 의 `_alwaysDefines`). 이것이 있는 머티리얼만 품질 define 을 받고 품질 단계마다 변형을 굽는다.
     * @details 언리얼이 Quality Switch 노드가 있는 머티리얼만 품질 단계마다 셰이더 맵을 따로 두는 것과 같다. 모든 머티리얼에 품질 define 을 얹으면 읽지 않는 셰이더(대부분)도
     *          요청 · 바이너리 · PSO 가 단계 수만큼 는다(컴파일할 글은 같다). 품질을 읽는 셰이더는 이 define 이 없는 머티리얼 컴파일을 `#error` 로 멈춘다(pbr_lit.hlsl · water.hlsl).
     */
    inline constexpr const utf8* kMaterialQualitySwitchDefine = "MATERIAL_QUALITY_SWITCH";

    /// @brief 머티리얼 사용 플래그 종류입니다.
    ENUM( Flags )
    enum class MaterialUsageFlags : uint16
    {
        None          = 0,
        StaticMesh    = BitUtil::bit( 0 ),
        SkeletalMesh  = BitUtil::bit( 1 ),
        Instanced     = BitUtil::bit( 2 ),
        Particles     = BitUtil::bit( 3 ),
        Decal         = BitUtil::bit( 4 ),
        UI            = BitUtil::bit( 5 ),
        PostProcess   = BitUtil::bit( 6 ),
        LightFunction = BitUtil::bit( 7 ),
        MorphTargets  = BitUtil::bit( 8 ),
        SplineMesh    = BitUtil::bit( 9 ),
    };

    /**
     * @struct MaterialPassFilter
     * @brief 패스가 그릴 머티리얼을 define 으로 고르는 조건입니다(유니티 Pass Tag `LightMode` 와 렌더러의 `ShaderTagId` 목록, 언리얼 `FMeshPassProcessor` 의 머티리얼 거르기 자리).
     * @details 필수 define 이 있으면 머티리얼 define 목록에 있어야 하고, 제외 define 이 있으면 없어야 한다. 둘 다 비면 모든 배치를 그린다. 있고 없음은 이름으로 본다(`MaterialPermutation::hasDefineName`).
     *          파이프라인 패스 서술이 적고(`RenderGraphPassDesc::_requiredMaterialDefine`), 비운 칸은 패스 종류 표의 값이다. 드로우 루프 · 머티리얼 PSO 변형 · 셰이더 쿠커가
     *          이 판정 하나를 본다 — 셋이 갈리면 쿠킹하지 않은 변형을 런타임이 찾는다.
     */
    struct MaterialPassFilter
    {
        string _requiredDefine; ///< 머티리얼에 있어야 하는 define(비면 묻지 않는다)
        string _excludedDefine; ///< 머티리얼에 없어야 하는 define(비면 묻지 않는다)

        /** @brief 거르지 않는 조건(모든 배치를 그린다)이면 true 입니다. */
        [[nodiscard]] bool isEmpty() const { return _requiredDefine.empty() && _excludedDefine.empty(); }
        /** @brief 이 조건의 패스가 define 목록 @p pListMaterialDefine 의 배치를 그리면 true 입니다. nullptr 은 머티리얼이 없는 배치다(필수 define 이 있으면 빠진다). 후처리 영역 머티리얼은 조건과 상관없이 false 입니다. */
        [[nodiscard]] SW_API bool shouldDraw( const vector<string>* pListMaterialDefine ) const;
        [[nodiscard]] bool        operator==( const MaterialPassFilter& other ) const { return _requiredDefine == other._requiredDefine && _excludedDefine == other._excludedDefine; }
        [[nodiscard]] bool        operator!=( const MaterialPassFilter& other ) const { return ( *this == other ) == false; }
    };

    /**
     * @brief 정적 스위치입니다(켜면 셰이더 define 이 추가됩니다). 기본은 꺼진 스위치다.
     * @details PROPERTY 가 `.material` 의 `<_staticSwitches><item …/>` 칸이다(`MaterialXML::makePermutation`). 이름은 필수다 — 자식 머티리얼이 이름으로 합친다(`makeInheritanceSchema`).
     */
    REFLECT()
    struct SW_API MaterialStaticSwitch
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _name{};
        PROPERTY()
        string _keyword{};
        PROPERTY()
        string _keywordOff{};
        PROPERTY( Name = "bEnabled" )
        bool _bEnabled{ false };
        /**
         * @brief 참이면 에셋이 정한 상태만 쿠킹합니다(유니티 shader_feature). 거짓이면 런타임에 바꿀 수 있는 스위치이므로 켠 상태와 끈 상태를 모두 쿠킹합니다(multi_compile).
         * @details Shipping 에는 실시간 컴파일이 없다. 참인 스위치를 코드가 `setStaticSwitch` 로 바꾸면 그 변형은 Dev 에서만 그려진다.
         */
        PROPERTY( Name = "bShaderFeature" )
        bool _bShaderFeature{ true };
    };

    /// @brief 멀티 컴파일 키워드 목록입니다. PROPERTY 가 `<_multiCompiles><item name selected>` 칸이고, 선택지는 감싼 자식 목록 `<_listChoice><item>…</item></_listChoice>` 이다.
    REFLECT()
    struct SW_API MaterialMultiCompile
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _name{};
        PROPERTY()
        string _selected{};
        PROPERTY( ChildElement, Name = "_listChoice" )
        vector<string> _listChoice{};
    };

    /** @brief 머티리얼 퍼뮤테이션 define 목록(용도 · 품질 · 키워드)과 그 해시, 퍼뮤테이션이 바뀐 세대를 담당합니다. */
    struct SW_API MaterialPermutation
    {
        /**
         * @brief 퍼뮤테이션(셰이더 define)이 바뀔 때마다 증가하는 세대입니다. 엔진에 묶인 머티리얼 캐시의 변경 기록이다(`MaterialCache::getPermutationLog`) — 엔진이 없으면 0(모름)입니다.
         * @details 정지한 씬을 위한 신호입니다. `GPUScene` 은 "등록과 해제도 없고 움직인 것도 없으면"
         *          수집 자체를 건너뜁니다. 그런데 머티리얼과 인스턴스의 정적 스위치, 키워드, 멀티 컴파일을
         *          런타임에 바꾸면 프리미티브는 하나도 더러워지지 않으므로, 그 건너뛰기에 걸려
         *          바뀐 퍼뮤테이션이 영원히 반영되지 않습니다(움직이는 씬에서는 가려집니다).
         *          세대와 함께 바꾼 주인(머티리얼 · 인스턴스)을 적어, 읽는 쪽은 그 주인을 쓰는 프리미티브만 다시 모은다(키워드 하나에 장면 전체를 다시 모으지 않는다).
         */
        static uint64 getPermutationGeneration();

        /**
         * @brief 세대를 올리고 @p pOwner(define 이 바뀐 머티리얼 · 인스턴스)를 적습니다. define 이 실제로 달라진 설정에서만 부릅니다.
         * @param pOwner 머티리얼이면 그 머티리얼(과 그 인스턴스)을 쓰는 프리미티브, 인스턴스면 그 인스턴스를 쓰는 프리미티브가 다시 모인다. nullptr 이면 모두다.
         */
        static void recordPermutationChange( const void* pOwner );

        /**
         * @brief define 목록 @p listDefine(머티리얼이 낼 수 있는 조합 하나)이 그려질 수 있는 조합이면 true 입니다. 아니면 이유와 함께 오류(`Material.UnsupportedFeature`)를 남기고 false 입니다.
         * @details 기능 define 마다의 조건(받는 알파 모드 · 함께 쓸 수 없는 기능 · 필수 프로퍼티)은 `MaterialPermutation.cpp` 의 표 하나다. 예전에는 조건이 패스 종류 표와 셰이더 `#error` 에
         *          흩어져, 불투명 왜곡 · 반투명 외곽선처럼 어느 패스도 그리지 않는 조합이 조용히 읽히고 쿠킹됐다. 머티리얼 읽기(`Material::loadComposed`)가 낼 수 있는 조합 모두에 부르므로
         *          쿠킹도 그 파일에서 멈춘다(`ShaderCookRequestCollector`).
         */
        [[nodiscard]] static bool validateFeatures( const MaterialDef& desc, const vector<MaterialProperty>& listProperty, const vector<string>& listDefine, string_view sourceLabel );
        /**
         * @brief 적은 이름(늘 켜는 define · 스위치 키워드 · 멀티 컴파일 선택지 · 프로퍼티 키워드)에 엔진 표지의 옛 이름(`MATERIAL_TAG_` 에서 `TAG_` 가 없는 것)이 없으면 true 입니다. 있으면 오류(`Material.RenamedTag`)를 남깁니다.
         * @details 옛 이름은 패스 거르기가 읽지 않는 define 이라, 받아 주면 적은 뜻 없이 표지 없는 머티리얼이 된다.
         */
        [[nodiscard]] static bool validateTagNames( const MaterialDef& desc, const vector<MaterialProperty>& listProperty, string_view sourceLabel );
        /** @brief @p define(이름 또는 `NAME=VALUE`)이 엔진 표지의 옛 이름이면 지금 이름, 아니면 nullptr 입니다. 머티리얼 읽기와 파이프라인 패스 거르기 검증이 씁니다. */
        [[nodiscard]] static const utf8* findRenamedTag( string_view define );

        static void appendUniqueDefine( vector<string>& outListDefine, string_view define );

        /**
         * @brief 변형 define 을 바탕 목록에 얹습니다 — 같은 이름(`=` 앞)이 있으면 그 자리의 값을 바꾸고, 없으면 뒤에 붙입니다.
         * @details 패스 PSO 는 머티리얼 없는 배치를 위해 `MATERIAL_TEXTURE_COUNT=0` 을 갖고, 머티리얼 변형은 같은 이름을 자기 칸 수로 바꾼다 — 같은 이름이 둘이면
         *          셰이더 컴파일이 재정의로 갈린다. 런타임 PSO 변형(FramePSOManager)과 쿠커(ShaderCookRequestCollector)가 이 함수 하나로 합쳐 같은 목록 · 같은 차례가 된다.
         */
        static void mergeDefine( vector<string>& inoutListDefine, string_view define );

        /** @brief define 목록에 이름 @p name 의 define(`NAME` 또는 `NAME=VALUE` — `mergeDefine` 과 같은 이름 규칙)이 있으면 true 입니다. */
        [[nodiscard]] static bool hasDefineName( const vector<string>& listDefine, string_view name );
        /** @brief define 의 이름 부분(`NAME=VALUE` 의 `=` 앞, `=` 가 없으면 통째)입니다. 같은 이름 규칙을 쓰는 곳은 이것만 부른다. */
        [[nodiscard]] static string_view getDefineName( string_view define ) { return define.substr( 0, define.find( '=' ) ); }

        /**
         * @brief @p define 이 머티리얼 표지(`kMaterialTagPrefix` 로 시작하는 이름)면 true 입니다.
         * @details 머티리얼 define 을 셰이더 컴파일에 넘기는 곳은 이 판정으로 표지를 뺀다 — 메시 패스 변형(`RenderPassTypeInfo::mergeMaterialDefines`, 런타임 PSO 와 쿠커가 함께 부른다),
         *          리플렉션용 레이아웃 변형(`Material::getShaderLayoutDefines`), 쿠커의 머티리얼 요청(`makeShaderDefines`).
         */
        [[nodiscard]] static bool isMaterialTag( string_view define );
        /** @brief 머티리얼 define 목록 @p defines 에서 표지를 뺀 사본입니다(셰이더 컴파일에 넘길 목록 — 차례는 그대로다). */
        [[nodiscard]] static vector<string> makeShaderDefines( const vector<string>& listDefine );

        /** @brief `MATERIAL_TEXTURE_COUNT=<count>` define 입니다(`kMaterialTextureCountDefine`). */
        static string makeTextureCountDefine( uint32 count );

        static void appendUsageDefines( MaterialUsageFlags usage, vector<string>& outListDefine );

        /**
         * @brief 품질 define(`MATERIAL_QUALITY=<n>` · `MATERIAL_QUALITY_<이름>`)을 더합니다. 값은 에셋 품질 @p assetQuality 와 플랫폼 · 품질 단계 상한 @p platformQuality 중 낮은 쪽입니다.
         * @details 언리얼 Material Quality Level(장치 프로필 · 스케일러빌리티의 `r.MaterialQualityLevel`) 자리다. 셰이더는 `MATERIAL_QUALITY` 로 비싼 갈래(시차 걸음 수 등)를 줄인다.
         *          상한이 에셋 품질보다 높아도 올리지 않는다(낮게 만든 에셋은 어느 플랫폼에서도 그 품질이다). 품질을 읽는다고 적은 머티리얼(`kMaterialQualitySwitchDefine`)에만 부른다.
         */
        static void appendQualityDefines( MaterialQualityLevel assetQuality, MaterialQualityLevel platformQuality, vector<string>& outListDefine );
        /** @brief 셰이더 LOD 상한이 없음을 뜻하는 값입니다(캐시 밖 머티리얼 — 도구 · 테스트는 에셋 값 그대로). */
        static constexpr uint32 kNoShaderLODCap = ~0u;
        /**
         * @brief `SHADER_LOD=<n>` define 을 더합니다. 값은 에셋 값 @p assetLOD 와 플랫폼 · 품질 단계 상한 @p maxLOD 중 낮은 쪽입니다(`appendQualityDefines` 와 같은 꼴).
         * @details 유니티 `Shader.globalMaximumLOD` 자리다. 상한이 에셋 값보다 높아도 올리지 않는다.
         */
        static void appendShaderLODDefine( uint32 assetLOD, uint32 maxLOD, vector<string>& outListDefine );
        /**
         * @brief 표면 모델의 define `MATERIAL_SURFACE_MODEL_<이름>` 을, 포워드 전용 모델이면 `MATERIAL_FORWARD_ONLY` 도 더합니다.
         * @details 셰이더 뼈대(material_shader.hlsli)가 모델 define 과 조명 훅을 맞춰 보고, G버퍼 패스는 포워드 전용 배치를 뺀다(`RenderPassTypeInfo` G버퍼 줄).
         */
        static void appendSurfaceModelDefines( MaterialSurfaceModel model, vector<string>& outListDefine );
        /** @brief G버퍼에 칸이 없어 포워드로만 그리는 표면 모델이면 true 입니다(`Toon` · `Hair` · `CustomLit`). */
        [[nodiscard]] static bool isForwardOnlySurfaceModel( MaterialSurfaceModel model );
    };

    /**
     * @struct MaterialDefineCache
     * @brief 머티리얼 · 인스턴스가 드는 define 목록 캐시와 그 퍼뮤테이션 해시입니다. 다시 만들 때 직전 해시를 남긴다(`getPreviousPermutationHash`).
     * @details define 을 바꾸는 설정은 `markChanged` 하나로 더럽히고 변경을 적는다. 둘을 따로 적던 자리마다 한쪽을 빠뜨릴 수 있었다.
     */
    struct MaterialDefineCache
    {
        vector<string> _listDefine;
        uint64         _hash{ 0 };
        uint64         _previousHash{ 0 }; ///< 다시 만들기 직전의 `_hash`. 처음 만들 때는 0 이다(직전 변형이 없다)
        bool           _bDirty{ true };

        /** @brief define 이 바뀌었다. 다음 물음에서 다시 만들고, @p pOwner 를 퍼뮤테이션 변경으로 적는다(`MaterialPermutation::recordPermutationChange`). */
        void markChanged( const void* pOwner )
        {
            _bDirty = true;
            MaterialPermutation::recordPermutationChange( pOwner );
        }

        /** @brief 더러우면 @p build 로 목록을 다시 채우고 그 해시를 받습니다(`uint64 build( vector<string>& outListDefine )`). */
        template <typename TBuild>
        void refresh( TBuild&& build )
        {
            if ( _bDirty == false )
                return;
            _previousHash = _hash;
            _hash         = build( _listDefine );
            _bDirty       = false;
        }
    };
} // namespace sw
