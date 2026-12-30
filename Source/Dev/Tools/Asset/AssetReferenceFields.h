/**
 * @file AssetReferenceFields.h
 * @brief 에셋 참조 규칙(`Config/Dev/AssetReferenceFields.json`: 도메인 · 글 확장자 · CMake · 설정 파일의 경로 · 패턴 칸)과 칸 목록입니다. 글 에셋에서 경로를 뽑고, 없는지 가리고, 옮긴 경로로 고칩니다.
 * @details 칸 이름은 파서가 낸 표(`kGeneratedFile`) 하나다 — 경로 칸은 모두 리플렉션 선언(`AssetRef<T>` · `DataPath`)이고 손으로 적는 이름 표는 없다
 *          (손으로 읽던 XML 칸은 `XMLFields` 로 읽는 스키마 구조체로 옮겼다 — 언리얼이 `FSoftObjectPath` 칸만 참조로 보는 것과 같다).
 *          참조 글은 GUID(`guid:<32자>`)이거나 경로다(정체성이 없는 폴더 · 작업 사본 · 임포트 산출물끼리 · 코드 · CMake). 둘 다 끊어지면 여기서 잡고, 같은 데이터 파일을
 *          다섯 곳이 읽는다: 커밋 전 검사(`Scripts/assets/asset_reference_scan.py`), `py -3 -m Scripts move-asset`, 헤드리스 검사(`App --check-asset-refs` — ctest
 *          `ToolCheckAssetRefs`), 에디터 이름 바꾸기 · 옮기기(`EditorAssetFileCommands::moveAsset`), 팩 쿠킹의 참조 따라가기(`PackDependencySet` — 쓰는 것만 담는다).
 *          뽑기 규칙은 파이썬 쪽(`asset_reference_scan.py` 의 `_extract*`)과 같은 것이다 — 두 쪽이 같은 답을 내는지 공통 사례(`Test/Unit/Dev/Tools/Asset/AssetReferenceCases.json`)를 두 언어의 테스트가 읽어 본다(언어가 달라 코드를 나눌 수 없는 자리라 둘이다).
 *          임포트 산출물 폴더는 정체성 규칙(`AssetIdentityRules` — `Config/Dev/AssetIdentity.json`)의 것을 쓴다.
 *          글 모양을 짐작해 찾지 않는다: 목록에 든 이름의 XML 속성 · XML 요소 글(`<_list<이름>><item>…</item></_list<이름>>` 포함) · JSON 키 · CMake 인자의 값만 보고,
 *          그 안에서도 도메인(`engine/` …)으로 시작하는 낱말만 경로다. 쓰는 곳이 팩 쿠커(DevTools — 패키징도 호스트 개발 빌드의 `--cook-all` 이다) · 에디터뿐이라
 *          DevTools 에 있다. 규칙 표는 소스 트리 프로세스만 기동 때 읽는다(`ProjectDevSettings`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"

#include "Engine/Data/Content/AssetGUID.h"
#include "Engine/Data/Serialization/Reference/AssetIdentityRules.h"

#include "sw/config/ConfigConstants.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class EngineDefaultAssetsSubsystem;
    class ValidationContext;

    /** @brief 참조를 담는 글의 문법입니다. 파일 종류로 고른다(`.json` → JSON, 테스트 CMake → CMake, 나머지 글 에셋 → XML). */
    ENUM()
    enum class AssetReferenceSyntax : uint8
    {
        XML,
        JSON,
        CMake,
    };

    /**
     * @enum AssetConfigPatternType
     * @brief 설정 파일 glob 패턴 칸이 무엇에 맞추는 패턴인지입니다(파이썬 `PATTERN_TYPES` 와 같은 이름).
     */
    ENUM()
    enum class AssetConfigPatternType : uint8
    {
        AssetID,        ///< 에셋 id 패턴(뿌리 칸이 있으면 그 글 뒤). 맞는 에셋이 있어야 하고 옮기기가 고친다
        DomainRelative, ///< 도메인(`engine` · `game`) 뒤 경로 패턴(팩 청크). 어느 도메인에서든 맞으면 되고, 모든 도메인에 닿아 한 도메인의 옮기기로 고치지 않는다
        FileName,       ///< 파일 이름 패턴(`*.psd`). 자리를 가리키지 않아 맞는지 보지도, 고치지도 않는다
    };

    /**
     * @brief 설정 파일의 glob 패턴 칸 하나입니다(`AssetReferenceFieldsConfig::_listConfigPattern` 의 원소, 파이썬 `ConfigPattern` 과 같은 칸).
     * @details 패턴 칸은 글(`string`)이라 리플렉션이 경로 칸으로 보지 않는다. 그래서 어느 파일의 어느 키 길이 패턴인지를 여기에 적는다(칸 이름 글자로 짐작하지 않는다).
     *          자리를 가리키지 않는 칸(`FileName`)도 적는다 — 선언 밖 경로 모양 칸 검사(`findUndeclaredPathValues`)가 남기지 않게 한다.
     */
    REFLECT()
    struct SW_DEV_TOOLS_API AssetReferenceConfigPattern
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _filePattern; ///< 저장소 기준 설정 파일 패턴(`Config/Game/*.json`, `AssetImportRules::matchesPathPattern`)

        PROPERTY( Required )
        string _keyPath; ///< 점으로 이은 키(`_cookRules._listAlwaysCook._listPattern`). 가는 길의 배열은 원소마다 내려간다

        PROPERTY( Required )
        string _withinKey; ///< 비지 않으면 같은 객체의 이 칸 패턴(비었으면 조건 없음)에도 맞는 에셋만 센다. 담기 패턴 밖만 가리키는 뺄 패턴은 아무것도 빼지 않는다
        PROPERTY( Required )
        AssetConfigPatternType _type{ AssetConfigPatternType::AssetID };

        PROPERTY( Required )
        bool _bMayMatchNothing{ SW_FALSE }; ///< 참이면 지금 맞는 에셋이 없어도 된다
    };

    /** @brief 칸 목록 파일(`AssetReferenceFields::kConfigFile`)의 스키마입니다. 키는 칸 이름 그대로이고 `Scripts/assets/asset_reference_scan.py` 도 같은 키를 읽는다. */
    REFLECT()
    struct SW_DEV_TOOLS_API AssetReferenceFieldsConfig
    {
        REFLECT_BODY();

        PROPERTY( Required )
        vector<string> _listUncheckedDomain;
        PROPERTY( Required )
        vector<string> _listTextExtension;
        PROPERTY( Required )
        vector<string> _listCMakeFile;
        PROPERTY( Required )
        vector<string> _listCMakeArgument;
        /** @brief `<요소>.<속성>` 꼴. 리플렉션 칸이 아닌데 참조(`guid:` · 경로)를 담는 속성(시나리오 `Launch.value` — 값이 전역 변수라 형식이 없다)입니다. */
        PROPERTY( Required )
        vector<string> _listTagAttribute;
        /** @brief 경로 칸(리플렉션 표)을 훑는 설정 JSON 의 저장소 기준 패턴(`Config/Engine/<이름>.json`)입니다. 설정의 경로가 옛 자리를 가리키면 콘텐츠와 같은 판정으로 잡는다. */
        PROPERTY( Required )
        vector<string> _listConfigFile;
        PROPERTY( Required )
        vector<AssetReferenceConfigPattern> _listConfigPattern;

        /** @brief 빈 글을 거절합니다 — 빈 글은 모든 경로의 앞머리가 되어 규칙을 망가뜨린다(`ConfigReader::readConfigJSON` 이 부른다). */
        void validate( ValidationContext& context ) const;
    };

    /** @brief 생성 표(`AssetReferenceFields::kGeneratedFile`)의 줄 하나입니다 — 한 모듈의 경로 칸 이름들. */
    REFLECT()
    struct SW_DEV_TOOLS_API AssetReferenceFieldOwner
    {
        REFLECT_BODY();

        PROPERTY()
        string _owner; ///< 칸을 선언한 모듈
        PROPERTY( Required )
        vector<string> _listProperty;
        /** @brief 쓰는 자리 칸(`PROPERTY( WriteTarget )`)입니다. 경로 칸이라 `_listProperty` 에도 든다. 없는 주인은 적지 않는다(생성기 `make_row`). */
        PROPERTY()
        vector<string> _listWriteTargetProperty;
    };

    /**
     * @class AssetReferenceFields
     * @brief 칸 목록 하나를 읽어 든 값 타입입니다. 상태는 읽은 목록뿐이라 여러 스레드가 함께 읽어도 된다.
     */
    class SW_DEV_TOOLS_API AssetReferenceFields
    {
    public:
        /**
         * @brief 참조 하나입니다 — 글의 [_offset, _offset + _length) 가 경로 `_path`(소문자 · `/`)입니다.
         * @details GUID 참조(`guid:<32자>`)는 글이 GUID 이고 `_path` 는 런타임 색인(`AssetIndex::resolve`)이 푼 지금 경로다 — 색인에 없거나 글이 틀리면 `_path` 가 글 그대로라
         *          있음 판정(`IDSet::contains`)에서 "없는 경로" 로 잡힌다. 옮기기의 고쳐 쓰기는 GUID 참조를 건드리지 않는다.
         */
        struct Reference
        {
            uint32              _line{ 0 };   ///< 1 부터
            string              _field;       ///< 칸 이름(속성 · 요소 · 키 · CMake 인자)
            size_t              _offset{ 0 }; ///< 글 안 자리
            size_t              _length{ 0 }; ///< 글 안 길이(바꿀 때 쓴다)
            string              _path;        ///< 정규화한 에셋 id
            optional<AssetGUID> _guid;        ///< GUID 참조면 그 GUID(글이 틀렸으면 없음 — `_path` 가 글 그대로다)
        };

        /** @brief 옮기기 규칙 하나입니다 — `_oldPath` 와 같거나(접두 규칙이면 `_oldPath/…` · `_oldPath.…` 도) 그 자리를 `_newPath` 로 바꾼다. */
        struct RewriteRule
        {
            string _oldPath;
            string _newPath;
            bool   _bPrefix{ false };
        };

        /** @brief 있는 에셋 id(소문자)와 그 폴더들입니다 — 파일 또는 폴더를 가리키는 참조가 있는지 봅니다. */
        class SW_DEV_TOOLS_API IDSet
        {
        public:
            /** @brief 파일 에셋 id 하나를 넣고 그 위 폴더들도 넣습니다. */
            void addFile( string_view assetID );
            /**
             * @brief 파일이거나 파일을 가진 폴더면 true 입니다. 참조 있음 판정이 이것 하나를 쓴다.
             * @details 임포트 산출물도 그 파일이 있어야 한다. 원본이 있다고 산출물을 있는 것으로 치면 원본에서 나오지 않는 이름(`x/models/a/typo.material`)이 통과했다.
             */
            bool contains( string_view assetID ) const;
            /** @brief 넣은 파일 에셋 id(소문자)입니다. 설정 파일의 glob 패턴이 맞는 에셋이 있는지 훑는다(`AssetReferenceFields::findUnmatchedPatterns`). */
            const unordered_set<string>& getFiles() const { return _uniqueFile; }

        private:
            unordered_set<string> _uniqueFile;
            unordered_set<string> _uniqueFolder;
        };

        /** @brief 맞는 에셋이 없는 패턴 하나입니다(`AssetReferenceFields::findUnmatchedPatterns`). */
        struct PatternMiss
        {
            string _keyPath; ///< 선언의 키 길
            string _pattern; ///< 패턴(소문자)
        };

        /** @brief 선언 밖인데 값이 에셋 경로 · 패턴 모양인 설정 칸 하나입니다(`AssetReferenceFields::findUndeclaredPathValues`). */
        struct UndeclaredValue
        {
            string _keyPath; ///< 점으로 이은 키 길
            string _value;   ///< 칸의 글
        };

        /** @brief 칸 목록 파일(프로젝트 루트 기준)입니다. 개발 정책이라 `Config/Dev` 에 둔다. */
        static constexpr const utf8* kConfigFile = "Config/Dev/AssetReferenceFields.json";
        /** @brief 리플렉션 파서가 낸 경로 칸 표(프로젝트 루트 기준)입니다. 빌드가 만들고 커밋하지 않는다(`Scripts/generators/build_steps.py`). 칸 이름은 이 표뿐이다(`kConfigFile` 에는 칸 이름이 없다). */
        static constexpr const utf8* kGeneratedFile = config::kFileAssetReferenceFieldTable;

        /**
         * @brief 프로젝트 루트의 칸 목록을 읽습니다. 없거나 칸이 빠지면 오류를 남기고 false 입니다(기본 목록으로 대신하지 않는다).
         * @details 도메인은 이 파일에 적지 않고 콘텐츠 뿌리 표에서 온다(`AssetPaths::collectReferenceDomains`).
         */
        [[nodiscard]] bool load( const AbsolutePath& projectRoot );
        /**
         * @brief 이 프로젝트의 칸 목록입니다(`ProcessRoots::_project`). 소스 트리에서 뜬 프로세스의 기동이 읽어 두고 그 뒤로 바뀌지 않는다. 못 읽으면 기동이 멈춘다.
         * @details 워커에서도 부른다(에디터 에셋 색인의 참조 뽑기). 패키지(개발 정책 파일이 없다)에서 부르면 멈춘다.
         */
        [[nodiscard]] static const AssetReferenceFields& getLoaded( const EngineDefaultAssetsSubsystem& startup );

        /** @brief 참조 경로의 첫 마디(`engine` · `common` · `dlc` · `dev` · 작업 도메인, `/` 없음)입니다. */
        const vector<string>& getDomains() const { return _listDomain; }

        /** @brief @p name 이 경로 칸이면 true 입니다(대소문자를 가린다 — 리플렉션 이름 · 속성 이름 그대로). */
        bool isField( string_view name ) const;
        /** @brief 참조를 훑는 글 에셋이면 true 입니다(에셋 id — 확장자, 검사하지 않는 도메인 밖). 임포터가 쓴 산출물은 `isGeneratedReferrerName` 과 디스크 판정으로 부르는 쪽이 뺀다. */
        bool isReferrer( string_view assetID ) const;
        /**
         * @brief @p assetID 의 이름이 참조를 임포터가 맞추는 산출물 종류(`AssetImportedFolder::_bGeneratedReferrers` 줄의 산출물 접미사)면 true 입니다.
         * @details 산출물은 원본과 같은 `Content/` 에 있어 이름만으로는 산출물인지 모른다 — 디스크를 보는 쪽이 `AssetIdentityRules::isImportOutput` 과 함께 묻는다.
         */
        bool isGeneratedReferrerName( string_view assetID ) const;
        /**
         * @brief 글 에셋 확장자(`_listTextExtension`)면 true 입니다 — 참조를 담을 수 있는 파일입니다.
         * @details `isReferrer` 와 달리 임포트 산출물(머티리얼 · 애니메이션 셋)도 받는다. 팩 쿠킹은 그 안의 참조(머티리얼 → 텍스처, 셋 → 클립)를 따라가야 한다 — 검사는 임포터의 몫이어도 담기는 그렇지 않다.
         */
        bool isTextAsset( string_view assetID ) const;
        /** @brief 글 에셋 확장자(`_listTextExtension`, `.xml` 꼴)입니다. 글 에셋을 확장자로 훑는 쪽(셰이더 쿠킹 목록)이 쓴다. */
        const vector<string>& getTextExtensions() const { return _config._listTextExtension; }
        /** @brief 있는지 검사하는 도메인의 경로면 true 입니다(`scratch/` 같은 실행마다의 사본은 아니다). */
        bool isChecked( string_view path ) const;
        /** @brief 참조를 훑는 CMake 파일(프로젝트 루트 기준)입니다. */
        const vector<string>& getCMakeFiles() const { return _config._listCMakeFile; }
        /** @brief @p projectRelativePath(프로젝트 루트 기준, `/`)가 경로 칸을 훑는 설정 파일(`_listConfigFile`)이면 true 입니다. */
        bool isConfigReferrer( string_view projectRelativePath ) const;
        /**
         * @brief @p projectRoot 의 설정 폴더(`config::kDirConfig`)에서 경로 칸을 훑거나 패턴 칸을 선언한 파일(프로젝트 루트 기준, 이름 순)입니다. 검사와 옮기기가 함께 쓴다.
         * @return 폴더를 훑지 못하면 오류를 남기고 비어 있습니다.
         */
        [[nodiscard]] optional<vector<string>> collectConfigFiles( const AbsolutePath& projectRoot ) const;
        /** @brief @p field 가 쓰는 자리 칸이면 true 입니다(생성 표 `listWriteTargetProperty` · `PROPERTY( WriteTarget )`). 옮기기는 고치지만 있는지는 보지 않는다(언리얼 출력 폴더 `FDirectoryPath` 가 참조가 아닌 것과 같다). */
        bool isWriteTarget( string_view field ) const;
        /**
         * @brief 설정 파일 하나(@p projectRelativePath, 글 @p text)의 패턴 칸 가운데 @p assets 에 맞는 에셋이 없는 것입니다(`_bMayMatchNothing` 칸은 빼고, 글 순서).
         * @details 파이썬 `find_unmatched_patterns` 와 같은 규칙이다.
         * @return 글이 JSON 이 아니면 오류를 남기고 비어 있습니다.
         */
        [[nodiscard]] optional<vector<PatternMiss>> findUnmatchedPatterns( string_view projectRelativePath, string_view text, const IDSet& assets ) const;
        /**
         * @brief 경로 칸을 훑는 설정 파일의 칸 가운데 값이 에셋 경로 모양(도메인 `engine/…` 으로 시작)이거나 glob 모양(`*` 가 든)인데 선언 밖인 것입니다. 빈칸이 든 글은 보지 않는다.
         * @details 선언은 리플렉션 경로 칸 표(키 길의 끝 이름)와 이 파일의 `_listConfigPattern` 키 길이다. 칸 이름으로 짐작하지 않고 값 모양으로 찾는다 — 새 칸이 선언을 비켜 가면
         *          그 칸의 끊긴 경로를 아무도 못 잡는다. 파이썬 `find_undeclared_path_values` 와 같은 규칙이다.
         */
        vector<UndeclaredValue> findUndeclaredPathValues( string_view projectRelativePath, string_view text ) const;
        /**
         * @brief 설정 파일의 에셋 id 패턴 칸(`AssetID`) 가운데 @p listRule 의 옮기는 자리를 가리키는 것을 새 자리로 고쳐 씁니다(와일드카드 앞의 글자 그대로인 앞머리만 맞춘다).
         * @details 글이 JSON 이 아니면 고치지 않는다(경로 칸 `rewrite` 가 따로 본다). 파이썬 `rewrite_config_patterns` 와 같은 규칙이다.
         * @return 고친 패턴 수입니다.
         */
        [[nodiscard]] uint32 rewriteConfigPatterns( string_view projectRelativePath, string& inoutText, const vector<RewriteRule>& listRule ) const;

        /** @brief @p text 에서 참조를 뽑아 @p outListReference 끝에 더합니다. 글 순서다. */
        void extract( string_view text, AssetReferenceSyntax syntax, vector<Reference>& outListReference ) const;
        /** @brief 파일 이름으로 문법을 고릅니다(`.json` → JSON, `CMakeLists.txt` · `.cmake` → CMake, 나머지 → XML). */
        static AssetReferenceSyntax getSyntaxOf( string_view path );
        /**
         * @brief @p ch 가 에셋 id 에 오는 글자(`[a-z0-9_.-/]`, 대소문자 무시)면 true 입니다. 에셋 id 의 문자 집합은 여기 하나다.
         * @details 글 안에서 참조의 앞뒤 경계를 찾는 훑기(에디터 에셋 색인, 옮기기의 참조 고쳐 쓰기)가 같은 집합을 써야 한쪽이 찾은 참조를 다른 쪽이 고친다.
         *          글에 적힌 참조는 대문자가 섞일 수 있어 대소문자를 접는다(id 는 `AssetPaths::normalizeAssetID` 가 소문자로 맞춘다).
         */
        [[nodiscard]] static bool isAssetIDChar( utf8 ch );
        /**
         * @brief @p path 가 @p listDomain(소문자 도메인 이름) 가운데 하나의 아래(`AssetPaths::isUnderDomain`)면 true 입니다.
         * @details 글 안 참조를 찾는 에디터 색인과 칸 뽑기가 이 판정 하나를 쓴다. 도메인 이름뿐인 글은 아래가 아니다.
         */
        [[nodiscard]] static bool startsWithDomain( string_view path, const vector<string>& listDomain );
        /**
         * @brief @p text 머리의 참조 토큰 — `guid:` 와 그 뒤에 이어지는 에셋 id 글자 전부입니다. @p text 는 `guid:` 로 시작해야 합니다.
         * @details 글 안에서 참조를 찾는 쪽은 32 자만 잘라 읽지 않고 이 토큰을 읽는다. 33 자 글의 앞 32 자를 참조로 받았다.
         */
        [[nodiscard]] static string_view takeReferenceToken( string_view text );
        /**
         * @brief 글 @p text 안의 GUID 참조(`guid:<32자>`)를 모두 지금 경로로 바꾼 글입니다 — 값이 참조 하나가 아니라 글인 칸(시나리오 `ExpectLog` 의 `contains`)이 쓴다.
         * @details 참조는 글자 경계(앞이 에셋 id 글자가 아닌 자리)에서 시작해 에셋 id 글자가 끝나는 자리까지다(`takeReferenceToken` — 바로 뒤의 `.` · `/` 도 틀린 참조다). 나머지 글은 그대로다.
         * @return 참조 하나라도 틀렸거나 색인에 없으면 `AssetIndex::readReferenceText` 의 오류입니다(그 참조를 남기거나 다른 글로 대신하지 않는다).
         */
        [[nodiscard]] static expected<string> expandReferenceTexts( string_view text );

        /**
         * @brief @p oldID 를 @p newID 로 옮길 때의 규칙입니다 — 그것 자신(폴더면 그 아래 전부)과, 원본(`raw/<…>/models/x.glb`)이면 그 산출물 자리(`<…>/models/x…`).
         * @details `move-asset`(`Scripts/assets/move_asset.py` 의 `make_rules`)과 같은 규칙이다.
         */
        vector<RewriteRule> makeRewriteRules( string_view oldID, string_view newID, bool bFolder ) const;
        /** @brief @p inoutText 의 참조 가운데 규칙에 맞는 것만 바꿉니다(칸 밖의 글은 그대로). 반환은 바꾼 수입니다. */
        uint32 rewrite( string& inoutText, AssetReferenceSyntax syntax, const vector<RewriteRule>& listRule ) const;

    private:
        /** @brief 빈 값(`load` 의 `StagedRead` 가 만든 새 값)에 칸 목록 · 정체성 규칙 · 생성 표를 읽습니다. 하나라도 틀리면 false 이고 `load` 는 옛 값을 그대로 둔다. */
        [[nodiscard]] bool loadFresh( const AbsolutePath& projectRoot );
        /** @brief 생성 표(`kGeneratedFile`)의 칸 이름을 더합니다. 없거나 꼴이 틀리면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool loadGeneratedProperties( const AbsolutePath& projectRoot );
        /** @brief `<tag attribute="…">` 의 값이 경로 칸이면 true 입니다(리플렉션 칸 `isField` 이거나 `_listTagAttribute` 의 `tag.attribute`). */
        bool isTagAttribute( string_view tag, string_view attribute ) const;
        /** @brief 값을 낱말로 갈라 참조(도메인 경로 · `guid:` 참조)를 더합니다. 글 칸(`_listTagAttribute`)도 같은 규칙이다 — 낱말이 `guid:` 면 받는 쪽이 푸는 참조다. */
        void appendTokens( string_view text, size_t valueStart, size_t valueEnd, string_view field, const vector<size_t>& listLineStart, vector<Reference>& outListReference ) const;
        void extractXML( string_view text, const vector<size_t>& listLineStart, vector<Reference>& outListReference ) const;
        void extractJSON( string_view text, const vector<size_t>& listLineStart, vector<Reference>& outListReference ) const;
        void extractCMake( string_view text, const vector<size_t>& listLineStart, vector<Reference>& outListReference ) const;
        /** @brief @p projectRelativePath 가 패턴 칸을 선언한 설정 파일(`_listConfigPattern` 의 `_filePattern`)이면 true 입니다. */
        bool hasConfigPatterns( string_view projectRelativePath ) const;

    private:
        AssetReferenceFieldsConfig _config; ///< 칸 목록 파일의 값. 검사하지 않는 도메인에는 작업 도메인이 더 든다(`loadFresh`)
        vector<string>             _listDomain;
        unordered_set<string>      _uniqueField;
        AssetIdentityRules         _identityRules; ///< 임포트 산출물 폴더(`AssetIdentityRules::_listImportedFolder`)
        vector<string>             _listWriteTargetProperty;
    };
} // namespace sw
