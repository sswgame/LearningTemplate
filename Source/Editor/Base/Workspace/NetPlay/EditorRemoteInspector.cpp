#include "pch.h"

#include "Editor/Base/Workspace/NetPlay/EditorRemoteInspector.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Dev/Tools/Console/DevConsole.h"
#include "Dev/Tools/Console/DevConsoleCompletion.h"

#include "Engine/Diagnostics/Observability/DebugChannel.h"

// 원격 인스펙터는 디버그 채널을 쓴다 — 채널은 개발 명령과 함께만 있다(배포 구성에는 없다, `DebugChannel.h`).

namespace sw::editor
{
    namespace
    {
        /** @brief 원격 서버의 자동완성 후보입니다. 명령과 사용법은 `help` 답, 오브젝트 이름은 하이어라키다. 서버의 전역 변수 · 디스크는 알 수 없다. */
        class RemoteCompletionSource final : public IDevConsoleCompletionSource
        {
        public:
            RemoteCompletionSource( const vector<string>& listUsage, const vector<SceneTreeRow>& listObjectRow )
                : _listUsage{ listUsage }
                , _listObjectRow{ listObjectRow }
            {
            }

            void collectNames( vector<string>& outListName ) const override
            {
                for ( const string& usage : _listUsage )
                {
                    outListName.emplace_back( getCommandName( usage ) );
                }
            }

            string_view findUsage( string_view name ) const override
            {
                for ( const string& usage : _listUsage )
                {
                    if ( StringUtil::equals( getCommandName( usage ), name, TextCase::IgnoreCase ) )
                        return usage;
                }
                return {};
            }

            bool collectValues( string_view placeholder, string_view /*partial*/, vector<string>& outListValue ) const override
            {
                if ( placeholder == "command" )
                {
                    collectNames( outListValue );
                    return true;
                }
                if ( placeholder != "object" )
                    return false;
                for ( const SceneTreeRow& row : _listObjectRow )
                {
                    if ( row._name.empty() == false )
                        outListValue.push_back( row._name );
                }
                return true;
            }

        private:
            static string_view getCommandName( string_view usage ) { return usage.substr( 0, usage.find( ' ' ) ); }

            const vector<string>&       _listUsage;
            const vector<SceneTreeRow>& _listObjectRow;
        };
    } // namespace

    EditorRemoteInspector::EditorRemoteInspector()
        : _client{ make_unique<DebugChannelClient>() }
        , _listObjectRow{}
        , _listUsage{}
        , _listConsoleLine{}
        , _selectedName{}
        , _dumpText{}
        , _lastError{}
        , _remoteAddress{}
        , _revision{ 0 }
    {
    }

    EditorRemoteInspector::~EditorRemoteInspector()
    {
        disconnect();
    }

    bool EditorRemoteInspector::connect( const NetAddress& remote, string_view token )
    {
        disconnect();
        ++_revision;
        _listObjectRow.clear();
        _listUsage.clear();
        _listConsoleLine.clear();
        _selectedName.clear();
        _dumpText.clear();
        _lastError.clear();
        _remoteAddress = remote;
        if ( _client->connect( remote, token, kConnectTimeout ) == false )
        {
            StringBuilder<constant::buffer::kMax256> errorBuilder;
            errorBuilder.appendFormat( "could not connect to the debug channel at %#", remote.toString() );
            _lastError = errorBuilder.toString();
            ++_revision;
            return false;
        }
        // 틀린 토큰은 연결이 열린 뒤 첫 요청에서 `ERR` 과 닫기로 드러난다 — 자동완성 원천을 묻는 첫 요청이 그 확인을 겸한다.
        string helpBody;
        if ( request( "help", helpBody ) == false )
        {
            StringBuilder<constant::buffer::kMax256> errorBuilder;
            errorBuilder.appendFormat( "the debug channel at %# did not answer help: %#", remote.toString(), _lastError );
            _lastError = errorBuilder.toString();
            ++_revision;
            disconnect();
            return false;
        }
        DevConsoleCompletion::parseHelpUsages( helpBody, _listUsage );
        ++_revision;
        return true;
    }

    void EditorRemoteInspector::disconnect()
    {
        _client->disconnect();
    }

    bool EditorRemoteInspector::isConnected() const
    {
        return _client->isConnected();
    }

    bool EditorRemoteInspector::request( string_view commandLine, string& outBody )
    {
        DebugChannelReply reply = _client->request( commandLine, kRequestTimeout );
        if ( reply.has_value() == false )
        {
            _lastError = std::move( reply.error() );
            ++_revision;
            return false;
        }
        outBody = std::move( *reply );
        return true;
    }

    bool EditorRemoteInspector::refreshTree()
    {
        string body;
        if ( request( "scene.tree", body ) == false )
            return false;
        optional<vector<SceneTreeRow>> listRow = SceneTreeRow::tryParseReply( body );
        ++_revision;
        if ( listRow.has_value() == false )
        {
            _lastError = "scene.tree answered in an unknown format";
            return false;
        }
        _listObjectRow.swap( *listRow );
        return true;
    }

    bool EditorRemoteInspector::dumpObject( string_view name )
    {
        _selectedName = string( name );
        string body;
        string commandLine{ "object.dump" };
        StringUtil::appendQuotedToken( commandLine, _selectedName ); // 이름에 공백이 있어도 인자 하나다
        const bool bOk = request( commandLine, body );
        _dumpText      = bOk ? std::move( body ) : _lastError;
        ++_revision;
        return bOk;
    }

    bool EditorRemoteInspector::execute( string_view line )
    {
        const string_view trimmed = StringUtil::trim( line );
        if ( trimmed.empty() )
            return true;
        // 게임 콘솔처럼 남기는 줄은 비밀 인자를 가린다(`set <비밀 변수> <값>`). 보내는 줄은 원래 줄이다.
        StringBuilder<constant::buffer::kMax256> lineBuilder;
        lineBuilder.appendFormat( "> %#", DevConsole{}.makeMaskedLine( trimmed ) );
        appendConsoleLine( lineBuilder.toString() );
        string     body;
        const bool bOk = request( trimmed, body );
        if ( bOk )
        {
            appendConsoleLine( std::move( body ) );
        }
        else
        {
            StringBuilder<constant::buffer::kMax256> errorLine;
            errorLine.appendFormat( "error: %#", _lastError );
            appendConsoleLine( errorLine.toString() );
        }
        return bOk;
    }

    void EditorRemoteInspector::appendConsoleLine( string line )
    {
        VectorUtil::pushKeepingLast( _listConsoleLine, std::move( line ), kMaxConsoleLine );
        ++_revision;
    }

    bool EditorRemoteInspector::complete( string& inoutLine, vector<string>& outListCandidate )
    {
        const RemoteCompletionSource source{ _listUsage, _listObjectRow };
        DevConsoleCompletion::collectCandidates( inoutLine, source, outListCandidate );
        const bool bChanged = DevConsoleCompletion::apply( inoutLine, outListCandidate );
        if ( outListCandidate.size() > 1 )
            appendConsoleLine( StringUtil::join( outListCandidate, "  " ) );
        return bChanged;
    }
} // namespace sw::editor
