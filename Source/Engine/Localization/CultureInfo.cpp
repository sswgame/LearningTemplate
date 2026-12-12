#include "pch.h"

#include "Engine/Localization/CultureInfo.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetTypeRegistrar.h"
#include "Engine/Localization/TimeZoneInfo.h"
#include "Engine/Serialization/Format/AssetXMLFormat.h"
#include "Engine/Serialization/Format/FormatUpgradeStep.h"
#include "Engine/Serialization/Format/SchemaOrphanValue.h"
#include "Engine/Serialization/Serializer/StrictRead.h"
#include "Engine/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLElementRow.h"
#include "Engine/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        struct CultureInfoInternal
        {
            /** @brief 통화 패턴에서 통화 기호 자리를 가리키는 `¤`(U+00A4) 의 UTF-8 입니다. */
            static constexpr const utf8* kCurrencySign = "\xC2\xA4";

            static constexpr auto kArrCategoryName = makeKeyedEnumTable<PluralCategory, const utf8*>( {
                { PluralCategory::Zero,  "zero"},
                {  PluralCategory::One,   "one"},
                {  PluralCategory::Two,   "two"},
                {  PluralCategory::Few,   "few"},
                { PluralCategory::Many,  "many"},
                {PluralCategory::Other, "other"},
            } );

            /** @brief 표 읽기 오류의 로그 id 입니다. 공개 읽기는 오류를 모두 모아 `ValidationContext::toExpected` 로 돌려준다. */
            static constexpr const utf8* kLogID = "CultureTable.Invalid";

            /**
             * @brief 패턴의 작은따옴표 구간을 문자 그대로 @p outText 에 쓰고 @p inoutPosition 을 구간 뒤로 옮깁니다.
             * @details `''` 는 작은따옴표 하나, 그 밖은 다음 작은따옴표까지 그대로 쓴다. 닫는 따옴표가 없으면 끝까지 쓴다.
             */
            static void appendQuotedLiteral( string& outText, string_view pattern, size_t& inoutPosition )
            {
                if ( inoutPosition + 1 < pattern.size() && pattern[inoutPosition + 1] == '\'' )
                {
                    outText.push_back( '\'' );
                    inoutPosition += 2;
                    return;
                }
                const size_t closePosition = pattern.find( '\'', inoutPosition + 1 );
                const size_t endPosition   = closePosition == string_view::npos ? pattern.size() : closePosition;
                outText.append( pattern.substr( inoutPosition + 1, endPosition - inoutPosition - 1 ) );
                inoutPosition = endPosition == pattern.size() ? endPosition : endPosition + 1;
            }

            /** @brief 2 자리 이상이 되도록 0 을 채운 ASCII 정수입니다. */
            static string makePadded( int64 value, uint32 width )
            {
                utf8         arrBuffer[constant::buffer::kMax32]{};
                const uint32 length = StringUtil::formatNumber( arrBuffer, constant::buffer::kMax32, value );
                string       text( arrBuffer, length );
                while ( text.size() < width )
                {
                    text.insert( text.begin(), '0' );
                }
                return text;
            }

            /**
             * @brief 범주 키워드 → 규칙 글 맵(`_pluralRules` · `_ordinalRules`, 적힌 것만)을 컴파일해 @p outRules 를 통째로 바꿉니다. 부모의 규칙은 섞지 않는다 — 상속 규칙 표에서
             *        이 칸은 구조체 칸이 아니라 통째로 바뀐다(범주 하나만 물려받으면 규칙이 겹친다).
             * @details 키가 범주 키워드이고 값이 CLDR 규칙 글(보기 `@integer` · `@decimal` 까지, other 는 보기만)이다. 빈 맵은 "모든 수가 other" 다.
             *          모르는 범주 · 틀린 글 · 보기 없는 규칙 · other 가 빠진 묶음 · 보기와 어긋난 규칙(CLDR 과 다르게 고친 글)이면 오류입니다.
             */
            [[nodiscard]] static expected<void> compileRuleSet( const map<string, string>& mapRule, const utf8* pFieldName, PluralRuleSet& outRules )
            {
                PluralRuleSet ruleSet;
                bool          bHasOther = false;
                for ( const auto& [keyword, ruleText] : mapRule )
                {
                    const expected<void> compiled = ruleSet.compileRule( keyword, ruleText );
                    if ( compiled.has_value() == false )
                        return unexpected( Error{ compiled.error().kind(), compiled.error().messageText(), pFieldName }.appendDetail( ": " ).appendDetail( compiled.error().detail() ) );
                    // 규칙 글은 CLDR 글을 보기째 붙여 넣은 것이어야 한다 — 보기가 규칙과 CLDR plurals.xml 의 대조다(`PluralRuleSet::verifySamples`).
                    PluralCategory category = PluralCategory::Other;
                    const bool     bKnown   = CultureInfo::tryParsePluralKeyword( keyword, category );
                    SW_ASSERT( bKnown ); // `compileRule` 이 모르는 범주를 거절했다
                    (void)bKnown;
                    if ( ruleSet.countSamples( category ) == 0 )
                    {
                        return unexpected( Error{ ErrorKind::InvalidArgument, "a category has no @integer / @decimal samples - paste the whole CLDR rule text", pFieldName }
                                               .appendDetail( ": " )
                                               .appendDetail( keyword ) );
                    }
                    bHasOther = bHasOther || category == PluralCategory::Other;
                }
                if ( mapRule.empty() == false && bHasOther == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "other samples are missing - paste every category of the CLDR rules, other included", pFieldName } );
                const expected<void> samplesMatch = ruleSet.verifySamples();
                if ( samplesMatch.has_value() == false )
                    return unexpected( Error{ samplesMatch.error().kind(), samplesMatch.error().messageText(), pFieldName }.appendDetail( ": " ).appendDetail( samplesMatch.error().detail() ) );
                outRules = std::move( ruleSet );
                return {};
            }

            /** @brief 개수가 정해진 문자열 목록 칸 하나의 규칙입니다. 빈 목록(뿌리가 적지 않음)은 받는다 — 패턴이 그 글자를 쓰지 않는 문화권이 있다. */
            struct ListFieldRow
            {
                vector<string> CultureInfo::* _pMember;
                size_t                        _expectedCount;
                const utf8*                   _pError;
            };

            static constexpr ListFieldRow kArrListField[] = {
                {        &CultureInfo::_listMonthName, 12,         "_listMonthName must be 12 strings"},
                {&CultureInfo::_listMonthAbbreviation, 12, "_listMonthAbbreviation must be 12 strings"},
                {        &CultureInfo::_listDayPeriod,  2,          "_listDayPeriod must be 2 strings"},
            };

            /**
             * @brief 합친(부모 없는) `<CultureInfo>` 원소 하나를 리플렉션으로 읽고, 규칙 글 · 숫자 체계 · 목록 개수를 확인합니다.
             * @details 표 읽기는 까닭을 오류 값으로 돌려주는 API 라 엄격한 읽기 결과를 로그 대신 글로 옮긴다(`StrictRead::describe`).
             */
            [[nodiscard]] static expected<CultureInfo> readCulture( const XMLNode& element, const map<string, vector<string>>& mapNumberingSystem )
            {
                const TypeInfo& type = *CultureInfo::StaticType();
                const string    rawCode{ element.getAttributeText( "_code" ) };
                CultureInfo     info;
                // 엄격한 `deserialize` 는 로그로 알린다. 여기는 소프트로 모으고 필수 칸을 따로 본 뒤 한 글로 옮긴다(엄격 읽기와 같은 판정).
                vector<SchemaOrphanValue> listOrphan;
                const SerializeReadResult softResult = XMLSerializer::deserialize( &info, type, element, SerializeReadParams::soft( listOrphan ) )._result;
                vector<string>            listMissing;
                if ( softResult != SerializeReadResult::NotParsed )
                    XMLSerializer::collectMissingRequired( element, type, listMissing );
                const StrictRead read( type, softResult, std::move( listOrphan ), std::move( listMissing ) );
                if ( read.isRead() == false )
                {
                    return unexpected( Error{ ErrorKind::InvalidArgument, "a culture field is unknown, unreadable or missing - the root of the _base chain writes the required ones", rawCode }
                                           .appendDetail( ": " )
                                           .appendDetail( read.describe() ) );
                }
                const string code = CultureTable::normalizeCode( info._code );
                if ( code != info._code )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "a culture code must be written in its normalized form", info._code }.appendDetail( " -> " ).appendDetail( code ) );
                expected<void> checked = compileRuleSet( info._pluralRules, "_pluralRules", info._pluralRuleSet );
                if ( checked.has_value() )
                    checked = compileRuleSet( info._ordinalRules, "_ordinalRules", info._ordinalRuleSet );
                if ( checked.has_value() == false )
                    return unexpected( Error{ checked.error().kind(), checked.error().messageText(), code }.appendDetail( ": " ).appendDetail( checked.error().detail() ) );
                const auto systemIt = mapNumberingSystem.find( info._numberingSystem );
                if ( systemIt == mapNumberingSystem.end() )
                    return unexpected( Error{ ErrorKind::NotFound, "unknown _numberingSystem (declare it in <numberingSystems>)", code }.appendDetail( ": " ).appendDetail( info._numberingSystem ) );
                info._listDigit = systemIt->second;
                for ( const ListFieldRow& row : kArrListField )
                {
                    const vector<string>& list = info.*( row._pMember );
                    if ( list.empty() == false && list.size() != row._expectedCount )
                        return unexpected( Error{ ErrorKind::InvalidArgument, row._pError, code } );
                }
                return info;
            }

            /**
             * @brief 표 글 한 벌을 읽는 문맥입니다. 숫자 체계 · 통화는 앞서 읽은 파일의 것을 사본으로 받아 그 위에 얹는다(같은 id · 코드는 바꾼다).
             * @details 오류는 첫 것에서 멈추지 않고 문맥 하나에 모두 적는다. 오류가 없을 때만 부르는 쪽이 사본을 표에 옮긴다(틀린 파일은 지금 표를 지킨다).
             */
            struct TableReader
            {
                XMLSourceText               _source;
                map<string, vector<string>> _mapNumberingSystem;
                vector<CurrencyInfo>        _listCurrency;
                map<string, CultureInfo>    _mapCulture;
                vector<string>              _listFileID;   ///< 이 파일이 적은 숫자 체계 id(파일 안에서 겹치면 오류)
                vector<string>              _listFileCode; ///< 이 파일이 적은 통화 코드(파일 안에서 겹치면 오류)

                /** @brief @p node 에서 난 읽기 오류를 `경로:줄: 까닭` 으로 @p context 에 적고 false 입니다. */
                template <typename... Args>
                bool fail( ValidationContext& context, const XMLNode& node, string_view format, Args&&... args ) const
                {
                    StringBuilder<constant::buffer::kMax256> message;
                    message.appendFormat( format, std::forward<Args>( args )... );
                    _source.addError( context, kLogID, node, message.view() );
                    return false;
                }

                /** @brief 원소 @p node 의 칸을 리플렉션 스키마 @p TDef 로 읽습니다. 칸 오류는 그 원소의 줄로 옮긴다. */
                template <typename TDef>
                [[nodiscard]] PropertyReadResult<TDef> readProperties( const XMLNode& node, ValidationContext& context ) const
                {
                    ValidationContext        issues;
                    PropertyReadResult<TDef> result = XMLFields::readProperties<TDef>( node, issues );
                    _source.addIssues( context, node, issues );
                    return result;
                }

                /** @brief `<numberingSystems>` 의 `<numberingSystem>` 을 모두 읽습니다. */
                [[nodiscard]] bool readNumberingSystems( const XMLNode& systems, ValidationContext& context )
                {
                    using Element                          = XMLElementRow<TableReader>;
                    static constexpr Element kArrElement[] = { Element::of<&TableReader::readNumberingSystem>( "numberingSystem" ) };
                    return XMLElementReadResult::readChildren( *this, systems, context, kArrElement, _source ).isClean();
                }

                /**
                 * @brief `<numberingSystem id="arab" digits="٠١٢٣٤٥٦٧٨٩"/>` 하나를 얹습니다.
                 * @details CLDR numberingSystems.xml 의 numeric 체계 모양이다. 글자는 꼭 10 개(0 ~ 9 순서)이고, 한 글자가 여러 바이트여도 된다(UTF-8).
                 */
                [[nodiscard]] bool readNumberingSystem( const XMLNode& system, ValidationContext& context )
                {
                    auto [def, bRead] = readProperties<CultureNumberingSystemDef>( system, context );
                    if ( bRead == false )
                        return false;
                    if ( def._id.empty() )
                        return fail( context, system, "<numberingSystem> needs a non-empty id" );
                    if ( VectorUtil::contains( _listFileID, def._id ) )
                        return fail( context, system, "numbering system '%#' is written twice", def._id );
                    _listFileID.push_back( def._id );
                    vector<string> listDigit;
                    size_t         offset = 0;
                    while ( offset < def._digits.size() )
                    {
                        const size_t start = offset;
                        (void)StringUtil::decodeUTF8( def._digits, offset ); // 글자 하나만큼 옮긴다(값은 쓰지 않는다)
                        listDigit.push_back( def._digits.substr( start, offset - start ) );
                    }
                    if ( listDigit.size() != CultureInfo::kDigitCount )
                        return fail( context, system, "numbering system '%#' must have exactly 10 digits", def._id );
                    _mapNumberingSystem[def._id] = std::move( listDigit );
                    return true;
                }

                /** @brief `<currencies>` 의 `<currency>` 를 모두 읽습니다. */
                [[nodiscard]] bool readCurrencies( const XMLNode& currencies, ValidationContext& context )
                {
                    using Element                          = XMLElementRow<TableReader>;
                    static constexpr Element kArrElement[] = { Element::of<&TableReader::readCurrency>( "currency" ) };
                    return XMLElementReadResult::readChildren( *this, currencies, context, kArrElement, _source ).isClean();
                }

                /** @brief `<currency code="KRW" symbol="₩" digits="0"/>` 하나를 얹습니다. 세 속성은 모두 필수입니다. */
                [[nodiscard]] bool readCurrency( const XMLNode& entry, ValidationContext& context )
                {
                    auto [def, bRead] = readProperties<CultureCurrencyDef>( entry, context );
                    if ( bRead == false )
                        return false;
                    if ( def._code.empty() || def._symbol.empty() )
                        return fail( context, entry, "<currency> needs a non-empty code and symbol" );
                    if ( VectorUtil::contains( _listFileCode, def._code ) )
                        return fail( context, entry, "currency '%#' is written twice", def._code );
                    _listFileCode.push_back( def._code );
                    CurrencyInfo currency;
                    currency._code            = def._code;
                    currency._symbol          = def._symbol;
                    currency._minorDigitCount = static_cast<uint8>( def._digits );
                    bool bReplaced            = false;
                    for ( CurrencyInfo& existing : _listCurrency )
                    {
                        if ( existing._code == currency._code )
                        {
                            existing  = currency;
                            bReplaced = true;
                        }
                    }
                    if ( bReplaced == false )
                        _listCurrency.push_back( std::move( currency ) );
                    return true;
                }

                /** @brief 합친 표 루트의 `<CultureInfo>` 하나를 읽습니다. 겹친 코드는 오류입니다. */
                [[nodiscard]] bool readCultureElement( const XMLNode& element, ValidationContext& context )
                {
                    expected<CultureInfo> read = readCulture( element, _mapNumberingSystem );
                    if ( read.has_value() == false )
                        return fail( context, element, "%# (%#)", read.error().message(), read.error().detail() );
                    if ( _mapCulture.find( read->_code ) != _mapCulture.end() )
                        return fail( context, element, "culture '%#' is written twice", read->_code );
                    string code = read->_code;
                    _mapCulture.emplace( std::move( code ), std::move( *read ) );
                    return true;
                }
            };
        };
    } // namespace
} // namespace sw

namespace sw
{
    const utf8* CultureInfo::getPluralKeyword( PluralCategory category )
    {
        return category < PluralCategory::Count ? CultureInfoInternal::kArrCategoryName[category] : "other";
    }

    bool CultureInfo::tryParsePluralKeyword( string_view keyword, PluralCategory& outCategory )
    {
        for ( const PluralCategory category : EnumRange<PluralCategory>{} )
        {
            if ( keyword == CultureInfoInternal::kArrCategoryName[category] )
            {
                outCategory = category;
                return true;
            }
        }
        return false;
    }

    CultureInfo::CultureInfo()
        : _listDigit{ "0", "1", "2", "3", "4", "5", "6", "7", "8", "9" }
        , _pluralRuleSet{}
        , _ordinalRuleSet{}
        , _pCurrencyList{}
    {
        // 불변 문화권(`CultureInfo{}`)의 패턴이다. 표 읽기는 이 값으로 빈 칸을 메우지 않는다(필수 칸) — 판 0 의 판 올림만 옛 규칙대로 뿌리에 적는다.
        _datePatterns._short  = "y-MM-dd";
        _datePatterns._medium = "y-MM-dd";
        _datePatterns._long   = "y-MM-dd";
        _timePatterns._short  = "HH:mm";
        _timePatterns._medium = "HH:mm:ss";
    }

    PluralCategory CultureInfo::selectPlural( const PluralOperands& operands ) const
    {
        return _pluralRuleSet.select( operands );
    }

    PluralCategory CultureInfo::selectOrdinal( const PluralOperands& operands ) const
    {
        return _ordinalRuleSet.select( operands );
    }

    void CultureInfo::appendDigits( string& inoutText, string_view asciiDigits ) const
    {
        SW_ASSERT( _listDigit.size() == kDigitCount && "the culture table reads exactly ten digits per numbering system" );
        for ( const utf8 character : asciiDigits )
        {
            const bool bDigit = '0' <= character && character <= '9';
            if ( bDigit )
                inoutText.append( _listDigit[static_cast<size_t>( character - '0' )] );
            else
                inoutText.push_back( character );
        }
    }

    string CultureInfo::formatInteger( int64 value ) const
    {
        utf8         arrBuffer[constant::buffer::kMax32]{};
        const uint64 magnitude = MathUtil::absAsUnsigned( value );
        const uint32 length    = StringUtil::formatNumber( arrBuffer, constant::buffer::kMax32, magnitude );
        string       text;
        if ( value < 0 )
            text.push_back( '-' );
        appendGroupedDigits( text, string_view( arrBuffer, length ) );
        return text;
    }

    void CultureInfo::appendGroupedDigits( string& inoutText, string_view asciiDigits ) const
    {
        const size_t length = asciiDigits.size();
        for ( size_t index = 0; index < length; ++index )
        {
            const size_t remaining = length - index;
            if ( index > 0 && remaining % 3 == 0 )
                inoutText.append( _groupSeparator );
            appendDigits( inoutText, asciiDigits.substr( index, 1 ) );
        }
    }

    uint32 CultureInfo::countVisibleFraction( float64 value, uint32 minFraction, uint32 maxFraction )
    {
        // 고정 소수 표기는 정수부를 모두 쓴다(1e308 은 309 자리). 64 바이트로는 큰 값이 잘려 빈 텍스트가 된다.
        utf8         arrBuffer[constant::buffer::kMax512]{};
        const uint32 length = StringUtil::formatNumber( arrBuffer, constant::buffer::kMax512, value < 0.0 ? -value : value, static_cast<int32>( maxFraction ) );
        string_view  text( arrBuffer, length );
        const size_t dotPosition = text.find( '.' );
        if ( dotPosition == string_view::npos )
            return 0;
        uint32 visible = static_cast<uint32>( text.size() - dotPosition - 1 );
        while ( visible > minFraction && text[dotPosition + visible] == '0' )
        {
            --visible;
        }
        return visible;
    }

    string CultureInfo::formatDecimal( float64 value, uint32 minFraction, uint32 maxFraction ) const
    {
        const uint32      visible   = countVisibleFraction( value, minFraction, maxFraction );
        const float64     magnitude = value < 0.0 ? -value : value;
        utf8              arrBuffer[constant::buffer::kMax512]{};
        const uint32      length = StringUtil::formatNumber( arrBuffer, constant::buffer::kMax512, magnitude, static_cast<int32>( maxFraction ) );
        string_view       digits( arrBuffer, length );
        const size_t      dotPosition = digits.find( '.' );
        const string_view integerPart = dotPosition == string_view::npos ? digits : digits.substr( 0, dotPosition );

        // 정수부는 정수로 되읽지 않고 글자 그대로 모은다. int64 를 넘는 값(≥ 9.2e18)도 자릿수가 그대로 남는다. inf 와 nan 은 숫자가 아니므로 그대로 쓴다.
        const bool bAllDigit = integerPart.empty() == false && integerPart.find_first_not_of( "0123456789" ) == string_view::npos;
        const bool bNonZero  = integerPart.find_first_not_of( '0' ) != string_view::npos;
        string     text;
        const bool bShowsDigit = bNonZero || visible > 0;
        if ( value < 0.0 && bShowsDigit )
            text.push_back( '-' );
        if ( bAllDigit )
            appendGroupedDigits( text, integerPart );
        else
            text.append( integerPart );
        if ( visible > 0 && dotPosition != string_view::npos )
        {
            text.append( _decimalSeparator );
            appendDigits( text, digits.substr( dotPosition + 1, visible ) );
        }
        return text;
    }

    string CultureInfo::formatPercent( float64 ratio ) const
    {
        const string number = formatDecimal( ratio * constant::ratio::kPercent<float64>, 0, 0 );
        string       text;
        for ( const utf8 character : _percentPattern )
        {
            if ( character == '#' )
                text.append( number );
            else
                text.push_back( character );
        }
        return text;
    }

    string CultureInfo::formatCurrency( float64 amount, string_view currencyCode ) const
    {
        const string_view   code      = currencyCode.empty() ? string_view( _currencyCode ) : currencyCode;
        const CurrencyInfo* pCurrency = findCurrency( code );
        const uint32        digits    = pCurrency != nullptr ? pCurrency->_minorDigitCount : 2u;
        const string        symbol    = pCurrency != nullptr ? pCurrency->_symbol : string( code );
        string              number    = formatDecimal( amount, digits, digits );
        const bool          bNegative = number.empty() == false && number.front() == '-';
        if ( bNegative )
            number.erase( 0, 1 ); // 부호는 기호 앞이 아니라 맨 앞에 쓴다(-$3.00, -3,00 €)
        const string_view sign = CultureInfoInternal::kCurrencySign;
        string            text;
        if ( bNegative )
            text.push_back( '-' );
        size_t position = 0;
        while ( position < _currencyPattern.size() )
        {
            if ( string_view( _currencyPattern ).substr( position, sign.size() ) == sign )
            {
                text.append( symbol );
                position += sign.size();
                continue;
            }
            if ( _currencyPattern[position] == '#' )
                text.append( number );
            else
                text.push_back( _currencyPattern[position] );
            ++position;
        }
        return text;
    }

    const CurrencyInfo* CultureInfo::findCurrency( string_view code ) const
    {
        if ( _pCurrencyList == nullptr )
            return nullptr;
        for ( const CurrencyInfo& currency : *_pCurrencyList )
        {
            if ( currency._code == code )
                return &currency;
        }
        return nullptr;
    }

    string_view CultureInfo::findDatePattern( string_view styleName ) const
    {
        if ( styleName.empty() || styleName == "medium" )
            return _datePatterns._medium;
        if ( styleName == "short" )
            return _datePatterns._short;
        if ( styleName == "long" || styleName == "full" )
            return _datePatterns._long;
        return {};
    }

    string_view CultureInfo::findTimePattern( string_view styleName ) const
    {
        if ( styleName.empty() || styleName == "short" )
            return _timePatterns._short;
        const bool bLongTimeStyle = styleName == "medium" || styleName == "long" || styleName == "full";
        if ( bLongTimeStyle )
            return _timePatterns._medium;
        return {};
    }

    string CultureInfo::formatDateTime( const TextDateTime& value, string_view pattern ) const
    {
        string text;
        size_t position = 0;
        while ( position < pattern.size() )
        {
            const utf8 character = pattern[position];
            if ( character == '\'' )
            {
                CultureInfoInternal::appendQuotedLiteral( text, pattern, position );
                continue;
            }
            const bool bLetter = ( 'a' <= character && character <= 'z' ) || ( 'A' <= character && character <= 'Z' );
            if ( bLetter == false )
            {
                text.push_back( character );
                ++position;
                continue;
            }
            uint32 runLength = 0;
            while ( position + runLength < pattern.size() && pattern[position + runLength] == character )
            {
                ++runLength;
            }
            position += runLength;

            const uint32 monthIndex = 1 <= value._month && value._month <= 12 ? static_cast<uint32>( value._month - 1 ) : 0u;
            switch ( character )
            {
                case 'y':
                {
                    const int64 year = runLength == 2 ? value._year % 100 : value._year;
                    appendDigits( text, CultureInfoInternal::makePadded( year, runLength == 2 ? 2u : runLength ) );
                    break;
                }
                case 'M':
                {
                    if ( runLength >= 4 && _listMonthName.size() == 12 )
                        text.append( _listMonthName[monthIndex] );
                    else if ( runLength == 3 && _listMonthAbbreviation.size() == 12 )
                        text.append( _listMonthAbbreviation[monthIndex] );
                    else
                        appendDigits( text, CultureInfoInternal::makePadded( value._month, runLength >= 2 ? 2u : 1u ) );
                    break;
                }
                case 'd':
                {
                    appendDigits( text, CultureInfoInternal::makePadded( value._day, runLength >= 2 ? 2u : 1u ) );
                    break;
                }
                case 'H':
                {
                    appendDigits( text, CultureInfoInternal::makePadded( value._hour, runLength >= 2 ? 2u : 1u ) );
                    break;
                }
                case 'h':
                {
                    const uint32 hour12 = value._hour % 12 == 0 ? 12u : static_cast<uint32>( value._hour % 12 );
                    appendDigits( text, CultureInfoInternal::makePadded( hour12, runLength >= 2 ? 2u : 1u ) );
                    break;
                }
                case 'm':
                {
                    appendDigits( text, CultureInfoInternal::makePadded( value._minute, runLength >= 2 ? 2u : 1u ) );
                    break;
                }
                case 's':
                {
                    appendDigits( text, CultureInfoInternal::makePadded( value._second, runLength >= 2 ? 2u : 1u ) );
                    break;
                }
                case 'a':
                {
                    if ( _listDayPeriod.size() == 2 )
                        text.append( _listDayPeriod[value._hour < 12 ? 0 : 1] );
                    break;
                }
                case 'z':
                {
                    // 시간대를 모르는 값(`_bZoned` 가 꺼진 값)에는 오프셋을 쓰지 않는다. 한 글자는 UTC+9, 넷은 UTC+09:00
                    if ( value._bZoned )
                        text.append( TimeZoneInfo::formatOffset( value._utcOffsetMinutes, runLength >= 4 ) );
                    break;
                }
                default:
                {
                    text.append( runLength, character );
                    break;
                }
            }
        }
        return text;
    }

    string CultureTable::normalizeCode( string_view code )
    {
        string normalized( StringUtil::trim( code ) );
        for ( utf8& character : normalized )
        {
            if ( character == '-' )
                character = '_';
            else
                character = StringUtil::toLowerChar( character );
        }
        return normalized;
    }

    string CultureTable::makeParentCode( string_view normalizedCode )
    {
        const size_t separatorPosition = normalizedCode.rfind( '_' );
        if ( separatorPosition == string_view::npos || separatorPosition == 0 )
            return {};
        return string( normalizedCode.substr( 0, separatorPosition ) );
    }

    expected<void> CultureTable::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        // 문화권의 부모 병합은 카탈로그 항목 상속이다(`datacataloginheritance.xml` 의 `CultureTable` 줄) — 순서 · 순환 · 없는 부모도 거기서 오류다.
        XMLDocument document;
        if ( document.parseData( xmlText, sourceName ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the culture table could not be read or its _base chain could not be flattened", document.getLastError() } );
        const XMLNode root = document.getRoot( "CultureTable" );
        if ( root.isValid() == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "root must be <CultureTable>", sourceName } );
        if ( AssetXMLFormat::upgradeToCurrentXMLVersion( kAssetType, root ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the culture table format version cannot be raised to the current one", sourceName } );
        // 숫자 체계 · 통화 줄을 먼저 다 읽는다(표 순서 읽기). 문화권이 id 로 가리키고, 어느 하나라도 틀리면 표를 바꾸지 않는다.
        using Reader                           = CultureInfoInternal::TableReader;
        using Element                          = XMLElementRow<Reader>;
        static constexpr Element kArrElement[] = {
            Element::of<&Reader::readNumberingSystems>( "numberingSystems" ).once(),
            Element::of<&Reader::readCurrencies>( "currencies" ).once(),
            Element::of<&Reader::readCultureElement>( "CultureInfo" ),
        };
        ValidationContext context;
        Reader            reader;
        reader._source             = XMLSourceText{ sourceName, document.getSourceText() };
        reader._mapNumberingSystem = _mapNumberingSystem;
        reader._listCurrency       = _pCurrencyList != nullptr ? *_pCurrencyList : vector<CurrencyInfo>{};
        for ( XMLAttribute attribute = root.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
        {
            if ( attribute.isNamed( AssetXMLFormat::kXMLAttributeName ) == false )
                (void)reader.fail( context, root, "<CultureTable> has unknown attribute '%#'", attribute.getName() );
        }
        (void)XMLElementReadResult::readChildrenInTableOrder( reader, root, context, kArrElement, reader._source ); // 오류는 모두 context 에 있다
        expected<void> read = context.toExpected();
        if ( read.has_value() == false )
            return read;
        _mapNumberingSystem = std::move( reader._mapNumberingSystem );
        _pCurrencyList      = make_shared<const vector<CurrencyInfo>>( std::move( reader._listCurrency ) );
        for ( auto& [code, info] : reader._mapCulture )
        {
            _mapCulture[code] = std::move( info );
        }
        for ( auto& [code, info] : _mapCulture )
        {
            info._pCurrencyList = _pCurrencyList; // 앞서 읽은 문화권도 새 통화를 본다
        }
        return {};
    }

    bool CultureTable::loadFromAsset( const AssetID& assetID )
    {
        const string_view assetPath = assetID.view();
        string            text;
        if ( AssetIO::readTextAsset( assetID, text ) == false )
        {
            SW_LOG_ERROR_ID( "CultureInfo.CultureTableCannotRead", "Culture table '%#' cannot be read", assetPath );
            return false;
        }
        const expected<void> loaded = loadFromDetachedText( text, assetPath );
        if ( loaded.has_value() == false )
        {
            SW_LOG_ERROR_ID( "CultureInfo.CultureTableNotLoaded", "Culture table is not loaded: %# (%#)", loaded.error().message(), loaded.error().detail() );
            return false;
        }
        return true;
    }

    const CultureInfo* CultureTable::findCulture( string_view code ) const
    {
        const auto it = _mapCulture.find( normalizeCode( code ) );
        return it != _mapCulture.end() ? &it->second : nullptr;
    }

    const CultureInfo* CultureTable::resolveCulture( string_view code ) const
    {
        string candidate = normalizeCode( code );
        while ( candidate.empty() == false )
        {
            const auto it = _mapCulture.find( candidate );
            if ( it != _mapCulture.end() )
                return &it->second;
            candidate = makeParentCode( candidate );
        }
        return nullptr;
    }

    const CurrencyInfo* CultureTable::findCurrency( string_view code ) const
    {
        if ( _pCurrencyList == nullptr )
            return nullptr;
        for ( const CurrencyInfo& currency : *_pCurrencyList )
        {
            if ( currency._code == code )
                return &currency;
        }
        return nullptr;
    }

    void CultureTable::clear()
    {
        _mapCulture.clear();
        _mapNumberingSystem.clear();
        _pCurrencyList.reset();
    }

    void CultureTable::collectCultureCodes( vector<string>& outListCode ) const
    {
        outListCode.clear();
        for ( const auto& [code, info] : _mapCulture )
        {
            outListCode.push_back( code );
        }
    }
} // namespace sw

namespace sw
{
    SW_ASSET_TYPE( CultureTable, CultureTable::kAssetType );
} // namespace sw
