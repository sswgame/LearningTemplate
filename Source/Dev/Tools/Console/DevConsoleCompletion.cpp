#include "pch.h"

#include "Dev/Tools/Console/DevConsoleCompletion.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    namespace
    {
        struct DevConsoleCompletionInternal
        {
            static constexpr string_view kHelpIndent    = "  ";
            static constexpr string_view kHelpSeparator = " - ";
            static constexpr string_view kEllipsis      = "...";

            /** @brief 사용법 글의 인자 낱말 하나입니다. */
            struct UsageWord
            {
                string_view _text;
                uint8       _bBranchHead{ SW_FALSE }; ///< 갈래가 둘 이상인 고르기의 첫 낱말(`on | off`)
                uint8       _bRepeats{ SW_FALSE };    ///< `...` — 뒤 자리도 이 낱말이다
            };
            /** @brief 사용법 글을 펼친 한 가지 꼴(뺄 수 있는 묶음 · 갈래를 고른 것)입니다. */
            using UsageSequence = vector<UsageWord>;

            /** @brief 범위가 끝날 때 낱말 목록의 바이트를 지웁니다. 친 줄을 나눈 사본에는 비밀 인자가 들 수 있다. */
            struct ScopedTokenSecureZero
            {
                vector<string>& _listToken;
                ~ScopedTokenSecureZero() { StringUtil::wipeSecret( _listToken ); }
            };

            /** @brief 완성이 새 낱말을 더하는가입니다(줄이 비었거나 공백으로 끝난다). 아니면 마지막 낱말 @p listToken.back() 을 바꾼다. */
            static bool isStartingToken( string_view line, const vector<string>& listToken )
            {
                return listToken.empty() || ( line.empty() == false && CharUtil::isAnyOf( line.back(), " \t" ) );
            }

            /** @brief 사용법 글을 낱말 · `[` · `]` 로 나눕니다. `<…>` 안의 공백 · 대괄호는 낱말의 일부다(`ArgumentCounts` 와 같은 문법). */
            static vector<string_view> splitUsage( string_view usage )
            {
                vector<string_view> listToken;
                size_t              start      = string_view::npos;
                int32               angleDepth = 0;
                for ( size_t index = 0; index <= usage.size(); ++index )
                {
                    const utf8 ch = index < usage.size() ? usage[index] : ' ';
                    if ( ch == '<' )
                        ++angleDepth;
                    if ( ch == '>' )
                        --angleDepth;
                    const bool bBracket = angleDepth == 0 && ( ch == '[' || ch == ']' );
                    const bool bBreak   = bBracket || ( angleDepth == 0 && ch == ' ' );
                    if ( bBreak == false )
                    {
                        if ( start == string_view::npos )
                            start = index;
                        continue;
                    }
                    if ( start != string_view::npos )
                        listToken.push_back( usage.substr( start, index - start ) );
                    start = string_view::npos;
                    if ( bBracket )
                        listToken.push_back( usage.substr( index, 1 ) );
                }
                return listToken;
            }

            /** @brief 펼친 꼴들의 뒤에 @p listSuffix 의 꼴을 하나씩 이어 붙인 모든 조합으로 바꿉니다. */
            static void appendProduct( vector<UsageSequence>& inoutList, const vector<UsageSequence>& listSuffix )
            {
                vector<UsageSequence> listProduct;
                for ( const UsageSequence& head : inoutList )
                {
                    for ( const UsageSequence& tail : listSuffix )
                    {
                        UsageSequence joined = head;
                        joined.insert( joined.end(), tail.begin(), tail.end() );
                        listProduct.push_back( std::move( joined ) );
                    }
                }
                inoutList = std::move( listProduct );
            }

            /** @brief @p index 가 지금 갈래 안의 낱말인가입니다(글 끝 · 다음 갈래 · 묶음 끝이 아니다). */
            static bool isInBranch( const vector<string_view>& listToken, size_t index )
            {
                if ( index >= listToken.size() )
                    return false;
                return listToken[index] != "|" && listToken[index] != "]";
            }

            /** @brief `|` 로 나뉜 갈래를 읽어 펼칩니다. @p commandName 이 있으면(맨 바깥) 갈래 앞의 명령 이름은 건너뛴다. */
            static vector<UsageSequence> parseChoices( const vector<string_view>& listToken, size_t& inoutIndex, string_view commandName )
            {
                vector<UsageSequence> listResult;
                uint32                branchCount = 0;
                while ( true )
                {
                    const bool bRepeatsName = commandName.empty() == false && inoutIndex < listToken.size() && StringUtil::equals( listToken[inoutIndex], commandName, TextCase::IgnoreCase );
                    if ( bRepeatsName )
                        ++inoutIndex;
                    vector<UsageSequence> listBranch( 1 );
                    while ( isInBranch( listToken, inoutIndex ) )
                    {
                        const string_view token = listToken[inoutIndex++];
                        if ( token == "[" )
                        {
                            vector<UsageSequence> listInner = parseChoices( listToken, inoutIndex, string_view{} );
                            ++inoutIndex;             // `]`
                            listInner.emplace_back(); // 묶음은 통째로 뺄 수 있다
                            appendProduct( listBranch, listInner );
                        }
                        else if ( token == kEllipsis )
                        {
                            for ( UsageSequence& sequence : listBranch )
                            {
                                if ( sequence.empty() == false )
                                    sequence.back()._bRepeats = SW_TRUE;
                            }
                        }
                        else
                        {
                            UsageWord  word{ token };
                            const bool bRepeats = StringUtil::endsWith( token, kEllipsis ) || StringUtil::endsWith( token, "...>" );
                            word._bRepeats      = bRepeats ? SW_TRUE : SW_FALSE;
                            for ( UsageSequence& sequence : listBranch )
                            {
                                sequence.push_back( word );
                            }
                        }
                    }
                    ++branchCount;
                    for ( UsageSequence& sequence : listBranch )
                    {
                        listResult.push_back( std::move( sequence ) );
                    }
                    if ( inoutIndex >= listToken.size() || listToken[inoutIndex] != "|" )
                        break;
                    ++inoutIndex;
                }
                if ( branchCount > 1 )
                {
                    for ( UsageSequence& sequence : listResult )
                    {
                        if ( sequence.empty() == false )
                            sequence.front()._bBranchHead = SW_TRUE;
                    }
                }
                return listResult;
            }

            /** @brief 그대로 치는 낱말인가입니다. `<…>` 는 자리 이름이고, 맨 낱말은 고르기의 갈래(`off` · `read|delete`)일 때만 값이다(`[count]` 는 자리 이름). */
            static bool isLiteral( const UsageWord& word )
            {
                if ( word._text.find( '<' ) != string_view::npos )
                    return false;
                return word._bBranchHead == SW_TRUE || word._text.find( '|' ) != string_view::npos;
            }

            /** @brief @p sequence 의 @p position 번째 인자 낱말입니다. 받지 않는 자리면 nullptr 입니다. */
            static const UsageWord* findWord( const UsageSequence& sequence, size_t position )
            {
                if ( position < sequence.size() )
                    return &sequence[position];
                const bool bRepeats = sequence.empty() == false && sequence.back()._bRepeats == SW_TRUE;
                return bRepeats ? &sequence.back() : nullptr;
            }

            /** @brief 이미 친 인자들이 이 꼴의 앞자리에 맞는가입니다. 값이 정해진 낱말만 다른 값을 거른다. */
            static bool isMatching( const UsageSequence& sequence, const vector<string>& listToken, size_t argumentCount )
            {
                for ( size_t position = 0; position < argumentCount; ++position )
                {
                    const UsageWord* pWord = findWord( sequence, position );
                    if ( pWord == nullptr )
                        return false;
                    if ( isLiteral( *pWord ) == false )
                        continue;
                    bool bFound = false;
                    for ( const string_view part : StringUtil::split( pWord->_text, "|", StringUtil::kSplitDropEmpty ) )
                    {
                        bFound = bFound || StringUtil::equals( part, listToken[position + 1], TextCase::IgnoreCase );
                    }
                    if ( bFound == false )
                        return false;
                }
                return true;
            }

            static string_view stripEllipsis( string_view text )
            {
                return StringUtil::endsWith( text, kEllipsis ) ? text.substr( 0, text.size() - kEllipsis.size() ) : text;
            }

            /** @brief `<a|b>` 의 갈래를 그대로 치는 값으로 볼 글인가입니다(설명 · 표시가 섞인 `npc id` · `#id` · `*` 는 아니다). */
            static bool isValueText( string_view text )
            {
                for ( const utf8 ch : text )
                {
                    if ( CharUtil::isIdentifierChar( ch ) == false && CharUtil::isAnyOf( ch, ".-" ) == false )
                        return false;
                }
                return text.empty() == false;
            }

            /** @brief 낱말 하나가 받는 값 후보를 더합니다. */
            static void addWordCandidates( const UsageWord& word, string_view partial, const IDevConsoleCompletionSource& source, vector<string>& outListCandidate )
            {
                const string_view text = word._text;
                if ( text.find( '<' ) == string_view::npos )
                {
                    if ( isLiteral( word ) == false )
                    {
                        (void)source.collectValues( stripEllipsis( text ), partial, outListCandidate ); // 모르는 자리(`[count]`)는 후보가 없다
                        return;
                    }
                    for ( const string_view part : StringUtil::split( text, "|", StringUtil::kSplitDropEmpty ) )
                    {
                        outListCandidate.emplace_back( part );
                    }
                    return;
                }
                // 낱말 전체가 `<…>` 인 자리만 짓는다(`scene=<asset path>` · `<tick | seconds>s` 처럼 섞인 낱말은 짓지 않는다).
                if ( text.front() != '<' || text.back() != '>' )
                    return;
                const vector<string_view> listAlternative = StringUtil::split( text.substr( 1, text.size() - 2 ), "|", StringUtil::kSplitTrimDropEmpty );
                for ( const string_view raw : listAlternative )
                {
                    const string_view alternative = StringUtil::trim( stripEllipsis( raw ) );
                    const size_t      space       = alternative.find_last_of( ' ' );
                    const string_view placeholder = space == string_view::npos ? alternative : alternative.substr( space + 1 ); // `<guard object>` 는 object
                    if ( source.collectValues( placeholder, partial, outListCandidate ) )
                        continue;
                    if ( listAlternative.size() > 1 && isValueText( alternative ) )
                        outListCandidate.emplace_back( alternative );
                }
            }

            /** @brief 낱말 하나를 이어 붙입니다(공백이 있으면 큰따옴표로 감쌉니다). */
            static void appendToken( string& inoutText, string_view token )
            {
                if ( inoutText.empty() == false )
                    inoutText += ' ';
                const bool bQuote = token.find( ' ' ) != string_view::npos;
                if ( bQuote )
                    inoutText += '"';
                inoutText += token;
                if ( bQuote )
                    inoutText += '"';
            }

            /** @brief 후보들의 공통 접두어(대소문자 무시)의 길이입니다. */
            static size_t computeCommonPrefixLength( const vector<string>& listCandidate )
            {
                size_t length = listCandidate[0].size();
                for ( const string& candidate : listCandidate )
                {
                    size_t index = 0;
                    while ( true )
                    {
                        const bool bCommonPrefixContinues = index < length && index < candidate.size() &&
                                                            CharUtil::toLower( candidate[index] ) == CharUtil::toLower( listCandidate[0][index] );
                        if ( bCommonPrefixContinues == false )
                            break;
                        ++index;
                    }
                    length = index;
                }
                return length;
            }
        };
    } // namespace

    void DevConsoleCompletion::collectCandidates( string_view line, const IDevConsoleCompletionSource& source, vector<string>& outListCandidate )
    {
        using Internal = DevConsoleCompletionInternal;
        outListCandidate.clear();
        // 친 줄에는 비밀 인자가 들 수 있다 — 낱말 사본을 지우고, 빈 낱말을 덧붙여 목록을 늘리지 않는다(늘며 옮긴 짧은 글 사본은 지울 수 없다).
        vector<string>                        listToken = StringUtil::splitQuotedTokens( line );
        const Internal::ScopedTokenSecureZero zeroToken{ listToken };
        const bool                            bAppend    = Internal::isStartingToken( line, listToken );
        const size_t                          tokenCount = listToken.size() + ( bAppend ? 1 : 0 );
        const string_view                     partial    = bAppend ? string_view{} : string_view{ listToken.back() };

        if ( tokenCount == 1 )
        {
            source.collectNames( outListCandidate );
        }
        else
        {
            const string_view usage = source.findUsage( listToken[0] );
            if ( usage.empty() )
                return;
            const vector<string_view>             listUsageToken = Internal::splitUsage( usage );
            size_t                                index          = 0;
            const vector<Internal::UsageSequence> listSequence   = Internal::parseChoices( listUsageToken, index, listToken[0] );
            const size_t                          position       = tokenCount - 2; // 명령 이름 뒤 0 부터
            for ( const Internal::UsageSequence& sequence : listSequence )
            {
                const Internal::UsageWord* pWord = Internal::findWord( sequence, position );
                if ( pWord != nullptr && Internal::isMatching( sequence, listToken, position ) )
                    Internal::addWordCandidates( *pWord, partial, source, outListCandidate );
            }
        }
        VectorUtil::removeIf( outListCandidate, [partial]( const string& candidate )
        { return StringUtil::startsWith( candidate, partial, TextCase::IgnoreCase ) == false; } );
        VectorUtil::sortUnique( outListCandidate );
    }

    bool DevConsoleCompletion::apply( string& inoutLine, const vector<string>& listCandidate )
    {
        using Internal = DevConsoleCompletionInternal;
        if ( listCandidate.empty() )
            return false;

        vector<string>                        listToken = StringUtil::splitQuotedTokens( inoutLine ); // 늘리지 않고 지운다(`collectCandidates` 와 같다)
        const Internal::ScopedTokenSecureZero zeroToken{ listToken };
        const bool                            bAppend   = Internal::isStartingToken( inoutLine, listToken );
        const size_t                          keptCount = bAppend ? listToken.size() : listToken.size() - 1;

        string replacement;
        if ( listCandidate.size() == 1 )
            replacement = listCandidate[0];
        else
            replacement = listCandidate[0].substr( 0, Internal::computeCommonPrefixLength( listCandidate ) );
        if ( bAppend == false && replacement.size() < listToken.back().size() )
            return false;

        // 다시 짓는 줄에도 앞 낱말(비밀 인자일 수 있다)이 든다 — 크기를 먼저 잡아 늘며 옮긴 사본을 남기지 않고, 맞바꾼 옛 줄은 지운다.
        // 받은 줄의 용량보다 작게 잡지 않는다(입력 줄은 상한까지 미리 잡아 두고 치는 동안 늘지 않게 한다 — `DevConsoleController`).
        const size_t rebuiltSize = inoutLine.size() + replacement.size() + 4; // 따옴표 둘 · 공백 · 끝 공백
        string       rebuilt;
        rebuilt.reserve( rebuiltSize > inoutLine.capacity() ? rebuiltSize : inoutLine.capacity() );
        for ( size_t tokenIndex = 0; tokenIndex < keptCount; ++tokenIndex )
        {
            Internal::appendToken( rebuilt, listToken[tokenIndex] );
        }
        Internal::appendToken( rebuilt, replacement );
        const bool bFolder = replacement.empty() == false && replacement.back() == '/'; // 폴더 안을 이어 완성한다
        if ( listCandidate.size() == 1 && bFolder == false )
            rebuilt += ' ';
        const bool bChanged = rebuilt != inoutLine;
        inoutLine.swap( rebuilt );
        StringUtil::wipeSecret( rebuilt );
        return bChanged;
    }

    void DevConsoleCompletion::appendHelpLine( string& inoutHelp, string_view usage, string_view help )
    {
        inoutHelp += '\n';
        inoutHelp += DevConsoleCompletionInternal::kHelpIndent;
        inoutHelp += usage;
        inoutHelp += DevConsoleCompletionInternal::kHelpSeparator;
        inoutHelp += help;
    }

    void DevConsoleCompletion::parseHelpUsages( string_view helpBody, vector<string>& outListUsage )
    {
        outListUsage.clear();
        StringUtil::forEachLine( helpBody, [&outListUsage]( string_view line )
        {
            if ( StringUtil::startsWith( line, DevConsoleCompletionInternal::kHelpIndent ) == false )
                return;
            const string_view text      = line.substr( DevConsoleCompletionInternal::kHelpIndent.size() );
            const size_t      separator = text.find( DevConsoleCompletionInternal::kHelpSeparator );
            if ( separator != string_view::npos && separator != 0 )
                outListUsage.emplace_back( text.substr( 0, separator ) );
        } );
    }
} // namespace sw
