#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"

#include "Editor/Common/Asset/AssetImportPathFilter.h"

#include "Engine/Data/Serialization/Serializer/SerializePurpose.h"
#include "Engine/Rendering/Graphics/Texture/TextureFormatFamily.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AssetImportOverride;
} // namespace sw

namespace sw::editor
{
    enum class ImageContentKind : uint8; // RawImageData.h — 값으로만 넘겨 헤더를 끌어오지 않는다

    /**
     * @enum TextureSwizzle
     * @brief 채널 순서입니다. 기본은 RGBA 이고, UI 용 BGRA(D3D9 의 `A8R8G8B8` 과 같은 메모리 순서), 불투명 RGB1 이 있습니다.
     */
    ENUM()
    enum class TextureSwizzle : uint8
    {
        RGBA = 0,
        BGRA,
        RGB1,
    };

    /**
     * @enum TextureKind
     * @brief 텍스처의 쓰임입니다. 원본 `.meta` 의 임포트 예외 `kind` 가 선언하고, 설정 파일(`TextureImportConfig.json` 의 `kinds`)이 쓰임마다 압축 · 색 공간을 정합니다.
     * @details 파일 · 폴더 이름으로 쓰임을 짐작하지 않는다. 이름 꼬리를 안 따른 노멀 맵이 sRGB 색으로 조용히 구워지기 때문이다. 선언이 없는 원본은 임포트 오류다.
     *          유니티 TextureImporter 의 Texture Type, 언리얼 Compression Settings 자리다. 같은 쓰임 안의 차이(빠른 압축 · 밉 끄기)는 그 원본 `.meta` 의 예외로 적는다.
     */
    ENUM()
    enum class TextureKind : uint8
    {
        Color = 0, ///< 색(알베도 · 발광 · 입자 · 팔레트). sRGB
        Normal,    ///< 탄젠트 공간 노멀 맵. 선형
        ORM,       ///< 가림 · 거칠기 · 금속도를 채널에 묶은 맵(glTF 배치). 선형
        Roughness, ///< 회색 거칠기 맵. 선형
        HDR,       ///< 높은 범위 환경 맵(`.hdr`)
        UI,        ///< UI · 커서 · 입력 아이콘. 밉 없음
        LUT,       ///< 색 보정 · 톤 곡선 룩업 띠. 밉 없음
        PixelArt,  ///< 픽셀 아트 스프라이트 · 타일. 비압축, 밉 없음
        Data,      ///< 압축하지 않는 선형 데이터(지형 디테일)
    };

    /**
     * @enum TextureRoughnessChannel
     * @brief 노멀 분산 거칠기(`TextureImportRule::_normalRoughnessSource`)가 고치는 거칠기 채널입니다. 언리얼 Composite Texture Mode(Add Normal Roughness To Green 류) 자리다.
     */
    ENUM()
    enum class TextureRoughnessChannel : uint8
    {
        Green = 0, ///< ORM · ARM(glTF 배치, G 가 거칠기)
        RGB,       ///< 회색 거칠기 맵(R = G = B). 어느 채널을 읽어도 같도록 셋을 함께 고친다
    };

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

    /**
     * @struct TextureKindRule
     * @brief 쓰임(`TextureKind`) 하나의 압축 · 색 공간 설정입니다. 설정 파일(`TextureImportConfig.json`)의 `kinds` 가 쓰임마다 하나씩 적습니다.
     * @details 형식은 이름이 아니라 `TextureImportFormat` 으로 든다 — 이름은 설정을 읽을 때 한 번 풀고 모르는 이름은 그때 거절한다. 쓰는 쪽에 "못 푸는 형식" 이 없다.
     *          키는 `PROPERTY` 이고(`JSONFields`), 원본 하나의 짝인 곁 파일 이름 칸은 여기 없어 설정에 적으면 모르는 키 오류다(`TextureImportRule`).
     *          커버리지 보존 밉 · 색 팽창은 언리얼 텍스처 설정의 Mip Gen, 유니티의 Mip Maps Preserve Coverage · Alpha Is Transparency 자리다. 둘 다 기본이 꺼짐이라 기존 결과는 그대로다.
     */
    REFLECT()
    struct TextureKindRule
    {
        REFLECT_BODY();

        PROPERTY()
        TextureImportFormat _format{ TextureImportFormat::BC7 };
        PROPERTY()
        TextureSwizzle _swizzle{ TextureSwizzle::RGBA };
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
        float32 _mipCoverageAlphaRef{ 0.5f }; ///< 커버리지 보존 밉의 알파 문턱이다. 머티리얼의 알파 테스트 문턱과 같게 둔다
        PROPERTY()
        TextureRoughnessChannel _normalRoughnessChannel{ TextureRoughnessChannel::Green }; ///< 노멀 분산 거칠기가 고치는 채널

        TextureKindRule()
            : _bGenerateMips{ SW_TRUE }
            , _bSRGB{ SW_TRUE }
            , _bInvertGreen{ SW_FALSE }
            , _bQuickCompress{ SW_FALSE }
            , _bPreserveMipCoverage{ SW_FALSE }
            , _bDilateColor{ SW_FALSE }
            , _reserved{ 0 }
        {
        }
    };

    /**
     * @struct TextureImportRule
     * @brief 텍스처 원본 하나의 임포트와 압축 규칙입니다 — 쓰임의 설정(`TextureKindRule`)에 그 원본 `.meta` 의 예외를 얹고, 원본 하나에만 뜻이 있는 칸을 더합니다.
     * @details 적지 않은 칸은 쓰임(`kind`)의 설정 값, 그것도 없으면 기본값이다. 채널 팩은 언리얼 텍스처 설정의 Composite Texture 자리다.
     */
    REFLECT()
    struct TextureImportRule : public TextureKindRule
    {
        REFLECT_BODY();

        PROPERTY( Name = "kind" )
        TextureKind _kind{ TextureKind::Color }; ///< 이 규칙의 쓰임. 원본 `.meta` 가 선언하고 설정이 그 쓰임의 값을 준다(원본 해시에는 들지 않는다. 해석한 칸이 든다)
        PROPERTY( Name = "channelSources" )
        vector<string> _listChannelSource{}; ///< 채널 팩. n 번째 글은 결과의 n 번째 채널(R · G · B · A)에 넣을 회색 맵 파일 이름이다(원본과 같은 폴더, 그 파일의 R 채널). 빈 글은 원본 채널을 둔다. 목록이 비면 팩하지 않는다
        /**
         * 노멀 분산 거칠기(Toksvig, 언리얼 Composite Texture 의 노멀 거칠기)가 읽을 노멀 맵의 파일 이름이다(원본과 같은 폴더). 밉마다 그 노멀들의 평균 길이로 잰 분산을 거칠기에 더한다.
         * 원본 하나의 짝이라 그 원본 `.meta` 에 적는다. 비면 끈다
         */
        PROPERTY( Name = "normalRoughnessSource" )
        string _normalRoughnessSource{};

        /**
         * @brief 원본의 픽셀 값으로 본 내용 @p content 가 이 규칙의 쓰임과 어긋나면 true 입니다(`RawImageData::classifyContent`).
         * @details 쓰임은 `.meta` 에 손으로 적어 틀려도 형식이 막지 못한다 — 노멀 맵을 Color 로 선언하면 sRGB 곡선이 걸리고, 색을 Normal 로 선언하면 BC5 가 B 를 버려 말없이 틀린 그림이 된다.
         *          Normal 은 노멀 맵이 아닌 내용과, 색 · 마스크(Color · ORM · Roughness)는 노멀 맵인 내용과 어긋난다. 그림 · 표 · 데이터(UI · PixelArt · LUT · Data · HDR)는 어떤 색도 정상이라 보지 않는다.
         *          언리얼은 임포트 뒤 내용으로 노멀 맵을 판별해 압축 설정을 바꾼다(기억에 의존한 비교). 이 엔진은 선언이 정본이라 바꾸지 않고 임포터가 경고한다(`TextureImporter.KindContentMismatch`).
         */
        [[nodiscard]] bool isMismatchedContent( ImageContentKind content ) const;
    };

    /** @brief 텍스처 규칙 해석의 결과입니다(`TextureImportConfig::resolveRule`). 오류가 없으면 `_bMatched` 가 참이다. */
    using TextureImportRuleMatch = AssetImportRuleMatch<TextureImportRule>;

    /**
     * @class TextureImportConfig
     * @brief TextureImportConfig.json 의 쓰임(`TextureKind`)마다의 압축 설정을 읽고, 원본 `.meta` 가 선언한 쓰임과 예외로 규칙을 풉니다.
     * @details 설정은 모든 쓰임을 한 번씩 적어야 한다(빠진 쓰임 · 모르는 이름은 로드 오류). 경로 · 파일 이름은 보지 않는다.
     */
    class TextureImportConfig
    {
    public:
        TextureImportConfig();
        ~TextureImportConfig() = default;

        /** @brief 파일에서 설정을 로드합니다. 규칙 파일은 필수다 — 없거나 읽지 못하면 오류를 남기고 false 입니다(기본 규칙으로 임포트하면 결과가 말없이 바뀐다). */
        [[nodiscard]] bool loadFromFile( const AbsolutePath& configPath );

        /** @brief 글에서 설정을 파싱합니다. 글은 JSON 입니다. 틀리면 false 이고 설정은 부르기 전 그대로입니다(핫 리로드가 틀린 규칙 파일 때문에 쓰던 규칙을 잃지 않는다). */
        [[nodiscard]] bool load( string_view text );

        /**
         * @brief 원본 @p relativePath 서술의 임포트 예외 @p listOverride 가 선언한 쓰임(`kind`)의 설정 위에 나머지 예외를 마지막 층으로 읽습니다. 우선순위는 쓰임 < 서술이다.
         * @details 규칙 파일과 같은 파서(`JSONFields`)다. `kind` 가 없거나 모르는 쓰임이면 고를 수 있는 쓰임을 적은 `_error` 다(이름으로 짐작해 제안하지 않는다).
         *          모르는 키 · 틀린 값 · 짝 없는 sRGB 도 `_error` 다(임포트 오류). @p relativePath 는 오류 글에만 쓴다.
         */
        [[nodiscard]] TextureImportRuleMatch resolveRule( string_view relativePath, const vector<AssetImportOverride>& listOverride ) const;

        /** @brief 서술 예외에서 쓰임을 선언하는 키입니다(`TextureImportRule::_kind` 의 칸 이름과 같다). */
        static constexpr string_view kKindKey = "kind";

        /** @brief 쓰임 @p kind 의 설정입니다. 읽은 설정은 모든 쓰임을 든다(로드가 확인한다). */
        [[nodiscard]] const TextureImportRule& getKindRule( TextureKind kind ) const;

        /** @brief 공유 원본 폴더 이름입니다(`Content/<x>/raw/textures/extracted/<묶음>/`). 모델이 꺼낸 내장 이미지가 여기에 내용 키 이름으로 한 벌만 있다. */
        static constexpr string_view kSharedFolderName = "extracted";
        /**
         * @brief 묶음 @p group 의 공유 원본 경로입니다(원본 쪽 도메인 폴더 `Content/<x>/raw` → `Content/<x>/raw/textures/extracted/<소문자 묶음>/<키><확장자>`).
         * @details 묶음은 같은 바이트를 다른 쓰임으로 꺼낼 때 파일을 가르는 폴더일 뿐이고 임포트는 보지 않는다(쓰임은 그 원본 `.meta` 가 선언한다).
         */
        static AbsolutePath makeSharedSourcePath( const AbsolutePath& sourceDomainFolder, string_view group, string_view key, string_view extension );
        /** @brief @p relativePath 가 공유 원본 폴더(`…/textures/extracted/<묶음>/…`) 아래면 true 입니다. 자리만 보고 쓰임은 보지 않는다. */
        static bool isSharedSource( string_view relativePath );

    private:
        /** @brief 빈 설정에 @p text 를 읽습니다. `load` 가 새 값에 부르므로 진 읽기의 반쯤 읽은 표는 버려진다. */
        [[nodiscard]] bool readKinds( string_view text );

    private:
        vector<TextureImportRule> _listKindRule; ///< 쓰임 값(`TextureKind`)마다 한 줄
    };
} // namespace sw::editor
