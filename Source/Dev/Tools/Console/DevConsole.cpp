#include "pch.h"

#include "Dev/Tools/Console/DevConsole.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/String/DebugReplyLine.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

namespace sw
{
    namespace
    {
        struct DevConsoleInternal
        {
            static constexpr const utf8* kArrBuiltin[] = { "clear", "get", "help", "set" };

            /**
             * @brief 범위가 끝날 때 낱말 목록의 바이트를 지웁니다. 친 줄을 나눈 사본에는 비밀 인자(`net.ticketconnect` 의 비밀번호)가 들 수 있다.
             * @details 명령이 비밀을 받는지 가려 지우면 빠뜨리는 길이 생기므로 줄마다 지운다. 콘솔 줄은 드물어 비용은 없는 셈이다.
             */
            struct ScopedTokenSecureZero
            {
                vector<string>& _listToken;
                ~ScopedTokenSecureZero() { StringUtil::wipeSecret( _listToken ); }
            };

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

            /** @brief @p first 부터 끝까지의 낱말을 공백으로 잇습니다(전역 변수에 쓸 값). 비밀 값 변수의 값이 지나가므로 늘며 옮긴 사본이 남지 않게 크기를 먼저 잡는다. */
            static string joinFrom( const vector<string>& listToken, size_t first )
            {
                size_t joinedSize = 0;
                for ( size_t index = first; index < listToken.size(); ++index )
                {
                    joinedSize += listToken[index].size() + 1;
                }
                string joined;
                joined.reserve( joinedSize );
                for ( size_t index = first; index < listToken.size(); ++index )
                {
                    if ( joined.empty() == false )
                        joined += ' ';
                    joined += listToken[index];
                }
                return joined;
            }

            /** @brief 후보들의 공통 접두어(대소문자 무시)의 길이입니다. */
            static size_t computeCommonPrefixLength( const vector<string>& listCandidate )
            {
                if ( listCandidate.empty() )
                    return 0;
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

            /** @brief 완성이 새 낱말을 더하는가입니다(줄이 비었거나 공백으로 끝난다). 아니면 마지막 낱말 @p listToken.back() 을 바꾼다. */
            static bool isStartingToken( string_view line, const vector<string>& listToken )
            {
                return listToken.empty() || ( line.empty() == false && CharUtil::isAnyOf( line.back(), " \t" ) );
            }

            /** @brief 전역 변수 표(없을 수 있다)에서 @p name 을 찾습니다. 표가 없거나 모르는 이름이면 nullptr 입니다. */
            static GlobalVariableInfo* findVariable( GlobalVariableManager* pVariables, string_view name )
            {
                return pVariables != nullptr ? pVariables->findVariable( name ) : nullptr;
            }

            /** @brief 비밀 값 변수(`GlobalSecret`)면 true 입니다. 모르는 이름이면 false 입니다. */
            static bool isSecretVariable( GlobalVariableManager* pVariables, string_view name )
            {
                const GlobalVariableInfo* pInfo = findVariable( pVariables, name );
                return pInfo != nullptr && pInfo->_type == GlobalVariableType::Secret;
            }

            static unexpected<DevConsole::Failure> fail( DevConsoleResult result, string reason )
            {
                return unexpected<DevConsole::Failure>( DevConsole::Failure{ result, std::move( reason ) } );
            }

            static DevConsole::Reply failUnknownVariable( string_view name )
            {
                StringBuilder<constant::buffer::kMax256> reply;
                reply.appendFormat( "unknown variable: %#", name );
                return fail( DevConsoleResult::Failed, reply.toString() );
            }

            static DevConsole::Reply readVariable( GlobalVariableManager* pVariables, string_view name )
            {
                GlobalVariableInfo* pInfo = findVariable( pVariables, name );
                if ( pInfo == nullptr )
                    return failUnknownVariable( name );
                StringBuilder<constant::buffer::kMax256> reply;
                reply.appendFormat( "%# = %#", name, pInfo->getValueAsString() );
                return reply.toString();
            }

            static DevConsole::Reply writeVariable( GlobalVariableManager* pVariables, string_view name, string_view value )
            {
                GlobalVariableInfo* pInfo = findVariable( pVariables, name );
                if ( pInfo == nullptr )
                    return failUnknownVariable( name );
                StringBuilder<constant::buffer::kMax256> reply;
                if ( pInfo->setValueFromString( value ) == false )
                {
                    reply.appendFormat( "could not set %# to '%#'", name, pInfo->_type == GlobalVariableType::Secret ? GlobalSecret::kMask : value );
                    return fail( DevConsoleResult::Failed, reply.toString() );
                }
                reply.appendFormat( "%# = %#", name, pInfo->getValueAsString() );
                return reply.toString();
            }

            /** @brief @p first 부터의 낱말을 이은 값을 변수에 쓰고, 이은 사본을 지웁니다(비밀 값 변수에 쓰는 줄). */
            static DevConsole::Reply writeJoinedVariable( GlobalVariableManager* pVariables, string_view name, const vector<string>& listToken, size_t first )
            {
                string            value = joinFrom( listToken, first );
                DevConsole::Reply reply = writeVariable( pVariables, name, value );
                StringUtil::wipeSecret( value );
                return reply;
            }

            static string makeHelp( string_view prefix )
            {
                string         help = "clear | get <variable> | set <variable> <value> | <variable> [value] | help [prefix]";
                vector<string> listName;
                engine::EngineScopeUtil::getSubsystem<DevCommandRegistrySubsystem>().collectNames( prefix, listName );
                for ( const string& name : listName )
                {
                    const DevCommandRegistration* pCommand = engine::EngineScopeUtil::getSubsystem<DevCommandRegistrySubsystem>().findCommand( name );
                    help += "\n  ";
                    help += pCommand->_pUsage;
                    help += " - ";
                    help += pCommand->_pHelp;
                }
                return help;
            }

            /**
             * @brief 로그로 내보낼 줄 `> <명령> : <답>` 을 만듭니다. 머리(`> <명령> : `)까지 포함해 `DebugReplyLine::kMaxBytes` 를 넘지 않으며,
             *        넘으면 답을 자르고 끝에 ` truncated=<원래 길이>` 를 붙입니다(명령이 길어도 같다).
             */
            static string makeLogLine( string_view command, string_view reply )
            {
                string head{ "> " };
                head += command;
                head += " : ";
                return DebugReplyLine::makeCapped( std::move( head ), [reply]( string& inoutText, size_t maxBytes )
                {
                    // 답은 자유 글이라 글자 경계에서 자른다(한글 · 이모지가 반 토막으로 남지 않는다).
                    if ( inoutText.size() < maxBytes )
                        inoutText.append( reply.substr( 0, StringUtil::floorToUTF8Boundary( reply, maxBytes - inoutText.size() ) ) );
                } );
            }
        };
    } // namespace

    DevConsole::DevConsole( GlobalVariableManager* pVariables )
        : _pVariables{ pVariables }
        , _listHistory{}
        , _listOutput{}
        , _historyCursor{ 0 }
        , _outputRevision{ 0 }
    {
    }

    GlobalVariableManager* DevConsole::findVariables() const
    {
        if ( _pVariables != nullptr )
            return _pVariables;
        return engine::EngineScopeUtil::findSubsystem<GlobalVariableManager>();
    }

    DevConsole::Reply DevConsole::execute( string_view line ) const
    {
        vector<string> listToken;
        listToken = StringUtil::splitQuotedTokens( line );
        const DevConsoleInternal::ScopedTokenSecureZero zeroToken{ listToken };
        if ( listToken.empty() )
            return DevConsoleInternal::fail( DevConsoleResult::Empty, string{} );

        const string& head = listToken[0];
        // 출력 줄은 `submit` 이 비운다 — 줄을 들지 않는 길(시나리오 `<DevCommand>` · 원격 채널)에서는 비울 것이 없어 답 없이 성공이다.
        if ( StringUtil::equals( head, "clear", TextCase::IgnoreCase ) )
            return string{};
        if ( StringUtil::equals( head, "help", TextCase::IgnoreCase ) )
            return DevConsoleInternal::makeHelp( listToken.size() > 1 ? string_view( listToken[1] ) : string_view{} );
        if ( StringUtil::equals( head, "get", TextCase::IgnoreCase ) )
        {
            if ( listToken.size() != 2 )
                return DevConsoleInternal::fail( DevConsoleResult::Failed, "usage: get <variable>" );
            return DevConsoleInternal::readVariable( findVariables(), listToken[1] );
        }
        if ( StringUtil::equals( head, "set", TextCase::IgnoreCase ) )
        {
            if ( listToken.size() < 3 )
                return DevConsoleInternal::fail( DevConsoleResult::Failed, "usage: set <variable> <value>" );
            return DevConsoleInternal::writeJoinedVariable( findVariables(), listToken[1], listToken, 2 );
        }

        if ( const DevCommandRegistration* pCommand = engine::EngineScopeUtil::getSubsystem<DevCommandRegistrySubsystem>().findCommand( head ) )
        {
            DevCommandResult result = DevCommandRegistrySubsystem::runTokens( *pCommand, listToken );
            if ( result.has_value() )
                return string{ result->toString() };
            string reason = std::move( result.error()._reason );
            if ( reason.empty() == false )
                reason += "\n";
            reason += "usage: ";
            reason += pCommand->_pUsage;
            return DevConsoleInternal::fail( DevConsoleResult::Failed, std::move( reason ) );
        }

        GlobalVariableManager* pVariables = findVariables();
        if ( DevConsoleInternal::findVariable( pVariables, head ) != nullptr )
        {
            if ( listToken.size() == 1 )
                return DevConsoleInternal::readVariable( pVariables, head );
            return DevConsoleInternal::writeJoinedVariable( pVariables, head, listToken, 1 );
        }

        StringBuilder<constant::buffer::kMax256> reply;
        reply.appendFormat( "unknown command: %# (help lists the commands)", head );
        return DevConsoleInternal::fail( DevConsoleResult::UnknownCommand, reply.toString() );
    }

    DevConsoleResult DevConsole::submit( string_view line )
    {
        const string_view trimmed = StringUtil::trim( line );
        if ( trimmed.empty() )
            return DevConsoleResult::Empty;

        // 친 줄은 기록 · 출력 · 로그 세 곳에 남는다 — 모두 비밀 인자를 가린 이 줄만 쓴다(실행은 원래 줄).
        const string maskedLine = makeMaskedLine( trimmed );
        if ( _listHistory.empty() || _listHistory.back() != maskedLine )
            _listHistory.push_back( maskedLine );
        if ( _listHistory.size() > kMaxHistoryCount )
            _listHistory.erase( _listHistory.begin() );
        resetHistoryCursor();

        // 내장 명령 clear(Quake · Source 콘솔과 같은 이름) — 친 줄과 답을 남기면 비운 화면에 다시 줄이 생기므로 여기서 끝낸다.
        if ( StringUtil::equals( trimmed, "clear", TextCase::IgnoreCase ) )
        {
            clearOutput();
            return DevConsoleResult::Ok;
        }

        StringBuilder<constant::buffer::kMax256> echo;
        echo.appendFormat( "> %#", maskedLine );
        appendOutput( echo.view(), false );
        Reply                  executed = execute( trimmed );
        const bool             bError   = executed.has_value() == false;
        const DevConsoleResult result   = bError ? executed.error()._result : DevConsoleResult::Ok;
        const string           reply    = bError ? std::move( executed.error()._reason ) : std::move( *executed );
        if ( reply.empty() == false )
            appendOutput( reply, bError );
        // 로그로 나가는 줄은 머리까지 포함해 한 줄 답의 상한을 넘지 않는다 - 개별 명령이 상한을 기억하지 않아도 되고 새 명령도 우회하지 못한다. 오버레이에는 전체가 남는다.
        const string logLine = DevConsoleInternal::makeLogLine( maskedLine, reply );
        if ( bError )
            SW_LOG_WARNING_ID( "DevCommand.Failed", "%#", logLine.c_str() ); // 시나리오 `<DevCommand>` 단계와 같은 사건 id 다(개발 명령의 답)
        else
            SW_LOG_INFO_ID( "DevCommand.Reply", "%#", logLine.c_str() );
        return result;
    }

    void DevConsole::appendOutput( string_view text, bool bError )
    {
        // 여러 줄 답은 줄마다 나눈다(오버레이가 한 줄씩 그린다). 끝 줄바꿈 뒤에 빈 줄을 더 만들지 않는다.
        StringUtil::forEachLine( text, [&]( string_view lineText )
        {
            DevConsoleLine line{};
            line._text   = string( lineText );
            line._bError = bError ? SW_TRUE : SW_FALSE;
            _listOutput.push_back( std::move( line ) );
        } );
        while ( _listOutput.size() > kMaxOutputCount )
        {
            _listOutput.erase( _listOutput.begin() );
        }
        ++_outputRevision;
    }

    void DevConsole::collectCompletions( string_view line, vector<string>& outListCandidate ) const
    {
        outListCandidate.clear();
        // 친 줄에는 비밀 인자가 들 수 있다 — 낱말 사본을 지우고, 빈 낱말을 덧붙여 목록을 늘리지 않는다(늘며 옮긴 짧은 글 사본은 지울 수 없다).
        vector<string>                                  listToken = StringUtil::splitQuotedTokens( line );
        const DevConsoleInternal::ScopedTokenSecureZero zeroToken{ listToken };
        const bool                                      bAppend    = DevConsoleInternal::isStartingToken( line, listToken );
        const size_t                                    tokenCount = listToken.size() + ( bAppend ? 1 : 0 );

        const string_view      partial      = bAppend ? string_view{} : string_view{ listToken.back() };
        GlobalVariableManager* pVariables   = findVariables();
        const auto             addVariables = [pVariables, &partial, &outListCandidate]
        {
            if ( pVariables == nullptr )
                return;
            vector<GlobalVariableInfo*> listVariable;
            pVariables->collectVariables( listVariable ); // 이름을 복사해 다시 찾지 않고 등록 항목을 한 번에 받는다
            for ( const GlobalVariableInfo* pInfo : listVariable )
            {
                if ( StringUtil::startsWith( pInfo->_name, partial, TextCase::IgnoreCase ) )
                    outListCandidate.push_back( pInfo->_name );
            }
        };

        const bool bVariableVerb = tokenCount == 2 && ( StringUtil::equals( listToken[0], "set", TextCase::IgnoreCase ) || StringUtil::equals( listToken[0], "get", TextCase::IgnoreCase ) );
        if ( tokenCount == 1 )
        {
            for ( const utf8* pBuiltin : DevConsoleInternal::kArrBuiltin )
            {
                if ( StringUtil::startsWith( pBuiltin, partial, TextCase::IgnoreCase ) )
                    outListCandidate.push_back( pBuiltin );
            }
            vector<string> listCommand;
            engine::EngineScopeUtil::getSubsystem<DevCommandRegistrySubsystem>().collectNames( partial, listCommand );
            outListCandidate.insert( outListCandidate.end(), listCommand.begin(), listCommand.end() );
            addVariables();
        }
        else if ( bVariableVerb )
        {
            addVariables();
        }
        else if ( tokenCount == 2 && StringUtil::equals( listToken[0], "help", TextCase::IgnoreCase ) )
        {
            engine::EngineScopeUtil::getSubsystem<DevCommandRegistrySubsystem>().collectNames( partial, outListCandidate );
        }
        VectorUtil::sort( outListCandidate );
    }

    bool DevConsole::complete( string& inoutLine, vector<string>& outListCandidate ) const
    {
        collectCompletions( inoutLine, outListCandidate );
        if ( outListCandidate.empty() )
            return false;

        vector<string>                                  listToken = StringUtil::splitQuotedTokens( inoutLine ); // 늘리지 않고 지운다(`collectCompletions` 와 같다)
        const DevConsoleInternal::ScopedTokenSecureZero zeroToken{ listToken };
        const bool                                      bAppend   = DevConsoleInternal::isStartingToken( inoutLine, listToken );
        const size_t                                    keptCount = bAppend ? listToken.size() : listToken.size() - 1;

        string replacement;
        if ( outListCandidate.size() == 1 )
            replacement = outListCandidate[0];
        else
            replacement = outListCandidate[0].substr( 0, DevConsoleInternal::computeCommonPrefixLength( outListCandidate ) );
        if ( bAppend == false && replacement.size() < listToken.back().size() )
            return false;

        // 다시 짓는 줄에도 앞 낱말(비밀 인자일 수 있다)이 든다 — 크기를 먼저 잡아 늘며 옮긴 사본을 남기지 않고, 맞바꾼 옛 줄은 지운다.
        // 받은 줄의 용량보다 작게 잡지 않는다(입력 줄은 상한까지 미리 잡아 두고 치는 동안 늘지 않게 한다 — `DevConsoleController`).
        const size_t rebuiltSize = inoutLine.size() + replacement.size() + 4; // 따옴표 둘 · 공백 · 끝 공백
        string       rebuilt;
        rebuilt.reserve( rebuiltSize > inoutLine.capacity() ? rebuiltSize : inoutLine.capacity() );
        for ( size_t tokenIndex = 0; tokenIndex < keptCount; ++tokenIndex )
        {
            DevConsoleInternal::appendToken( rebuilt, listToken[tokenIndex] );
        }
        DevConsoleInternal::appendToken( rebuilt, replacement );
        if ( outListCandidate.size() == 1 )
            rebuilt += ' ';
        const bool bChanged = rebuilt != inoutLine;
        inoutLine.swap( rebuilt );
        StringUtil::wipeSecret( rebuilt );
        return bChanged;
    }

    string DevConsole::makeMaskedLine( string_view line ) const
    {
        vector<string>                                  listToken = StringUtil::splitQuotedTokens( line );
        const DevConsoleInternal::ScopedTokenSecureZero zeroToken{ listToken };
        if ( listToken.empty() )
            return string( line );
        // 차례는 `execute` 와 같다 — 내장 set, 명령, 변수.
        const bool                    bSet     = StringUtil::equals( listToken[0], "set", TextCase::IgnoreCase );
        const DevCommandRegistration* pCommand = bSet ? nullptr : engine::EngineScopeUtil::getSubsystem<DevCommandRegistrySubsystem>().findCommand( listToken[0] );
        if ( pCommand != nullptr )
            return DevCommandRegistrySubsystem::makeMaskedLine( *pCommand, line );
        const size_t nameIndex = bSet ? 1 : 0;
        if ( listToken.size() <= nameIndex + 1 || DevConsoleInternal::isSecretVariable( findVariables(), listToken[nameIndex] ) == false )
            return string( line );
        StringBuilder<constant::buffer::kMax256> maskedLine;
        maskedLine.appendFormat( "%#%# %#", bSet ? "set " : "", listToken[nameIndex], GlobalSecret::kMask );
        return maskedLine.toString();
    }

    bool DevConsole::moveHistoryBack( string& outLine )
    {
        if ( _historyCursor == 0 || _listHistory.empty() )
            return false;
        --_historyCursor;
        StringUtil::wipeSecret( outLine ); // 덮이는 줄은 치던 입력 줄이다 — 짧은 기록 줄로 덮으면 꼬리가 버퍼에 남는다
        outLine = _listHistory[_historyCursor];
        return true;
    }

    bool DevConsole::moveHistoryForward( string& outLine )
    {
        if ( _historyCursor >= _listHistory.size() )
            return false;
        ++_historyCursor;
        StringUtil::wipeSecret( outLine );
        if ( _historyCursor != _listHistory.size() )
            outLine = _listHistory[_historyCursor];
        return true;
    }
} // namespace sw
