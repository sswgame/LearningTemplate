/**
 * @file LocalizationProject.h
 * @brief 로컬라이제이션 저작 파일 세트를 정의합니다. 원문 문자열 테이블(`*.strings.xml`), 문화권 번역 테이블(`<culture>.translation.xml`), 프로젝트(`*.locproject.xml`)입니다.
 * @details 원문 테이블이 원본이다(언리얼 String Table, 유니티 Shared Table Data). 키마다 원문, 맥락, 설명, 최대 길이, 나온 위치를 가진다.
 *          번역 테이블은 번역마다 번역할 때의 원문 해시를 가지며, 원문이 바뀌면 그 번역은 낡은(stale) 것이 되어 화면에 나오지 않는다(언리얼과 같다.
 *          낡은 번역 대신 다음 문화권으로 넘어간다). 모르는 속성 · 자식은 로드 오류이고, 쓰기는 키 사전 순이라 diff 가 작다. 형식은 XML 이다(키는 `<entry key="…">` 의 속성 — 키가 값마다 다른 맵이라 칸 이름으로 쓸 수 없다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/map.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AbsolutePath;
    class DiskPath;
    /** @brief 원문 표의 한 줄입니다. */
    struct SW_API SourceTextEntry
    {
        string         _source;         ///< 원문(ICU MessageFormat 패턴)
        string         _context;        ///< 같은 글자의 다른 뜻을 구분하는 맥락입니다(번역가에게 보입니다. PO `#.`).
        string         _comment;        ///< 개발자 설명(PO `#.`)
        vector<string> _listOrigin;     ///< 수집기가 찾은 위치입니다(저장소 상대 파일, 에셋 경로). 비어 있으면 손으로 넣은 줄이고 수집기가 지우지 않습니다.
        uint32         _maxLength{ 0 }; ///< 번역의 최대 글자 수(UTF-8 글자, 0 = 제한 없음)

        // 원문 해시와 키 규칙처럼 저작 파일 세트가 함께 쓰는 유틸리티입니다.
        /** @brief 원문 해시입니다(대소문자 구분 64 비트 FNV-1a). 0 은 "해시 없음" 이라 쓰지 않습니다. 글로는 `HexUtil::encodeUint64` · `Hash::tryParseText` 로 쓰고 읽는다. */
        static uint64 computeSourceHash( string_view sourceText );
        /** @brief 코드의 키(`SW_LOCTEXT( "Namespace", "Key", … )`)를 표의 키(`Namespace.Key`)로 잇습니다. 이름공간이 비면 키 그대로입니다. */
        static string makeFullKey( string_view textNamespace, string_view key );
    };

    /**
     * @class LocalizationEntryTable
     * @brief 원문 · 번역 표가 함께 쓰는 몸통(문화권 + 키 → 항목)입니다. 형식마다 다른 것은 루트 이름 · 읽기 · 쓰기뿐이라 그것만 파생 형식이 둔다.
     */
    template <typename TEntry>
    class LocalizationEntryTable
    {
    public:
        const TEntry* findEntry( string_view key ) const
        {
            const auto it = _mapEntry.find( key );
            return it != _mapEntry.end() ? &it->second : nullptr;
        }
        TEntry&            getOrCreateEntry( string_view key ) { return _mapEntry[string( key )]; }
        [[nodiscard]] bool removeEntry( string_view key )
        {
            const auto it = _mapEntry.find( key ); // std::map 의 다른 형식 키 erase 는 C++23 이다
            if ( it == _mapEntry.end() )
                return false;
            _mapEntry.erase( it );
            return true;
        }

        const string&              getCulture() const { return _culture; }
        const map<string, TEntry>& getEntries() const { return _mapEntry; }
        map<string, TEntry>&       getMutableEntries() { return _mapEntry; }

    protected:
        string              _culture;
        map<string, TEntry> _mapEntry;
    };

    /**
     * @class SourceStringTable
     * @brief 원문 문자열 테이블 파일 하나(`*.strings.xml`)입니다.
     * @details `<SourceStringTable culture="en"><entries><entry key="Menu.Start" source="Start" context="…" comment="…" maxLength="12"><origins><item>…</item></origins></entry></entries></SourceStringTable>`
     */
    class SW_API SourceStringTable : public LocalizationEntryTable<SourceTextEntry>
    {
    public:
        static constexpr const utf8* kExtension = ".strings.xml";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { kExtension, AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `LocalizationProject.cpp` 의 `SW_ASSET_TYPE`). */
        static constexpr AssetTypeDesc kAssetType{ "SourceStringTable", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} };

        /** @brief 글을 읽습니다. 틀리면 모든 오류를 한 줄에 하나씩(`원본:줄: 까닭`) 담은 오류이고 내용은 그대로입니다. */
        [[nodiscard]] expected<void> loadFromDetachedText( string_view xmlText, string_view sourceName );
        /** @brief 파일을 읽습니다. 못 읽거나 틀리면 그 까닭입니다. */
        [[nodiscard]] expected<void> loadFromFile( const DiskPath& absolutePath );
        string                       saveToString() const;
        [[nodiscard]] bool           saveToFile( const AbsolutePath& absPath ) const;
        /** @brief 문화권 코드를 정규 표기로 적습니다(`CultureTable::normalizeCode`). */
        void setCulture( string_view culture );
    };

    /** @brief 번역 표의 한 줄입니다. */
    struct TranslationEntry
    {
        string _text;              ///< 번역(ICU MessageFormat 패턴)
        string _translatorComment; ///< 번역가 메모입니다(PO `# `). 왕복에서 유지합니다.
        uint64 _sourceHash{ 0 };   ///< 번역할 때의 원문 해시입니다. 0 이면 확인하지 않습니다(손으로 넣은 테이블).
        bool   _bReview{ false };  ///< 검토가 필요한지 나타냅니다(번역 메모리의 근사 일치, PO `#, fuzzy`). 화면에 나오지 않습니다.
    };

    // 표 루트와 항목(`<entry …/>`)의 속성 스키마다 — `XMLFields` 가 이 칸으로 읽고 쓰며 필수 칸 · 값 꼴 · 모르는 속성을 본다(원본 · 번역 표가 같은 길).

    /** @brief 원본 · 번역 표의 루트(`<SourceStringTable culture>` · `<TranslationTable culture>`)입니다. */
    REFLECT()
    struct LocalizationTableDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _culture;
    };

    /** @brief 목록 원소 `<item>글</item>` 하나입니다(출처 · 문화권 · 표 이름 · 코드 뿌리 · 규칙 원소). */
    REFLECT()
    struct LocalizationItemDef
    {
        REFLECT_BODY();

        PROPERTY( ElementText )
        string _text;
    };

    /** @brief 원본 표의 `<entry key source context comment maxLength>` 입니다. */
    REFLECT()
    struct SourceTextEntryDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _key;
        PROPERTY( Required )
        string _source;
        PROPERTY()
        string _context;
        PROPERTY()
        string _comment;
        PROPERTY()
        uint32 _maxLength{ 0 }; ///< 0 = 제한 없음
    };

    /** @brief 번역 표의 `<entry key text sourceHash review translatorComment>` 입니다. */
    REFLECT()
    struct TranslationEntryDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _key;
        PROPERTY( Required )
        string _text;
        PROPERTY()
        string _sourceHash; ///< 16 자리 16 진수(읽은 뒤 `Hash::tryParseText`)
        PROPERTY( Name = "review" )
        bool _bReview{ false }; ///< NOLINT(sw-bool-flag): 스키마 집합체다(XMLFields 가 칸마다 쓴다)
        PROPERTY()
        string _translatorComment;
    };

    /** @brief 번역 한 줄이 지금 원문에 대해 어떤 상태인지입니다. */
    ENUM()
    enum class TranslationState : uint8
    {
        Missing = 0, ///< 번역이 없습니다.
        Current,     ///< 지금 원문의 번역이며 화면에 나옵니다.
        Stale,       ///< 원문이 바뀐 뒤의 번역입니다.
        Review,      ///< 검토 표시가 있습니다.
        Orphan,      ///< 원문 테이블에 없는 키의 번역입니다.
        Count,
    };

    /**
     * @class TranslationTable
     * @brief 문화권 하나의 번역 테이블 파일(`<culture>.translation.xml`)입니다.
     * @details `<TranslationTable culture="ko"><entries><entry key="Menu.Start" text="시작" sourceHash="…16 진수…" review="true" translatorComment="…" /></entries></TranslationTable>`
     */
    class SW_API TranslationTable : public LocalizationEntryTable<TranslationEntry>
    {
    public:
        static constexpr const utf8* kExtension = ".translation.xml";
        /** @brief 번역은 있지만 번역가가 확인해야 하는 상태(낡음 · 검토 표시)인지입니다. 확인 단추와 PO 의 fuzzy 표시가 쓴다. */
        static constexpr bool needsConfirmation( TranslationState state ) { return state == TranslationState::Stale || state == TranslationState::Review; }
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { kExtension, AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `LocalizationProject.cpp` 의 `SW_ASSET_TYPE`). */
        static constexpr AssetTypeDesc kAssetType{ "TranslationTable", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} };

        /** @brief 글을 읽습니다. 틀리면 모든 오류를 한 줄에 하나씩(`원본:줄: 까닭`) 담은 오류이고 내용은 그대로입니다. */
        [[nodiscard]] expected<void> loadFromDetachedText( string_view xmlText, string_view sourceName );
        /** @brief 파일을 읽습니다. 못 읽거나 틀리면 그 까닭입니다. */
        [[nodiscard]] expected<void> loadFromFile( const DiskPath& absolutePath );
        string                       saveToString() const;
        [[nodiscard]] bool           saveToFile( const AbsolutePath& absPath ) const;
        /** @brief 문화권 코드를 정규 표기로 적습니다(`CultureTable::normalizeCode`). */
        void setCulture( string_view culture );

        /** @brief @p pSource 원문에 대한 @p key 번역의 상태입니다(@p pSource 가 nullptr 이면 원문 테이블에 없는 키입니다). */
        TranslationState computeState( string_view key, const SourceTextEntry* pSource ) const;
    };

    /** @brief 에셋 규칙이 모은 속성 값의 뜻입니다(규칙의 `type`, 열거자 이름 그대로). */
    ENUM()
    enum class LocalizationAssetValueType : uint8
    {
        Text = 0, ///< 키이거나 텍스트 그대로 — 텍스트면 원문 표에 넣는다
        Key,      ///< 키 참조 — 원문 표에 있어야 한다
        NotText,  ///< 번역하지 않는 값(조건식 · 이름 목록 · 고유 명사) — 모으지 않고, 카탈로그의 글 추정 경고에서 뺀다
        TextList  ///< 쉼표로 이은 화면 글 여럿(`choices="Easy, Normal, Hard"`) — 낱말마다 `Text` 로 모은다(앞뒤 공백은 뗀다). 화면이 낱말마다 번역을 찾는다
    };

    /**
     * @struct LocalizationAssetRule
     * @brief 리플렉션으로 읽지 않는 데이터(손으로 읽는 XML 카탈로그, 스키마)에서 텍스트를 모으는 규칙 한 줄입니다(프로젝트의 `assetRules`).
     * @details `<rule files=".items.xml" attribute="name" type="Text" context="Item name"><elements><item>Item</item></elements></rule>` 형태이며, 파일 이름이 `files` 로
     *          끝나는 XML 에서 그 요소들의 속성 값을 모은다. 카탈로그 파일의 글로 보이는 속성에 줄이 없으면 수집이 경고한다(`LocalizationTools::gatherAssetFile`).
     */
    REFLECT()
    struct LocalizationAssetRule
    {
        REFLECT_BODY();

        PROPERTY( Required, Name = "files" )
        string _fileSuffix;
        PROPERTY( Required )
        string _attribute;
        PROPERTY()
        string _context;
        PROPERTY( ChildElement, Required, NonEmpty, Name = "elements" )
        vector<string> _listElement;
        PROPERTY( Required )
        LocalizationAssetValueType _type{ LocalizationAssetValueType::Text };
    };

    /**
     * @class LocalizationProject
     * @brief 로컬라이제이션 프로젝트 파일(`*.locproject.xml`)입니다. 원문 문화권, 대상 문화권, 수집 설정을 담습니다(언리얼 Localization Dashboard 의 타깃 하나에 해당).
     * @details `<LocalizationProject name="engine" sourceCulture="en"><cultures><item>ko</item><item>ja</item></cultures><stringTables><item>engine.strings.xml</item></stringTables>
     *            <codeRoots><item>Source/Engine</item></codeRoots><assetRoots><item>engine/settings</item></assetRoots></LocalizationProject>` 형태이며, 테이블 이름은 프로젝트 파일 옆의 상대 경로, `codeRoots` 는 저장소 상대 경로,
     *          `assetRoots` 는 에셋 경로다. 수집기는 첫 테이블(`stringTables[0]`)에 쓴다. 번역 테이블은 문화권마다 `<culture>.translation.xml`,
     *          번역 메모리는 `tm/<culture>.tm.xml`, 교환 파일은 `po/<culture>.po` 이다. 배포 팩에는 프로젝트 파일과 쿠킹본(`.locres`)만 든다 — 원문 · 번역 테이블 XML 은 팩 제외 규칙(`PackConfig.json` 의 `Exclude_Localization_Authoring_Tables`)이 뺀다.
     *          `stagedCultures` 는 출시하는 문화권이다(언리얼 패키징 설정의 Cultures to Stage). `cultures` 의 부분 집합이어야 하고, `--check-text` 는 이 문화권의
     *          빠지거나 낡은 번역을 실패로 본다. 목록 밖 문화권은 번역 중으로 보고 개수만 보고한다.
     *          자산 뿌리(`assetRoots`)는 에셋 경로 칸이라 리플렉션 칸으로 선언한다 — 참조 검사 · 옮기기가 칸 이름을 생성 목록에서 안다. 목록은 모두 자식 원소 칸(`<이름><item>…</item></이름>`, 규칙 줄은 `<rule>`)이다.
     */
    REFLECT()
    class SW_API LocalizationProject
    {
    public:
        REFLECT_BODY();

        static constexpr const utf8* kExtension = ".locproject.xml";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { kExtension, AssetSuffixRole::Plain },
        };

        PROPERTY( Required )
        string _name;
        PROPERTY( Required )
        string _sourceCulture;
        PROPERTY( ChildElement, Name = "cultures" )
        vector<string> _listCulture;
        PROPERTY( ChildElement, Name = "stagedCultures" )
        vector<string> _listStagedCulture;
        PROPERTY( ChildElement, Required, NonEmpty, Name = "stringTables" )
        vector<string> _listStringTable;
        PROPERTY( ChildElement, Name = "codeRoots" )
        vector<string> _listCodeRoot;
        PROPERTY( ChildElement, Name = "assetRoots" )
        vector<DataPath> _listAssetRoot; ///< 글을 모을 에셋 폴더(폴더는 정체성이 없어 경로 글이다)
        PROPERTY( ChildElement, Name = "assetRules", ItemElement = "rule" )
        vector<LocalizationAssetRule> _listAssetRule;
        /**
         * @brief 이 프로젝트가 키를 빌려 쓰는 다른 프로젝트입니다(키트 프로젝트 → 엔진 프로젝트). 수집이 그 원문 표를 참조로만 본다 — 키를 옮겨 오지 않는다.
         * @details 언리얼 현지화 타깃의 Dependencies(플러그인 타깃이 Engine 타깃에 기대어 같은 글을 다시 모으지 않는다)와 같은 자리다. 실행 중에는 올린 프로젝트를 모두 찾으므로 쓰지 않는다.
         */
        PROPERTY( ChildElement, Name = "dependencies" )
        vector<DataPath> _listDependency;
        /** @brief 이 에셋 종류입니다(등록은 `LocalizationProject.cpp` 의 `SW_ASSET_TYPE`). */
        static constexpr AssetTypeDesc kAssetType{ "LocalizationProject", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} };

        /** @brief 글을 읽습니다. 틀리면 모든 오류를 한 줄에 하나씩(`원본:줄: 까닭`) 담은 오류이고 내용은 그대로입니다. */
        [[nodiscard]] expected<void> loadFromDetachedText( string_view xmlText, string_view sourceName );
        /** @brief 파일을 읽습니다. 못 읽거나 틀리면 그 까닭입니다. */
        [[nodiscard]] expected<void> loadFromFile( const DiskPath& absolutePath );

        /** @brief 프로젝트 파일 옆 @p fileName 의 경로입니다. */
        static string makeSiblingPath( string_view projectPath, string_view fileName );
        /** @brief `makeSiblingPath` 의 디스크 경로 판입니다. */
        static DiskPath makeSiblingPath( const DiskPath& projectPath, string_view fileName );
        /** @brief 문화권 번역 테이블 경로(`<폴더>/<culture>.translation.xml`)입니다. */
        static string makeTranslationPath( string_view projectPath, string_view culture );
        /** @brief `makeTranslationPath` 의 디스크 경로 판입니다. */
        static DiskPath makeTranslationPath( const DiskPath& projectPath, string_view culture );
        /** @brief @p culture 가 출시 문화권(`stagedCultures`)이면 true 입니다. */
        bool isStagedCulture( string_view culture ) const;
        /** @brief 쿠킹이 이진 번역 표(`.locres`)로 굽는 문화권입니다 — 원문 문화권 다음에 출시 문화권(정규화, 겹침 없음). */
        vector<string> collectCookedCultures() const;
        /**
         * @brief 문화권 하나의 쿠킹된 이진 번역 표 경로(`<폴더>/<이름>.<culture>.locres`)입니다. 쿠커(`LocalizationCooker`)와 쿠킹본을 읽는 런타임이 같은 규칙 하나를 쓴다.
         * @details 쿠킹 스테이징은 콘텐츠 루트 기준 같은 상대 경로라(`PackCooker`) 에셋 id 그대로 팩에서 찾는다.
         */
        string makeCookedTablePath( string_view projectPath, string_view culture ) const;
    };
} // namespace sw
