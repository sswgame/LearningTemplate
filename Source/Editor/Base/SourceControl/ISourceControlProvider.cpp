#include "pch.h"

#include "Editor/Base/SourceControl/ISourceControlProvider.h"

#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"

namespace sw::editor
{
    Process::Command GitLfsSourceControlProvider::makeProbeCommand()
    {
        return Process::Command::fromSearchPath( "git", { "lfs", "version" } );
    }

    Process::Command GitLfsSourceControlProvider::makeRefreshCommand() const
    {
        return Process::Command::fromSearchPath( "git", { "lfs", "locks", "--json" } );
    }

    bool GitLfsSourceControlProvider::parseRefreshOutput( const vector<string>& listLine, vector<SourceControlLock>& outListLock ) const
    {
        outListLock.clear();
        // 출력은 JSON 배열 한 줄이지만 앞뒤에 경고 줄이 섞일 수 있다 — '[' 로 시작하는 줄을 찾는다.
        string text;
        for ( const string& line : listLine )
        {
            const bool bNotHeader = line.empty() || line.front() != '[';
            if ( text.empty() && bNotHeader )
                continue;
            text += line;
        }
        if ( text.empty() )
            return false;

        JSONDocument document{ TextCase::Exact }; // git lfs 출력이다
        if ( document.tryParse( text ) == false )
            return false;
        const JSONValue root = document.getRoot();
        if ( root.isArray() == false )
            return false;
        for ( size_t index = 0; index < root.size(); ++index )
        {
            const JSONValue entry = root.at( index );
            if ( entry.isObject() == false || entry.get( "path" ).isString() == false )
            {
                outListLock.clear();
                return false;
            }
            SourceControlLock lock;
            lock._path            = entry.get( "path" ).asString();
            lock._id              = entry.get( "id" ).isString() ? entry.get( "id" ).asString() : string{};
            const JSONValue owner = entry.get( "owner" );
            lock._owner           = owner.isObject() && owner.get( "name" ).isString() ? owner.get( "name" ).asString() : string{ "?" };
            outListLock.push_back( std::move( lock ) );
        }
        return true;
    }

    Process::Command GitLfsSourceControlProvider::makeLockCommand( string_view repositoryPath ) const
    {
        // `--` 뒤는 옵션으로 읽지 않는다 — `-` 로 시작하는 파일 이름이 `--force` · `--id` 같은 옵션이 되지 않게(git-lfs 는 cobra · pflag 라 `--` 에서 옵션 읽기를 멈춘다).
        return Process::Command::fromSearchPath( "git", { "lfs", "lock", "--", string( repositoryPath ) } );
    }

    Process::Command GitLfsSourceControlProvider::makeUnlockCommand( string_view repositoryPath ) const
    {
        return Process::Command::fromSearchPath( "git", { "lfs", "unlock", "--", string( repositoryPath ) } );
    }

    Process::Command GitChangeCommands::makeProbeCommand()
    {
        return Process::Command::fromSearchPath( "git", { "--version" } );
    }

    Process::Command GitChangeCommands::makeStatusCommand()
    {
        // 경로를 따옴표로 감싸지 않게 한다(한글 파일 이름) — 그래도 감싼 경로는 아래에서 벗긴다
        return Process::Command::fromSearchPath( "git", { "-c", "core.quotepath=false", "status", "--porcelain=v1", "--untracked-files=all" } );
    }

    bool GitChangeCommands::parseStatusOutput( const vector<string>& listLine, vector<SourceControlChange>& outListChange )
    {
        outListChange.clear();
        const auto unquote = []( string_view path )
        {
            const bool bQuoted = path.size() >= 2 && path.front() == '"' && path.back() == '"';
            if ( bQuoted )
                path = path.substr( 1, path.size() - 2 );
            return string( path );
        };
        // porcelain v1 의 상태 글자(`git status --help` "Short Format")다. 프로세스 출력은 stderr 를 합쳐 받으므로(`Process::OutputDelegate`)
        // 이 꼴이 아닌 줄(`warning: …` · `hint: …`)은 git 의 알림이라 건너뛴다 — 하나 때문에 목록 전체를 버리면 창이 비었다. 실패는 종료 코드가 가른다.
        constexpr string_view kStatusLetters = " MTADRCU?";
        for ( const string& line : listLine )
        {
            const bool bStatusShape = line.size() >= 4 && line[2] == ' ';
            const bool bStatusLine  = bStatusShape && kStatusLetters.find( line[0] ) != string_view::npos && kStatusLetters.find( line[1] ) != string_view::npos;
            if ( bStatusLine == false )
                continue;
            const utf8          indexState    = line[0];
            const utf8          worktreeState = line[1];
            const string_view   rest          = string_view( line ).substr( 3 );
            SourceControlChange change{};
            const size_t        arrow = rest.find( " -> " );
            if ( arrow != string_view::npos )
            {
                change._originalPath = unquote( rest.substr( 0, arrow ) );
                change._path         = unquote( rest.substr( arrow + 4 ) );
            }
            else
            {
                change._path = unquote( rest );
            }
            const bool bConflict = indexState == 'U' || worktreeState == 'U' || ( indexState == 'A' && worktreeState == 'A' ) || ( indexState == 'D' && worktreeState == 'D' );
            const bool bModified = indexState == 'M' || worktreeState == 'M' || indexState == 'T' || worktreeState == 'T';
            if ( indexState == '?' && worktreeState == '?' )
            {
                change._type = SourceControlChangeType::Untracked;
            }
            else if ( bConflict )
            {
                change._type = SourceControlChangeType::Conflicted;
            }
            else if ( indexState == 'R' || indexState == 'C' )
            {
                change._type = SourceControlChangeType::Renamed;
            }
            else if ( indexState == 'A' )
            {
                change._type = SourceControlChangeType::Added;
            }
            else if ( indexState == 'D' || worktreeState == 'D' )
            {
                change._type = SourceControlChangeType::Deleted;
            }
            else if ( bModified )
            {
                change._type = SourceControlChangeType::Modified;
            }
            else
            {
                outListChange.clear();
                return false; // 모르는 상태 글자 — 틀린 목록을 보이지 않는다
            }
            change._bStaged = indexState != ' ' && indexState != '?';
            outListChange.push_back( std::move( change ) );
        }
        return true;
    }

    Process::Command GitChangeCommands::makeDiffCommand( string_view repositoryPath )
    {
        return Process::Command::fromSearchPath( "git", { "--no-pager", "diff", "--no-color", "HEAD", "--", string( repositoryPath ) } );
    }

    Process::Command GitChangeCommands::makeHistoryCommand( string_view repositoryPath )
    {
        return Process::Command::fromSearchPath( "git", { "--no-pager", "log", "--no-color", "--date=short", "--pretty=format:%h %ad %an  %s", "-n", to_string( kHistoryCount ), "--", string( repositoryPath ) } );
    }

    Process::Command GitChangeCommands::makeRevertCommand( string_view repositoryPath )
    {
        return Process::Command::fromSearchPath( "git", { "restore", "--source=HEAD", "--staged", "--worktree", "--", string( repositoryPath ) } );
    }

    bool GitChangeCommands::canRevert( const SourceControlChange& change )
    {
        // 추적 밖 파일을 "되돌리면" 지워진다 — 되돌리기 어려운 삭제라 하지 않는다. 충돌은 손으로 푼다.
        return change._type != SourceControlChangeType::Untracked && change._type != SourceControlChangeType::Conflicted;
    }
} // namespace sw::editor
