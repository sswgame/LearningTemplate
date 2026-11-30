#pragma once
#include "Core/Container/map.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Constants.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Foundation/expected.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Common/Asset/AssetImportPathFilter.h"

#include "Engine/Graphics/Texture/TextureFormatFamily.h"
#include "Engine/Reflection/ReflectionMacros.h"
#include "Engine/Serialization/Serializer/SerializePurpose.h"

namespace sw
{
    class JSONValue;

    struct AssetImportOverride;
} // namespace sw

namespace sw::editor
{
    /**
     * @enum TextureSwizzle
     * @brief 채널 순서입니다. 기본은 RGBA 이고, UI 용 BGRA, 레거시 ARGB, 불투명 RGB1 등이 있습니다.
     */
    ENUM()
    enum class TextureSwizzle : uint8
    {
        RGBA = 0,
        BGRA,
        ARGB,
        RGB1,
    };

    /**
     * @enum TextureRoughnessChannel
     * @brief 노멀 분산 거칠기(`TextureImportRule::_listNormalRoughnessSuffix`)가 고치는 거칠기 채널입니다. 언리얼 Composite Texture Mode(Add Normal Roughness To Green 류) 자리다.
     */
    ENUM()
    enum class TextureRoughnessChannel : uint8
    {
        Green = 0, ///< ORM · ARM(glTF 배치, G 가 거칠기)
        RGB,       ///< 회색 거칠기 맵(R = G = B). 어느 채널을 읽어도 같도록 셋을 함께 고친다
    };
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @enum TextureImportFormat
     * @brief 임포트 결과의 픽셀 형식입니다. 규칙의 `format` 은 열거자 이름(`BC7` · `B8G8R8A8` …)입니다.
     * @details 설정 로드가 모르는 이름을 거절하고, 임포터는 이 열거형을 DXGI 로 바꿀 뿐이라 "모르는 이름이면 BC7" 같은 기본값이 설 자리가 없습니다.
     *          BC2 는 없다 — 같은 크기에 BC3 가 알파를 더 잘 담고 언리얼 · 유니티의 압축 설정에도 없다(규칙의 `BC2` 는 로드 오류).
     */
    ENUM()
    enum class TextureImportFormat : uint8
    {
        BC1 = 0,
        BC3,
        BC4,
        BC5,
        BC6H,
        BC7,
        B8G8R8A8,
        R8G8B8A8,
        R16G16B16A16Float,
        /** @brief 1 채널(R8_UNORM, DXGI 61). 마스크 · 높이 같은 데이터 텍스처이며 원본의 R 채널만 남습니다. DDS 는 DX10 머리로 씁니다. */
        R8,
    };
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @struct TextureImportFormatTable
     * @brief `TextureImportFormat` 과 DXGI 이름 · 번호를 잇는 표입니다.
     */
    struct TextureImportFormatTable
    {
        /** @brief @p format 의 DXGI 이름(`BC7_UNORM` …)입니다. 로그에 씁니다. */
        [[nodiscard]] static string_view getName( TextureImportFormat format );
        /**
         * @brief 임포터가 @p format · @p bSRGB 로 써 내는 DDS 의 DXGI 형식 번호입니다. sRGB 짝이 없는 형식(BC4 · BC5 · BC6H · R16G16B16A16_FLOAT · R8)은 @p bSRGB 를 보지 않습니다.
         * @details 임포터(`TextureImporter`)는 이 함수로만 DXGI 를 고른다 — 이름 · 번호 · sRGB 짝이 한 표에 있다.
         */
        [[nodiscard]] static uint32 getDXGIFormat( TextureImportFormat format, bool bSRGB );
        /** @brief @p format 에 sRGB 짝(_SRGB 번호)이 있으면 true 입니다(BC1 · BC3 · BC7 · B8G8R8A8 · R8G8B8A8). 짝이 없는 형식에 `sRGB: true` 인 규칙은 읽기 오류다. */
        [[nodiscard]] static bool hasSRGBPair( TextureImportFormat format );
        /**
         * @brief 규칙의 형식이 뜻하는 용도입니다(BC5 노멀 · BC4 마스크 · BC6H HDR · 비압축 Raw · 나머지 색). 쿠킹이 대상 묶음에서 이 용도의 형식을 고릅니다(`TextureImporter::cookTextureVariants`).
         * @details 규칙에 칸을 더하지 않는다 — 형식이 이미 용도를 말하고, BC 결과(원본 해시)가 그대로여야 한다. 언리얼의 압축 설정(`TC_Normalmap` · `TC_HDR`)에 해당한다(기억에 의존한 비교).
         */
        [[nodiscard]] static TextureFormatUsage getUsage( TextureImportFormat format );
    };
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @struct TextureImportRule
     * @brief 텍스처 임포트와 압축 규칙입니다.
     * @details 형식은 이름이 아니라 `TextureImportFormat` 으로 든다 — 이름은 설정을 읽을 때 한 번 풀고 모르는 이름은 그때 거절한다. 쓰는 쪽에 "못 푸는 형식" 이 없다.
     *          키는 `PROPERTY` 이고(`JSONFields`), 적지 않은 칸은 `inherits` 의 값, 그것도 없으면 기본값이다.
     *          커버리지 보존 밉 · 색 팽창 · 채널 팩은 언리얼 텍스처 설정의 Mip Gen · Composite Texture, 유니티의 Mip Maps Preserve Coverage · Alpha Is Transparency 자리다. 셋 다 기본이 꺼짐이라 기존 결과는 그대로다.
     */
    REFLECT()
    struct TextureImportRule
    {
        REFLECT_BODY();

        PROPERTY()
        string _name; ///< 규칙 이름(로그 · 경고에 나온다). 프리셋은 키가 이름이다
        PROPERTY()
        string _inherits; ///< 값을 물려받을 프리셋 이름 — 위에 정의되지 않은 이름은 로드 오류
        PROPERTY()
        AssetImportPathFilter _filter;
        PROPERTY()
        TextureImportFormat _format;
        PROPERTY()
        TextureSwizzle _swizzle;
        PROPERTY()
        uint8 _bGenerateMips : 1;
        PROPERTY()
        uint8 _bSRGB : 1; ///< sRGB 색 공간으로 읽는다(노멀 · 데이터 텍스처는 false). DDS 에 _SRGB 번호를 쓰고 샘플러가 선형으로 푼다. 짝이 없는 형식(BC4 · BC5 · BC6H · R8 · 실수)이면 읽기 오류
        PROPERTY()
        uint8 _bInvertGreen : 1; ///< G 채널을 뒤집는다(DirectX ↔ OpenGL 노멀 맵)
        PROPERTY()
        uint8 _bQuickCompress : 1; ///< BC7 빠른 프로필(모드 6 하나 — DirectXTex BC7_QUICK). 기본 압축은 2K 한 장에 수십 분이라 큰 팩에 쓴다
        PROPERTY()
        uint8 _bPreserveMipCoverage : 1; ///< 밉마다 알파가 `_mipCoverageAlphaRef` 이상인 칸의 비율이 맨 위 밉과 같도록 알파를 키운다. 알파 테스트 풀 · 잎 · 철망이 멀어질수록 얇아져 사라지는 것을 막는다
        PROPERTY()
        uint8                  _bDilateColor : 1; ///< 알파 0 칸의 색을 가장 가까운 불투명 칸들의 평균으로 채운다. 밉 · 쌍선형 필터가 투명 칸의 색을 끌어와 테두리가 번지는 것을 막는다
        [[maybe_unused]] uint8 _reserved     : 2;
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _mipCoverageAlphaRef; ///< 커버리지 보존 밉의 알파 문턱이다. 머티리얼의 알파 테스트 문턱과 같게 둔다
        PROPERTY( Name = "channelSources" )
        vector<string> _listChannelSource; ///< 채널 팩. n 번째 글은 결과의 n 번째 채널(R · G · B · A)에 넣을 회색 맵 파일 이름이다(원본과 같은 폴더, 그 파일의 R 채널). 빈 글은 원본 채널을 둔다. 목록이 비면 팩하지 않는다
        /**
         * 노멀 분산 거칠기(Toksvig, 언리얼 Composite Texture 의 노멀 거칠기)의 이름 짝 목록이다. 글 둘씩 [이 원본 이름의 조각, 노멀 맵 이름의 조각]이고, 원본 파일 이름에서
         * 앞 조각(마지막 자리)을 뒤 조각으로 바꾼 같은 폴더 파일이 노멀 맵이다. 밉마다 그 노멀들의 평균 길이로 잰 분산을 거칠기에 더한다.
         * 앞 조각이 이름에 없는 원본(공유 원본의 내용 키 이름)은 고치지 않는다. 비면 끈다
         */
        PROPERTY( Name = "normalRoughnessSuffix" )
        vector<string> _listNormalRoughnessSuffix;
        PROPERTY()
        TextureRoughnessChannel _normalRoughnessChannel; ///< 노멀 분산 거칠기가 고치는 채널

        TextureImportRule()
            : _name{}
            , _inherits{}
            , _filter{}
            , _format{ TextureImportFormat::BC7 }
            , _swizzle{ TextureSwizzle::RGBA }
            , _bGenerateMips{ SW_TRUE }
            , _bSRGB{ SW_TRUE }
            , _bInvertGreen{ SW_FALSE }
            , _bQuickCompress{ SW_FALSE }
            , _bPreserveMipCoverage{ SW_FALSE }
            , _bDilateColor{ SW_FALSE }
            , _reserved{ 0 }
            , _mipCoverageAlphaRef{ 0.5f }
            , _listChannelSource{}
            , _listNormalRoughnessSuffix{}
            , _normalRoughnessChannel{ TextureRoughnessChannel::Green }
        {
        }
    };
} // namespace sw::editor

namespace sw::editor
{
    /** @brief 텍스처 규칙 선택의 결과입니다(`TextureImportConfig::findMatchingRule`). */
    using TextureImportRuleMatch = AssetImportRuleMatch<TextureImportRule>;

    /**
     * @class TextureImportConfig
     * @brief TextureImportConfig.json 을 읽고 프리셋 상속과 패턴 매칭을 담당합니다. 한 원본에는 조건 있는 규칙이 하나만 맞아야 합니다.
     */
    class TextureImportConfig
    {
    public:
        TextureImportConfig();
        ~TextureImportConfig() = default;

        /** @brief 파일에서 설정을 로드하고 프리셋 상속 트리를 해석합니다. 규칙 파일은 필수다 — 없거나 읽지 못하면 오류를 남기고 false 입니다(기본 규칙으로 임포트하면 결과가 말없이 바뀐다). */
        [[nodiscard]] bool loadFromFile( const AbsolutePath& configPath );

        /** @brief 글에서 설정을 파싱합니다. 지금 읽는 형식은 JSON 뿐이라 다른 @p format 은 오류입니다. 틀리면 false 이고 설정은 부르기 전 그대로입니다(핫 리로드가 틀린 규칙 파일 때문에 쓰던 규칙을 잃지 않는다). */
        [[nodiscard]] bool load( string_view text, SerializeFormat format );

        /**
         * @brief 상대 텍스처 경로(예: "editor/textures_raw/splash.png")에 맞는 규칙을 찾습니다.
         * @details 조건 있는 규칙은 하나만 맞아야 하고 둘 이상 맞으면 `_error` 를 채웁니다(순서로 고르지 않는다). 조건 있는 규칙이 하나도 맞지 않으면
         *          조건 없는 규칙(나머지 규칙)이 받고, 그것도 없으면 `_bMatched` 가 거짓이며 기본 규칙입니다.
         */
        [[nodiscard]] TextureImportRuleMatch findMatchingRule( string_view relativePath ) const;

        /**
         * @brief `findMatchingRule` 로 고른 규칙에 그 에셋 서술의 임포트 예외 @p listOverride 를 마지막 층으로 읽습니다 — 우선순위는 프리셋 < 규칙 < 서술.
         * @details 규칙 파일과 같은 파서(`JSONFields`)다. 모르는 키 · 틀린 값 · 규칙을 고르는 칸(`name` · `filter` · `inherits`)은 `_error` 다(임포트 오류).
         */
        [[nodiscard]] TextureImportRuleMatch resolveRule( string_view relativePath, const vector<AssetImportOverride>& listOverride ) const;

        /** @brief 등록된 프리셋 맵을 반환합니다. */
        const map<string, TextureImportRule>& getPresets() const { return _mapPreset; }

        /** @brief 등록된 규칙 목록을 반환합니다. */
        const vector<TextureImportRule>& getRules() const { return _listRule; }
        /** @brief 이름(대소문자 무시)의 규칙입니다. 없으면 nullptr 입니다 — 경로가 아니라 이름으로 규칙을 고르는 쪽(공유 원본 폴더 · 옷차림 아틀라스 맵)이 쓴다. */
        [[nodiscard]] const TextureImportRule* findRuleByName( string_view ruleName ) const;
        /** @brief 공유 원본 폴더 이름입니다(`textures_raw/_shared/<규칙>/`). 모델이 꺼낸 내장 이미지가 여기에 내용 키 이름으로 한 벌만 있다. */
        static constexpr string_view kSharedFolderName = "_shared";
        /** @brief 규칙이 없을 때(설정 파일 없음)의 공유 원본 폴더 이름입니다. */
        static constexpr string_view kSharedDefaultRuleName = "default";
        /** @brief 규칙 @p ruleName 으로 임포트할 공유 원본의 경로입니다(`<x>/textures_raw/_shared/<소문자 규칙>/<키><확장자>`). */
        static AbsolutePath makeSharedSourcePath( const AbsolutePath& domainFolder, string_view ruleName, string_view key, string_view extension );
        /**
         * @brief 경로로 규칙을 고르는 칸(이름 · 조건)만 적은 글입니다. 규칙의 압축 설정은 들지 않는다.
         * @details 모델이 꺼낸 내장 이미지는 고른 규칙의 이름이 원본 폴더다 — 이 글이 바뀌면 그 자리가 바뀔 수 있어 모델의 원본 해시에 섞는다(`ModelImportUtil::mixExternalFiles`). 설정만 바뀐 규칙은 텍스처 임포트가 따라간다.
         */
        string makeSelectionText() const;
        /** @brief @p relativePath 가 공유 원본이면 폴더에 적힌 규칙 이름(소문자)을, 아니면 빈 글을 돌려줍니다. */
        static string findSharedRuleName( string_view relativePath );

        /**
         * @brief 맨 끝이 아닌 자리에 있는 조건 없는 규칙의 인덱스입니다. 없으면 비어 있습니다.
         *
         * @details 조건 없는 규칙은 나머지를 받는 규칙(`Fallback_Default`)이라 맨 끝에 하나만 둡니다. 맨 끝의 캐치올은 정상이고 흔한 쓰임이라
         *          "비어 있다" 만 보지 않고 "비어 있는데 뒤에 규칙이 더 있다" 를 봅니다. 로드는 이 자리가 있으면 오류로 멈춥니다.
         */
        [[nodiscard]] optional<uint32> findShadowingRuleIndex() const;

    private:
        /**
         * @brief `inherits` 가 가리키는 프리셋을 @p inoutRule 의 바탕으로 적용합니다. `inherits` 가 없으면 아무것도 하지 않고 true 입니다.
         * @details 찾기는 그 시점까지 파싱된 프리셋만 본다. 오타이거나 부모를 아래쪽에 적었으면 오류를 남기고 false 를 반환한다.
         *          상속이 통째로 사라진 채 기본값으로 임포트되면 아무도 알 수 없기 때문이다.
         */
        [[nodiscard]] bool applyInheritance( const sw::JSONValue& jsonValue, TextureImportRule& inoutRule ) const;
        /** @brief 빈 설정에 @p jsonString 을 읽습니다. `load` 가 새 값에 부르므로 진 읽기의 반쯤 읽은 표는 버려진다. */
        [[nodiscard]] bool readJSONString( string_view jsonString );

    private:
        map<string, TextureImportRule> _mapPreset;
        vector<TextureImportRule>      _listRule;
    };
} // namespace sw::editor
