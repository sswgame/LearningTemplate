#include "pch.h"

#include "Engine/Localization/TextFormatter.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/Container/set.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/ReadLimits.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/TextCursor.h"
#include "Core/String/fixed_string.h"

#include "Engine/Localization/TimeZoneInfo.h"

namespace sw
{
    namespace
    {
        /** @brief 패턴을 한 번 훑는 동안 하는 일입니다. 포맷, 검사, 이름 모으기, 텍스트 조각 바꾸기가 같은 파서를 씁니다. */
        enum class TextParseMode : uint8
        {
            Format = 0, ///< 고른 분기만 풀어 씁니다.
            Validate,   ///< 쓰지 않고 구문만 봅니다.
            Rebuild     ///< 구문은 그대로 두고 텍스트 조각만 바꿔 모든 분기를 다시 씁니다.
        };

        /** @brief 분기를 고르는 인자의 종류입니다. */
        enum class TextChoiceKind : uint8
        {
            Select = 0, ///< 값(글)과 같은 이름의 분기
            Plural,     ///< 복수형 범주(`one` …)와 `=N`
            Ordinal     ///< 서수 범주(`selectordinal`). `=N` 은 되지만 offset 은 없다
        };

        /**
         * @class TextFormatParser
         * @brief ICU MessageFormat 부분 집합의 재귀 하강 파서입니다.
         */
        class TextFormatParser
        {
        public:
            /** @brief 분기 본문 안의 메시지 중첩 상한입니다. 번역 글이 재귀 하강 파서의 스택을 다 쓰지 않게 한다. */
            static constexpr ReadLimits kMessageLimits = ReadLimits::depthOnly( 16 );
            /** @brief `{n, number, ::currency/USD}` 의 스켈레톤 머리입니다(ICU). 뒤가 통화 코드입니다. */
            static constexpr string_view kCurrencySkeleton = "::currency/";

            TextFormatParser( string_view pattern, TextParseMode mode )
                : _cursor{ pattern }
                , _error{}
                , _listPluralNumber{}
                , _uniqueName{}
                , _pArguments{ nullptr }
                , _pCulture{ nullptr }
                , _pfnMap{ nullptr }
                , _mode{ mode }
            {
            }

            void bindFormat( const TextArgumentList* pArguments, const CultureInfo* pCulture )
            {
                _pArguments = pArguments;
                _pCulture   = pCulture;
            }
            void bindMap( TextLiteralMapFunc pfnMap ) { _pfnMap = pfnMap; }

            /** @brief 최상위 메시지를 훑습니다. 구문 오류가 없으면 true 입니다(인자 오류는 `_error` 에만 남긴다). */
            bool visit( string& outText )
            {
                const bool bParsed = parseMessage( 0, false, true, outText );
                if ( bParsed && _cursor.isAtEnd() == false )
                    return fail( "unmatched '}'" );
                return bParsed;
            }

            const string&      getError() const { return _error; }
            const set<string>& getNames() const { return _uniqueName; }

        private:
            bool fail( string_view reason )
            {
                if ( _error.empty() )
                    _error = _cursor.formatError( reason );
                return false;
            }

            /** @brief 인자 오류입니다. 구문은 맞으므로 계속 훑습니다. */
            void recordArgumentError( string_view reason )
            {
                if ( _error.empty() )
                    _error = string( reason );
            }

            static bool isNameCharacter( utf8 character )
            {
                return CharUtil::isIdentifierChar( character ) || CharUtil::isAnyOf( character, "-:." );
            }

            /** @brief 인자 스타일 글자입니다. 이름 글자에 더해 ICU 스켈레톤의 `/`(`::currency/USD`)를 받습니다. */
            static bool isStyleCharacter( utf8 character ) { return isNameCharacter( character ) || character == '/'; }

            /** @brief 텍스트 조각을 내보냅니다. Rebuild 면 바꾼 원문, Format 이면 해석한 텍스트입니다. */
            void emitLiteral( bool bEmit, string_view rawText, string_view resolvedText, string& outText ) const
            {
                if ( bEmit == false || rawText.empty() )
                    return;
                if ( _mode == TextParseMode::Rebuild )
                    outText.append( _pfnMap != nullptr ? _pfnMap( rawText ) : string( rawText ) );
                else if ( _mode == TextParseMode::Format )
                    outText.append( resolvedText );
            }

            /**
             * @brief 메시지 하나(최상위 또는 분기 본문)를 `}` 또는 끝까지 훑습니다.
             * @param bInPlural `#` 이 숫자 위치인지(복수형 분기 안)를 나타냅니다.
             */
            bool parseMessage( uint32 depth, bool bInPlural, bool bEmit, string& outText )
            {
                if ( kMessageLimits.allowsDepth( depth ) == false )
                    return fail( "message nesting is too deep" );
                string rawRun;
                string resolvedRun;
                while ( _cursor.isAtEnd() == false )
                {
                    const utf8 character = _cursor.peek();
                    if ( character == '}' )
                    {
                        if ( depth == 0 )
                            return fail( "unmatched '}'" );
                        break;
                    }
                    if ( character == '{' )
                    {
                        emitLiteral( bEmit, rawRun, resolvedRun, outText );
                        rawRun.clear();
                        resolvedRun.clear();
                        if ( parseArgument( depth, bEmit, outText ) == false )
                            return false;
                        continue;
                    }
                    if ( character == '#' && bInPlural )
                    {
                        emitLiteral( bEmit, rawRun, resolvedRun, outText );
                        rawRun.clear();
                        resolvedRun.clear();
                        const bool bEmitPluralNumber = bEmit && _mode == TextParseMode::Format && _listPluralNumber.empty() == false;
                        if ( bEmit && _mode == TextParseMode::Rebuild )
                            outText.push_back( '#' );
                        else if ( bEmitPluralNumber )
                            outText.append( _listPluralNumber.back() );
                        _cursor.advance();
                        continue;
                    }
                    if ( character == '\'' )
                    {
                        const size_t start = _cursor.getPosition();
                        parseQuote( bInPlural, resolvedRun );
                        rawRun.append( _cursor.sliceFrom( start ) );
                        continue;
                    }
                    rawRun.push_back( character );
                    resolvedRun.push_back( character );
                    _cursor.advance();
                }
                emitLiteral( bEmit, rawRun, resolvedRun, outText );
                return true;
            }

            /** @brief 작은따옴표 하나를 처리합니다. 해석한 텍스트는 @p inoutResolved 에 붙습니다. */
            void parseQuote( bool bInPlural, string& inoutResolved )
            {
                if ( _cursor.consume( "''" ) )
                {
                    inoutResolved.push_back( '\'' );
                    return;
                }
                const utf8 next         = _cursor.peek( 1 );
                const bool bStartsQuote = next == '{' || next == '}' || ( bInPlural && next == '#' );
                _cursor.advance();
                if ( bStartsQuote == false )
                {
                    inoutResolved.push_back( '\'' );
                    return;
                }
                while ( _cursor.isAtEnd() == false )
                {
                    if ( _cursor.consume( "''" ) )
                    {
                        inoutResolved.push_back( '\'' );
                        continue;
                    }
                    if ( _cursor.consume( '\'' ) )
                        return;
                    inoutResolved.push_back( _cursor.peek() );
                    _cursor.advance();
                }
            }

            /** @brief `{` 에서 시작하는 인자 하나를 짝 `}` 뒤까지 훑습니다. */
            bool parseArgument( uint32 depth, bool bEmit, string& outText )
            {
                const size_t openPosition = _cursor.getPosition();
                _cursor.advance(); // '{'
                _cursor.skipSpace();
                const string_view name = _cursor.readWhile( isNameCharacter );
                if ( name.empty() )
                    return fail( "argument name expected" );
                _uniqueName.insert( string( name ) );
                _cursor.skipSpace();
                if ( _cursor.isAtEnd() )
                    return fail( "unterminated argument" );

                if ( _cursor.consume( '}' ) )
                {
                    if ( bEmit && _mode == TextParseMode::Rebuild )
                        outText.append( _cursor.sliceFrom( openPosition ) );
                    else if ( bEmit && _mode == TextParseMode::Format )
                        appendSimpleArgument( name, outText );
                    return true;
                }
                if ( _cursor.consume( ',' ) == false )
                    return fail( "',' or '}' expected after argument name" );
                _cursor.skipSpace();
                const string_view type = _cursor.readWhile( isNameCharacter );
                _cursor.skipSpace();
                const bool bSelectorType = type == "plural" || type == "select" || type == "selectordinal";
                if ( bSelectorType )
                {
                    if ( _cursor.consume( ',' ) == false )
                        return fail( "',' expected after plural/select" );
                    const TextChoiceKind kind = type == "plural" ? TextChoiceKind::Plural : ( type == "select" ? TextChoiceKind::Select : TextChoiceKind::Ordinal );
                    return parseChoices( depth, name, kind, openPosition, bEmit, outText );
                }

                string_view style;
                if ( _cursor.consume( ',' ) )
                {
                    _cursor.skipSpace();
                    style = _cursor.readWhile( isStyleCharacter );
                    _cursor.skipSpace();
                }
                if ( _cursor.consume( '}' ) == false )
                    return fail( "'}' expected after argument style" );
                const bool bKnownType = type == "number" || type == "date" || type == "time";
                if ( bKnownType == false )
                {
                    fixed_string<constant::buffer::kMax256> message;
                    message.assignFormatTruncated( "unknown argument type '%#'", type );
                    return fail( message );
                }
                if ( bEmit && _mode == TextParseMode::Rebuild )
                    outText.append( _cursor.sliceFrom( openPosition ) );
                else if ( bEmit && _mode == TextParseMode::Format )
                    appendTypedArgument( name, type, style, outText );
                return true;
            }

            /** @brief plural · selectordinal · select 의 분기들을 훑고, Format 이면 맞는 분기 하나만 씁니다. */
            bool parseChoices( uint32 depth, string_view name, TextChoiceKind kind, size_t openPosition, bool bEmit, string& outText )
            {
                const bool          bPlural   = kind != TextChoiceKind::Select;
                const bool          bOrdinal  = kind == TextChoiceKind::Ordinal;
                const bool          bFormat   = _mode == TextParseMode::Format && bEmit;
                const bool          bRebuild  = _mode == TextParseMode::Rebuild && bEmit;
                const TextArgument* pArgument = ( bFormat && _pArguments != nullptr ) ? _pArguments->findArgument( name ) : nullptr;
                if ( bFormat && pArgument == nullptr )
                {
                    fixed_string<constant::buffer::kMax256> message;
                    message.assignFormatTruncated( "missing argument '%#'", name );
                    recordArgumentError( message );
                }

                _cursor.skipSpace();
                if ( bRebuild )
                    outText.append( _cursor.sliceFrom( openPosition ) );

                float64    offset{ 0.0 };
                const bool bHasOffsetPrefix = bPlural && bOrdinal == false && _cursor.consume( "offset:" );
                if ( bHasOffsetPrefix )
                {
                    _cursor.skipSpace();
                    const string_view offsetText = _cursor.readWhile( isNameCharacter );
                    if ( StringUtil::parseDouble( offsetText, offset ) == false )
                        return fail( "offset number expected" );
                    if ( bRebuild )
                        outText.append( "offset:" ).append( offsetText ).append( " " );
                }

                vector<string> listSelector;
                vector<size_t> listBodyStart;
                while ( true )
                {
                    _cursor.skipSpace();
                    if ( _cursor.isAtEnd() )
                        return fail( "unterminated plural/select" );
                    if ( _cursor.consume( '}' ) )
                        break;
                    const size_t selectorStart = _cursor.getPosition();
                    (void)_cursor.consume( '=' );
                    (void)_cursor.readWhile( isNameCharacter ); // 이름 글자를 건너뛸 뿐이다. 고른 말은 아래 selector 로 다시 잘라 본다
                    const string_view selector = _cursor.sliceFrom( selectorStart );
                    if ( selector.empty() || selector == "=" )
                        return fail( "plural/select keyword expected" );
                    const bool bExact = selector[0] == '=';
                    if ( bExact && bPlural == false )
                        return fail( "'=N' is only for plural" );
                    PluralCategory category{ PluralCategory::Other };
                    const bool     bUnknownPluralKeyword = bPlural && bExact == false && CultureInfo::tryParsePluralKeyword( selector, category ) == false;
                    if ( bUnknownPluralKeyword )
                    {
                        fixed_string<constant::buffer::kMax256> message;
                        message.assignFormatTruncated( "unknown plural keyword '%#'", selector );
                        return fail( message );
                    }
                    _cursor.skipSpace();
                    if ( _cursor.consume( '{' ) == false )
                    {
                        fixed_string<constant::buffer::kMax256> message;
                        message.assignFormatTruncated( "'{' expected after keyword '%#'", selector );
                        return fail( message );
                    }
                    listSelector.push_back( string( selector ) );
                    listBodyStart.push_back( _cursor.getPosition() );
                    if ( bRebuild )
                        outText.append( selector ).append( " {" );
                    if ( parseMessage( depth + 1, bPlural, bRebuild, outText ) == false )
                        return false;
                    if ( _cursor.consume( '}' ) == false )
                        return fail( "'}' expected to close a branch" );
                    if ( bRebuild )
                        outText.append( "} " );
                }
                bool bHasOther{ false };
                for ( const string& selector : listSelector )
                {
                    bHasOther = bHasOther || selector == "other";
                }
                if ( bHasOther == false )
                    return fail( "plural/select needs an 'other' branch" );
                if ( bRebuild )
                {
                    while ( outText.empty() == false && outText.back() == ' ' )
                    {
                        outText.pop_back();
                    }
                    outText.push_back( '}' );
                }
                if ( bFormat == false || pArgument == nullptr )
                    return true;

                float64      value{ 0.0 };
                const size_t chosen = chooseBranch( *pArgument, kind, offset, listSelector, value );
                if ( chosen >= listSelector.size() )
                    return true;
                const size_t endPosition = _cursor.getPosition();
                _cursor.setPosition( listBodyStart[chosen] );
                if ( bPlural )
                    _listPluralNumber.push_back( formatPluralNumber( *pArgument, offset, value - offset ) );
                const bool bWritten = parseMessage( depth + 1, bPlural, true, outText );
                if ( bPlural )
                    _listPluralNumber.pop_back();
                _cursor.setPosition( endPosition );
                return bWritten;
            }

            /** @brief 쓸 분기의 번호입니다. 복수형은 `=N`, 범주, other 순서이고 select 는 값, other 순서입니다. 인자가 맞지 않으면 other 입니다. */
            size_t chooseBranch( const TextArgument& argument, TextChoiceKind kind, float64 offset, const vector<string>& listSelector, float64& outValue )
            {
                string wanted;
                if ( kind != TextChoiceKind::Select )
                {
                    if ( argument._kind == TextArgumentKind::Integer )
                    {
                        outValue = static_cast<float64>( argument._integer );
                    }
                    else if ( argument._kind == TextArgumentKind::Decimal )
                    {
                        outValue = argument._decimal;
                    }
                    else
                    {
                        fixed_string<constant::buffer::kMax256> message;
                        message.assignFormatTruncated( "plural argument '%#' must be a number", argument._name );
                        recordArgumentError( message );
                    }
                    for ( size_t index = 0; index < listSelector.size(); ++index )
                    {
                        if ( listSelector[index][0] != '=' )
                            continue;
                        // 정수 인자는 정수로 견준다. float64 로 견주면 2^53 위의 이웃 정수가 같은 값이 된다.
                        const string_view exactText = string_view( listSelector[index] ).substr( 1 );
                        int64             exactInteger{ 0 };
                        if ( argument._kind == TextArgumentKind::Integer && StringUtil::parseInt64( exactText, exactInteger ) )
                        {
                            if ( exactInteger == argument._integer )
                                return index;
                            continue;
                        }
                        float64 exactValue{ 0.0 };
                        if ( StringUtil::parseDouble( exactText, exactValue ) && exactValue == outValue )
                            return index;
                    }
                    wanted = categorySelector( argument, kind == TextChoiceKind::Ordinal, offset, outValue );
                }
                else if ( argument._kind == TextArgumentKind::Text || argument._kind == TextArgumentKind::Integer )
                {
                    wanted = argument._text;
                }
                else
                {
                    fixed_string<constant::buffer::kMax256> message;
                    message.assignFormatTruncated( "select argument '%#' must be text", argument._name );
                    recordArgumentError( message );
                }

                size_t otherIndex = listSelector.size();
                for ( size_t index = 0; index < listSelector.size(); ++index )
                {
                    if ( listSelector[index] == wanted )
                        return index;
                    if ( listSelector[index] == "other" )
                        otherIndex = index;
                }
                return otherIndex;
            }

            /** @brief 복수형 범주 키워드입니다(offset 을 뺀 값으로 고른다). */
            string categorySelector( const TextArgument& argument, bool bOrdinal, float64 offset, float64 value ) const
            {
                const float64 shown = value - offset;
                // 무한대 · NaN 에는 범주가 없다(ICU `PluralRules::select` 도 other 다).
                if ( _pCulture == nullptr || MathUtil::isFinite( shown ) == false )
                    return "other";
                const optional<int64> shownInteger = findShownInteger( argument, offset );
                const PluralOperands  operands     = shownInteger.has_value() ? PluralOperands::makeInteger( shownInteger.value() )
                                                                              : PluralOperands::makeDecimal( shown, CultureInfo::countVisibleFraction( shown, argument._minFraction, argument._maxFraction ) );
                const PluralCategory  category     = bOrdinal ? _pCulture->selectOrdinal( operands ) : _pCulture->selectPlural( operands );
                return CultureInfo::getPluralKeyword( category );
            }

            string formatPluralNumber( const TextArgument& argument, float64 offset, float64 shownValue ) const
            {
                if ( _pCulture == nullptr )
                    return {};
                const optional<int64> shownInteger = findShownInteger( argument, offset );
                if ( shownInteger.has_value() )
                    return _pCulture->formatInteger( shownInteger.value() );
                return _pCulture->formatDecimal( shownValue, argument._minFraction, argument._maxFraction );
            }

            /**
             * @brief 정수 인자에서 offset 을 뺀 보이는 값을 int64 로 셉니다. 정수 인자가 아니거나, offset 이 int64 정수가 아니거나, 뺀 값이 int64 밖이면 없음입니다.
             * @details float64 로 빼면 2^53 위 자리가 반올림되어 `#` 이 다른 수를 쓴다. offset 은 번역 글의 실수(`offset:1e30`)라 범위 밖 실수를 int64 로 바꾸면 정의되지 않은 동작이다.
             *          없음이면 소수 길(float64)로 간다(ICU 도 offset 을 정수로 다룬다).
             */
            static optional<int64> findShownInteger( const TextArgument& argument, float64 offset )
            {
                const bool bIntegerOffset = PluralOperands::canMakeInteger( offset ) && MathUtil::floor( offset ) == offset;
                if ( argument._kind != TextArgumentKind::Integer || bIntegerOffset == false )
                    return nullopt;
                const int64 offsetInteger = static_cast<int64>( offset );
                const bool  bUnderflow    = offsetInteger > 0 && argument._integer < std::numeric_limits<int64>::min() + offsetInteger;
                const bool  bOverflow     = offsetInteger < 0 && argument._integer > std::numeric_limits<int64>::max() + offsetInteger;
                if ( bUnderflow || bOverflow )
                    return nullopt;
                return argument._integer - offsetInteger;
            }

            void appendSimpleArgument( string_view name, string& outText )
            {
                const TextArgument* pArgument = _pArguments != nullptr ? _pArguments->findArgument( name ) : nullptr;
                if ( pArgument == nullptr )
                {
                    fixed_string<constant::buffer::kMax256> message;
                    message.assignFormatTruncated( "missing argument '%#'", name );
                    recordArgumentError( message );
                    outText.append( "{" ).append( name ).append( "}" );
                    return;
                }
                switch ( pArgument->_kind )
                {
                    case TextArgumentKind::Text:
                    {
                        outText.append( pArgument->_text );
                        break;
                    }
                    case TextArgumentKind::Integer:
                    {
                        outText.append( _pCulture->formatInteger( pArgument->_integer ) );
                        break;
                    }
                    case TextArgumentKind::Decimal:
                    {
                        outText.append( _pCulture->formatDecimal( pArgument->_decimal, pArgument->_minFraction, pArgument->_maxFraction ) );
                        break;
                    }
                    case TextArgumentKind::DateTime:
                    {
                        outText.append( _pCulture->formatDateTime( pArgument->_dateTime, _pCulture->findDatePattern( "medium" ) ) );
                        break;
                    }
                }
            }

            void appendTypedArgument( string_view name, string_view type, string_view style, string& outText )
            {
                const TextArgument* pArgument = _pArguments != nullptr ? _pArguments->findArgument( name ) : nullptr;
                if ( pArgument == nullptr )
                {
                    fixed_string<constant::buffer::kMax256> message;
                    message.assignFormatTruncated( "missing argument '%#'", name );
                    recordArgumentError( message );
                    outText.append( "{" ).append( name ).append( "}" );
                    return;
                }
                if ( type == "number" )
                {
                    const bool bNumber = pArgument->_kind == TextArgumentKind::Integer || pArgument->_kind == TextArgumentKind::Decimal;
                    if ( bNumber == false )
                    {
                        fixed_string<constant::buffer::kMax256> message;
                        message.assignFormatTruncated( "number argument '%#' is not a number", name );
                        recordArgumentError( message );
                        outText.append( pArgument->_text );
                        return;
                    }
                    const float64 value = pArgument->_kind == TextArgumentKind::Integer ? static_cast<float64>( pArgument->_integer ) : pArgument->_decimal;
                    if ( style == "percent" )
                    {
                        outText.append( _pCulture->formatPercent( value ) );
                    }
                    else if ( style == "integer" )
                    {
                        outText.append( _pCulture->formatDecimal( value, 0, 0 ) );
                    }
                    else if ( style == "currency" )
                    {
                        outText.append( _pCulture->formatCurrency( value, {} ) );
                    }
                    else if ( StringUtil::startsWith( style, kCurrencySkeleton ) )
                    {
                        outText.append( _pCulture->formatCurrency( value, style.substr( kCurrencySkeleton.size() ) ) );
                    }
                    else if ( style.empty() )
                    {
                        outText.append( pArgument->_kind == TextArgumentKind::Integer ? _pCulture->formatInteger( pArgument->_integer ) : _pCulture->formatDecimal( value, pArgument->_minFraction, pArgument->_maxFraction ) );
                    }
                    else
                    {
                        fixed_string<constant::buffer::kMax256> message;
                        message.assignFormatTruncated( "unknown number style '%#'", style );
                        recordArgumentError( message );
                    }
                    return;
                }
                if ( pArgument->_kind != TextArgumentKind::DateTime )
                {
                    fixed_string<constant::buffer::kMax256> message;
                    message.assignFormatTruncated( "date/time argument '%#' is not a date", name );
                    recordArgumentError( message );
                    return;
                }
                const string_view pattern = type == "date" ? _pCulture->findDatePattern( style ) : _pCulture->findTimePattern( style );
                if ( pattern.empty() )
                {
                    fixed_string<constant::buffer::kMax256> message;
                    message.assignFormatTruncated( "unknown date/time style '%#'", style );
                    recordArgumentError( message );
                    return;
                }
                outText.append( _pCulture->formatDateTime( pArgument->_dateTime, pattern ) );
                // 시각의 long · full 스타일은 시간대를 아는 값에 오프셋을 붙인다(ICU 의 z)
                const bool bLongTime = type == "time" && ( style == "long" || style == "full" );
                if ( bLongTime && pArgument->_dateTime._bZoned )
                    outText.append( " " ).append( TimeZoneInfo::formatOffset( pArgument->_dateTime._utcOffsetMinutes, false ) );
            }

        private:
            TextCursor              _cursor;
            string                  _error;
            vector<string>          _listPluralNumber; ///< 바깥에서 안쪽 순서이며, `#` 은 가장 안쪽 복수형의 수입니다.
            set<string>             _uniqueName;
            const TextArgumentList* _pArguments;
            const CultureInfo*      _pCulture;
            TextLiteralMapFunc      _pfnMap;
            TextParseMode           _mode;
        };
    } // namespace
} // namespace sw

namespace sw
{
    TextArgument& TextArgumentList::getOrCreateArgument( string_view name )
    {
        TextArgument* pFound = VectorUtil::findBy<&TextArgument::_name>( _listArgument, name );
        if ( pFound != nullptr )
            return *pFound;
        TextArgument& added = _listArgument.emplace_back();
        added._name         = string( name );
        return added;
    }

    TextArgumentList& TextArgumentList::addText( string_view name, string_view value )
    {
        TextArgument& argument = getOrCreateArgument( name );
        argument._kind         = TextArgumentKind::Text;
        argument._text         = string( value );
        return *this;
    }

    TextArgumentList& TextArgumentList::addInteger( string_view name, int64 value )
    {
        TextArgument& argument = getOrCreateArgument( name );
        argument._kind         = TextArgumentKind::Integer;
        argument._integer      = value;
        argument._text         = to_string( value );
        return *this;
    }

    TextArgumentList& TextArgumentList::addDecimal( string_view name, float64 value )
    {
        TextArgument& argument = getOrCreateArgument( name );
        argument._kind         = TextArgumentKind::Decimal;
        argument._decimal      = value;
        argument._minFraction  = 0;
        argument._maxFraction  = 3;
        return *this;
    }

    TextArgumentList& TextArgumentList::addDecimal( string_view name, float64 value, uint32 fractionDigits )
    {
        (void)addDecimal( name, value );
        // 자리 수는 uint8 칸이다. 그냥 줄이면 256 자리가 0 자리로 돈다. 칸의 끝 값에 붙인다.
        const uint8   digits   = static_cast<uint8>( MathUtil::min( fractionDigits, static_cast<uint32>( std::numeric_limits<uint8>::max() ) ) );
        TextArgument& argument = getOrCreateArgument( name );
        argument._minFraction  = digits;
        argument._maxFraction  = digits;
        return *this;
    }

    TextArgumentList& TextArgumentList::addDateTime( string_view name, const TextDateTime& value )
    {
        TextArgument& argument = getOrCreateArgument( name );
        argument._kind         = TextArgumentKind::DateTime;
        argument._dateTime     = value;
        return *this;
    }

    TextArgumentList& TextArgumentList::addUnixTime( string_view name, int64 unixMilliseconds, const TimeZoneInfo& zone )
    {
        return addDateTime( name, TimeZoneInfo::convertUnixMilliseconds( unixMilliseconds, zone ) );
    }

    const TextArgument* TextArgumentList::findArgument( string_view name ) const
    {
        return VectorUtil::findBy<&TextArgument::_name>( _listArgument, name );
    }

    expected<void> TextFormatter::format( string_view pattern, const TextArgumentList& arguments, const CultureInfo& culture, string& outText )
    {
        outText.clear();
        TextFormatParser traversal( pattern, TextParseMode::Format );
        traversal.bindFormat( &arguments, &culture );
        const bool bParsed = traversal.visit( outText );
        if ( bParsed == false )
            outText = string( pattern ); // 구문이 틀린 번역은 원문 그대로 쓴다. 반쯤 해석된 텍스트보다 낫다
        if ( bParsed && traversal.getError().empty() )
            return {};
        return unexpected( Error{ ErrorKind::InvalidArgument, "the text pattern cannot be formatted", traversal.getError() } );
    }

    expected<void> TextFormatter::validatePattern( string_view pattern )
    {
        string           ignored;
        TextFormatParser traversal( pattern, TextParseMode::Validate );
        if ( traversal.visit( ignored ) )
            return {};
        return unexpected( Error{ ErrorKind::InvalidArgument, "the text pattern is not valid", traversal.getError() } );
    }

    void TextFormatter::collectArgumentNames( string_view pattern, vector<string>& outListName )
    {
        string           ignored;
        TextFormatParser traversal( pattern, TextParseMode::Validate );
        (void)traversal.visit( ignored );
        outListName.assign( traversal.getNames().begin(), traversal.getNames().end() );
    }

    string TextFormatter::mapLiteralText( string_view pattern, TextLiteralMapFunc pfnMap )
    {
        string           rebuilt;
        TextFormatParser traversal( pattern, TextParseMode::Rebuild );
        traversal.bindMap( pfnMap );
        if ( traversal.visit( rebuilt ) == false )
            rebuilt = string( pattern );
        return rebuilt;
    }
} // namespace sw
