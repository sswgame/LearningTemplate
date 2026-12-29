#include "pch.h"

#include "Editor/Base/Workspace/NetPlay/EditorRemoteInspector.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Engine/Diagnostics/Observability/DebugChannel.h"

#include <algorithm>

// 원격 인스펙터는 디버그 채널을 쓴다 — 채널은 개발 명령과 함께만 있다(배포 구성에는 없다, `DebugChannel.h`).

namespace sw::editor
{
    namespace
    {
        struct EditorRemoteInspectorInternal
        {
            /** @brief 채널이 받는 줄 가운데 `help` 의 명령 목록 밖에 있는 것입니다 — 서버 루프 명령과 콘솔 내장 명령. */
            static constexpr const utf8* kArrBuiltinName[] = { "get", "help", "pause", "resume", "set", "step" };
            /** @brief `help` 답에서 개발 명령 한 줄의 머리입니다(`  <사용법> - <설명>`). */
            static constexpr string_view kCommandLinePrefix = "  ";

            /** @brief 채널 `help` 답에서 명령 이름(사용법의 첫 낱말)을 뽑아 이름 순으로 담습니다. 서버 루프 명령(`pause` · `resume` · `step`)과 `get` · `set` · `help` 도 넣습니다. */
            static void parseCommandNames( string_view helpBody, vector<string>& outListName )
            {
                outListName.clear();
                for ( const utf8* pName : EditorRemoteInspectorInternal::kArrBuiltinName )
                {
                    outListName.emplace_back( pName );
                }
                size_t      cursor = 0;
                string_view line;
                while ( StringUtil::takeLine( helpBody, cursor, line ) )
                {
                    if ( StringUtil::startsWith( line, EditorRemoteInspectorInternal::kCommandLinePrefix ) == false )
                        continue;
                    const string_view usage   = StringUtil::trim( line );
                    const size_t      nameEnd = usage.find( ' ' );
                    const string_view name    = usage.substr( 0, nameEnd );
                    if ( name.empty() == false )
                        outListName.emplace_back( name );
                }
                VectorUtil::sortUnique( outListName );
            }
        };
    } // namespace

    EditorRemoteInspector::EditorRemoteInspector()
        : _client{ make_unique<DebugChannelClient>() }
        , _listObjectRow{}
        , _listCommandName{}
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
        _listCommandName.clear();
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
        EditorRemoteInspectorInternal::parseCommandNames( helpBody, _listCommandName );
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
        string                                   body;
        StringBuilder<constant::buffer::kMax256> commandLine; // 원격이 받는 명령이라 이름이 잘리면 다른 오브젝트를 찾는다
        commandLine.appendFormat( "object.dump %#", _selectedName );
        const bool bOk = request( commandLine.view(), body );
        _dumpText      = bOk ? std::move( body ) : _lastError;
        ++_revision;
        return bOk;
    }

    bool EditorRemoteInspector::execute( string_view line )
    {
        const string_view trimmed = StringUtil::trim( line );
        if ( trimmed.empty() )
            return true;
        StringBuilder<constant::buffer::kMax256> lineBuilder;
        lineBuilder.appendFormat( "> %#", trimmed );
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
        _listConsoleLine.push_back( std::move( line ) );
        ++_revision;
        if ( _listConsoleLine.size() > kMaxConsoleLine )
            _listConsoleLine.erase( _listConsoleLine.begin(), _listConsoleLine.begin() + static_cast<ptrdiff_t>( _listConsoleLine.size() - kMaxConsoleLine ) );
    }

    void EditorRemoteInspector::collectCompletions( string_view prefix, vector<string>& outListName ) const
    {
        outListName.clear();
        for ( const string& name : _listCommandName )
        {
            if ( StringUtil::startsWith( name, prefix, TextCase::IgnoreCase ) )
                outListName.push_back( name );
        }
    }
} // namespace sw::editor
