/**
 * @file AssetReferenceFields.h
 * @brief 에셋 참조 규칙(`Config/Dev/AssetReferenceFields.json`: 도메인 · 글 확장자 · CMake · 설정 파일의 경로 · 패턴 칸)과 칸 목록입니다. 글 에셋에서 경로를 뽑고, 없는지 가리고, 옮긴 경로로 고칩니다.
 * @details 칸 이름은 파서가 낸 표(`kGeneratedFile`) 하나다 — 경로 칸은 모두 리플렉션 선언(`AssetRef<T>` · `DataPath`)이고 손으로 적는 이름 표는 없다
 *          (손으로 읽던 XML 칸은 `XMLFields` 로 읽는 스키마 구조체로 옮겼다 — 언리얼이 `FSoftObjectPath` 칸만 참조로 보는 것과 같다).
 *          참조 글은 GUID(`guid:<32자>`)이거나 경로다(정체성이 없는 폴더 · 작업 사본 · 임포트 산출물끼리 · 코드 · CMake). 둘 다 끊어지면 여기서 잡고, 같은 데이터 파일을
 *          다섯 곳이 읽는다: 커밋 전 검사(`Scripts/lint/asset_reference_scan.py`), `py -3 -m Scripts move-asset`, 헤드리스 검사(`App --check-asset-refs` — ctest
 *          `ToolCheckAssetRefs`), 에디터 이름 바꾸기 · 옮기기(`EditorAssetFileCommands::moveAsset`), 팩 쿠킹의 참조 따라가기(`PackReachableSet` — 쓰는 것만 담는다).
 *          뽑기 규칙은 파이썬 쪽(`asset_reference_scan.py` 의 `_extract*`)과 같은 것이다 — 두 쪽이 같은 답을 내는지 공통 사례(`Test/Unit/Engine/Asset/Reference/AssetReferenceCases.json`)를 두 언어의 테스트가 읽어 본다(언어가 달라 코드를 나눌 수 없는 자리라 둘이다).
 *          임포트 산출물 폴더는 정체성 규칙(`AssetIdentityRules` — `Config/Dev/AssetIdentity.json`)의 것을 쓴다.
 *          글 모양을 짐작해 찾지 않는다: 목록에 든 이름의 XML 속성 · XML 요소 글(`<_listX><item>…</item></_listX>` 포함) · JSON 키 · CMake 인자의 값만 보고,
 *          그 안에서도 도메인(`engine/` …)으로 시작하는 낱말만 경로다. 팩 쿠커가 쓰므로 엔진(`Engine/Asset/Reference`)에 둔다 — 배포 실행 파일도 패키징 때
 *          쿠커다(`package.py` 의 `--cook-all`). 예전에는 에디터 모듈에 있어 쿠커가 참조를 볼 수 없었다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Content/AssetGUID.h"
#include "Engine/Serialization/Reference/AssetDatabase.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;

    /** @brief 참조를 담는 글의 문법입니다. 파일 종류로 고른다(`.json` → JSON, 테스트 CMake → CMake, 나머지 글 에셋 → XML). */
    enum class AssetReferenceSyntax : uint8
    {
        XML,
        JSON,
        CMake,
    };

    /**
     * @brief 참조 하나입니다 — 글의 [_offset, _offset + _length) 가 경로 `_path`(소문자 · `/`)입니다.
     * @details GUID 참조(`guid:<32자>`)는 글이 GUID 이고 `_path` 는 런타임 색인(`AssetIndex::resolve`)이 푼 지금 경로다 — 색인에 없거나 글이 틀리면 `_path` 가 글 그대로라
     *          있음 판정(`canResolve`)에서 "없는 경로" 로 잡힌다. 옮기기의 고쳐 쓰기는 GUID 참조를 건드리지 않는다.
     */
    struct AssetReference
    {
        uint32              _line{ 0 };   ///< 1 부터
        string              _field;       ///< 칸 이름(속성 · 요소 · 키 · CMake 인자)
        size_t              _offset{ 0 }; ///< 글 안 자리
        size_t              _length{ 0 }; ///< 글 안 길이(바꿀 때 쓴다)
        string              _path;        ///< 정규화한 에셋 id
        optional<AssetGUID> _guid;        ///< GUID 참조면 그 GUID(글이 틀렸으면 없음 — `_path` 가 글 그대로다)
    };

    /** @brief 옮기기 규칙 하나입니다 — `_oldPath` 와 같거나(접두 규칙이면 `_oldPath/…` · `_oldPath.…` 도) 그 자리를 `_newPath` 로 바꾼다. */
    struct AssetReferenceRewriteRule
    {
        string _oldPath;
        string _newPath;
        bool   _bPrefix{ false };
    };

    /** @brief 있는 에셋 id(소문자)와 그 폴더들입니다 — 파일 또는 폴더를 가리키는 참조가 있는지 봅니다. */
    class SW_API AssetIDSet
    {
    public:
        /** @brief 파일 에셋 id 하나를 넣고 그 위 폴더들도 넣습니다. */
        void addFile( string_view assetID );
        /** @brief 파일이거나 파일을 가진 폴더면 true 입니다. */
        bool contains( string_view assetID ) const;
        /** @brief 넣은 파일 에셋 id(소문자)입니다. 설정 파일의 glob 패턴이 맞는 에셋이 있는지 훑는다(`AssetReferenceFields::findUnmatchedPatterns`). */
        const unordered_set<string>& getFiles() const { return _setFile; }

    private:
        unordered_set<string> _setFile;
        unordered_set<string> _setFolder;
    };

    /**
     * @enum AssetConfigPatternKind
     * @brief 설정 파일 glob 패턴 칸이 무엇에 맞추는 패턴인지입니다(파이썬 `PATTERN_KINDS` 와 같은 이름).
     */
    ENUM()
    enum class AssetConfigPatternKind : uint8
    {
        AssetID,        ///< 에셋 id 패턴(뿌리 칸이 있으면 그 글 뒤). 맞는 에셋이 있어야 하고 옮기기가 고친다
        DomainRelative, ///< 도메인(`engine` · `game/<팩>`) 뒤 경로 패턴(팩 청크). 어느 도메인에서든 맞으면 되고, 모든 도메인에 닿아 한 도메인의 옮기기로 고치지 않는다
        FileName,       ///< 파일 이름 패턴(`*.psd`). 자리를 가리키지 않아 맞는지 보지도, 고치지도 않는다
    };

    /**
     * @brief 설정 파일의 glob 패턴 칸 하나입니다(`AssetReferenceFieldsConfig::_listConfigPattern` 의 원소, 파이썬 `ConfigPattern` 과 같은 칸).
     * @details 패턴 칸은 글(`string`)이라 리플렉션이 경로 칸으로 보지 않는다. 그래서 어느 파일의 어느 키 길이 패턴인지를 여기에 적는다(칸 이름 글자로 짐작하지 않는다).
     *          자리를 가리키지 않는 칸(`FileName`)도 적는다 — 선언 밖 경로 모양 칸 검사(`findUndeclaredPathValues`)가 남기지 않게 한다.
     */
    REFLECT()
    struct SW_API AssetReferenceConfigPattern
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _filePattern; ///< 저장소 기준 설정 파일 패턴(`Config/Game/*.json`, `StringUtil::matchesPathPattern`)

        PROPERTY( Required )
        string _keyPath; ///< 점으로 이은 키(`_cookRules._listAlwaysCook._listPattern`). 가는 길의 배열은 원소마다 내려간다

        PROPERTY( Required )
        AssetConfigPatternKind _kind{ AssetConfigPatternKind::AssetID };

        PROPERTY( Required )
        string _rootKey; ///< 비지 않으면 그 파일 맨 위 이 키의 글을 패턴 앞에 붙인다(게임 설정의 팩 루트 `_packRoot`, `PackCookRules::mergeGameRules` 와 같다)

        PROPERTY( Required )
        string _withinKey; ///< 비지 않으면 같은 객체의 이 칸 패턴(비었으면 조건 없음)에도 맞는 에셋만 센다. 담기 패턴 밖만 가리키는 뺄 패턴은 아무것도 빼지 않는다

        PROPERTY( Required )
        bool _bMayMatchNothing{ SW_FALSE }; ///< 참이면 지금 맞는 에셋이 없어도 된다
    };

    /** @brief 맞는 에셋이 없는 패턴 하나입니다(`AssetReferenceFields::findUnmatchedPatterns`). */
    struct AssetPatternMiss
    {
        string _keyPath; ///< 선언의 키 길
        string _pattern; ///< 뿌리를 붙인 패턴(소문자)
    };

    /** @brief 선언 밖인데 값이 에셋 경로 · 패턴 모양인 설정 칸 하나입니다(`AssetReferenceFields::findUndeclaredPathValues`). */
    struct AssetUndeclaredValue
    {
        string _keyPath; ///< 점으로 이은 키 길
        string _value;   ///< 칸의 글
    };

    /** @brief 설정 패턴 고쳐 쓰기의 결과입니다(`AssetReferenceFields::rewriteConfigPatterns`). */
    struct AssetPatternRewrite
    {
        uint32         _rewriteCount{ 0 }; ///< 고친 패턴 수
        vector<string> _listUnfixed;       ///< 뿌리 밖으로 옮겨져 적을 수 없는 패턴(`<파일>: <키 길> = '<패턴>'`)
    };

    /** @brief 칸 목록 파일(`AssetReferenceFields::kConfigFile`)의 스키마입니다. 키는 칸 이름 그대로이고 `Scripts/lint/asset_reference_scan.py` 도 같은 키를 읽는다. */
    REFLECT()
    struct SW_API AssetReferenceFieldsConfig
    {
        REFLECT_BODY();

        PROPERTY( Required )
        vector<string> _listDomain;
        PROPERTY( Required )
        vector<string> _listUncheckedDomain;
        PROPERTY( Required )
        vector<string> _listTextExtension;
        PROPERTY( Required )
        vector<string> _listCMakeFile;
        PROPERTY( Required )
        vector<string> _listCMakeArgument;
        /** @brief `<요소>.<속성>` 꼴. 리플렉션 칸이 아닌데 경로를 담는 속성(시나리오 `Launch.value` — 값이 전역 변수라 형식이 없다)입니다. */
        PROPERTY( Required )
        vector<string> _listTagAttribute;
        /** @brief 경로 칸(리플렉션 표)을 훑는 설정 JSON 의 저장소 기준 패턴(`Config/Engine/*.json`)입니다. 설정의 경로가 옛 자리를 가리키면 콘텐츠와 같은 판정으로 잡는다. */
        PROPERTY( Required )
        vector<string> _listConfigFile;
        PROPERTY( Required )
        vector<AssetReferenceConfigPattern> _listConfigPattern;
        /** @brief 값이 쓰는 자리(산출물 폴더 · 저장 파일)인 경로 칸입니다. 옮기기는 고치지만 있는지는 보지 않는다(언리얼 `FDirectoryPath` 출력 폴더가 참조가 아닌 것과 같다). */
        PROPERTY( Required )
        vector<string> _listWriteTargetField;

        /** @brief 빈 글을 거절합니다 — 빈 글은 모든 경로의 앞머리가 되어 규칙을 망가뜨린다(`ConfigSubsystem::readConfigJSON` 이 부른다). */
        void validate( ValidationContext& context ) const;
    };

    /**
     * @class AssetReferenceFields
     * @brief 칸 목록 하나를 읽어 든 값 타입입니다. 상태는 읽은 목록뿐이라 여러 스레드가 함께 읽어도 된다.
     */
    class SW_API AssetReferenceFields
    {
    public:
        /** @brief 칸 목록 파일(프로젝트 루트 기준)입니다. 개발 정책이라 `Config/Dev` 에 둔다. */
        static constexpr const utf8* kConfigFile = "Config/Dev/AssetReferenceFields.json";
        /** @brief 리플렉션 파서가 낸 경로 칸 표(프로젝트 루트 기준)입니다. 손으로 고치지 않는다(`Scripts/generate/asset_reference_field_list.py`). 칸 이름은 이 표뿐이다(`kConfigFile` 에는 칸 이름이 없다). */
        static constexpr const utf8* kGeneratedFile = "Config/Dev/AssetReferenceFields.generated.json";

        /** @brief 에셋 검색 우선순위가 든 엔진 설정(프로젝트 루트 기준)입니다. 그 목록은 도메인 목록(`_listDomain`)의 부분집합이어야 한다(`load` 가 본다). */
        static constexpr const utf8* kEngineConfigFile = "Config/Engine/EngineConfig.json";

        /**
         * @brief 프로젝트 루트의 칸 목록을 읽습니다. 없거나 칸이 빠지면 오류를 남기고 false 입니다(기본 목록으로 대신하지 않는다).
         * @details 엔진 설정의 `_listAssetSearchPriority` 에 도메인 목록 밖의 이름이 있어도 false 다. 도메인 목록의 정본은 `_listDomain` 하나다.
         */
        [[nodiscard]] bool load( const AbsolutePath& projectRoot );
        /**
         * @brief 이 프로젝트의 칸 목록입니다(`ProcessRoots::_project`). 소스 트리에서 뜬 프로세스의 기동이 읽어 두고 그 뒤로 바뀌지 않는다. 못 읽으면 기동이 멈춘다.
         * @details 워커에서도 부른다(에디터 에셋 색인의 참조 뽑기). 패키지(개발 정책 파일이 없다)에서 부르면 멈춘다. `AssetIdentityRules::getProjectRules` 와 같은 꼴이다.
         */
        [[nodiscard]] static const AssetReferenceFields& getProjectRules();

        /** @brief 참조 경로가 시작하는 도메인 이름(`engine` · `common` …, `/` 없음)입니다. */
        const vector<string>& getDomains() const { return _listDomain; }

        /** @brief @p name 이 경로 칸이면 true 입니다(대소문자를 가린다 — 리플렉션 이름 · 속성 이름 그대로). */
        bool isField( string_view name ) const;
        /** @brief 참조를 훑는 글 에셋이면 true 입니다(에셋 id — 확장자, 검사하지 않는 도메인 밖, 임포터가 쓴 산출물 밖). */
        bool isReferrer( string_view assetID ) const;
        /**
         * @brief 글 에셋 확장자(`_listTextExtension`)면 true 입니다 — 참조를 담을 수 있는 파일입니다.
         * @details `isReferrer` 와 달리 임포트 산출물(머티리얼 · 애니메이션 셋)도 받는다. 팩 쿠킹은 그 안의 참조(머티리얼 → 텍스처, 셋 → 클립)를 따라가야 한다 — 검사는 임포터의 몫이어도 담기는 그렇지 않다.
         */
        bool isTextAsset( string_view assetID ) const;
        /** @brief 글 에셋 확장자(`_listTextExtension`, `.xml` 꼴)입니다. 글 에셋을 확장자로 훑는 쪽(셰이더 쿠킹 목록)이 쓴다. */
        const vector<string>& getTextExtensions() const { return _listTextExtension; }
        /** @brief 있는지 검사하는 도메인의 경로면 true 입니다(`scratch/` 같은 실행마다의 사본은 아니다). */
        bool isChecked( string_view path ) const;
        /** @brief 참조를 훑는 CMake 파일(프로젝트 루트 기준)입니다. */
        const vector<string>& getCMakeFiles() const { return _listCMakeFile; }
        /** @brief @p projectRelativePath(프로젝트 루트 기준, `/`)가 경로 칸을 훑는 설정 파일(`_listConfigFile`)이면 true 입니다. */
        bool isConfigReferrer( string_view projectRelativePath ) const;
        /** @brief @p projectRelativePath 가 패턴 칸을 선언한 설정 파일(`_listConfigPattern` 의 `_filePattern`)이면 true 입니다. */
        bool hasConfigPatterns( string_view projectRelativePath ) const;
        /**
         * @brief @p projectRoot 의 설정 폴더(`config::kDirConfig`)에서 경로 칸을 훑거나 패턴 칸을 선언한 파일(프로젝트 루트 기준, 이름 순)입니다. 검사와 옮기기가 함께 쓴다.
         * @return 폴더를 훑지 못하면 오류를 남기고 비어 있습니다.
         */
        [[nodiscard]] optional<vector<string>> collectConfigFiles( const AbsolutePath& projectRoot ) const;
        /** @brief @p field 가 쓰는 자리 칸(`_listWriteTargetField`)이면 true 입니다. 있는지 보지 않는다. */
        bool isWriteTarget( string_view field ) const;
        /**
         * @brief 설정 파일 하나(@p projectRelativePath, 글 @p text)의 패턴 칸 가운데 @p assets 에 맞는 에셋이 없는 것입니다(`_bMayMatchNothing` 칸은 빼고, 글 순서).
         * @details 산출물(`imported/<도메인>/…`)은 원본이 속한 팩 자리로 맞춘다(쿠커 `PackReachableSet` 의 항상 담기와 같다). 파이썬 `find_unmatched_patterns` 와 같은 규칙이다.
         * @return 글이 JSON 이 아니거나 뿌리 칸이 비었으면 오류를 남기고 비어 있습니다.
         */
        [[nodiscard]] optional<vector<AssetPatternMiss>> findUnmatchedPatterns( string_view projectRelativePath, string_view text, const AssetIDSet& assets ) const;
        /**
         * @brief 경로 칸을 훑는 설정 파일의 칸 가운데 값이 에셋 경로 모양(도메인 `engine/…` 으로 시작)이거나 glob 모양(`*` 가 든)인데 선언 밖인 것입니다. 빈칸이 든 글은 보지 않는다.
         * @details 선언은 리플렉션 경로 칸 표(키 길의 끝 이름)와 이 파일의 `_listConfigPattern` 키 길이다. 칸 이름으로 짐작하지 않고 값 모양으로 찾는다 — 새 칸이 선언을 비켜 가면
         *          그 칸의 끊긴 경로를 아무도 못 잡는다. 파이썬 `find_undeclared_path_values` 와 같은 규칙이다.
         */
        vector<AssetUndeclaredValue> findUndeclaredPathValues( string_view projectRelativePath, string_view text ) const;
        /**
         * @brief 설정 파일의 에셋 id 패턴 칸(`AssetID`) 가운데 @p listRule 의 옮기는 자리를 가리키는 것을 새 자리로 고쳐 씁니다(와일드카드 앞의 글자 그대로인 앞머리만 맞춘다).
         * @details 뿌리 칸이 있는 패턴이 뿌리 밖으로 옮겨지면 적을 수 없어 고치지 않고 `_listUnfixed` 에 남긴다. 글이 JSON 이 아니면 고치지 않는다(경로 칸 `rewrite` 가 따로 본다).
         *          파이썬 `rewrite_config_patterns` 와 같은 규칙이다.
         */
        AssetPatternRewrite rewriteConfigPatterns( string_view projectRelativePath, string& inoutText, const vector<AssetReferenceRewriteRule>& listRule ) const;

        /** @brief @p text 에서 참조를 뽑아 @p outListReference 끝에 더합니다. 글 순서다. */
        void extract( string_view text, AssetReferenceSyntax syntax, vector<AssetReference>& outListReference ) const;
        /** @brief 파일 이름으로 문법을 고릅니다(`.json` → JSON, `CMakeLists.txt` · `.cmake` → CMake, 나머지 → XML). */
        static AssetReferenceSyntax getSyntaxOf( string_view path );

        /**
         * @brief @p assetID 가 @p assets 에 있으면(파일 · 폴더) true 입니다. 임포트 산출물(`imported/…`)도 그 파일이 있어야 한다.
         * @details 원본이 있다고 산출물을 있는 것으로 치면 원본에서 나오지 않는 이름(`imported/x/models/a/typo.material`)이 통과했다. 산출물은 파생 뿌리를 훑어 넣는다(`App --check-asset-refs` 는 임포트 뒤에 돈다).
         */
        bool canResolve( string_view assetID, const AssetIDSet& assets ) const;

        /**
         * @brief @p oldID 를 @p newID 로 옮길 때의 규칙입니다 — 그것 자신(폴더면 그 아래 전부)과, 원본(`raw/<…>/models/x.glb`)이면 그 산출물 자리(`<…>/models/x…`).
         * @details `move-asset`(`Scripts/refactor/move_asset.py` 의 `make_rules`)과 같은 규칙이다.
         */
        vector<AssetReferenceRewriteRule> makeRewriteRules( string_view oldID, string_view newID, bool bFolder ) const;
        /** @brief @p inoutText 의 참조 가운데 규칙에 맞는 것만 바꿉니다(칸 밖의 글은 그대로). 반환은 바꾼 수입니다. */
        uint32 rewrite( string& inoutText, AssetReferenceSyntax syntax, const vector<AssetReferenceRewriteRule>& listRule ) const;

    private:
        /** @brief 생성 표(`kGeneratedFile`)의 칸 이름을 더합니다. 없거나 꼴이 틀리면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool loadGeneratedProperties( const AbsolutePath& projectRoot );
        /** @brief `<tag attribute="…">` 의 값이 경로 칸이면 true 입니다(리플렉션 칸 `isField` 이거나 `_listTagAttribute` 의 `tag.attribute`). */
        bool isTagAttribute( string_view tag, string_view attribute ) const;
        /** @brief 값을 낱말로 갈라 참조를 더합니다. @p bFreeText 면(명령 글 · 전역 변수 값 — `_listTagAttribute`) 도메인 경로만 본다 — 그 안의 `guid:` 는 실행 중에 생기는 에셋일 수 있다(파이썬 도구와 같은 규칙). */
        void appendTokens( string_view text, size_t valueStart, size_t valueEnd, string_view field, const vector<size_t>& listLineStart, vector<AssetReference>& outListReference,
                           bool bFreeText = false ) const;
        void extractXML( string_view text, const vector<size_t>& listLineStart, vector<AssetReference>& outListReference ) const;
        void extractJSON( string_view text, const vector<size_t>& listLineStart, vector<AssetReference>& outListReference ) const;
        void extractCMake( string_view text, const vector<size_t>& listLineStart, vector<AssetReference>& outListReference ) const;

    private:
        vector<string>                      _listDomain;
        vector<string>                      _listUncheckedDomain;
        vector<string>                      _listTextExtension;
        unordered_set<string>               _setField;
        AssetIdentityRules                  _identityRules; ///< 임포트 산출물 폴더(`AssetIdentityRules::_listImportedFolder`)
        vector<string>                      _listCMakeFile;
        vector<string>                      _listCMakeArgument;
        vector<string>                      _listTagAttribute;
        vector<string>                      _listConfigFile;
        vector<AssetReferenceConfigPattern> _listConfigPattern;
        vector<string>                      _listWriteTargetField;
    };
} // namespace sw
