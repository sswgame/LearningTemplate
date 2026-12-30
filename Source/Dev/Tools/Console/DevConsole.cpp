#include "pch.h"

#include "Dev/Tools/Console/DevConsole.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/String/DebugReplyLine.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Console/DevConsoleCompletion.h"
#include "Dev/Tools/Console/Interface/DebugHUDRegistrySubsystem.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/World/Interface/DevSceneIterationAccess.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw
{
    namespace
    {
        struct DevConsoleInternal
        {
            static constexpr const utf8* kHistoryFile         = "DevConsole/History.txt";
            static constexpr uint64      kMaxHistoryFileBytes = 256 * 1024;

            /**
             * @brief 범위가 끝날 때 낱말 목록의 바이트를 지웁니다. 친 줄을 나눈 사본에는 비밀 인자(`net.ticketconnect` 의 비밀번호)가 들 수 있다.
             * @details 명령이 비밀을 받는지 가려 지우면 빠뜨리는 길이 생기므로 줄마다 지운다. 콘솔 줄은 드물어 비용은 없는 셈이다.
             */
            struct ScopedTokenSecureZero
            {
                vector<string>& _listToken;
                ~ScopedTokenSecureZero() { StringUtil::wipeSecret( _listToken ); }
            };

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

            static DevCommandResult readVariable( GlobalVariableManager* pVariables, string_view name )
            {
                GlobalVariableInfo* pInfo = findVariable( pVariables, name );
                if ( pInfo == nullptr )
                    return DevCommandFailure::makeFormat( "unknown variable: %#", name );
                return DevCommandReply::okFormat( "%# = %#", name, pInfo->getValueAsString() );
            }

            static DevCommandResult writeVariable( GlobalVariableManager* pVariables, string_view name, string_view value )
            {
                GlobalVariableInfo* pInfo = findVariable( pVariables, name );
                if ( pInfo == nullptr )
                    return DevCommandFailure::makeFormat( "unknown variable: %#", name );
                if ( pInfo->setValueFromString( value ) == false )
                    return DevCommandFailure::makeFormat( "could not set %# to '%#'", name, pInfo->_type == GlobalVariableType::Secret ? GlobalSecret::kMask : value );
                return DevCommandReply::okFormat( "%# = %#", name, pInfo->getValueAsString() );
            }

            /** @brief @p first 부터의 낱말을 이은 값을 변수에 쓰고, 이은 사본을 지웁니다(비밀 값 변수에 쓰는 줄). */
            static DevCommandResult writeJoinedVariable( GlobalVariableManager* pVariables, string_view name, const vector<string>& listToken, size_t first )
            {
                string           value  = joinFrom( listToken, first );
                DevCommandResult result = writeVariable( pVariables, name, value );
                StringUtil::wipeSecret( value );
                return result;
            }

            static DevCommandResult runHelp( const DevConsole& console, const vector<string>& listArgument )
            {
                string         help = "<variable> [value] reads or writes a global variable";
                vector<string> listName;
                console.collectCommandNames( listArgument.empty() ? string_view{} : string_view{ listArgument[0] }, listName );
                for ( const string& name : listName )
                {
                    const DevCommandRegistration* pCommand = console.findCommand( name );
                    DevConsoleCompletion::appendHelpLine( help, pCommand->_pUsage, pCommand->_pHelp );
                }
                return DevCommandReply::ok( std::move( help ) );
            }

            static DevCommandResult runGet( const DevConsole& console, const vector<string>& listArgument )
            {
                return readVariable( console.findVariables(), listArgument[0] );
            }

            static DevCommandResult runSet( const DevConsole& console, const vector<string>& listArgument )
            {
                return writeJoinedVariable( console.findVariables(), listArgument[0], listArgument, 1 );
            }

            /** @brief 비우는 것은 `submit` 이 한다 — 줄을 들지 않는 길(시나리오 `<DevCommand>` · 원격 채널)에서는 비울 것이 없어 답 없이 성공이다. */
            static DevCommandResult runClear( const DevConsole& /*console*/, const vector<string>& /*listArgument*/ )
            {
                return DevCommandReply::ok();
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

            /** @brief 이 프로세스의 자동완성 후보입니다. */
            struct ProcessCompletionSource final : IDevConsoleCompletionSource
            {
                const DevConsole& _console;

                explicit ProcessCompletionSource( const DevConsole& console )
                    : _console{ console }
                {
                }

                void collectNames( vector<string>& outListName ) const override
                {
                    addCommandNames( outListName );
                    addVariableNames( outListName );
                }

                string_view findUsage( string_view name ) const override
                {
                    const DevCommandRegistration* pCommand = _console.findCommand( name );
                    return pCommand != nullptr ? string_view{ pCommand->_pUsage } : string_view{};
                }

                /** @brief 사용법의 자리 이름별 값입니다. 자리 이름을 더 알면 모든 명령이 그 후보를 얻는다(명령 쪽에 적을 것은 없다). */
                bool collectValues( string_view placeholder, string_view partial, vector<string>& outListValue ) const override
                {
                    if ( placeholder == "variable" )
                        addVariableNames( outListValue );
                    else if ( placeholder == "command" )
                        addCommandNames( outListValue );
                    else if ( placeholder == "object" )
                        addObjectNames( outListValue );
                    else if ( placeholder == "section" )
                        addSectionNames( outListValue );
                    else if ( placeholder == "file" || placeholder == "path" )
                        addDiskEntries( partial, false, outListValue );
                    else if ( placeholder == "folder" )
                        addDiskEntries( partial, true, outListValue );
                    else
                        return false;
                    return true;
                }

                void addCommandNames( vector<string>& outListName ) const
                {
                    vector<string> listCommand;
                    _console.collectCommandNames( string_view{}, listCommand );
                    outListName.insert( outListName.end(), listCommand.begin(), listCommand.end() );
                }

                void addVariableNames( vector<string>& outListName ) const
                {
                    GlobalVariableManager* pVariables = _console.findVariables();
                    if ( pVariables == nullptr )
                        return;
                    vector<GlobalVariableInfo*> listVariable;
                    pVariables->collectVariables( listVariable ); // 이름을 복사해 다시 찾지 않고 등록 항목을 한 번에 받는다
                    for ( const GlobalVariableInfo* pInfo : listVariable )
                    {
                        outListName.push_back( pInfo->_name );
                    }
                }

                static void addObjectNames( vector<string>& outListName )
                {
                    const GameObjectManager* pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                    if ( pManager == nullptr )
                        return;
                    vector<GameObject*> listObject;
                    pManager->getAllGameObjects( DevSceneIterationAccess::getKey(), listObject );
                    for ( const GameObject* pObject : listObject )
                    {
                        const string name = pObject->getName().c_str();
                        if ( name.empty() == false )
                            outListName.push_back( name );
                    }
                }

                static void addSectionNames( vector<string>& outListName )
                {
                    const DebugHUDRegistrySubsystem* pSections = engine::EngineScopeUtil::findSubsystem<DebugHUDRegistrySubsystem>();
                    if ( pSections == nullptr )
                        return;
                    for ( const DebugHUDSectionRegistration* pSection : pSections->getSections() )
                    {
                        outListName.push_back( pSection->_pName );
                    }
                }

                /** @brief 절대 경로를 치는 중이면 그 폴더의 항목입니다(명령의 디스크 경로 인자는 절대 경로만 받는다). 폴더는 `/` 로 끝난다. */
                static void addDiskEntries( string_view partial, bool bFoldersOnly, vector<string>& outListPath )
                {
                    const size_t slash = partial.find_last_of( "/\\" );
                    if ( slash == string_view::npos )
                        return;
                    const string_view            folderText = partial.substr( 0, slash + 1 );
                    const optional<AbsolutePath> folder     = AbsolutePath::tryMake( folderText );
                    if ( folder.has_value() == false )
                        return;
                    // 없는 폴더를 치는 중이면 후보가 없을 뿐이다.
                    (void)FileUtil::forEachFolderEntry( *folder, ScanDepth::TopOnly, [folderText, bFoldersOnly, &outListPath]( const FileUtil::FolderEntry& entry )
                    {
                        if ( bFoldersOnly && entry._bFolder == false )
                            return true;
                        string path{ folderText };
                        path += entry._path.substr( entry._path.find_last_of( '/' ) + 1 );
                        if ( entry._bFolder )
                            path += '/';
                        outListPath.push_back( std::move( path ) );
                        return true;
                    } );
                }
            };
        };
    } // namespace

    // 콘솔 내장 낱말도 명령 등록 줄이다 — `help` 목록 · 자동완성 · 원격 검사기가 다른 명령과 같은 길로 읽는다.
    SW_DEV_COMMAND( ConsoleHelp, "help", "help [<command>]", "List the commands starting with <command>", &DevConsoleInternal::runHelp );
    SW_DEV_COMMAND( ConsoleGet, "get", "get <variable>", "Read a global variable", &DevConsoleInternal::runGet );
    SW_DEV_COMMAND( ConsoleSet, "set", "set <variable> <value...>", "Write a global variable", &DevConsoleInternal::runSet );
    SW_DEV_COMMAND( ConsoleClear, "clear", "clear", "Clear the console output", &DevConsoleInternal::runClear );

    DevConsole::DevConsole( GlobalVariableManager* pVariables, const DevCommandRegistrySubsystem* pLocalCommands )
        : _pVariables{ pVariables }
        , _pLocalCommands{ pLocalCommands }
        , _listHistory{}
        , _listOutput{}
        , _historyPath{}
        , _historyCursor{ 0 }
        , _outputRevision{ 0 }
        , _appendedLineCount{ 0 }
    {
    }

    GlobalVariableManager* DevConsole::findVariables() const
    {
        if ( _pVariables != nullptr )
            return _pVariables;
        return engine::EngineScopeUtil::findSubsystem<GlobalVariableManager>();
    }

    const DevCommandRegistration* DevConsole::findCommand( string_view name ) const
    {
        if ( _pLocalCommands != nullptr )
        {
            if ( const DevCommandRegistration* pCommand = _pLocalCommands->findCommand( name ) )
                return pCommand;
        }
        return engine::EngineScopeUtil::getSubsystem<DevCommandRegistrySubsystem>().findCommand( name );
    }

    void DevConsole::collectCommandNames( string_view prefix, vector<string>& outListName ) const
    {
        engine::EngineScopeUtil::getSubsystem<DevCommandRegistrySubsystem>().collectNames( prefix, outListName );
        if ( _pLocalCommands == nullptr )
            return;
        vector<string> listLocal;
        _pLocalCommands->collectNames( prefix, listLocal );
        outListName.insert( outListName.end(), listLocal.begin(), listLocal.end() );
        VectorUtil::sortUnique( outListName );
    }

    DevConsole::Reply DevConsole::execute( string_view line ) const
    {
        vector<string> listToken;
        listToken = StringUtil::splitQuotedTokens( line );
        const DevConsoleInternal::ScopedTokenSecureZero zeroToken{ listToken };
        if ( listToken.empty() )
            return DevConsoleInternal::fail( DevConsoleResult::Empty, string{} );

        const string& head = listToken[0];
        if ( const DevCommandRegistration* pCommand = findCommand( head ) )
        {
            DevCommandResult result = DevCommandRegistrySubsystem::runTokens( *pCommand, listToken, this );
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
            DevCommandResult result = listToken.size() == 1 ? DevConsoleInternal::readVariable( pVariables, head ) : DevConsoleInternal::writeJoinedVariable( pVariables, head, listToken, 1 );
            if ( result.has_value() )
                return string{ result->toString() };
            return DevConsoleInternal::fail( DevConsoleResult::Failed, std::move( result.error()._reason ) );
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
            VectorUtil::pushKeepingLast( _listHistory, maskedLine, kMaxHistoryCount );
        resetHistoryCursor();
        saveHistory();

        // 내장 명령 clear(Quake · Source 콘솔과 같은 이름) — 친 줄과 답을 남기면 비운 화면에 다시 줄이 생기므로 여기서 끝낸다.
        const DevCommandRegistration* pWholeLine = findCommand( trimmed );
        if ( pWholeLine != nullptr && pWholeLine->_pConsoleFunc == &DevConsoleInternal::runClear )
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
            ++_appendedLineCount;
        } );
        VectorUtil::keepLast( _listOutput, kMaxOutputCount );
        ++_outputRevision;
    }

    void DevConsole::collectCompletions( string_view line, vector<string>& outListCandidate ) const
    {
        const DevConsoleInternal::ProcessCompletionSource source{ *this };
        DevConsoleCompletion::collectCandidates( line, source, outListCandidate );
    }

    bool DevConsole::complete( string& inoutLine, vector<string>& outListCandidate ) const
    {
        collectCompletions( inoutLine, outListCandidate );
        return DevConsoleCompletion::apply( inoutLine, outListCandidate );
    }

    string DevConsole::makeMaskedLine( string_view line ) const
    {
        vector<string>                                  listToken = StringUtil::splitQuotedTokens( line );
        const DevConsoleInternal::ScopedTokenSecureZero zeroToken{ listToken };
        if ( listToken.empty() )
            return string( line );
        // 차례는 `execute` 와 같다 — 명령, 변수. `set` 은 비밀 자리가 인자가 아니라 변수에 달렸다.
        const DevCommandRegistration* pCommand = findCommand( listToken[0] );
        const bool                    bSet     = pCommand != nullptr && pCommand->_pConsoleFunc == &DevConsoleInternal::runSet;
        if ( pCommand != nullptr && bSet == false )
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

    AbsolutePath DevConsole::findHistoryFile()
    {
        const CommandLine* pCommandLine = engine::EngineScopeUtil::findSubsystem<CommandLine>();
        if ( pCommandLine == nullptr )
            return {};
        // 자동화 실행은 사람의 기록을 읽지도 쓰지도 않는다(`EditorPaths::getEditorStateFolder` 와 같은 판정).
        const ProcessRoots& roots = ProcessRoots::get();
        return ( pCommandLine->isAutomatedRun() ? roots._run : roots._state ).join( DevConsoleInternal::kHistoryFile );
    }

    void DevConsole::bindHistoryFile( const AbsolutePath& historyPath )
    {
        _historyPath = historyPath;
        if ( _historyPath.empty() )
            return;
        string text;
        if ( FileUtil::readOptionalTextFile( _historyPath, text, DevConsoleInternal::kMaxHistoryFileBytes ) != ReadResult::Read )
            return; // 처음이면 없다. 읽지 못한 까닭은 `FileUtil` 이 남긴다
        _listHistory.clear();
        StringUtil::forEachLine( text, [this]( string_view line )
        {
            if ( line.empty() == false )
                _listHistory.emplace_back( line );
        } );
        VectorUtil::keepLast( _listHistory, kMaxHistoryCount );
        resetHistoryCursor();
    }

    void DevConsole::saveHistory() const
    {
        if ( _historyPath.empty() )
            return;
        const string text = StringUtil::join( _listHistory, "\n" );
        if ( FileUtil::writeFile( _historyPath, string_view{ text } ).has_value() == false )
            SW_LOG_WARNING_ID( "DevConsole.HistoryNotSaved", "콘솔 입력 기록을 쓰지 못했다: %#", _historyPath.str().c_str() );
    }
} // namespace sw
