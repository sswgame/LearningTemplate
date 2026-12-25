/**
 * @file AssetDatabase.h
 * @brief 에셋 정체성의 규칙(`AssetIdentityRules`), 원본 곁의 서술(`AssetMeta`), 그리고 콘텐츠 루트를 훑어 지은 GUID ↔ 에셋 id 색인(`AssetDatabase`)입니다.
 * @details 정체성은 무작위 GUID(`AssetGUID`)다 — 경로 id 는 옮기면 바뀌어 리다이렉트 표가 영구히 자란다. 모든 파일이
 *          곁의 `<파일>.meta` 에 든다(유니티 `.meta`, Godot 4.4 의 `.uid` 곁 파일과 같은 자리). 도구가 만들고 짝을 지킨다 — 사람은 서술을 만지지 않는다
 *          (`py -3 -m Scripts asset-ids --fix` · 에디터 옮기기 · 복제 · 가져오기 · 내용 바꾸기).
 *          임포트 산출물(원본과 같은 상대 경로의 `Content/common/resource/models/<이름>.mesh`, 커밋한다)은 자기 곁 `.meta` 가 없고, 정체성은 원본 `.meta` 의 산출물 표(`AssetMeta::_listOutput` — 이름 → GUID)에 있다.
 *          유니티 `.meta` 의 하위 에셋 표(`internalIDToNameTable`) 자리다. 임포터가 표를 결과에 맞추고(새 이름은 `AssetGUID::fromName( 원본, 이름 )`, 있던 이름은 그 GUID 그대로), 색인은 표의 줄을 산출물마다 적어
 *          참조가 산출물도 GUID 하나로 가리킨다(원본을 옮겨도 · 다시 임포트해도 그대로다). 자기 정체성(곁 `.meta`)이 있는 파일은 산출물 자리에 있어도 사람이 적는 에셋이다.
 *          색인을 짓다 만난 결함(겹친 GUID · 짝 없는 `.meta` · `.meta` 없는 파일)은 모두 문제 목록으로 낸다 — 고르거나 새 GUID 로 메우지 않는다(폴백 없음).
 *          개발 실행은 이 색인을 런타임 색인(`AssetIndex`)의 층으로 건다(`AssetManager`), 배포 구성은 팩마다 든 `assetindex.xml` 을 건다.
 *          `.meta` · 리다이렉트 표를 XML 로 읽어서 직렬화 폴더에 둔다. 언리얼 AssetRegistry 도 CoreUObject 직렬화 위에 있다(콘텐츠 경로 층은 이것을 모른다). keep-old-name
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Data/Content/AssetGUID.h"
#include "Engine/Data/Content/AssetIDKey.h"
#include "Engine/Data/Content/AssetIndex.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AssetScanCache;
    class ValidationContext;
    enum class ContentRootKind : uint8;

    /** @brief 콘텐츠 파일 하나가 정체성을 어디에 드는가입니다(`AssetIdentityRules::classify`). */
    ENUM()
    enum class AssetIdentityKind : uint8
    {
        Skipped, ///< 정체성이 없는 파일(골든 · 출처 문서 · 도구 설정)
        Sidecar, ///< 원본의 서술 `<파일>.meta` 자신
        Source,  ///< 원본 — 곁의 `.meta` 가 정체성을 든다. 곁 `.meta` 가 없는 임포트 산출물도 이 자리다(정체성은 원본 `.meta` 의 표 줄)
    };

    /**
     * @brief 임포트 원본 종류 하나입니다 — 원본 폴더 이름 · 원본 확장자 · 그 원본에서 나오는 산출물 접미사.
     * @details 산출물은 원본에서 만들어 원본의 콘텐츠 상대 경로를 그대로 따른 `Content/` 자리에 두고 커밋한다
     *          (`raw/common/models/x.glb` → `common/models/x.mesh` · `common/models/x/…`). 한 접미사(모델의 `.material`)는 그 형식 폴더의 같은 상대 경로에 둔다(`common/materials/x/…`, `_formatFolder`).
     *          원본이 곧 런타임 에셋인 줄(음성)만 원본을 콘텐츠 트리에 두고 팩에 담는다(`_bPackedSource`). 언리얼은 원본 아트를 Content 밖에 두고, 유니티는 원본(.wav)이 곧 에셋이라 빌드에 든다.
     */
    REFLECT()
    struct SW_API AssetImportedFolder
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _folder; ///< 원본이 놓이는 폴더 이름(`textures` · `voice`) — 임포터가 자기 원본 확장자를 묻는 열쇠다(`forEachSourceExtension`)
        PROPERTY( Required )
        vector<string> _listSourceExtension;
        PROPERTY( Required )
        vector<string> _listOutputSuffix; ///< 그 원본에서 나오는 산출물의 접미사 — 나오지 않는 종류(손으로 적은 글)는 산출물로 풀리지 않는다
        PROPERTY( Required )
        bool _bGeneratedReferrers{ false }; ///< 산출물 안의 글 에셋(임포터가 쓴 머티리얼 · 프리팹)은 참조자로 훑지 않는다. 임포터의 몫이다 NOLINT(sw-bool-flag): 집합체다(중괄호 · 지정 초기화로 만든다) — C++17 비트필드는 기본값을 둘 수 없어 `T x;` 가 값을 남기지 않는다
        PROPERTY()
        bool _bPackedSource{ false }; ///< 원본이 원본 도메인(`raw/`)이 아니라 콘텐츠 트리의 `_folder` 에 있고 원본 확장자 파일을 팩에 담는다 NOLINT(sw-bool-flag): 위 칸과 같다(집합체)

        PROPERTY()
        string _formatFolderSuffix{}; ///< 이 접미사의 산출물은 원본 줄기 곁이 아니라 형식 폴더 `_formatFolder` 에 둔다(`.material`). 빈 글이면 모두 줄기 곁이다
        PROPERTY()
        string _formatFolder{}; ///< 그 형식 폴더 이름이자 산출물 이름의 첫 마디(`materials` — `/materials/x.material`)

        /**
         * @brief 원본 줄기 폴더 @p sideFolderID(`common/models/a/b`)의 형식 폴더 쪽 자리(`common/materials/a/b`)입니다. 나누지 않는 줄이거나 `_folder` 아래가 아니면 빈 글입니다.
         * @details 형식 폴더 안에 다른 형식 폴더를 두지 않는 규칙(FolderLayout 5)의 계산은 이 형식의 세 함수뿐이다(파이썬 `asset_guid.ImportedFolder`).
         */
        [[nodiscard]] string makeFormatFolderID( string_view sideFolderID ) const;
        /** @brief 줄기 꼴 산출물 id(`common/models/a/materials/x.material`)를 놓는 자리(`common/materials/a/x.material`)로 바꿉니다. 형식 폴더로 나누지 않는 산출물은 그대로다. */
        [[nodiscard]] string placeOutput( string_view sideID ) const;
        /**
         * @brief `placeOutput` 의 짝입니다 — 놓인 자리 @p outputID(파일이나 폴더)의 줄기 꼴을 돌려줍니다. 형식 폴더와 무관한 자리는 그대로다.
         * @details 형식 폴더에 있어야 할 산출물이 줄기 곁(`models/a/materials/x.material`)에 있으면 산출물이 아니다(빈 글).
         */
        [[nodiscard]] string findSideOutput( string_view outputID ) const;

        /**
         * @brief 팩 포함 원본 폴더(`_bPackedSource`, `_folder` 구간 아래)의 파일 @p path 를 팩에서 빼면 true 입니다. 원본 확장자 파일과 그 산출물만 담고 나머지(장부 · 서술)는 뺀다.
         * @details 원본 도메인 줄과 `_folder` 밖의 파일은 뺄 것이 없다(false). 폴더 판정은 `makePackedOutputID` 와 같은 함수(`isUnderFolder`)다.
         */
        [[nodiscard]] bool isExcludedFromPack( string_view path ) const;
        /**
         * @brief 팩 포함 원본 @p sourceID(`game/x/voice/line.wav`)의 산출물 자리(`game/x/voice/line.visemes.xml`)입니다. 원본이 `<@p folder>/` 안(도메인 바로 아래도 된다)에 없거나
         *        @p sourceExtension 으로 끝나지 않거나 원본 도메인(`raw/`) 안이면 빈 글입니다.
         * @details 산출물은 원본 곁의 같은 줄기다. 규칙 표의 줄(`AssetIdentityRules::makeOutputID`)과 런타임의 곁 파일 규칙(`VisemeTrack::makePathForAudio`)이 이 함수 하나를 쓴다.
         *          런타임은 개발 정책 파일을 읽지 않으므로 줄 대신 폴더와 확장자를 넘긴다.
         */
        [[nodiscard]] static string makePackedOutputID( string_view sourceID, string_view folder, string_view sourceExtension, string_view outputName );
        /**
         * @brief 뿌리가 @p sourceRoot 인 원본의 몸 @p body(원본 도메인 줄은 `raw/` 를 뗀 자리, 팩 포함 줄은 원본 id)가 이 줄의 원본이면 그 확장자, 아니면 nullptr 입니다.
         * @details 줄기가 남아야 한다(확장자만인 이름은 아니다). 산출물 자리 짓기(`makeOutputID`)와 거꾸로 찾기(`collectImportedOutputs`)가 같은 판정을 쓴다.
         */
        [[nodiscard]] const string* findSourceExtension( ContentRootKind sourceRoot, string_view body ) const;

    private:
        /** @brief @p path 의 폴더 구간에 @p folder 가 있으면 true 입니다(대소문자 무시, 구간 경계에서만 맞춰 `voices/` · `xvoice/` 는 아니다). 도메인 바로 아래 폴더도 된다. */
        [[nodiscard]] static bool isUnderFolder( string_view path, string_view folder );
    };

    /** @brief 여러 원본이 나눠 쓰는 산출물의 종류 하나입니다 — 형식 폴더와 접미사(`AssetIdentityRules::isSharedOutput`). */
    REFLECT()
    struct SW_API AssetSharedOutput
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _folder; ///< 도메인의 형식 폴더 이름(`animation`)
        PROPERTY( Required )
        string _suffix; ///< 그 폴더의 산출물 접미사(`.animclip`)
    };

    /** @brief 임포트 산출물 자리 하나가 가리킬 수 있는 원본 하나입니다(`AssetIdentityRules::collectImportedSources`). */
    struct AssetImportedSource
    {
        string _sourceID;   ///< 원본 에셋 id(`raw/common/models/a/b.glb`, 팩 포함 줄은 `common/voice/a.wav`)
        string _outputName; ///< 원본 안의 산출물 이름 — 줄기 꼴 산출물 id 에서 원본 줄기를 뺀 나머지(`.mesh` · `/materials/mi_eyes.material`)
    };

    /**
     * @struct AssetIdentityRules
     * @brief 정체성 규칙 파일(`kConfigFile`)입니다. 파이썬 도구(`Scripts/assets/asset_guid.py`)가 같은 키를 읽는다. 경로는 `Content/` 뒤의 에셋 id 이고 패턴의 `*` 는 `/` 도 넘는다(`StringUtil::matchesWildcard`).
     * @details 키는 칸 이름 그대로다(`ConfigSubsystem::readConfigFile` 의 엄격 읽기 — 모르는 키 · 빠진 칸 · 빈 글은 오류). 칸마다의 뜻:
     *          - `_listSkipPattern`: 정체성이 없는 파일. 골든은 기록 도구가 통째로 다시 쓰는 증거, `*.md` 는 출처 문서, `.clang-format` 은 도구 설정, `*.po` 는 번역가와 주고받는
     *            바깥 형식(`App --export-po` 의 산출물), `*.stamp` 는 임포터 장부, `*.astc.dds` · `*.etc2.dds` 는 임포트한 DDS 곁의 형식 변형(`TextureFormatFamily`,
     *            Godot `.etc2.ctex` 자리)이라 정체성은 그 DDS 하나다.
     *            `scratch/`(테스트 · 시나리오 작업 폴더)는 빼지 않는다 — 사본 안의 가져오기가 GUID 를 받아야 한다(기동 색인은 작업 도메인을 건너뛴다).
     *          - `_listSharedOutput`: 여러 원본이 나눠 쓰는 산출물의 종류. 이름이 내용 지문이라 원본이 없고 경로로 가리킨다(`isSharedOutput`).
     *          - `_listImportedFolder`: 임포트 원본 종류(원본 폴더 · 원본 확장자 · 산출물 접미사). `_listSourceExtension` 이 원본 확장자의 정본이다(임포터 · 에디터 종류 판정 · 파일 감시 ·
     *            가져오기 대화상자가 `isImportSource` 로 묻는다). 새 확장자는 그 임포터의 디코더가 읽을 수 있을 때만 더한다. 산출물의 정체성은 원본 `.meta` 의 산출물 표(`AssetMeta::_listOutput`) 줄이다.
     *          산출물은 자기 정체성(곁 `.meta`)이 없고 디스크의 원본이 그 자리를 내는 파일이다(`isImportOutput`). 폴더 이름은 보지 않는다.
     */
    REFLECT()
    struct SW_API AssetIdentityRules
    {
        REFLECT_BODY();

        /** @brief 규칙 파일(프로젝트 루트 기준)입니다. 개발 정책이라 `Config/Dev` 에 둔다. */
        static constexpr const utf8* kConfigFile = "Config/Dev/AssetIdentity.json";

        PROPERTY( Required )
        vector<string> _listSkipPattern; ///< 정체성이 없는 파일의 에셋 id 패턴
        PROPERTY( Required )
        vector<AssetSharedOutput> _listSharedOutput; ///< 내용 지문 이름의 공유 산출물이 놓이는 형식 폴더와 접미사(`isSharedOutput`)
        PROPERTY( Required )
        vector<AssetImportedFolder> _listImportedFolder; ///< 임포트 원본 종류 — 원본에서 나오는 산출물의 자리 · 접미사를 정한다

        /** @brief 빈 글(모든 경로의 앞머리가 되어 규칙을 망가뜨린다)과 빈 원본 종류 목록을 거절합니다(`ConfigSubsystem::readConfigJSON` 이 부른다). */
        void validate( ValidationContext& context ) const;

        /**
         * @brief 이 프로젝트의 규칙입니다(`ProcessRoots::_project`). 소스 트리에서 뜬 프로세스의 기동이 읽어 두고(`EngineStartupSettings`) 그 뒤로 바뀌지 않는다. 못 읽으면 기동이 멈춘다.
         * @details 임포터와 에디터의 종류 판정이 원본 확장자(`isImportSource`)를 물을 때 쓴다. 워커 · 정적 규칙 표에서도 물어 서비스 범위를 찾지 않는다. 패키지(개발 정책 파일이 없다)에서 부르면 멈춘다.
         */
        [[nodiscard]] static const AssetIdentityRules& getProjectRules();
        /**
         * @brief 원본 폴더 이름(`AssetImportedFolder::_folder` — `textures` · `voice`)이 @p sourceFolder 인 줄들의 원본 확장자(`.png`)를 하나씩 @p func 에 넘깁니다(줄이 겹치면 같은 확장자가 다시 나온다).
         *        그런 줄이 없으면 단언입니다(임포터의 폴더 이름과 규칙이 어긋났다).
         */
        template <typename Func>
        void forEachSourceExtension( string_view sourceFolder, Func&& func ) const
        {
            bool bFound = false;
            for ( const AssetImportedFolder& imported : _listImportedFolder )
            {
                if ( imported._folder != sourceFolder )
                    continue;
                bFound = true;
                for ( const string& extension : imported._listSourceExtension )
                {
                    func( string_view{ extension } );
                }
            }
            assertSourceFolder( bFound, sourceFolder );
        }
        /**
         * @brief @p path 의 확장자가 원본 폴더 @p sourceFolder("textures")에서 임포트하는 원본이면 true 입니다(폴더 자리는 보지 않는다, 대소문자 무시).
         * @details 원본 확장자의 정본이다 — 임포터 · 에디터 종류 판정 · 파일 감시 · 가져오기 대화상자 · 참조 검사 · 파이썬 도구가 같은 목록을 본다.
         */
        [[nodiscard]] bool isImportSource( string_view sourceFolder, string_view path ) const;

        /** @brief 프로젝트 루트의 규칙 파일을 읽습니다. 없거나 칸이 빠지면 오류를 남기고 false 입니다(기본 규칙으로 대신하지 않는다). */
        [[nodiscard]] bool load( const AbsolutePath& projectRoot );
        /** @brief 에셋 id @p assetID 의 정체성 자리입니다(접미사로 정한다). 건너뛰는 패턴과 공유 산출물(`isSharedOutput`)이 먼저입니다. 대소문자는 가리지 않습니다. */
        AssetIdentityKind classify( string_view assetID ) const;
        /** @brief 공유 산출물 이름 끝의 내용 지문 길이(소문자 16 진수)입니다. */
        static constexpr size_t kSharedOutputKeyLength = 16;
        /**
         * @brief 에셋 id @p assetID 가 여러 원본이 나눠 쓰는 임포트 산출물이면 true 입니다 — `_listSharedOutput` 의 형식 폴더 바로 아래에 있고 이름이 `<지문>` 이나 `<이름>_<지문>` 이다(원본 도메인 `raw/` 제외).
         * @details 손 에셋과 같은 폴더에 있어 이름의 지문으로만 가른다. 임포터가 쓰고 지우는 파일이라 손 에셋은 이 꼴의 이름을 쓰지 않는다 — 곁 `.meta` 가 있으면 짝 없는 서술 결함이다(린트 `assets`).
         *          파이썬 거울은 `asset_guid.classify` 가 부르는 `_is_shared_output` 이다.
         */
        [[nodiscard]] bool isSharedOutput( string_view assetID ) const;
        /**
         * @brief 디스크 파일 @p absPath(에셋 id @p assetID)가 자기 정체성을 들면 true 입니다 — 곁 `.meta` 가 있을 때(`.meta` 자신도).
         * @details 건너뛰는 파일은 정체성이 없다(false). 임포터는 정체성을 든 파일을 제 산출물로 보지 않아 묻지 않고 덮지 않는다(언리얼 임포트의 덮어쓰기 확인).
         */
        [[nodiscard]] bool hasOwnIdentity( const DiskPath& absPath, string_view assetID ) const;
        /**
         * @brief 에셋 @p assetID 를 가리키는 참조 글입니다 — 정체성 @p guid 가 있으면 GUID 참조(`guid:<32자>`), 없고 정체성이 없는 파일(건너뛰는 패턴)이면 경로 글이다.
         * @details 팩 색인(`AssetPackIndex`)이 같은 규칙으로 싣는다 — 원본 없는 산출물(`isSharedOutput`)은 GUID 줄이 없고 산출물끼리 경로로 가리킨다.
         *          에셋을 가리키는 색인(머티리얼 태그 색인)은 이 글을 열쇠로 써서 팩과 같은 키를 쓴다.
         * @return 정체성이 있어야 하는 파일에 없으면 `NotFound` 입니다(경로로 대신하지 않는다 — `py -3 -m Scripts asset-ids --fix`).
         */
        [[nodiscard]] expected<string> makeIdentityReference( string_view assetID, const optional<AssetGUID>& guid ) const;
        // ------------------------------------------------------------------------------
        // 산출물 ↔ 원본 자리 — 원본(`raw/<도메인>/…`)과 산출물(맨 id)은 콘텐츠 상대 경로가 같아 계산은 도메인 앞머리를 붙이고 떼는 것이다.
        // 임포터 · 에디터 · 쿠커 · 참조 검사가 이 함수들만 쓴다(폴더 이름을 글로 찾지 않는다). 파이썬 거울은 `Scripts/assets/asset_guid.py`.
        // ------------------------------------------------------------------------------
        /**
         * @brief 콘텐츠 id @p contentID(`engine/textures/a.png` · 폴더 `engine/textures`)의 원본 id(`raw/engine/textures/a.png`)입니다. 맞출 수 없는 id(빈 글 · `..`)면 빈 글입니다.
         * @details 작업 도메인 사본은 그 안에 원본 도메인을 둔다(`scratch/<x>` → `scratch/raw/<x>`, 디스크 자리는 `AssetPaths::joinContentPath`).
         */
        [[nodiscard]] static string makeImportSourceID( string_view contentID );
        /**
         * @brief 원본 id @p sourceID(`raw/engine/textures/a.png` · `scratch/raw/<x>`, 도메인 이름은 대소문자 무시)의 콘텐츠 쪽 같은 자리(`engine/textures/a.png` · `scratch/<x>`)입니다.
         *        원본 도메인 아래가 아니면 빈 글입니다. 작업 도메인 쪽은 가운데 구간을 빼므로 새 글로 돌려준다.
         */
        [[nodiscard]] static string findImportSourceContentID( string_view sourceID );
        /**
         * @brief 원본 폴더 @p sourceFolderID(`raw/common/models` · 팩 포함 원본 `common/voice`)의 임포트 장부 id(`common/models/<digestFileName>`)입니다.
         * @details 장부는 원본 트리가 아니라 산출물 곁에 두고 함께 커밋한다 — 받은 체크아웃이 원본 해시로 산출물이 최신인지 알아 다시 굽지 않는다(언리얼 .uasset 의 원본 해시 자리).
         *          맞출 수 없는 id 면 빈 글입니다. 디스크 자리는 `AssetPaths::joinContentPath` 다.
         */
        [[nodiscard]] static string makeImportDigestID( string_view sourceFolderID, string_view digestFileName );
        /** @brief 원본 줄기 폴더 @p sideFolderID 의 형식 폴더 쪽 자리입니다(`AssetImportedFolder::makeFormatFolderID` 를 내는 첫 줄). 없으면 빈 글입니다. */
        [[nodiscard]] string makeFormatFolderID( string_view sideFolderID ) const;
        /** @brief 원본 id @p sourceID 의 디스크 자리입니다(`AssetPaths::joinContentPath`). 원본 도메인 id 는 그 도메인의 `raw` 폴더, 팩 포함 원본(`common/voice/a.wav`)은 `resource` 폴더 아래다. */
        [[nodiscard]] static AbsolutePath makeSourceDiskPath( const AbsolutePath& contentRoot, string_view sourceID );

        /**
         * @brief 산출물 자리 @p outputID 의 원본 후보를 가까운 것부터 @p outListSource 끝에 더합니다(있는지는 보지 않는다). 원본 도메인(`raw/`) 아래 id 면 더하지 않는다.
         * @details 원본은 산출물 자리와 같은 콘텐츠 경로의 어느 조상이다 — `x/models/a/b/c.mesh` 는 `raw/x/models/a/b/c.glb` → `…/a/b.glb` → `…/a.glb` 순서로 본다
         *          (옆 폴더 `a/clips` 도 `a.glb` 의 것). 형식 폴더의 산출물은 줄기 꼴로 되돌려 푼다(`x/materials/a/b/c.material` 은 `a/b.glb` 의 것, `AssetImportedFolder::findSideOutput`). 그 원본에서 나오지 않는 종류의 파일(`_listOutputSuffix` 밖)은 산출물이 아니다. 폴더는 접미사를 보지 않는다.
         *          끊어진 참조 검사(`AssetReferenceFields`)와 산출물 정체성이 이 규칙 하나를 쓴다(파이썬 `asset_guid.py` 의 `iterate_imported_sources`).
         */
        void collectImportedSources( string_view outputID, vector<AssetImportedSource>& outListSource ) const;
        /**
         * @brief 원본 @p sourceID 와 그 `.meta` 산출물 표의 이름 @p outputName 이 가리키는 산출물 자리입니다 — `collectImportedSources` 의 짝이다. 그 원본에서 나올 수 없는 이름(접미사)이면 없음입니다.
         * @details `raw/<…>/models/a/b.glb` + `/materials/x.material` → `<…>/materials/a/b/x.material`. 자리가 바뀌어도 GUID(`AssetGUID::fromName( 원본, 이름 )`)는 같다.
         *          산출물이 디스크에 없어도 된다(파이썬 `asset_guid.py` 의 `make_output_id`).
         */
        [[nodiscard]] optional<string> makeOutputID( string_view sourceID, string_view outputName ) const;
        /** @brief `matchImportedOutputs` 가 어느 원본에서도 나오지 않은 산출물에 적는 번호입니다. */
        static constexpr size_t kNoImportedSource = static_cast<size_t>( -1 );
        /**
         * @brief 원본 목록 @p listSourceID 와 산출물 후보 목록 @p listOutputID 를 짝짓습니다(원본 → 산출물). 산출물마다 그 원본의 번호를, 목록의 어느 원본에서도 나오지 않았으면
         *        `kNoImportedSource` 를 @p outListSourceIndex 에 씁니다(길이는 @p listOutputID 와 같다). 디스크를 보지 않는다.
         * @details 짝은 `collectImportedSources` 하나로 정한다(가까운 원본 후보가 먼저). 원본 id 는 대소문자를 가리지 않는다. 콘텐츠 브라우저의 하위 에셋과 참조 찾기가 쓴다.
         */
        void matchImportedOutputs( const vector<string>& listSourceID, const vector<string>& listOutputID, vector<size_t>& outListSourceIndex ) const;
        /**
         * @brief 원본 @p sourceID 의 산출물 id 를 디스크(@p contentRoot)에서 모아 @p outListOutputID 끝에 더합니다.
         * @details 짝 폴더에서 `<줄기>.*` 파일과 `<줄기>/` 아래, 형식 폴더(`makeFormatFolderID`) 직속 파일 가운데 자기 정체성이 없는 것(`hasOwnIdentity`)만 읽고 `matchImportedOutputs` 로 거른다. 유니티가 모델 아래에 보이는 하위 에셋 목록 자리다. 원본 하나를 다루는 쪽(참조 찾기)이 쓴다.
         */
        void collectImportedOutputs( const AbsolutePath& contentRoot, string_view sourceID, vector<string>& outListOutputID ) const;
        /** @brief 산출물 @p outputID 의 원본 가운데 디스크(@p contentRoot 기준)에 있는 첫 원본 id 입니다(`collectImportedSources` 순서). 산출물이 아니거나 원본이 없으면 빈 글입니다. */
        [[nodiscard]] string findImportedSource( const AbsolutePath& contentRoot, string_view outputID ) const;
        /**
         * @brief 디스크 파일 @p absPath(에셋 id @p assetID)가 임포트 산출물이면 true 입니다 — 자기 정체성이 없고(`hasOwnIdentity`, 아직 없는 파일 포함) 디스크(@p contentRoot)에 있는 원본(파일이나 `.meta`)이 그 자리를 낸다.
         * @details 산출물은 사람이 적는 에셋과 같은 종류 폴더에 있어 폴더로 가르지 않는다. 처음 임포트하는 원본은 `.meta` 가 아직 없고, 저장소 밖(`store:`) 원본은 `.meta` 만 있다(파이썬 `asset_guid.py` 도 같다).
         */
        [[nodiscard]] bool isImportOutput( const AbsolutePath& contentRoot, const DiskPath& absPath, string_view assetID ) const;

        // ------------------------------------------------------------------------------
        // 디스크의 에셋 파일 하나의 정체성 — 에디터 새로 만들기 · 복제 · 가져오기(새 GUID)와 내용 바꾸기(GUID 유지)가 함께 지난다. 자리는 `classify` 가 정한다.
        // ------------------------------------------------------------------------------
        /** @brief 정체성 읽기가 글을 읽는 입구입니다. 쿠커는 읽은 파일이 작업 입력으로 기록되게 `AssetIO::readTextFile` 을 넘긴다. */
        using TextReader = bool ( * )( const DiskPath& path, string& outText );
        /**
         * @brief 디스크 파일 @p absPath(에셋 id @p assetID, 경로는 id 로 끝난다)의 GUID 입니다. 곁의 `.meta`, 임포트 산출물은 원본의 `.meta` 와 산출물 이름.
         * @param readText 글을 읽는 입구입니다. 기본은 디스크를 바로 읽는다(`FileUtil::readTextFile`).
         * @return 정체성이 없거나 읽지 못하면 없음입니다.
         */
        [[nodiscard]] optional<AssetGUID> readIdentity( const DiskPath& absPath, string_view assetID, TextReader readText = &readDiskText ) const;
        /**
         * @brief 막 생긴 파일 @p absPath(에셋 id @p assetID)에 새 GUID 를 줍니다. 베낀 파일의 옛 서술은 새 것으로 바꾼다(복사본은 새 에셋이다).
         * @return 읽거나 쓰지 못하거나 이름이 공유 산출물 꼴(`isSharedOutput`)이면 오류를 남기고 false 입니다. 정체성이 없는 파일(건너뛰는 파일 · `.meta` 자신)은 할 일이 없어 true 입니다.
         */
        [[nodiscard]] bool assignNewIdentity( const AbsolutePath& absPath, string_view assetID ) const;
        /**
         * @brief 통째로 다시 만든 글 @p text 를 @p absPath(에셋 id @p assetID)에 씁니다. 생성기 · 문서를 다시 쓰는 저장이 지나는 입구다.
         * @details 곁 `.meta` 가 없는 새 파일은 새 GUID 의 `.meta` 를 함께 쓰고 `AssetIndex` 에 적는다. 정체성이 없는 파일 · 콘텐츠 밖(@p assetID 가 빔) · 임포트 산출물 자리
         *          (`isImportOutput` — 정체성은 원본 `.meta` 의 표 줄)는 글만 쓴다. 줄 끝(`\r`)만 다른 같은 내용이면 글을 쓰지 않는다(파일 시간이 바뀌면 핫 리로드 · 빌드 스탬프가 헛돈다).
         * @param pOutbWritten 글을 디스크에 썼으면 true 를 받는다(nullptr 이면 받지 않는다).
         * @return 쓰지 못하면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] bool writeAssetText( const AbsolutePath& absPath, string_view assetID, string_view text, bool* pOutbWritten = nullptr ) const;
        /** @brief 위와 같고, 에셋 id 는 @p absPath 에서 찾습니다(`AssetPaths::toAssetID` — 콘텐츠 밖이거나 서비스가 없으면 글만 쓴다). 디스크 경로만 아는 문서 저장이 쓴다. */
        [[nodiscard]] bool writeAssetText( const AbsolutePath& absPath, string_view text ) const;
        /**
         * @brief 에셋 @p targetAbs 의 내용을 @p newContentAbs 의 바이트로 바꾸고 정체성(GUID)은 그대로 둡니다 — 지우고 다시 만들면 새 GUID 가 되어 가리키던 참조가 끊긴다.
         * @details 바이트만 바꾼다(곁의 `.meta` 는 그대로). 쓰기가 지면 옛 바이트로 되돌린다.
         * @return 대상에 정체성이 없거나(`.meta` 없음 — `asset-ids --fix` 먼저) 읽기 · 쓰기가 지면 오류를 남기고 false 입니다(디스크는 시작 상태).
         */
        [[nodiscard]] bool replaceContentKeepingIdentity( const AbsolutePath& targetAbs, string_view targetID, const AbsolutePath& newContentAbs ) const;

    private:
        static void assertSourceFolder( bool bFound, string_view sourceFolder );
        /** @brief `readIdentity` 의 기본 입구입니다(디스크를 바로 읽는다). */
        static bool readDiskText( const DiskPath& path, string& outText );
    };

    /**
     * @struct AssetImportOverride
     * @brief 에셋 한 개의 임포트 예외 한 칸입니다 — 폴더 규칙(기본값)과 다른 값만 적는다(유니티 `.meta` 임포터 블록 · Godot `.import` `[params]` 의 자리).
     * @details Engine 은 임포터 설정 형식(Editor)을 모르므로 글 쌍이다. 칸 이름 · 값의 검증은 임포터가 규칙 사슬을 푼 뒤 마지막 층으로 같은 파서에 넣어 한다.
     */
    REFLECT()
    struct SW_API AssetImportOverride
    {
        REFLECT_BODY();

        PROPERTY( Required, InheritKey )
        string _key; ///< 규칙 파일과 같은 칸 이름("animationCodec" · "generateMips")
        PROPERTY( Required )
        string _value; ///< 그 칸의 값 글(규칙 파일 JSON 값의 글 표기)
    };

    /**
     * @struct AssetSourceAddress
     * @brief 서술이 적는 원본의 자리(`AssetMeta::_source`)입니다 — 곁의 파일 이름 `x.glb`, 또는 원본을 저장소 밖에 둔 내용 주소 `store:<SHA-256>/x.glb`. 다른 꼴은 없다.
     * @details 이름은 늘 서술의 짝(서술 이름에서 `.meta` 를 뗀 것)이다 — 임포트 규칙 · 결과 자리 · 종류가 이름에서 나오고 내용만 주소로 찾는다(언리얼 Virtual Assets). SHA-256 인 까닭은
     *          Git LFS 의 oid 와 같은 값이라 저장소를 새로 만들지 않고 옮길 수 있어서다. 내용을 여는 곳은 에디터의 `AssetSourceLocator` 하나다.
     */
    struct SW_API AssetSourceAddress
    {
        /** @brief 내용 주소 꼴의 머리입니다. */
        static constexpr string_view kStoreScheme = "store:";
        /** @brief SHA-256 글(소문자 16진)의 길이입니다. */
        static constexpr size_t kContentHashLength = 64;

        string _name;        ///< 원본 파일 이름
        string _contentHash; ///< 내용의 SHA-256(소문자 16진). 비면 곁의 파일이다

        /** @brief @p text 를 읽습니다. 두 꼴이 아니면(폴더가 든 이름 · 다른 머리 · 대문자 16진) 없음입니다. */
        [[nodiscard]] static optional<AssetSourceAddress> tryParse( string_view text );
        /** @brief 서술에 적는 글입니다. */
        string toText() const;
        /** @brief 원본이 저장소 밖(내용 주소)에 있습니까. */
        bool isStoredExternally() const { return _contentHash.empty() == false; }
    };

    /**
     * @struct AssetImportOutput
     * @brief 원본 `.meta` 의 산출물 표 한 줄입니다 — 원본 안의 산출물 이름(`AssetImportedSource::_outputName` — `.mesh` · `/materials/mi_eyes.material`)과 그 GUID.
     */
    REFLECT()
    struct SW_API AssetImportOutput
    {
        REFLECT_BODY();

        PROPERTY( Required, InheritKey )
        string _name;
        PROPERTY( Required )
        string _guid; ///< `AssetGUID` 글 표기

        [[nodiscard]] bool operator==( const AssetImportOutput& other ) const { return _name == other._name && _guid == other._guid; }
    };

    /**
     * @struct AssetMaterialRemap
     * @brief 원본 `.meta` 의 머티리얼 리맵 한 줄입니다 — 모델 안 머티리얼 슬롯 이름과, 그 슬롯에 대신 쓸 손 머티리얼의 GUID 참조(`guid:<32자>`).
     * @details 유니티 ModelImporter 의 `externalObjects`(Extract Materials 뒤 슬롯 → 에셋) 자리다. 칸만 이 층이 들고 적용은 임포터 · Extract Materials 가 한다.
     */
    REFLECT()
    struct SW_API AssetMaterialRemap
    {
        REFLECT_BODY();

        PROPERTY( Required, InheritKey )
        string _slot; ///< 원본 모델 안의 머티리얼 이름(대소문자 그대로)
        PROPERTY( Required )
        string _material; ///< 대신 쓸 머티리얼의 GUID 참조 글(`AssetIndex::makeReferenceText`)

        [[nodiscard]] bool operator==( const AssetMaterialRemap& other ) const { return _slot == other._slot && _material == other._material; }
    };

    /**
     * @struct AssetMeta
     * @brief 원본 곁의 서술 `<파일>.meta` 한 장입니다 — `<AssetMeta _guid="…" _source="…"/>`. 읽고 쓰는 곳은 이 구조체 하나입니다.
     * @details `_source` 는 원본의 자리(`AssetSourceAddress`)다 — 곁의 파일 이름이거나, 원본을 저장소 밖에 두면 그 내용 주소다.
     *          그 에셋만의 임포트 예외는 `_listImportOverride` 에 차이만 든다(기본값은 폴더 규칙 — 우선순위는 프리셋 < 규칙 < 서술). 모르는 속성 · 빠진 칸은 오류다(엄격한 읽기).
     */
    REFLECT()
    struct SW_API AssetMeta
    {
        REFLECT_BODY();

        /** @brief 서술 파일의 접미사입니다. */
        static constexpr string_view kExtension = ".meta";

        PROPERTY( Required )
        string _guid; ///< 정체성(`AssetGUID` 글 표기)
        PROPERTY( Required )
        string _source; ///< 원본의 자리(`AssetSourceAddress` 글 표기)
        PROPERTY( SkipIfEmpty )
        vector<AssetImportOverride> _listImportOverride; ///< 이 에셋만의 임포트 예외(비면 쓰지 않는다)
        PROPERTY( SkipIfEmpty )
        vector<AssetImportOutput> _listOutput; ///< 임포트 산출물 표(이름 순 — 임포터가 결과에 맞춘다). 임포트하지 않는 원본은 비어 있다
        PROPERTY( SkipIfEmpty )
        vector<AssetMaterialRemap> _listMaterialRemap; ///< 머티리얼 슬롯 리맵(비면 쓰지 않는다 — 모델이 낸 머티리얼을 그대로 쓴다). 복사는 임포트 예외처럼 지킨다

        /** @brief XML 글로 씁니다. */
        string toXML() const;
        /**
         * @brief @p text 를 엄격하게 읽고 GUID 를 돌려줍니다. 읽지 못하거나 GUID · 원본 자리 · 리맵의 머티리얼(`guid:` 참조)이 글 표기가 아니거나 리맵 슬롯이 겹치면
         *        @p sourceLabel 과 이유를 오류로 남기고 없음입니다.
         */
        [[nodiscard]] optional<AssetGUID> parseXML( string_view text, string_view sourceLabel );
        /** @brief @p text 에서 GUID 칸만 찾아 읽습니다(파싱 없음, 결함 알림 없음 — 수천 장을 훑는 색인용). 칸이 없거나 글 표기가 아니면 없음입니다. 엄격한 읽기는 `parseXML` 입니다. */
        [[nodiscard]] static optional<AssetGUID> findGUID( string_view text );
        /**
         * @brief 산출물 이름 @p outputName(대소문자 무시)의 GUID 입니다. 표에 줄이 있으면 그 GUID, 없으면 원본 GUID 와 이름에서 만든 값(`AssetGUID::fromName`)입니다.
         * @details 줄이 없을 때의 값은 임포트가 그 줄에 적을 값과 같다. 그래서 표를 쓰지 않는 실행(자동 실행의 임포트 · 쿠킹 · 런타임 색인)도 파일을 건드리지 않고 같은 정체성을 읽는다.
         *          줄의 GUID 나 원본 GUID 가 글 표기가 아니면 없음입니다.
         */
        [[nodiscard]] optional<AssetGUID> findOutputGUID( string_view outputName ) const;
        /** @brief 산출물 표에서 이름 @p outputName(대소문자 무시)의 줄입니다. 없으면 nullptr 입니다. */
        [[nodiscard]] const AssetImportOutput* findOutputRow( string_view outputName ) const;
        /** @brief 원본을 @p sourcePath 로 옮긴 서술로 고칩니다 — 이름만 바꾸고 GUID · 내용 주소 · 임포트 예외 · 산출물 표는 그대로입니다(읽은 서술에만 부른다). */
        void renameSource( string_view sourcePath );
        /** @brief 원본 에셋 id @p sourcePath 의 서술 id(`<id>.meta`)입니다 — 색인 키 · 오류 표시용 글. 디스크 자리는 `AbsolutePath` 판입니다. */
        static string makePath( string_view sourcePath );
        /** @brief @p path 가 서술 id(`<id>.meta`, 대소문자 무시)인지입니다. */
        [[nodiscard]] static bool isSidecarPath( string_view path );
        /** @brief 서술 id @p sidecarPath 의 원본 에셋 id(`.meta` 를 뗀 앞부분)입니다. @p sidecarPath 는 `isSidecarPath` 가 참이어야 한다. */
        [[nodiscard]] static string_view getSourcePath( string_view sidecarPath );
        /** @brief 원본 디스크 경로 @p sourcePath 의 서술 디스크 경로(`<경로>.meta`)입니다 — 글로 잇고 다시 올리지 않는다(`AbsolutePath::appendSuffix`). */
        [[nodiscard]] static AbsolutePath makePath( const AbsolutePath& sourcePath ) { return sourcePath.appendSuffix( kExtension ); }
        [[nodiscard]] static DiskPath     makePath( const DiskPath& sourcePath ) { return sourcePath.appendSuffix( kExtension ); }
        /**
         * @brief 곁의 원본 @p sourcePath 에 @p guid 를 주는 서술 글입니다. 임포트 예외 @p listOverride · 산출물 표 @p listOutput · 머티리얼 리맵 @p listMaterialRemap 을 함께 든다.
         * @details 복사는 예외 · 리맵을 지키고 표는 비운다 — 복사본의 산출물은 새 원본 GUID 로 다시 임포트한다(같은 GUID 두 벌이 되지 않게). 옮기기는 `renameSource` 다.
         */
        static string makeText( string_view sourcePath, const AssetGUID& guid, const vector<AssetImportOverride>& listOverride = {}, const vector<AssetImportOutput>& listOutput = {},
                                const vector<AssetMaterialRemap>& listMaterialRemap = {} );
        /** @brief 디스크의 원본 @p sourcePath 곁에 @p guid · @p listOverride · @p listMaterialRemap 의 서술을 씁니다 — 새 서술을 쓰는 곳은 이 함수 하나다. 지면 오류를 남기고 false 입니다. */
        [[nodiscard]] static bool saveSidecar( const AbsolutePath& sourcePath, const AssetGUID& guid, const vector<AssetImportOverride>& listOverride = {},
                                               const vector<AssetMaterialRemap>& listMaterialRemap = {} );
    };

    /** @brief 색인을 짓다 만난 결함의 종류입니다. */
    ENUM()
    enum class AssetIdentityIssueKind : uint8
    {
        DuplicateGUID,   ///< 두 파일이 같은 GUID 를 든다(복사)
        MissingMeta,     ///< 원본 곁에 `.meta` 가 없다
        OrphanMeta,      ///< `.meta` 곁에 원본이 없고 저장소 주소도 아니다(원본만 옮기거나 지웠다)
        InvalidMeta,     ///< `.meta` 를 읽지 못했다 · 원본 이름이 맞지 않는다 · 곁에 원본이 있는데 저장소 주소를 적었다
        InvalidRedirect, ///< 리다이렉트 표(`redirects.xml`)의 정체성 대체 줄이 틀렸다
        Unreadable,      ///< 파일을 읽지 못했다
    };

    /** @brief 결함 하나입니다. `_otherAssetID` 는 겹친 GUID 의 다른 쪽입니다. */
    struct SW_API AssetIdentityIssue
    {
        AssetIdentityIssueKind _kind{ AssetIdentityIssueKind::Unreadable };
        string                 _assetID;
        string                 _otherAssetID;

        /** @brief 사람이 읽는 한 줄입니다. */
        string toString() const;
    };

    /** @brief 색인을 지을 파일 하나입니다 — 에셋 id 와, 판정이 글을 보는 파일(`.meta` · 리다이렉트 표)이면 그 글입니다. */
    struct AssetIdentityFile
    {
        string _assetID;
        string _text; ///< `.meta` · 리다이렉트 표만 — 그 밖은 비어도 된다
    };

    /**
     * @class AssetDatabase
     * @brief GUID ↔ 에셋 id 색인입니다. 지은 뒤에는 읽기만 하므로 여러 스레드가 함께 읽어도 된다(조회는 복사로 돌려준다).
     */
    class SW_API AssetDatabase
    {
    public:
        /**
         * @brief 파일 목록에서 색인을 짓습니다(디스크를 보지 않는다 — 단위 테스트 · 파이썬 도구와 같은 규칙).
         * @details 결함은 @p outListIssue 에 더한다. 겹친 GUID 는 먼저 온 쪽만 색인에 남고, 결함이 있는 파일은 색인에 들지 않는다.
         *          원본 `.meta` 산출물 표의 줄은 산출물이 디스크에 없어도 정체성으로 오른다. 곁 `.meta` 가 없는 파일은 원본 `.meta` 가 그 자리를 내면
         *          산출물이다 — 표에 이름이 없으면 `AssetMeta::findOutputGUID` 의 값(원본 GUID + 이름)으로 오르고, 내는 원본이 없으면 `.meta` 가 빠진 결함이다.
         *          판정은 파이썬 `asset_guid.evaluate_identities` 와 같다(공통 사례 `Test/Unit/Engine/Data/Asset/AssetIdentityCases.json`).
         */
        static AssetDatabase build( const vector<AssetIdentityFile>& listFile, const AssetIdentityRules& rules, vector<AssetIdentityIssue>& outListIssue );
        /**
         * @brief 콘텐츠 뿌리 @p contentRoot(`Content`)의 모든 도메인(`AssetPaths::collectContentDomains` — 배포 · 원본 · 개발 전용, 있는 것만)을 훑어 색인을 짓습니다. 정체성을 드는 파일만 읽는다.
         * @details 폴더를 훑지 못하면 `Unreadable` 하나를 낸다. @p pCache(판 `kScanPayloadVersion`)를 주면 크기 · 시각이 그대로인 파일은 열지 않고 그 줄을 쓴다.
         */
        static AssetDatabase scan( const AbsolutePath& contentRoot, const AssetIdentityRules& rules, vector<AssetIdentityIssue>& outListIssue, AssetScanCache* pCache = nullptr );
        /** @brief 훑기 캐시에 두는 글(`.meta` · 리다이렉트 표)의 판입니다. 남기는 글의 규칙을 바꾸면 올린다. */
        static constexpr uint32 kScanPayloadVersion = 1;

        /** @brief @p guid 의 에셋 id 입니다(복사). 없으면 없음입니다. */
        [[nodiscard]] optional<string> findPath( const AssetGUID& guid ) const;
        /** @brief 에셋 id @p assetID 의 GUID 입니다. 없으면 없음입니다. 대소문자는 가리지 않습니다. */
        [[nodiscard]] optional<AssetGUID> findGUID( string_view assetID ) const;
        /** @brief 색인의 에셋 수입니다. */
        [[nodiscard]] size_t getCount() const { return _mapGUIDToPath.size(); }
        /** @brief 런타임 색인(`AssetIndex`)에 넘길 층입니다 — 개발 실행(느슨한 소스 트리)의 유일한 층이다. 줄 순서는 정하지 않는다. */
        [[nodiscard]] AssetIndexLayer makeIndexLayer( string_view sourceName ) const;

    private:
        unordered_map<AssetGUID, string>     _mapGUIDToPath;
        unordered_map<AssetIDKey, AssetGUID> _mapPathToGUID; ///< 키는 접은 에셋 id
        vector<AssetIdentityRedirect>        _listRedirect;  ///< 도메인 리다이렉트 표의 정체성 대체 줄
    };
} // namespace sw
