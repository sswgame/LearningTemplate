/**
 * @file CultureInfo.h
 * @brief 문화권(culture) 데이터와 그 테이블(`*.cultures.xml`)을 정의합니다. 복수형 규칙, 숫자 체계, 통화, 숫자와 날짜 형식, 쓰기 방향, 폰트 대체 목록을 담습니다.
 * @details 문화권의 모든 내용(복수형 · 서수 규칙 글, 숫자 글자, 통화 기호와 소수 자리, 숫자 기호, 날짜 패턴, 월 이름, 폰트 목록)은 데이터다 — 언어 하나를 더하는 일은 표에 `<CultureInfo>` 한 장이다.
 *          코드는 CLDR 형식의 부분 집합을 읽고 쓸 뿐이다(복수형 규칙 문법 `CultureInfo::PluralRuleSet`, 날짜 패턴 기호 y, M, d, H, h, m, s, a, z). ICU 는 들이지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/map.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 통화(ISO 4217) 한 줄입니다. 문화권 표(`*.cultures.xml` 의 `<currencies>`)의 데이터이고 `CultureInfo::formatCurrency` 와 `{n, number, currency}` 가 읽습니다.
     * @details 표에 없는 통화는 찾기가 nullptr 이고 코드를 기호 자리에 쓰고 소수 2 자리로 다룹니다. 기호는 문화권마다 달리 쓰이지만(미국 밖의 `US$`) 이 표는 한 가지
     *          철자만 가집니다 — 문화권별 기호가 필요해지면 문화권 데이터로 덮는 칸을 더합니다(CLDR 의 문화권별 currencies).
     */
    struct CurrencyInfo
    {
        string _code{};               ///< ISO 4217 코드(`KRW`)
        string _symbol{};             ///< 화면에 쓰는 기호(`₩`)
        uint8  _minorDigitCount{ 2 }; ///< 소수 자리 수(KRW · JPY 0, USD · EUR 2). 표의 `digits` 는 필수다
    };

    /** @brief CLDR 복수형 범주입니다. 열거자 옆 글(`Text`)은 ICU MessageFormat 의 키워드입니다(`CultureInfo::getPluralKeyword` · `tryParsePluralKeyword`). */
    ENUM()
    enum class PluralCategory : uint8
    {
        Zero  ENUMERATOR( Text = "zero" ) = 0,
        One   ENUMERATOR( Text = "one" ),
        Two   ENUMERATOR( Text = "two" ),
        Few   ENUMERATOR( Text = "few" ),
        Many  ENUMERATOR( Text = "many" ),
        Other ENUMERATOR( Text = "other" ),
        Count,
    };

    /** @brief 의사 로컬라이제이션 방식입니다(`*.cultures.xml` 의 `_pseudoMode`). */
    ENUM()
    enum class PseudoLocaleMode : uint8
    {
        None = 0,
        Accented, ///< 악센트를 붙이고 길이를 늘리고 괄호로 감쌉니다. 잘림과 하드코딩 텍스트를 찾는 용도입니다(`qps-ploc`).
        Mirrored, ///< 위 처리에 더해 오른쪽에서 왼쪽 표시 문자로 감쌉니다. RTL 배치를 확인하는 용도입니다(`qps-plocm`).
    };

    /**
     * @brief 날짜와 시각 값입니다(달력은 그레고리력입니다).
     * @details 값은 받은 그대로 쓰고 시간대 변환은 하지 않습니다. 시간대가 필요하면 `TimeZoneInfo::convertUnixMilliseconds` 가 UTC 시각을 그 시간대의 값으로 바꾸고
     *          `_bZoned` 와 `_utcOffsetMinutes` 를 채웁니다(패턴의 `z` 가 그 오프셋을 씁니다).
     */
    struct TextDateTime
    {
        int32 _year{ 1970 };
        int16 _utcOffsetMinutes{ 0 }; ///< UTC 와의 차이이며 `_bZoned` 일 때만 뜻이 있습니다.
        uint8 _month{ 1 };            ///< 1..12
        uint8 _day{ 1 };              ///< 1..31
        uint8 _hour{ 0 };             ///< 0..23
        uint8 _minute{ 0 };
        uint8 _second{ 0 };
        bool  _bZoned{ false };
    };

    /** @brief 날짜 패턴 묶음(CLDR dateFormats 의 short · medium · long)입니다. 물려받을 때 적은 스타일만 덮는다(상속 규칙 표의 구조체 칸). */
    REFLECT()
    struct SW_API CultureDatePatternSet
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _short;
        PROPERTY( Required )
        string _medium;
        PROPERTY( Required )
        string _long;
    };

    /** @brief 시각 패턴 묶음(CLDR timeFormats 의 short · medium)입니다. */
    REFLECT()
    struct SW_API CultureTimePatternSet
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _short;
        PROPERTY( Required )
        string _medium;
    };

    /**
     * @struct CultureInfo
     * @brief 문화권 하나의 형식 데이터입니다. 표의 `<CultureInfo>` 한 장을 부모(`_base`)와 합친 뒤 리플렉션 XML 직렬화로 읽은 값입니다.
     * @details 이 구조체의 `PROPERTY` 가 곧 스키마다 — 칸 목록을 파서가 따로 알지 않는다. 부모 병합은 카탈로그 항목 상속(`DataCatalogInheritance`,
     *          규칙 줄은 `data_catalog_inheritance.xml` 의 `CultureTable`)이 읽기 전에 끝내므로, 읽는 쪽에는 부모가 없다. 그래서 `Required` 가
     *          "사슬의 뿌리가 꼭 적는 칸" 이다(자식은 뿌리에서 물려받아 늘 채워진다). 생성자의 초기값은 표 밖에서 만드는 `CultureInfo{}`(불변 문화권)의 값이고,
     *          표 읽기는 그 값으로 빈 칸을 메우지 않는다(필수 칸이 빠지면 오류).
     *          복수형 규칙은 범주 키워드 → CLDR 규칙 글의 맵으로 읽고 `CultureInfo::PluralRuleSet` 으로 컴파일한다(`_pluralRuleSet`).
     */
    REFLECT()
    struct SW_API CultureInfo
    {
        REFLECT_BODY();
        /**
         * @struct PluralOperands
         * @brief CLDR 복수형 피연산자(n, i, v, f, e)입니다. t 는 f 에서 낸다(`PluralRuleSet`).
         */
        struct SW_API PluralOperands
        {
            float64 _absoluteValue{ 0.0 };      ///< n 이며 절댓값입니다.
            uint64  _integerDigits{ 0 };        ///< i 이며 절댓값의 정수 부분입니다(`INT64_MIN` 의 크기 2^63 도 담는다).
            int64   _fractionDigits{ 0 };       ///< f 이며 보이는 소수 자리(뒤의 0 포함)를 정수로 만든 값입니다.
            uint32  _visibleFractionCount{ 0 }; ///< v 이며 보이는 소수 자리 수입니다.
            uint32  _exponent{ 0 };             ///< e(= c) 이며 압축 표기의 10 의 지수입니다(`1.2c6` → 6). 숫자 서식은 압축 표기를 내지 않아 0 이다 — CLDR 보기가 채운다.

            /** @brief 정수의 피연산자입니다(v = 0). */
            static PluralOperands makeInteger( int64 value );
            /** @brief @p value 를 int64 로 바꿔 `makeInteger` 에 넘길 수 있으면 true 입니다. 범위 밖 · 무한대 · NaN 을 바꾸면 정의되지 않은 동작이라 `makeDecimal` 로 간다. */
            static bool canMakeInteger( float64 value );
            /** @brief 소수 @p visibleFractionCount 자리로 보일 실수의 피연산자를 만듭니다. 정수부가 uint64 를 넘거나 무한대 · NaN 이면 정수부를 가장 큰 값에 붙입니다. */
            static PluralOperands makeDecimal( float64 value, uint32 visibleFractionCount );
            /**
             * @brief CLDR 보기 글 하나(`15`, `1.50`, `1c6`, `1.0000001c6`)의 피연산자를 만듭니다. 보이는 자리를 글에서 그대로 센다(`1.50` 은 v = 2, f = 50).
             * @details 지수(`c` · `e`)는 소수점을 그만큼 오른쪽으로 옮기고 e 에 적는다(`1.1c6` → n = 1100000, v = 0, e = 6). 숫자가 아니거나 너무 크면 false 입니다.
             */
            [[nodiscard]] static bool parseSample( string_view text, PluralOperands& outOperands );
        };

        /**
         * @struct PluralRuleSet
         * @brief 범주(other 를 뺀 다섯)마다 컴파일한 규칙과 범주(other 포함)마다의 보기입니다. 규칙이 비어 있으면 모든 수가 other 입니다(일본어 · 한국어 · 중국어).
         * @details 규칙은 문화권 데이터(`*.cultures.xml` 의 `<_mapPluralRule><entry key="one">…</entry></_mapPluralRule>` · `<_mapOrdinalRule>`)이고, 코드는 CLDR 문법(UTS #35 Part 3 "Language Plural Rules")만 안다 —
         *          언어를 더할 때 코드를 고치지 않는다(언리얼 · ICU 는 CLDR plurals.xml 을 그대로 쓴다).
         *          지원하는 문법: `condition = and_condition ('or' and_condition)*`, `and_condition = relation ('and' relation)*`,
         *          `relation = operand (('mod' | '%') value)? ('=' | '!=') range_list`, `range_list = (value | value'..'value) (',' …)*`.
         *          피연산자는 n · i · v · f · t · e(= c, 압축 표기의 지수)다. 숫자 서식은 압축 표기를 내지 않아 서식이 넘기는 e 는 늘 0 이다.
         *          범위(`3..10`)는 값이 정수일 때만 맞는다(CLDR: `n = 3..10` 은 3.5 에 거짓). 범주는 zero → one → two → few → many 순서로 보고, 맞는 것이 없으면 other 다.
         *
         *          보기(`@integer` · `@decimal`)는 규칙 글의 일부다. CLDR 글을 보기째 붙여 넣고(`other` 는 보기만), 읽은 뒤 보기마다 그 범주가 고르는지 대조한다(`verifySamples`) —
         *          손으로 고친 규칙이 CLDR plurals.xml 과 어긋나면 문화권 표가 읽히지 않는다(ICU 의 규칙 보기 검사와 같은 자리).
         */
        struct SW_API PluralRuleSet
        {
            /** @brief 관계 하나입니다(`i % 10 = 2..4`). */
            struct Clause
            {
                struct Range
                {
                    float64 _min{ 0.0 };
                    float64 _max{ 0.0 };
                };

                vector<Range> _listRange{};
                float64       _modulus{ 0.0 }; ///< 0 이면 나머지를 내지 않는다
                utf8          _operand{ 'n' }; ///< n · i · v · f · t
                bool          _bNegated{ false };
            };

            /** @brief `and` 로 이은 관계들입니다. */
            using AndCondition = vector<Clause>;

            /** @brief 범주 하나의 규칙입니다. `or` 로 이은 조건들이고, 비어 있으면 이 범주는 고르지 않는다. */
            using Rule = vector<AndCondition>;

            Rule                   _arrRule[5]{};   ///< zero · one · two · few · many(`PluralCategory` 순서)
            vector<PluralOperands> _arrSample[6]{}; ///< 범주마다(other 포함) 규칙 글의 보기 — `verifySamples` 가 대조한다

            /**
             * @brief 범주 키워드 @p keyword(`one` … `other`)의 규칙 글을 읽어 넣습니다. `other` 는 조건 없이 보기만 받는다(나머지 범주다).
             *        모르는 키워드, 틀린 글 · 보기면 그 까닭(대상은 `범주 rule '글': 깊은 쪽 대상`)입니다.
             * @details 실패해도 다른 범주는 그대로다 — 읽는 쪽(문화권 표)이 표 전체를 거절한다.
             */
            [[nodiscard]] expected<void> compileRule( string_view keyword, string_view ruleText );
            /** @brief 범주 @p category 의 규칙 글에 적힌 보기 수입니다. */
            size_t countSamples( PluralCategory category ) const;
            /** @brief 보기마다 그 범주를 고르는지 대조합니다. 어긋난 첫 보기를 오류의 대상으로 돌려줍니다. 범주를 모두 읽은 뒤 부른다. */
            [[nodiscard]] expected<void> verifySamples() const;
            /** @brief @p operands 의 범주입니다. */
            PluralCategory select( const PluralOperands& operands ) const;
        };

        /** @brief 숫자 글자 수입니다(0 ~ 9). */
        static constexpr uint32 kDigitCount = 10;

        PROPERTY( Required, Tooltip = "Culture code in its normalized form (ko_kr) - the catalog key that _base points at" )
        string _code{};
        PROPERTY( Tooltip = "Name in its own language (language menu)" )
        string _nativeName{};
        PROPERTY( Required, Tooltip = "Numbering system id declared in <numberingSystems>" )
        string _numberingSystem{ "latn" }; ///< 숫자 체계 id(`latn` · `arab` — 표의 `<numberingSystems>`)
        PROPERTY( Required )
        string _decimalSeparator{ "." };
        PROPERTY( Required )
        string _groupSeparator{ "," };
        PROPERTY( Required )
        string _percentPattern{ "#%" }; ///< `#` 위치에 숫자가 들어갑니다(`#%`, `# %`).
        PROPERTY( Required )
        string _currencyCode{ "USD" }; ///< 이 문화권의 기본 통화(ISO 4217, `KRW`)입니다.
        PROPERTY( Required )
        string _currencyPattern{ "\xC2\xA4#" }; ///< `#` 위치에 숫자가, `¤` 위치에 통화 기호가 들어갑니다(`¤#`, `# ¤`).
        PROPERTY( Required )
        CultureDatePatternSet _datePatterns{};
        PROPERTY( Required )
        CultureTimePatternSet _timePatterns{};
        PROPERTY()
        vector<string> _listMonthName{}; ///< 12 개이며 날짜 패턴의 `MMMM` 에 씁니다.
        PROPERTY()
        vector<string> _listMonthAbbreviation{}; ///< 12 개이며 `MMM` 에 씁니다.
        PROPERTY()
        vector<string> _listDayPeriod{}; ///< 2 개(오전, 오후)이며 `a` 에 씁니다.
        PROPERTY()
        vector<string> _listFont{}; ///< 폰트 대체 목록입니다(패밀리 이름이며 앞이 우선). 카탈로그 기본 패밀리를 적으면 그 자리에 오고, 적지 않으면 기본 패밀리가 맨 앞입니다(`FontFallbackChain`).
        PROPERTY( Required, Tooltip = "Plural category keyword -> CLDR rule text with its samples (empty when every number is other)" )
        map<string, string> _mapPluralRule{};
        PROPERTY( Tooltip = "Ordinal category keyword -> CLDR rule text with its samples" )
        map<string, string> _mapOrdinalRule{};
        PROPERTY()
        PseudoLocaleMode _pseudoMode{ PseudoLocaleMode::None };
        PROPERTY( Tooltip = "Writing direction of the culture; the UI root lays out in it" )
        TextDirection _textDirection{ TextDirection::LeftToRight };

        vector<string>                         _listDigit;      ///< 숫자 체계의 글자 0 ~ 9(10 개, UTF-8 한 글자씩) — 표가 `_numberingSystem` 으로 걸어 준다
        PluralRuleSet                          _pluralRuleSet;  ///< `_mapPluralRule` 를 컴파일한 것(`plural`)
        PluralRuleSet                          _ordinalRuleSet; ///< `_mapOrdinalRule` 를 컴파일한 것(`selectordinal`)
        shared_ptr<const vector<CurrencyInfo>> _pListCurrency;  ///< 표의 통화 목록(`<currencies>`). 표가 문화권을 읽을 때 걸어 준다

        CultureInfo();

        /** @brief 복수형 범주를 고릅니다. */
        PluralCategory selectPlural( const PluralOperands& operands ) const;
        /** @brief 서수(1st · 2nd) 범주를 고릅니다. */
        PluralCategory selectOrdinal( const PluralOperands& operands ) const;
        /** @brief 복수형 범주의 키워드(`one` …, ICU MessageFormat)입니다. */
        static const utf8* getPluralKeyword( PluralCategory category );
        /** @brief 키워드를 범주로 읽습니다. 모르는 키워드면 false 입니다. */
        [[nodiscard]] static bool tryParsePluralKeyword( string_view keyword, PluralCategory& outCategory );
        /** @brief 의사 로컬라이제이션 문화권인지입니다. */
        bool isPseudo() const { return _pseudoMode != PseudoLocaleMode::None; }

        /** @brief 정수를 자릿수 구분 기호와 이 문화권의 숫자 글자로 씁니다. */
        string formatInteger( int64 value ) const;
        /** @brief 실수를 소수 @p minFraction ~ @p maxFraction 자리로 씁니다(반올림하고, 뒤의 0 은 최소 자리까지 지웁니다). */
        string formatDecimal( float64 value, uint32 minFraction, uint32 maxFraction ) const;
        /** @brief 비율(0.5 → 50 %)을 이 문화권의 백분율 패턴으로 씁니다. */
        string formatPercent( float64 ratio ) const;
        /**
         * @brief 금액을 통화 패턴으로 씁니다. 소수 자리는 통화가 정합니다(KRW · JPY 0, USD · EUR 2).
         * @param currencyCode ISO 4217 코드이며 비우면 이 문화권의 기본 통화입니다. 표에 없는 코드는 기호 자리에 코드를 쓰고 소수 2 자리입니다(ICU 가 모르는 통화를 쓰는 방식).
         */
        string formatCurrency( float64 amount, string_view currencyCode ) const;
        /** @brief 날짜와 시각을 CLDR 패턴(`y`, `M`, `d`, `H`, `h`, `m`, `s`, `a`, 작은따옴표 텍스트)으로 씁니다. */
        string formatDateTime( const TextDateTime& value, string_view pattern ) const;
        /** @brief `short`, `medium`, `long` 날짜 패턴입니다. 모르는 이름이면 빈 값입니다. */
        string_view findDatePattern( string_view styleName ) const;
        /** @brief `short`, `medium` 시각 패턴입니다. 모르는 이름이면 빈 값입니다. */
        string_view findTimePattern( string_view styleName ) const;
        /** @brief 소수 실수의 보이는 소수 자리 수입니다(`formatDecimal` 과 같은 반올림). 복수형 피연산자를 만들 때 씁니다. */
        static uint32 countVisibleFraction( float64 value, uint32 minFraction, uint32 maxFraction );

    private:
        /** @brief ASCII 숫자를 이 문화권의 숫자 글자로 바꿉니다. */
        void appendDigits( string& inoutText, string_view asciiDigits ) const;
        /** @brief ASCII 숫자열을 세 자리마다 이 문화권의 구분 기호로 나누고, 이 문화권의 숫자 글자로 붙입니다. */
        void appendGroupedDigits( string& inoutText, string_view asciiDigits ) const;
        /** @brief 표의 통화입니다(대소문자 구분). 없으면 nullptr 입니다. */
        const CurrencyInfo* findCurrency( string_view code ) const;
    };

    /**
     * @class CultureTable
     * @brief 문화권 테이블(`*.cultures.xml`)입니다. 문화권은 카탈로그 항목이라 `_base` 로 부모를 가리키고 적은 칸만 덮으며, 지역이 붙은 코드(`ko_kr`)는 없으면 언어(`ko`)로 찾습니다.
     * @details 형식(CLDR 의 numberingSystems · currencyData · plurals 를 한 파일에 모은 모양 — 문화권 원소는 `CultureInfo` 의 리플렉션 XML 이다):
     * @code
     *     <CultureTable formatVersion="0">
     *         <numberingSystems><numberingSystem id="latn" digits="0123456789"/><numberingSystem id="arab" digits="٠١٢٣٤٥٦٧٨٩"/></numberingSystems>
     *         <currencies><currency code="KRW" symbol="₩" digits="0"/></currencies>
     *         <CultureInfo _code="ru" _nativeName="Русский" _numberingSystem="latn" …>
     *             <_mapPluralRule><entry key="one">v = 0 and i % 10 = 1 and i % 100 != 11 @integer …</entry>…</_mapPluralRule>
     *             <_datePatterns _short="…" _medium="…" _long="…"/>
     *             <_listMonthName><item>…</item></_listMonthName>
     *         </CultureInfo>
     *         <CultureInfo _code="ru_ua" _base="ru" _nativeName="…"/>
     *     </CultureTable>
     * @endcode
     *          부모 병합(순서 · 순환 · 없는 부모)은 `DataCatalogInheritance` 가 하고, 필수 칸(`PROPERTY( Required )` — 뿌리가 적는다)은 리플렉션 스키마가 본다.
     *          모르는 칸 · 범주 · 숫자 체계, 틀린 규칙 글, 글자가 10 개가 아닌 숫자 체계, 겹친 id · 코드, 없는 부모, 부모 순환은 로드 오류이고 표는 그대로 남는다.
     *          숫자 체계와 통화는 앞서 읽은 파일의 것도 쓰고, 같은 id 는 바꾼다.
     */
    REFLECT( DevReflect )
    class SW_API CultureTable
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 문화권 테이블 파일의 접미사입니다. */
        static constexpr const utf8* kExtension = ".cultures.xml";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { kExtension, AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `CultureInfo.cpp` 의 `SW_ASSET_TYPE`). 문화권은 리플렉션 원소 · `_base` 상속으로 적는다. */
        static constexpr AssetTypeDesc kAssetType{ "CultureTable", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), 0, {}, {} };

        /** @brief 언어 코드의 정규 표기입니다. 소문자로 쓰고 `-` 는 `_` 로 바꿉니다(`ko-KR` → `ko_kr`). */
        static string normalizeCode( string_view code );
        /** @brief 코드의 부모 후보(`ko_kr` → `ko`, `zh_hant_tw` → `zh_hant`)입니다. 없으면 빈 값입니다. */
        static string makeParentCode( string_view normalizedCode );

        /** @brief 에셋 경로의 테이블을 읽습니다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );

        /** @brief 정확히 그 코드의 문화권입니다(없으면 nullptr). */
        const CultureInfo* findCulture( string_view code ) const;
        /** @brief 그 코드를 찾고, 없으면 지역을 뗀 부모 코드를 차례로 찾습니다(`ko_kr` → `ko`). 끝까지 없으면 nullptr 입니다. */
        const CultureInfo* resolveCulture( string_view code ) const;
        /** @brief 표의 모든 문화권 코드입니다(사전 순). */
        void collectCultureCodes( vector<string>& outListCode ) const;
        /** @brief 표의 통화입니다(대소문자 구분). 없으면 nullptr 입니다. */
        const CurrencyInfo* findCurrency( string_view code ) const;

    private:
        /** @brief 테이블을 읽습니다(이미 있는 문화권은 바꿉니다). 실패하면 모든 오류를 한 줄에 하나씩(`원본:줄: 까닭`) 담은 오류이고, 테이블은 그대로 둡니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        expected<void> loadFromDetachedText( string_view xmlText, string_view sourceName );

    private:
        map<string, CultureInfo>               _mapCulture;
        map<string, vector<string>>            _mapNumberingSystem; ///< 숫자 체계 id → 글자 0 ~ 9
        shared_ptr<const vector<CurrencyInfo>> _pListCurrency;      ///< 문화권이 나눠 든다(읽을 때마다 새 목록으로 바꿔 건다)
    };
} // namespace sw
