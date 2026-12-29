#include "pch.h"

#include "Editor/Panels/Diagnostics/OutputLog/Model/EditorSourceLocation.h"

#include "Core/Base/CharUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Process/Process.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Config/EditorPreferences.h"
#include "Editor/Base/Config/EditorPreferencesStore.h"
#include "Editor/Base/Config/EditorToolDefaults.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

namespace sw::editor
{
    namespace
    {
        struct EditorSourceLocationInternal
        {
            /** @brief 경로를 끝내는 문자입니다(공백 · 따옴표 · 괄호 · 꺾쇠 · 대괄호). */
            static bool isPathBoundary( utf8 ch )
            {
                return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '"' || ch == '\'' || ch == '<' || ch == '>' || ch == '[' || ch == ']' ||
                       ch == '(' || ch == '|' || ch == '=';
            }

            /** @brief @p position 에서 시작하는 숫자를 읽습니다. 숫자가 없거나 아홉 자리 값을 넘으면 false 입니다. */
            [[nodiscard]] static bool readNumber( string_view text, size_t position, uint32& outValue, size_t& outEnd )
            {
                constexpr uint64 kMaxNumber = 999999999;
                uint64           value      = 0;
                string_view      rest;
                if ( position > text.size() || StringUtil::parseDecimalPrefix( text.substr( position ), value, rest, kMaxNumber ) == false )
                    return false;
                outValue = static_cast<uint32>( value );
                outEnd   = text.size() - rest.size();
                return true;
            }

            /**
             * @brief 구분자(`(` · `:`) 앞의 경로를 거꾸로 읽습니다. 확장자(`.` + 영숫자 1~8 자)로 끝나야 경로로 봅니다.
             * @return 경로가 아니면 빈 문자열
             */
            static string_view readPathBefore( string_view text, size_t separator )
            {
                string_view result{};
                size_t      begin = separator;
                while ( begin > 0 && isPathBoundary( text[begin - 1] ) == false )
                {
                    --begin;
                }
                const string_view path = text.substr( begin, separator - begin );
                const size_t      dot  = path.rfind( '.' );
                if ( dot == string_view::npos || dot == 0 )
                    return result;
                const size_t extensionLength = path.size() - dot - 1;
                if ( extensionLength == 0 || extensionLength > 8 )
                    return result;
                for ( size_t index = dot + 1; index < path.size(); ++index )
                {
                    if ( CharUtil::isAlphaNumeric( path[index] ) == false )
                        return result;
                }
                // 확장자 앞에 이름이 있어야 한다(`.cpp` 하나만으로는 경로가 아니다).
                const utf8 beforeDot = path[dot - 1];
                if ( beforeDot == '/' || beforeDot == '\\' )
                    return result;
                result = path;
                return result;
            }

            /**
             * @brief 문자열 안에서 첫 소스 위치를 찾습니다. `경로(줄)` 와 `경로(줄,열)`(MSVC, clang-cl), `경로:줄` 과 `경로:줄:열`(clang, gcc) 형식을 읽습니다.
             * @details 경로는 확장자(`.cpp`, `.hlsl`, `.xml` 등)로 끝나야 한다. 드라이브 문자(`D:\`)의 콜론은 숫자가 뒤따르지 않으므로 위치로 보지 않는다.
             * @return 찾으면 true 입니다.
             */
            static bool parseSourceLocation( string_view text, EditorSourceLocation& outLocation )
            {
                for ( size_t index = 0; index < text.size(); ++index )
                {
                    const utf8 ch = text[index];
                    if ( ch != '(' && ch != ':' )
                        continue;

                    uint32 line = 0;
                    size_t end  = 0;
                    if ( EditorSourceLocationInternal::readNumber( text, index + 1, line, end ) == false || line == 0 )
                        continue;
                    // `경로(줄)` 은 닫는 괄호나 열 번호(`,`)가 뒤따라야 한다.
                    const bool bLineClosed = end < text.size() && ( text[end] == ')' || text[end] == ',' );
                    if ( ch == '(' && bLineClosed == false )
                        continue;

                    const string_view path = EditorSourceLocationInternal::readPathBefore( text, index );
                    if ( path.empty() )
                        continue;
                    outLocation._file = string( path );
                    outLocation._line = line;
                    return true;
                }
                return false;
            }

            /**
             * @brief 쓸 IDE 명령 템플릿을 반환합니다. 환경설정 General 의 `_ideOpenCommand` 이고, 비어 있으면 플랫폼 기본값(VS Code)입니다.
             * @details Windows 의 `code` 는 `code.cmd` 이므로 `CreateProcess` 가 바로 실행하지 못한다. 그래서 `cmd /c` 를 붙인다.
             */
            static string getOpenCommandTemplate()
            {
                const string& configured = EditorSubsystem::getInEditorScope<EditorPreferencesFile>().get<EditorGeneralPreferences>()._ideOpenCommand;
                if ( configured.empty() == false )
                    return configured;
#if defined( SW_PLATFORM_WINDOWS )
                return "cmd /c code -g \"{file}:{line}\"";
#else
                return "code -g \"{file}:{line}\"";
#endif
            }
        };
    } // namespace

    bool EditorSourceLocation::tryGetLogEntryLocation( string_view message, string_view entryFile, int32 entryLine, EditorSourceLocation& outLocation )
    {
        if ( EditorSourceLocationInternal::parseSourceLocation( message, outLocation ) )
            return true;
        if ( entryFile.empty() )
            return false;
        outLocation._file = string( entryFile );
        outLocation._line = entryLine > 0 ? static_cast<uint32>( entryLine ) : 1u;
        return true;
    }

    expected<Process::Command> EditorSourceLocation::makeOpenCommand( string_view commandTemplate, const EditorSourceLocation& location )
    {
        vector<string> listToken = StringUtil::splitQuotedTokens( commandTemplate );
        if ( listToken.empty() || location._file.empty() )
            return unexpected( Error{ Error::Type::NotFound, "no command template (Editor/General IDE open command in Preferences) or no file" } );
        // 경로는 로그 본문에서 뽑은 바깥 글이다. cmd 는 따옴표 안의 `%이름%` 도 펼치므로(기본 템플릿이 `cmd /c`) 인용으로 막지 못한다.
        if ( location._file.find( '%' ) != string::npos )
            return unexpected( Error{ Error::Type::InvalidArgument, "the file path has '%', which cmd expands even inside quotes", location._file } );
        const string line = to_string( location._line );
        for ( string& token : listToken )
        {
            token = StringUtil::replace( StringUtil::replace( token, kFilePlaceholder, location._file ), kLinePlaceholder, line );
        }
        const string executable = std::move( listToken.front() );
        listToken.erase( listToken.begin() );
        // 사람이 적은 설정이다 - 여기(입력 경계)에서 한 번 가른다: 절대 경로면 그 파일, 아니면 PATH 의 이름(`code`).
        const optional<AbsolutePath> executablePath = AbsolutePath::tryMake( executable );
        if ( executablePath.has_value() )
            return Process::Command::at( *executablePath, std::move( listToken ) );
        return Process::Command::fromSearchPath( executable, std::move( listToken ) );
    }

    bool EditorSourceLocation::openInIDE( const EditorSourceLocation& location )
    {
        // 로그를 쓴 위치(`source_location::file_name()`)는 저장소 루트 기준 상대 경로라 IDE 에 넘기기 전에 루트 아래로 푼다(에디터의 작업 폴더에 기대지 않는다).
        EditorSourceLocation         resolved = location;
        const optional<AbsolutePath> filePath = AbsolutePath::tryResolve( location._file, ProcessRoots::get()._project );
        if ( filePath.has_value() )
            resolved._file = filePath->str();

        const expected<Process::Command> command = makeOpenCommand( EditorSourceLocationInternal::getOpenCommandTemplate(), resolved );
        if ( command.has_value() == false )
        {
            SW_LOG_WARNING_ID( "EditorLog.OpenIDENoCommand", "Open in IDE: %#", command.error() );
            return false;
        }
        if ( Process::launchDetached( *command ).has_value() == false )
        {
            SW_LOG_WARNING_ID( "EditorLog.OpenIDEFailedLaunch", "Open in IDE: failed to launch '%#'", command->toCommandLine() );
            return false;
        }
        SW_LOG_INFO_ID( "EditorLog.OpenIDE", "Open in IDE: %#", command->toCommandLine() );
        return true;
    }

    EditorLogTagFilter::EditorLogTagFilter()
        : _uniqueHiddenTag{}
        , _revision{ 0 }
    {
    }

    void EditorLogTagFilter::setTagVisible( string_view tag, bool bVisible )
    {
        const string key = StringUtil::toLower( tag );
        if ( bVisible )
            _uniqueHiddenTag.erase( key );
        else
            _uniqueHiddenTag.insert( key );
        ++_revision;
    }

    bool EditorLogTagFilter::isTagVisible( string_view tag ) const
    {
        if ( _uniqueHiddenTag.empty() )
            return true;
        return ContainerUtil::contains( _uniqueHiddenTag, StringUtil::toLower( tag ) ) == false;
    }

    void EditorLogTagFilter::showAll()
    {
        _uniqueHiddenTag.clear();
        ++_revision;
    }
} // namespace sw::editor
