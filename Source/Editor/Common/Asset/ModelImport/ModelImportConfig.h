/**
 * @file ModelImportConfig.h
 * @brief 모델 임포트 규칙(`Config/Editor/ModelImportConfig.json`)을 읽고 원본 경로에 맞는 규칙을 고릅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"

#include "Editor/Common/Asset/AssetImportPathFilter.h"

#include "Engine/Data/Serialization/Serializer/SerializePurpose.h"
#include "Engine/World/Destruction/Fracture/FractureSettings.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AssetPaths;

    struct AssetImportOverride;

    class JSONValue;
} // namespace sw

namespace sw::editor
{
    /**
     * @enum ModelRecenter
     * @brief 합친 메시를 원점 기준으로 옮기는 방법입니다. 엔진 공간의 경계 상자를 기준으로 합니다.
     */
    ENUM()
    enum class ModelRecenter : uint8
    {
        None = 0,     ///< 원본 노드 변환을 그대로 둔다
        Xz,           ///< 경계 상자의 XZ 중심을 원점으로 옮긴다. Y 는 그대로 둔다
        BottomCenter, ///< XZ 중심을 원점으로, 가장 낮은 Y 를 0 으로 옮긴다
    };

    /**
     * @struct ModelImportLODRule
     * @brief 규칙의 `lods` 한 칸 — 메시 LOD 단계 하나를 만드는 단순화 설정입니다(`meshopt_simplify`). 단계는 원본에서 따로 단순화합니다.
     * @details 단계를 언제 그릴지는 적지 않는다. 단순화가 낸 오차가 `MeshLODLevel::_error` 로 실려 런타임이 화면 오차로 고른다(언리얼 Nanite 처럼 임계값을 손으로 맞추지 않는다).
     */
    REFLECT()
    struct ModelImportLODRule
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _triangleRatio{ 0.5f }; ///< 원본 삼각형 수에 대한 목표 비율(0..1)
        PROPERTY( Min = 0.0 )
        float32 _maxError{ 0.01f }; ///< 허용 오차(메시 크기에 대한 비율). 목표 비율보다 먼저 닿으면 거기서 멈춘다
    };

    /**
     * @struct ModelImportImpostorRule
     * @brief 규칙의 `impostor` — 메시의 팔면체 임포스터를 굽는 설정입니다(`MeshImpostor::bake`). 결과는 `.mesh` 의 `IMPO` 덩어리와 옆 폴더의 아틀라스 DDS 두 장이다.
     * @details 값은 늘 규칙 데이터가 정한다. 적지 않은 칸은 0 이라 굽기가 범위 밖으로 거절한다(`MeshImpostor::isValid` — 짝수 · 2 의 거듭제곱 · 아틀라스 상한도 거기서 본다).
     */
    REFLECT()
    struct ModelImportImpostorRule
    {
        REFLECT_BODY();

        PROPERTY( Min = 4, Max = 32 )
        uint32 _framesPerAxis{ 0 }; ///< 한 축 프레임 수(짝수)
        PROPERTY( Min = 16, Max = 512 )
        uint32 _frameResolution{ 0 }; ///< 프레임 한 변 텍셀 수(2 의 거듭제곱)
    };

    /**
     * @struct ModelImportRule
     * @brief 모델 원본 하나에 적용하는 임포트 규칙입니다. 규칙이 없는 원본은 기본값(옮기지 않음, 애니메이션 모두, ACL)을 씁니다.
     * @details 적용 순서는 `translation` 다음 `recenter` 이다. 스킨드 모델에는 둘 다 쓸 수 없다. 바인드 행렬이 어긋나기 때문이다.
     *          키는 `PROPERTY` 이고(`JSONFields`), 모르는 키나 틀린 값은 설정 오류다. 한 원본에 규칙이 둘 이상 맞으면 임포트 오류다(`excludePatterns` 로 풀어 쓴다).
     *          한 파일만의 값은 규칙이 아니라 그 에셋의 서술(`.meta` 의 `_listImportOverride`)에 같은 키로 적는다 — 우선순위는 규칙 < 서술(`ModelImportConfig::resolveRule`).
     */
    REFLECT()
    struct ModelImportRule
    {
        REFLECT_BODY();

        PROPERTY()
        string _name{};
        PROPERTY()
        AssetImportPathFilter _filter{};
        PROPERTY()
        FractureSettings _fracture{}; ///< 적으면 `.mesh` 옆에 `.fracture` 를 쓴다(스킨 없는 메시만). 읽기가 `_bFracture` 를 켠다
        PROPERTY()
        ModelImportImpostorRule _impostor{}; ///< 적으면 팔면체 임포스터를 굽는다(스킨 없는 메시만 — 식생의 먼 거리 단계). 읽기가 `_bImpostor` 를 켠다
        /** @brief 메시 LOD 1 이상(`lods`, 순서대로 단계 — 단계 사이 순서 검사가 있어 `ModelImportConfig::parseLODKeys` 가 읽는다). 비면 LOD 0 하나입니다. 스킨 · 모프 · 머티리얼 구간이 없는 메시만 받는다(`Mesh::setLODs`). */
        PROPERTY( HandRead, Name = "lods" )
        vector<ModelImportLODRule> _listLOD{};
        /** @brief 모든 노드의 월드 위치에 더하는 이동입니다. glTF 원본 공간이며 축 변환 전입니다. 원본이 배치 오프셋을 포함하고 있을 때 씁니다. */
        PROPERTY( Name = "translation" )
        float32 _arrTranslation[3]{ 0.0f, 0.0f, 0.0f };
        PROPERTY( Name = "clips" )
        vector<string> _listClipName{}; ///< 가져올 클립 이름(비면 모두 — 원본에 없는 이름은 임포트 오류)
        PROPERTY( DefaultName )
        string _animationCodec{ "acl" }; ///< `AnimationCodecRegistry` 에 없으면 설정 오류
        PROPERTY()
        string _rootMotionBone{}; ///< 루트 모션 트랙이 될 본(비면 없음)
        PROPERTY( Min = 0.000001 )
        float32 _animationSampleRate{ 30.0f }; ///< 초당 표본 수
        PROPERTY( Min = 0.000001 )
        float32 _animationPrecision{ 0.0001f }; ///< 코덱 정밀도(`AnimationCodecSettings`)
        PROPERTY( Min = 0.000001 )
        float32 _animationShellDistance{ 0.1f }; ///< 코덱 껍질 거리(미터)
        PROPERTY( Min = 0.0 )
        float32 _animationKeyFrameStripThreshold{ 0.0f }; ///< 이 오차(미터) 이하로 되살아나는 키프레임을 뺀다(손실, `AnimationCodecSettings::_keyFrameStripThreshold`). 0 이면 끈다
        PROPERTY( Min = 0.0 )
        float32 _animationCurveTolerance{ 0.0f }; ///< 구운 실수 곡선(모프 가중치)에서 이 오차 안에 되살아나는 키를 뺀다(`AnimationClipCurve::reduceKeys`). 0 이면 끈다
        PROPERTY()
        string _bodySurface{}; ///< 장비 메시면 몸 `.mesh` 에셋 id — 몸의 스킨 · 체형 모프를 옮긴다(`BodySurfaceTransfer::transfer`). 비면 하지 않는다
        PROPERTY( Min = 0.000001 )
        float32 _bodySurfaceDistance{ 0.05f }; ///< 몸 표면에 묶는 최대 거리(미터). 넘는 정점이 있으면 임포트 오류다
        PROPERTY()
        ModelRecenter _recenter{ ModelRecenter::None };
        PROPERTY()
        uint8 _bImportAnimations : 1;
        PROPERTY()
        uint8 _bImportAttachments : 1; ///< 본 아래 스킨 없는 메시를 따로 임포트한다
        PROPERTY()
        uint8 _bImportMaterials : 1; ///< glTF 머티리얼을 모델 옆 머티리얼로 옮긴다(VRM 툰 머티리얼은 늘 옮긴다). 끄면 머티리얼 색을 정점에 굽고 머티리얼 파일을 쓰지 않는다
        PROPERTY()
        uint8                  _bPartialSkeleton : 1; ///< 다른 스켈레톤의 일부인 복장 · 소품 모델이다 — 스켈레톤을 부품으로 선언한다(`Skeleton::isPartial`)
        uint8                  _bFracture        : 1; ///< 규칙에 `fracture` 가 있으면 참이다. `.mesh` 옆에 `.fracture` 를 쓴다
        uint8                  _bImpostor        : 1; ///< 규칙에 `impostor` 가 있으면 참이다. 임포스터를 굽는다
        [[maybe_unused]] uint8 _reserved         : 2;

        ModelImportRule()
            : _bImportAnimations{ SW_TRUE }
            , _bImportAttachments{ SW_TRUE }
            , _bImportMaterials{ SW_TRUE }
            , _bPartialSkeleton{ SW_FALSE }
            , _bFracture{ SW_FALSE }
            , _bImpostor{ SW_FALSE }
            , _reserved{ 0 }
        {
        }

        /** @brief 원본 해시에 섞을 애니메이션과 부착 규칙의 문자열입니다. 규칙만 바꿔도 다시 임포트하게 합니다. */
        string makeAnimationHashText() const;
        /** @brief 클립 바이트를 정하는 설정의 글입니다(코덱 · 루트 모션 · 샘플 간격 · 정밀도). 클립의 공유 키에 섞는다 — 설정이 다르면 다른 결과다(`ImportedAssetStore`). */
        string makeClipParamsText() const;
        /** @brief 기본값이 끔인 클립 칸(손실 키프레임 빼기 · 곡선 키 줄이기)을 @p inoutText 에 붙입니다. 끈 값은 섞지 않아 이 칸이 생기기 전의 스탬프와 공유 키가 그대로 맞고, 두 해시 글이 함께 부릅니다. */
        void appendClipOptionText( string& inoutText ) const;
        /** @brief 원본 해시에 섞을 파쇄 규칙의 문자열입니다. 파쇄가 없으면 빈 문자열입니다. */
        string makeFractureHashText() const;
        /** @brief 원본 해시에 섞을 LOD 규칙의 문자열입니다. LOD 가 없으면 빈 문자열입니다. */
        string makeLODHashText() const;
        /** @brief 원본 해시에 섞을 임포스터 규칙의 문자열입니다. 임포스터가 없으면 빈 문자열입니다. */
        string makeImpostorHashText() const;
    };

    /** @brief 모델 규칙 선택의 결과입니다(`ModelImportConfig::findMatchingRule`). */
    using ModelImportRuleMatch = AssetImportRuleMatch<ModelImportRule>;

    /**
     * @class ModelImportConfig
     * @brief ModelImportConfig.json 의 `rules` 배열을 읽습니다. 한 원본에는 규칙이 하나만 맞아야 하고(순서는 뜻이 없다), 둘 이상 맞으면 오류입니다.
     */
    class ModelImportConfig
    {
    public:
        ModelImportConfig();
        ~ModelImportConfig() = default;

        /** @brief 파일에서 설정을 읽습니다. 규칙 파일은 필수다 — 없거나 읽지 못하면 오류를 남기고 false 입니다(규칙 없이 임포트하면 결과가 말없이 바뀐다). */
        [[nodiscard]] bool loadFromFile( const AbsolutePath& configPath );

        /** @brief 글에서 설정을 읽습니다. 글은 JSON 입니다. 모르는 키 · 값, 숫자 세 개가 아닌 `translation`, 객체가 아닌 규칙도 오류입니다. */
        [[nodiscard]] bool load( string_view text );

        /**
         * @brief 원본 id(예: "raw/game/x/models/a.glb")에 맞는 규칙을 반환합니다. 맞는 규칙이 없으면 기본 규칙(`_bMatched` 거짓)입니다.
         * @details 규칙 둘 이상이 맞으면 순서로 고르지 않고 `_error` 를 채웁니다. 호출부는 오류를 전해야 합니다(`[[nodiscard]]`).
         */
        [[nodiscard]] ModelImportRuleMatch findMatchingRule( string_view relativePath ) const;

        /**
         * @brief `findMatchingRule` 로 고른 규칙에 그 에셋 서술의 임포트 예외 @p listOverride 를 마지막 층으로 읽습니다(규칙 파일과 같은 파서 — 같은 키 · 같은 검증).
         * @details 모르는 키 · 틀린 값 · 규칙을 고르는 칸(`name` · `filter`)은 `_error` 다(임포트 오류). 해석한 규칙이 원본 해시에 들어 예외를 고치면 그 에셋만 다시 임포트한다.
         */
        [[nodiscard]] ModelImportRuleMatch resolveRule( string_view relativePath, const vector<AssetImportOverride>& listOverride ) const;

        const vector<ModelImportRule>& getRules() const { return _listRule; }
        /**
         * @brief 조건 있는 규칙 중 @p listAssetPath(콘텐츠 루트 기준 원본 경로 — `findMatchingRule` 이 받는 경로) 어느 것에도 맞지 않는 규칙의 이름입니다.
         * @details 그런 규칙은 죽은 패턴이다 — 원본 폴더를 옮기며 패턴만 남은 것이 조용히 기본 규칙으로 임포트된다. 일괄 임포트가 문제로 알려 설정을 고치게 한다. 조건 없는 규칙(나머지)은 보지 않는다.
         */
        [[nodiscard]] vector<string> findRulesMatchingNothing( const vector<string>& listAssetPath ) const;

        /** @brief 에디터 설정을 거치지 않은 기본 경로(`<프로젝트>/Config/Editor/ModelImportConfig.json`)를 반환합니다(프로젝트 루트는 기동 때 정한 값이라 워커에서 불러도 된다). */
        static AbsolutePath makeDefaultConfigPath();

    private:
        /** @brief 규칙 객체 @p ruleValue 의 키를 @p inoutRule 에 읽습니다(적지 않은 칸은 그대로). 규칙 파일과 서술의 예외가 함께 쓴다. 오류가 있으면 false 입니다. */
        [[nodiscard]] static bool readRuleKeys( const JSONValue& ruleValue, ModelImportRule& inoutRule, string_view source );

        /**
         * @brief 규칙의 `lods` 배열을 읽습니다. 모르는 키, (0, 1) 밖의 비율, 음수 오차, 앞 단계보다 크거나 같은 비율이 있으면 false 입니다.
         */
        [[nodiscard]] static bool parseLODKeys( const JSONValue& lodsValue, ModelImportRule& inoutRule );

        vector<ModelImportRule> _listRule;
    };
} // namespace sw::editor
