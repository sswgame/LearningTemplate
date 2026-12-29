#include "pch.h"

#include "Editor/Base/Workspace/NetPlay/EditorStateHashComparer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Diagnostics/Observability/DebugChannel.h"

#include <algorithm>

namespace sw::editor
{
    namespace
    {
        /** @brief 틱 순으로 정렬된 두 목록에서 둘 다 있는 틱 수를 셉니다. */
        uint32 countCommonTicks( const vector<StateHashSample>& leftList, const vector<StateHashSample>& rightList )
        {
            uint32 count      = 0;
            size_t leftIndex  = 0;
            size_t rightIndex = 0;
            while ( leftIndex < leftList.size() && rightIndex < rightList.size() )
            {
                const uint64 leftTick  = leftList[leftIndex]._tick;
                const uint64 rightTick = rightList[rightIndex]._tick;
                if ( leftTick == rightTick )
                {
                    ++count;
                    ++leftIndex;
                    ++rightIndex;
                }
                else if ( leftTick < rightTick )
                {
                    ++leftIndex;
                }
                else
                {
                    ++rightIndex;
                }
            }
            return count;
        }

        /** @struct EditorStateHashComparerInternal @brief 이 .cpp 만 쓰는 함수입니다. */
        struct EditorStateHashComparerInternal
        {
            /** @brief `writeReport` 의 글을 되읽습니다. 빈 줄은 건너뛰고, 형식이 다른 줄이 하나라도 있으면 목록을 비우고 false 입니다. */
            static bool parseReport( string_view text, vector<StateHashSample>& outSamples )
            {
                outSamples.clear();
                for ( const string_view line : StringUtil::split( text, "\n", StringUtil::kSplitTrimDropEmpty ) )
                {
                    const size_t    space = line.find( ' ' );
                    StateHashSample sample;
                    const bool      bHasTick = space != string_view::npos && StringUtil::parseUint64( line.substr( 0, space ), sample._tick );
                    const bool      bHasHash = bHasTick && Hash::tryParseText( line.substr( space + 1 ), sample._hash );
                    // 읽지 못한 줄을 건너뛰면 그 틱이 비교에서 조용히 빠진다 — 다른 글(오류 답 · 다른 파일)을 이력으로 받지 않는다.
                    if ( bHasHash == false )
                    {
                        outSamples.clear();
                        return false;
                    }
                    outSamples.push_back( sample );
                }
                return true;
            }

            /**
             * @brief 두 이력에서 틱이 같은데 해시가 다른 가장 이른 틱을 찾습니다. 한쪽에만 있는 틱은 건너뜁니다.
             * @return 찾았으면 true
             */
            static bool tryGetFirstDivergence( const vector<StateHashSample>& leftList, const vector<StateHashSample>& rightList, uint64& outTick )
            {
                bool bFound = false;
                for ( const StateHashSample& left : leftList )
                {
                    for ( const StateHashSample& right : rightList )
                    {
                        const bool bDiffers = left._tick == right._tick && left._hash != right._hash;
                        const bool bEarlier = bFound == false || left._tick < outTick;
                        if ( bDiffers && bEarlier )
                        {
                            outTick = left._tick;
                            bFound  = true;
                        }
                    }
                }
                return bFound;
            }
        };
    } // namespace

    EditorStateHashComparer::EditorStateHashComparer()
        : _sources{}
        , _channels{}
        , _clientProcesses{ constant::invalid_index::kInt32, constant::invalid_index::kInt32 }
        , _comparison{}
        , _differingObjects{}
        , _lastError{}
        , _hashChannel{ StateHashHistorySubsystem::kSceneChannelName }
        , _objectTick{ 0 }
        , _bComparisonCurrent{ SW_FALSE }
        , _bObjectComparison{ SW_FALSE }
    {
    }

    bool EditorStateHashComparer::setHashChannel( string_view channelName )
    {
        if ( channelName != StateHashHistorySubsystem::kSceneChannelName && StateHashHistorySubsystem::isValidChannelName( channelName ) == false )
        {
            StringBuilder<constant::buffer::kMax256> errorBuilder;
            errorBuilder.appendFormat( "'%#' is not a state hash channel name ([a-z0-9_.-], up to 32 characters)", channelName );
            _lastError = errorBuilder.toString();
            return false;
        }
        _hashChannel        = string( channelName );
        _bComparisonCurrent = SW_FALSE;
        return true;
    }

    bool EditorStateHashComparer::validateSourceIndex( int32 sourceIndex )
    {
        const bool bValid = 0 <= sourceIndex && sourceIndex < kSourceCount;
        if ( bValid == false )
        {
            StringBuilder<constant::buffer::kMax256> lastErrorBuilder;
            lastErrorBuilder.appendFormat( "no history slot %#", sourceIndex );
            _lastError = lastErrorBuilder.toString();
        }
        return bValid;
    }

    const EditorStateHashSource& EditorStateHashComparer::getSource( int32 sourceIndex ) const
    {
        SW_ASSERT( 0 <= sourceIndex && sourceIndex < kSourceCount );
        return _sources[sourceIndex];
    }

    bool EditorStateHashComparer::loadFromReport( int32 sourceIndex, string_view label, string_view reportText )
    {
        if ( validateSourceIndex( sourceIndex ) == false )
            return false;
        vector<StateHashSample> samples;
        if ( EditorStateHashComparerInternal::parseReport( reportText, samples ) == false )
        {
            StringBuilder<constant::buffer::kMax256> errorBuilder;
            errorBuilder.appendFormat( "%# is not a state hash history (<tick> <hex hash> per line)", label );
            _lastError = errorBuilder.toString();
            return false;
        }
        if ( samples.empty() )
        {
            StringBuilder<constant::buffer::kMax256> errorBuilder;
            errorBuilder.appendFormat( "%# has no recorded ticks", label );
            _lastError = errorBuilder.toString();
            return false;
        }
        VectorUtil::sort( samples, []( const StateHashSample& left, const StateHashSample& right )
        {
            return left._tick < right._tick;
        } );
        EditorStateHashSource& source = _sources[sourceIndex];
        source._label                 = string( label );
        source._samples.swap( samples );
        _channels[sourceIndex]        = ChannelOrigin{};                 // 채널에서 읽었으면 loadFromChannel 이 곧 다시 채운다
        _clientProcesses[sourceIndex] = constant::invalid_index::kInt32; // 클라이언트에서 읽었으면 탭이 setClientOrigin 으로 다시 적는다
        _bComparisonCurrent           = SW_FALSE;
        _bObjectComparison            = SW_FALSE;
        return true;
    }

    bool EditorStateHashComparer::requestOnce( const NetAddress& remote, string_view token, string_view commandLine, string& outBody )
    {
        DebugChannelClient client;
        if ( client.connect( remote, token, kChannelTimeout ) == false )
        {
            StringBuilder<constant::buffer::kMax256> errorBuilder;
            errorBuilder.appendFormat( "could not connect to the debug channel at %#", remote.toString() );
            _lastError = errorBuilder.toString();
            return false;
        }
        DebugChannelReply reply = client.request( commandLine, kChannelTimeout );
        client.disconnect();
        if ( reply.has_value() == false )
        {
            // 서버가 이력을 켜지 않았거나 그 이름의 줄이 없으면 명령이 그 이유를 오류로 답한다.
            const string_view                        command = commandLine.substr( 0, commandLine.find( ' ' ) );
            StringBuilder<constant::buffer::kMax256> errorBuilder;
            errorBuilder.appendFormat( "no %# answer from %#: %#", command, remote.toString(), reply.error() );
            _lastError = errorBuilder.toString();
            return false;
        }
        outBody = std::move( *reply );
        return true;
    }

    bool EditorStateHashComparer::loadFromChannel( int32 sourceIndex, const NetAddress& remote, string_view token )
    {
        if ( validateSourceIndex( sourceIndex ) == false )
            return false;
        const bool                               bSceneChannel = _hashChannel == StateHashHistorySubsystem::kSceneChannelName;
        StringBuilder<constant::buffer::kMax256> textBuilder;
        textBuilder.appendFormat( "state.hashes 0 %#", kMaxRequestedTicks );
        if ( bSceneChannel == false )
            textBuilder.appendFormat( " %#", _hashChannel );
        string body;
        if ( requestOnce( remote, token, textBuilder.view(), body ) == false )
            return false;
        StringBuilder<constant::buffer::kMax256> labelBuilder;
        if ( bSceneChannel )
            labelBuilder.append( remote.toString() );
        else
            labelBuilder.appendFormat( "%# [%#]", remote.toString(), _hashChannel );
        if ( loadFromReport( sourceIndex, labelBuilder.view(), body ) == false )
            return false;
        _channels[sourceIndex] = ChannelOrigin{ remote, SecretText( token ), true };
        return true;
    }

    bool EditorStateHashComparer::readObjectsFromChannel( int32 sourceIndex, uint64& outTick, vector<GameObjectHash>& outObjects )
    {
        if ( validateSourceIndex( sourceIndex ) == false )
            return false;
        const ChannelOrigin& origin = _channels[sourceIndex];
        if ( origin._bValid == false )
        {
            StringBuilder<constant::buffer::kMax256> lastErrorBuilder;
            lastErrorBuilder.appendFormat( "slot %# was not read from a debug channel - object hashes come only from a live process", sourceIndex );
            _lastError = lastErrorBuilder.toString();
            return false;
        }
        string text;
        if ( requestOnce( origin._remote, origin._token.reveal(), "state.objects", text ) == false )
            return false;
        if ( GameObjectHash::parseTickedObjectReport( text, outTick, outObjects ) == false )
        {
            _lastError = "an answer is not a ticked object hash list (tick <n>, then <hex hash> <name> per line)";
            return false;
        }
        return true;
    }

    bool EditorStateHashComparer::compareObjectsFromChannels()
    {
        uint64                 ticks[kSourceCount] = {};
        vector<GameObjectHash> lists[kSourceCount];
        for ( int32 sourceIndex = 0; sourceIndex < kSourceCount; ++sourceIndex )
        {
            if ( readObjectsFromChannel( sourceIndex, ticks[sourceIndex], lists[sourceIndex] ) == false )
                return false;
        }
        return compareObjects( ticks[0], lists[0], ticks[1], lists[1] );
    }

    void EditorStateHashComparer::setClientOrigin( int32 sourceIndex, int32 processIndex )
    {
        if ( validateSourceIndex( sourceIndex ) )
            _clientProcesses[sourceIndex] = processIndex;
    }

    int32 EditorStateHashComparer::getClientOrigin( int32 sourceIndex ) const
    {
        return 0 <= sourceIndex && sourceIndex < kSourceCount ? _clientProcesses[sourceIndex] : int32{ constant::invalid_index::kInt32 };
    }

    bool EditorStateHashComparer::compareObjects( uint64 leftTick, const vector<GameObjectHash>& leftList, uint64 rightTick, const vector<GameObjectHash>& rightList )
    {
        if ( leftTick != rightTick )
        {
            // 두 서버가 다른 틱에서 답했다 — 그 해시를 견주면 움직이는 오브젝트가 모두 다른 것으로 나온다. 두 서버를 pause 한 채 다시 누른다.
            StringBuilder<constant::buffer::kMax256> lastErrorBuilder;
            lastErrorBuilder.appendFormat( "the two servers answered at different ticks (%# vs %#) - pause both and try again", leftTick, rightTick );
            _lastError = lastErrorBuilder.toString();
            return false;
        }
        vector<string> names;
        static_cast<void>( GameObjectHash::tryGetDifferingObjects( leftList, rightList, names ) );
        _differingObjects  = std::move( names );
        _objectTick        = leftTick;
        _bObjectComparison = SW_TRUE;
        return true;
    }

    bool EditorStateHashComparer::loadFromFile( int32 sourceIndex, const AbsolutePath& path )
    {
        if ( validateSourceIndex( sourceIndex ) == false )
            return false;
        string text;
        if ( FileUtil::readTextFile( path, text ).has_value() == false )
        {
            StringBuilder<constant::buffer::kMax256> errorBuilder;
            errorBuilder.appendFormat( "could not read %#", path.str() );
            _lastError = errorBuilder.toString();
            return false;
        }
        return loadFromReport( sourceIndex, path.str(), text );
    }

    bool EditorStateHashComparer::saveToFile( int32 sourceIndex, const AbsolutePath& path ) const
    {
        const bool bValid = 0 <= sourceIndex && sourceIndex < kSourceCount && _sources[sourceIndex]._samples.empty() == false;
        if ( bValid == false )
            return false;
        string text;
        StateHashHistorySubsystem::writeReport( _sources[sourceIndex]._samples, text );
        return FileUtil::writeFile( path, text ).has_value();
    }

    void EditorStateHashComparer::clearSource( int32 sourceIndex )
    {
        if ( validateSourceIndex( sourceIndex ) == false )
            return;
        _sources[sourceIndex]         = EditorStateHashSource{};
        _channels[sourceIndex]        = ChannelOrigin{};
        _clientProcesses[sourceIndex] = constant::invalid_index::kInt32;
        _bComparisonCurrent           = SW_FALSE;
        _bObjectComparison            = SW_FALSE;
    }

    bool EditorStateHashComparer::compare()
    {
        const vector<StateHashSample>& leftList  = _sources[0]._samples;
        const vector<StateHashSample>& rightList = _sources[1]._samples;
        if ( leftList.empty() || rightList.empty() )
        {
            _lastError = "load both histories before comparing";
            return false;
        }
        EditorStateHashComparison comparison;
        comparison._commonTickCount = countCommonTicks( leftList, rightList );
        comparison._bDiverged       = EditorStateHashComparerInternal::tryGetFirstDivergence( leftList, rightList, comparison._firstDivergentTick );
        _comparison                 = comparison;
        _bComparisonCurrent         = SW_TRUE;
        return true;
    }
} // namespace sw::editor
