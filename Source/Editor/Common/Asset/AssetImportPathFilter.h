/**
 * @file AssetImportPathFilter.h
 * @brief 임포트 규칙이 어떤 원본에 적용되는지 고르는 경로 조건(포함 · 제외 패턴과 경로)과, 한 원본에 규칙이 하나만 맞게 하는 선택기입니다. 모델 임포트 설정이 쓴다.
 *        서술(`.meta`) 예외 읽기(`readMetaOverrides` · `makeOverrideObject`)와 결과 형식(`AssetImportRuleMatch`)은 텍스처 임포트도 함께 쓴다(텍스처는 경로로 고르지 않고 서술의 `kind` 로 고른다).
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class JSONDocument;

    struct AssetImportOverride;
    struct AssetMeta;
} // namespace sw

namespace sw::editor
{
    /**
     * @struct AssetImportRuleMatch
     * @brief 규칙 선택의 결과입니다. 오류(`_error` 가 비지 않음)와 "맞는 규칙 없음"(`_bMatched` 거짓)은 다른 결과입니다.
     * @tparam Rule `_name` 과 `_filter`(`AssetImportPathFilter`)를 가진 임포트 규칙
     */
    template <typename Rule>
    struct [[nodiscard]] AssetImportRuleMatch
    {
        Rule   _rule{};            ///< 맞는 규칙. 맞는 규칙이 없거나 오류이면 기본 규칙
        bool   _bMatched{ false }; ///< 규칙 하나가 맞았다
        string _error{};           ///< 한 원본에 규칙이 둘 이상 맞을 때의 설명(영어 로그 문장). 비어 있지 않으면 이 원본은 임포트할 수 없다

        bool hasError() const { return _error.empty() == false; }
    };

    /**
     * @struct AssetImportPathFilter
     * @brief 콘텐츠 루트 기준 경로에 대한 포함 · 제외 조건입니다.
     * @details 패턴은 `/` 가 없으면 파일 이름에만 맞춥니다. `/` 가 있으면 경로를 마디(폴더 이름 · 파일 이름) 단위로 맞춥니다.
     *          마디 안에서 `*`(0 글자 이상) · `?`(한 글자)는 마디를 넘지 않고, 마디 하나가 통째로 `**` 이면 0 개 이상의 마디에 맞습니다
     *          (`**` 만 폴더를 넘는다). 대소문자는 가리지 않습니다. 경로(`includePaths` · `excludePaths`)는 폴더 마디의 연속이며
     *          (`ui/` 는 `…/ui/…` 에 맞고 `…/guide/…` 에는 맞지 않는다) 부분 문자열이 아닙니다.
     *          제외가 먼저이고, 포함 목록이 비어 있으면 그 검사는 통과입니다 — 네 목록이 모두 비면 무엇에나 맞습니다.
     *          규칙 목록에서 원본 하나에 맞는 규칙을 하나만 고르는 정적 함수(`select` 등)도 여기에 있습니다. 순서가 뜻을 갖는 "첫 매칭" 이 아닙니다.
     */
    REFLECT()
    struct AssetImportPathFilter
    {
        REFLECT_BODY();

        PROPERTY( Name = "includePatterns" )
        vector<string> _listIncludePattern{};
        PROPERTY( Name = "excludePatterns" )
        vector<string> _listExcludePattern{};
        PROPERTY( Name = "includePaths" )
        vector<string> _listIncludePath{};
        PROPERTY( Name = "excludePaths" )
        vector<string> _listExcludePath{};

        AssetImportPathFilter() = default;

        /** @brief @p relativePath(콘텐츠 루트 기준)가 조건에 맞는지 봅니다. */
        bool matchesPath( string_view relativePath ) const;

        /** @brief 네 목록이 모두 비어 무엇에나 맞는지 봅니다. */
        bool isCatchAll() const;

        /**
         * @brief 와일드카드(`*` · `?`)가 없는 포함 패턴입니다. 없으면 빈 글입니다.
         * @details 그런 패턴은 파일 하나를 가리킨다 — 한 파일 예외는 규칙이 아니라 그 에셋의 서술(`AssetMeta::_listImportOverride`)에 든다.
         *          규칙에 두면 파일을 옮기거나 이름을 바꿀 때 패턴이 조용히 빗나가 기본 규칙으로 임포트된다. 규칙 로더가 로드 오류로 거절한다.
         */
        string_view findSingleFilePattern() const;

        /**
         * @brief @p relativePath 에 맞는 규칙을 고릅니다.
         * @details 조건 없는 규칙(`isCatchAll`)은 겹침 검사에서 빼고, 조건 있는 규칙이 하나도 맞지 않을 때만 받는 나머지 규칙입니다.
         *          조건 있는 규칙이 둘 이상 맞으면 순서로 고르지 않고 `_error` 에 두 규칙의 이름과 경로를 적어 돌려줍니다 — 겹침은 `exclude_patterns` 로 풀어 씁니다.
         *          목록에서 순서는 결과에 영향을 주지 않습니다.
         * @param configName 오류 문장에 쓰는 설정 이름("ModelImportConfig")
         */
        template <typename Rule>
        [[nodiscard]] static AssetImportRuleMatch<Rule> select( const vector<Rule>& listRule, string_view relativePath, string_view configName )
        {
            AssetImportRuleMatch<Rule> match{};
            size_t                     firstIndex    = listRule.size();
            size_t                     catchAllIndex = listRule.size();
            for ( size_t ruleIndex = 0; ruleIndex < listRule.size(); ++ruleIndex )
            {
                const Rule& rule = listRule[ruleIndex];
                if ( rule._filter.matchesPath( relativePath ) == false )
                    continue;
                if ( rule._filter.isCatchAll() )
                {
                    if ( catchAllIndex == listRule.size() )
                        catchAllIndex = ruleIndex;
                    continue;
                }
                if ( firstIndex != listRule.size() )
                {
                    StringBuilder<constant::buffer::kMax512> errorBuilder;
                    errorBuilder.appendFormat( "%#: '%#' matches both rule %# and rule %#. Narrow one of them with exclude_patterns.", configName, relativePath,
                                               describe( listRule[firstIndex]._name, firstIndex ), describe( rule._name, ruleIndex ) );
                    match._error = string( errorBuilder.view() );
                    return match;
                }
                firstIndex = ruleIndex;
            }

            const size_t chosenIndex = firstIndex != listRule.size() ? firstIndex : catchAllIndex;
            if ( chosenIndex != listRule.size() )
            {
                match._rule     = listRule[chosenIndex];
                match._bMatched = true;
            }
            return match;
        }

        /**
         * @brief 맨 끝이 아닌 자리에 있는 조건 없는 규칙의 인덱스입니다. 없으면 비어 있습니다.
         * @details 조건 없는 규칙은 나머지를 받는 규칙이라 하나뿐이고 맨 끝에 있어야 합니다. 그 뒤에 규칙이 더 있으면 설정을 적은 사람이 의도한 순서와 다르게 읽히므로 로드 오류로 막습니다.
         */
        template <typename Rule>
        [[nodiscard]] static optional<uint32> findMisplacedCatchAllIndex( const vector<Rule>& listRule )
        {
            for ( size_t ruleIndex = 0; ruleIndex + 1 < listRule.size(); ++ruleIndex )
            {
                if ( listRule[ruleIndex]._filter.isCatchAll() )
                    return static_cast<uint32>( ruleIndex );
            }
            return nullopt;
        }

        /**
         * @brief 조건 있는 규칙 중 @p listAssetPath(콘텐츠 루트 기준 원본 경로 — `select` 가 받는 경로) 어느 것에도 맞지 않는 규칙의 이름입니다.
         * @details 그런 규칙은 죽은 패턴이다 — 원본 폴더를 옮기며 패턴만 남은 것(예: 별표 마디 + `common/...` 패턴은 맨 앞 마디 `common` 앞에 별표가 맞을 마디가 없어 맞지 않는다)이 조용히 기본 규칙으로 임포트된다.
         *          일괄 임포트가 문제로 알려 설정을 고치게 한다. 조건 없는 규칙(나머지)은 보지 않는다.
         */
        template <typename Rule>
        [[nodiscard]] static vector<string> findRulesMatchingNothing( const vector<Rule>& listRule, const vector<string>& listAssetPath )
        {
            vector<string> listDead;
            for ( size_t ruleIndex = 0; ruleIndex < listRule.size(); ++ruleIndex )
            {
                const Rule& rule = listRule[ruleIndex];
                if ( rule._filter.isCatchAll() )
                    continue;
                const bool bMatchesSome = VectorUtil::containsIf( listAssetPath, [&rule]( const string& assetPath )
                { return rule._filter.matchesPath( assetPath ); } );
                if ( bMatchesSome == false )
                    listDead.push_back( describe( rule._name, ruleIndex ) );
            }
            return listDead;
        }

        /**
         * @brief 한 파일 포함 패턴(`AssetImportPathFilter::findSingleFilePattern`)이 있는 첫 규칙을 오류로 남기고 false 입니다. 모두 괜찮으면 true 입니다.
         * @param configName 오류 문장에 쓰는 설정 이름("ModelImportConfig")
         */
        template <typename Rule>
        [[nodiscard]] static bool rejectSingleFilePatterns( const vector<Rule>& listRule, string_view configName )
        {
            for ( size_t ruleIndex = 0; ruleIndex < listRule.size(); ++ruleIndex )
            {
                const string_view pattern = listRule[ruleIndex]._filter.findSingleFilePattern();
                if ( pattern.empty() == false )
                {
                    reportSingleFilePattern( configName, describe( listRule[ruleIndex]._name, ruleIndex ), pattern );
                    return false;
                }
            }
            return true;
        }

        /**
         * @brief 원본 @p sourcePath(디스크 경로) 곁 `.meta` 의 임포트 예외를 읽습니다. 서술이 없으면 예외 없음이고 true 입니다(테스트 · 아직 GUID 없는 원본).
         * @return 서술이 있는데 읽지 못하면 오류를 남기고 false 입니다 — 예외를 버리고 규칙만으로 임포트하지 않는다(폴백 없음).
         */
        [[nodiscard]] static bool readMetaOverrides( const AbsolutePath& sourcePath, vector<AssetImportOverride>& outListOverride );
        /**
         * @brief 원본 @p sourcePath 곁 `.meta` 를 통째로 @p outMeta 에 읽습니다(임포트 예외 · 머티리얼 리맵을 함께 보는 임포터가 쓴다). 서술이 없으면 빈 서술이고 true 입니다.
         * @return 서술이 있는데 읽지 못하면 오류를 남기고 false 입니다(`readMetaOverrides` 와 같은 규칙 — 그 함수가 이것을 부른다).
         */
        [[nodiscard]] static bool readSourceMeta( const AbsolutePath& sourcePath, AssetMeta& outMeta );
        /**
         * @brief @p config 가 에셋 경로 @p assetPath 에 고른 규칙에 원본 @p sourcePath 곁 서술의 임포트 예외를 얹어 @p outRule 에 담습니다(모델 · 텍스처 임포터가 함께 쓴다).
         * @return 서술 · 예외를 읽지 못하거나 규칙 선택이 오류(겹침 · 쓰임 없음)이면 오류를 남기고 false 입니다.
         * @tparam TOverride 예외 형식. 이 헤더는 `AssetImportOverride` 를 전방 선언만 하므로 목록 형식을 인스턴스화 때 정하게 둔다(바꾸지 않는다).
         */
        template <typename TConfig, typename TRule, typename TOverride = AssetImportOverride>
        [[nodiscard]] static bool tryResolveSourceRule( const TConfig& config, const AbsolutePath& sourcePath, string_view assetPath, TRule& outRule )
        {
            vector<TOverride> listOverride;
            if ( readMetaOverrides( sourcePath, listOverride ) == false )
                return false;
            auto match = config.resolveRule( assetPath, listOverride );
            if ( match.hasError() )
            {
                reportRuleRejected( match._error );
                return false;
            }
            outRule = std::move( match._rule );
            return true;
        }

        /** @brief 규칙을 고르는 칸(`name` · `filter` · `inherits`)이면 true 입니다. 예외로 쓸 수 없다 — 임포트(`makeOverrideObject`)와 인스펙터 표가 이 한 곳을 본다. */
        static bool isSelectorKey( string_view key );

        /**
         * @brief 서술의 예외 @p listOverride 를 규칙 파일과 같은 꼴의 JSON 객체(`{"키": 값, …}`)로 @p outDoc 에 짓습니다 — 규칙과 같은 파서로 마지막 층을 읽게 한다.
         * @details 값은 규칙 파일 JSON 값의 글이다(`false` · `"raw"` · `{"pieces": 24}`). 이름이 식별자가 아니거나 겹치거나 규칙을 고르는 칸(`isSelectorKey`)이면,
         *          값이 JSON 값 하나가 아니면 오류입니다(대상은 칸 이름).
         */
        [[nodiscard]] static expected<void> makeOverrideObject( const vector<AssetImportOverride>& listOverride, JSONDocument& outDoc );

        /** @brief `makeOverrideObject` 의 오류를 규칙 선택 결과(`AssetImportRuleMatch::_error`)의 한 문장으로 씁니다. */
        static string describeOverrideError( string_view label, const Error& error )
        {
            StringBuilder<constant::buffer::kMax512> errorBuilder;
            errorBuilder.appendFormat( "%#: %#.", label, error );
            return string( errorBuilder.view() );
        }

    private:
        static void reportSingleFilePattern( string_view configName, const string& ruleName, string_view pattern );
        static void reportRuleRejected( const string& error );

        /** @brief 오류 문장에 쓰는 규칙 이름입니다. 이름이 없으면 목록 번호입니다. */
        static string describe( const string& name, size_t ruleIndex )
        {
            StringBuilder<constant::buffer::kMax128> nameBuilder;
            if ( name.empty() )
                nameBuilder.appendFormat( "#%#", static_cast<uint32>( ruleIndex ) );
            else
                nameBuilder.appendFormat( "'%#'", name );
            return string( nameBuilder.view() );
        }
    };
} // namespace sw::editor
