#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/File/FileWritePolicy.h"
#include "Core/Path/AbsolutePath.h"

namespace sw
{
    enum class TextureFormatUsage : uint8;

    struct TextureFormatFamily;

    class TaskSubsystem;
} // namespace sw

namespace sw::editor
{
    struct AssetImportSummary;
    struct AssetSourceBatch;
    struct RawImageData;
    struct TextureImportRule;

    class TextureImportConfig;
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @struct TextureImportResult
     * @brief 텍스처 임포트 결과입니다.
     */
    struct TextureImportResult
    {
        string                 _sourcePath;
        string                 _outputPath;
        uint64                 _sourceSizeBytes;
        uint64                 _outputSizeBytes;
        uint32                 _width;
        uint32                 _height;
        uint32                 _mipCount;
        uint32                 _sourceChannelCount; ///< 원본 이미지의 채널 수(1 회색 · 2 회색+알파 · 3 RGB · 4 RGBA). 압축 형식과 알파 유무를 고르는 근거다.
        uint8                  _bSuccess : 1;
        [[maybe_unused]] uint8 _reserved : 7;

        TextureImportResult()
            : _sourcePath{}
            , _outputPath{}
            , _sourceSizeBytes{ 0 }
            , _outputSizeBytes{ 0 }
            , _width{ 0 }
            , _height{ 0 }
            , _mipCount{ 0 }
            , _sourceChannelCount{ 0 }
            , _bSuccess{ SW_FALSE }
            , _reserved{ 0 }
        {
        }
    };
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @struct TextureImporter
     * @brief DirectXTex 로 소스 이미지(PNG/JPG 등)를 DDS 텍스처(밉맵 · 압축)로 임포트하는 에디터 애셋 임포터입니다.
     */
    struct TextureImporter
    {
        /**
         * @brief 원본 이미지(`raw/<도메인>/textures/…`)와 임포트한 DDS(`<도메인>/textures/…`)가 함께 쓰는 폴더 이름입니다(정체성 규칙 `AssetIdentity.json` 의 산출물 폴더).
         * @details 원본 확장자는 `AssetIdentityRules::isImportSource( kImportFolder, … )` 가 답한다.
         */
        static constexpr string_view kImportFolder = "textures";
        /** @brief 임포트한 텍스처의 확장자입니다(DDS). 이 확장자인 파일은 원본이 아니라 임포트 결과다. */
        static constexpr string_view kImportedExtension = ".dds";
        /** @brief Radiance RGBE 원본의 확장자입니다. 1 을 넘는 값을 가져 부동소수점으로 읽고 HDR 포맷으로만 임포트하며, 시트 원본이 아니다. */
        static constexpr string_view kHDRSourceExtension = ".hdr";

        /**
         * @brief 텍스처 파일 하나를 주어진 임포트 규칙에 따라 DDS 로 임포트합니다.
         * @param sourcePath 원본 소스 이미지 경로입니다.
         * @param outputPath 출력 DDS 경로입니다.
         * @param rule 적용할 임포트 규칙입니다.
         * @param pOutResult 임포트 결과의 세부 정보입니다. 생략할 수 있습니다.
         * @param pTaskManager 밴드 압축을 나눠 돌릴 작업 시스템입니다. 생략하면(nullptr) 부른 스레드가 차례로 압축하며 결과 바이트는 같습니다.
         * @details 일괄 임포트는 이 함수를 워커에서 부른다. 워커는 에디터 서비스 범위를 읽을 수 없으므로(`findEditorScope`) 작업 시스템은 안에서 찾지 않고 인자로 받는다.
         * @return 성공하면 true 입니다.
         */
        [[nodiscard]] static bool importTexture( const AbsolutePath& sourcePath, const AbsolutePath& outputPath, const TextureImportRule& rule, TextureImportResult* pOutResult = nullptr,
                                                 TaskSubsystem* pTaskManager = nullptr );
        /**
         * @brief 이미 읽은 RGBA 이미지 @p rawImage 를 규칙대로 DDS 로 씁니다(`importTexture` 의 읽은 뒤 단계). 스위즐 · G 반전이 @p rawImage 를 바꿉니다.
         * @details 채널 팩 · 색 팽창은 읽기 단계라 부른 쪽 몫이다. 다른 임포트가 메모리에서 만든 이미지(옷차림 아틀라스)를 원본 파일 없이 결과 자리에 굽는 길이다.
         * @param sourcePath 로그 · 결과에 적는 원본 이름입니다.
         */
        [[nodiscard]] static bool importTextureImage( RawImageData& rawImage, const AbsolutePath& sourcePath, const AbsolutePath& outputPath, const TextureImportRule& rule,
                                                      TextureImportResult* pOutResult = nullptr, TaskSubsystem* pTaskManager = nullptr );

        /** @brief 스위즐이나 그린 채널 반전 같은 채널 조작을 적용합니다. */
        static void applyChannelManipulations( RawImageData& rawImage, const TextureImportRule& rule, size_t totalPixels );

        /**
         * @brief 핫 리로드가 넘긴 텍스처 파일 가운데 소스 이미지를 임포트합니다. 원본 트리의 `textures/` 아래 소스 이미지를 결과 트리 같은 자리의 DDS 로 만듭니다.
         * @details 런타임은 DDS 만 읽으므로 소스 이미지는 임포트하는 것이 리로드다. 임포트한 DDS 를 쓰면 다음 감시 이벤트로 들어오고,
         *          텍스처 캐시가 다시 읽는다. 임포트 설정은 매번 읽으므로 규칙을 고치면 재시작 없이 반영된다.
         *          `.hdr` 는 부동소수점으로 읽어 BC6H 와 RGBA16F 로만 임포트한다. 규칙의 포맷이 8비트이면 실패한다. 원본 트리의 `textures/` 밖 소스 이미지는 경고만 한다.
         *          바뀐 원본만 임포트한다(`AssetImportDigestUtil::importSources`). 루트 전체의 대조는 `importAllTextures`(`App --import-textures`)가 한다.
         *          워커에서 불린다(`AssetHotReloadSubsystem` 의 임포트 잡) — UI 서브시스템을 건드리지 않고 공유 상태를 두지 않는다. 소스 이미지는 임포트했든 경고만 했든 처리한 것이고 `.dds` 는 처리하지 않은 것이다.
         */
        static void importChangedSources( AssetSourceBatch& batch );

        /**
         * @brief 원본 트리(`Content_Raw`)의 모든 `textures/` 원본을 그 폴더의 `import.stamp` 와 대조합니다. @p mode 가 Apply 이면 어긋난 것을 임포트합니다.
         * @details 절차는 `AssetImportDigestUtil::importAll` 을 따른다. 스탬프 한 줄은 `<원본 해시> <DDS 해시> <원본 폴더 기준 상대 경로>` 형식이다. 원본 해시는 원본 바이트와 적용한 규칙
         *          (`computeSourceHash`)으로 계산하므로 규칙만 바꿔도 어긋남이 된다. DDS 해시는 임포트된 결과 그대로이므로 손으로 바꾼 DDS 도 잡힌다.
         *          판정은 파일 시간이 아니라 내용으로 한다. 원본과 DDS 를 둘 다 커밋하므로 `git` 이 시간 순서를 임의로 뒤집기 때문이다.
         *          원본이 사라진 스탬프 줄도 어긋남이다. Apply 는 줄만 지우고 DDS 는 두므로, 남은 DDS 는 사람이 정리한다.
         *          `.hdr` 는 부동소수점으로 읽어 BC6H 와 RGBA16F 로만 임포트한다. 규칙의 포맷이 8비트이면 그 원본의 실패로 보고한다.
         * @param contentRoot `Content/` 의 절대 경로입니다.
         * @param config 원본마다 규칙을 고르는 임포트 설정입니다. 콘텐츠 루트 기준 상대 경로로 매칭합니다.
         */
        [[nodiscard]] static AssetImportSummary importAllTextures( const AbsolutePath& contentRoot, const TextureImportConfig& config, WriteMode mode );

        /**
         * @brief 원본 하나를 형식 묶음 @p family 의 쿠킹 변형으로 @p outputPath 에 씁니다. 원본 + 규칙이 중간본이고, 압축은 묶음마다 여기서 한다.
         * @details 밉 체인까지는 BC 임포트와 같은 함수다(같은 4 배수 다시 표본 · 같은 필터). 비압축 용도는 규칙 그대로, HDR 은 묶음의 형식(R16G16B16A16_FLOAT)으로 임포트한다. 인코더가 없는 형식이면 오류다.
         */
        [[nodiscard]] static bool cookTextureVariant( const AbsolutePath& sourcePath, const AbsolutePath& outputPath, const TextureImportRule& rule, const TextureFormatFamily& family, TaskSubsystem* pTaskManager = nullptr );
        /**
         * @brief 이미 읽은 RGBA 이미지 @p image 를 묶음 @p family 의 변형으로 씁니다(`cookTextureVariant` 의 읽은 뒤 단계, `importTextureImage` 의 짝). @p image 는 바꾸지 않는다.
         * @details 메모리에서 만든 이미지(옷차림 아틀라스)가 BC 본과 같은 이미지로 변형을 굽는 길이다. 채널 팩 · 색 팽창은 부른 쪽 몫이다.
         * @param sourcePath 로그에 적는 원본 이름입니다.
         */
        [[nodiscard]] static bool cookTextureVariantImage( const RawImageData& image, const AbsolutePath& sourcePath, const AbsolutePath& outputPath, const TextureImportRule& rule,
                                                           const TextureFormatFamily& family, TaskSubsystem* pTaskManager = nullptr );
        /**
         * @brief 이미 만든 RGBA8 밉 사슬 @p listMip(밉 0 부터, 밉 n 의 한 변은 max(1, 한 변 >> n))을 묶음 @p family 의 @p usage 형식으로 인코딩해 DDS 로 씁니다(`cookTextureVariantImage` 의 밉 뒤 단계).
         * @details 밉을 스스로 만드는 에셋(임포스터 아틀라스는 프레임 안에서만 줄인다)이 BC 본과 같은 밉으로 변형을 굽는 길이다.
         * @param bSRGB 색 공간이 sRGB 인 밉이면 true 입니다. 묶음 형식의 sRGB 짝을 머리에 적는다(BC 본의 `_SRGB` 와 같다).
         * @return 짝이 없는 형식에 @p bSRGB 이거나 인코더가 없는 형식(비압축 · HDR 용도 포함)이면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool writeVariantMipChain( const vector<const uint8*>& listMip, uint32 width, uint32 height, const TextureFormatFamily& family, TextureFormatUsage usage,
                                                        bool bSRGB, const AbsolutePath& sourcePath, const AbsolutePath& outputPath, TaskSubsystem* pTaskManager = nullptr );
        /** @brief BC 본의 원본 해시 @p sourceHash 에 변형 인코더 판과 묶음 @p family 의 형식을 섞은 변형 원본 해시입니다(변형 스탬프 · 아틀라스 스탬프가 같은 섞기를 쓴다). */
        [[nodiscard]] static uint64 mixVariantHash( uint64 sourceHash, const TextureFormatFamily& family );
        /** @brief 쿠킹 묶음 @p listCookFamily 마다 `mixVariantHash` 와 접미사(결과 파일 이름)를 섞습니다. 한 임포트가 BC 본과 변형을 함께 굽는 에셋(옷차림 아틀라스 · 임포스터)의 스탬프다. */
        [[nodiscard]] static uint64 mixCookFamiliesHash( uint64 hash, const vector<TextureFormatFamily>& listCookFamily );

        /**
         * @brief 접미사를 가진 묶음 @p family(ASTC · ETC2 — 모든 배포 대상의 합, `TextureFormatFamily::resolveCookFamilies`)로 모든 원본의 변형을 굽습니다(`App --cook-texture-variants` · `--check-texture-variants`).
         * @details 임포트한 DDS 곁에 쓰고 원본 폴더의 `import<접미사>.stamp` 로 대조한다(`AssetImportDigestUtil`). 곁 파일 규칙으로 팩에 담긴다(`SW_ASSET_COMPANION`).
         */
        [[nodiscard]] static AssetImportSummary cookTextureVariants( const AbsolutePath& contentRoot, const TextureImportConfig& config, const TextureFormatFamily& family, WriteMode mode );

        /**
         * @brief 원본 id 에 해당하는 DDS id 를 만듭니다(`raw/<x>/textures/<y>.png` → `imported/<x>/textures/<y>.dds`). 원본 트리의 `textures/` 아래가 아니면 빈 값입니다.
         */
        static string makeImportedTexturePath( string_view rawTexturePath );
        /** @brief `makeImportedTexturePath` 의 디스크 경로 판입니다(콘텐츠 루트 @p contentRoot 기준, `Content_Raw/<x>/textures/<y>.png` → `Derived/Imported/<x>/textures/<y>.dds`). */
        static AbsolutePath makeImportedTexturePath( const AbsolutePath& contentRoot, const AbsolutePath& rawTexturePath );
        /** @brief 텍스처 칸에 놓은 에셋 @p path 의 쿠킹본 에셋 id 입니다 — 쿠킹본이면 그대로, 원본 이미지면 임포트한 자리다. 산출물 자리가 없는 원본은 @p path 그대로라 칸의 종류 검사가 거절한다. */
        static string resolveTextureAsset( string_view path );

        /**
         * @brief 원본 바이트, 규칙(해석한 DXGI 포맷, 스위즐, 밉, sRGB, 그린 반전, 켠 후처리), 채널 팩 입력의 바이트, 임포터 버전을 섞어 FNV-1a 64 해시를 계산합니다. 원본이나 팩 입력을 읽지 못하면 0 입니다.
         * @param outListInput 채널 팩 입력 파일의 자리를 더합니다(`IRawAssetImporter::computeSourceHash` 의 입력 기록).
         */
        static uint64 computeSourceHash( const AbsolutePath& sourcePath, const TextureImportRule& rule, vector<AbsolutePath>& outListInput );
        /** @brief 원본 해시에 섞는 규칙 글입니다(임포터 판 · 해석한 형식 · 스위즐 · 켠 후처리). 채널 팩 이름은 원본 곁 파일이라 `computeSourceHash` 가 덧붙인다. */
        static string makeRuleText( const TextureImportRule& rule );

        /**
         * @brief 에디터 설정을 거치지 않은 기본 임포트 설정 경로(`<프로젝트>/Config/Editor/TextureImportConfig.json`)를 반환합니다.
         * @details 헤드리스 임포트와 테스트가 쓴다. 에디터가 떠 있을 때는 `EditorToolDefaults` 가 정한 경로를 쓴다(`importChangedSources`).
         *          프로젝트 루트(`ProcessRoots`)는 기동 때 정한 값이라 워커에서 불러도 된다.
         */
        static AbsolutePath makeDefaultImportConfigPath();
    };
} // namespace sw::editor
