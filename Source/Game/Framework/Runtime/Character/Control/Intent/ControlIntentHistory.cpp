#include "pch.h"

#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntentHistory.h"

#include "Core/Base/Constants.h"
#include "Core/File/ByteRange.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Data/Content/AssetIO.h"
#include "Engine/World/Replay/ReplayFile.h"

namespace sw
{
    namespace
    {
        struct ControlIntentHistoryInternal
        {
            /** @brief 읽는 동안 폰 하나의 이어진 틱입니다. */
            struct LoadingTrack
            {
                vector<ControlIntent>  _listIntent{};
                hashed_string          _pawnName{};
                uint32                 _firstTick{ 0 };
                ControlIntentTrackKind _kind{ ControlIntentTrackKind::Pawn };
            };

            static unexpected<Error> reject( string_view label, const utf8* pReason, uint32 tick )
            {
                Error                                   error{ ErrorKind::InvalidArgument, pReason, label };
                StringBuilder<constant::buffer::kMax64> tickBuilder;
                tickBuilder.appendFormat( " (tick %#)", tick );
                error.appendDetail( tickBuilder.view() );
                return unexpected( error );
            }
        };
    } // namespace

    ControlIntentHistory::ControlIntentHistory()
        : _listTrack{}
        , _mapComponentIDToTrack{}
        , _capacityTicks{ kDefaultCapacityTicks }
    {
    }

    void ControlIntentHistory::initialize( int32 capacityTicks )
    {
        _capacityTicks = capacityTicks > 0 ? capacityTicks : 1;
        reset();
    }

    void ControlIntentHistory::reset()
    {
        _listTrack.clear();
        _mapComponentIDToTrack.clear();
    }

    void ControlIntentHistory::record( uint32 tick, const TComponentHandle<PawnComponent>& pawn, const hashed_string& pawnName, const ControlIntent& intent )
    {
        const unordered_map<uint64, int32>::const_iterator found      = _mapComponentIDToTrack.find( pawn.getComponentID() );
        const int32                                        trackIndex = found != _mapComponentIDToTrack.end() ? found->second : static_cast<int32>( _listTrack.size() );
        if ( found == _mapComponentIDToTrack.end() )
        {
            _listTrack.emplace_back();
            ControlIntentTrack& created = _listTrack.back();
            created._ring.initialize( _capacityTicks );
            created._pawnName = pawnName;
            created._pawn     = pawn;
            _mapComponentIDToTrack.emplace( pawn.getComponentID(), trackIndex );
        }
        appendTick( trackIndex, tick, intent );
    }

    void ControlIntentHistory::record( uint32 tick, ControlIntentTrackKind kind, const hashed_string& trackName, const ControlIntent& intent )
    {
        SW_ASSERT( kind != ControlIntentTrackKind::Pawn && kind != ControlIntentTrackKind::Count ); // 폰 트랙은 폰 판이 컴포넌트 id 로 잇는다
        const optional<int32> found      = findTrack( kind, trackName );
        const int32           trackIndex = found.has_value() ? *found : static_cast<int32>( _listTrack.size() );
        if ( found.has_value() == false )
        {
            ControlIntentTrack& created = _listTrack.emplace_back();
            created._ring.initialize( _capacityTicks );
            created._pawnName = trackName;
            created._kind     = kind;
        }
        appendTick( trackIndex, tick, intent );
    }

    void ControlIntentHistory::appendTick( int32 trackIndex, uint32 tick, const ControlIntent& intent )
    {
        ControlIntentTrack& track       = _listTrack[static_cast<size_t>( trackIndex )];
        const bool          bContinuing = track._ring.getCount() > 0 && uint64{ tick } == uint64{ track._lastTick } + 1; // 마지막 틱 다음에서 0 으로 감아 잇지 않는다
        if ( bContinuing == false )
        {
            // 처음이거나 틱이 건너뛰었다 — 이어 붙일 수 없으니 그 틱부터 다시 쌓는다.
            track._ring.reset();
            track._firstTick = tick;
        }
        track._ring.claim( tick ) = intent;
        track._lastTick           = tick;
    }

    expected<void> ControlIntentHistory::readChunks( const ReplayFile& file, string_view label )
    {
        // 트랙은 지역 목록에 읽고 다 읽었을 때만 옮긴다. 용량(`_capacityTicks`)은 읽기와 무관한 설정이라 새 객체(`StagedRead`)에 읽지 않는다.
        using Internal = ControlIntentHistoryInternal;
        vector<Internal::LoadingTrack> listLoading;
        vector<uint8>                  nameBytes;
        for ( const ReplayChunk& chunk : file.getChunks() )
        {
            if ( chunk._track != ReplayTrack::Intent )
                continue;
            // 마지막 틱 값은 고리의 빈 칸 표시라 그 틱의 의도는 담기지 않는다(`KeyedRingBuffer::kEmpty`). 파일 값이라 읽는 자리에서 거절한다.
            if ( chunk._tick == constant::invalid_index::kUint32 )
                return Internal::reject( label, "intent chunk stands at the reserved last tick", chunk._tick );
            BitReader    reader( chunk._bytes.data(), static_cast<int32>( chunk._bytes.size() ) );
            const uint64 newTrackCount = reader.readVarUint();
            if ( reader.hasFailed() || newTrackCount > static_cast<uint64>( kMaxTrackCount ) - listLoading.size() )
                return Internal::reject( label, "intent chunk has a broken pawn count", chunk._tick );
            for ( uint64 newIndex = 0; newIndex < newTrackCount; ++newIndex )
            {
                if ( reader.readBlob( nameBytes, kMaxNameBytes ) == false )
                    return Internal::reject( label, "intent chunk has a broken pawn name", chunk._tick );
                const uint64 kind = reader.readVarUint();
                if ( reader.hasFailed() || kind >= static_cast<uint64>( ControlIntentTrackKind::Count ) )
                    return Internal::reject( label, "intent chunk has an unknown track kind", chunk._tick );
                Internal::LoadingTrack& loading = listLoading.emplace_back();
                loading._pawnName               = hashed_string( string_view( reinterpret_cast<const utf8*>( nameBytes.data() ), nameBytes.size() ) );
                loading._kind                   = static_cast<ControlIntentTrackKind>( kind );
            }
            // 의도 하나는 적어도 한 비트다. 남은 비트보다 많은 수는 깨진 덩이다(돌기 전에 거른다).
            const uint64 intentCount = reader.readVarUint();
            if ( reader.hasFailed() || intentCount > static_cast<uint64>( reader.getBitsRemaining() ) )
                return Internal::reject( label, "intent chunk has a broken intent count", chunk._tick );
            for ( uint64 intentIndex = 0; intentIndex < intentCount; ++intentIndex )
            {
                const uint64 trackIndex = reader.readVarUint();
                if ( reader.hasFailed() || trackIndex >= listLoading.size() )
                    return Internal::reject( label, "intent chunk names an unknown pawn", chunk._tick );
                Internal::LoadingTrack& loading = listLoading[static_cast<size_t>( trackIndex )];
                if ( loading._listIntent.empty() || uint64{ chunk._tick } != uint64{ loading._firstTick } + loading._listIntent.size() )
                {
                    // 처음이거나 틱이 건너뛰었다(`record` 와 같은 규칙).
                    loading._listIntent.clear();
                    loading._firstTick = chunk._tick;
                }
                if ( loading._listIntent.emplace_back().read( reader ) == false )
                    return Internal::reject( label, "intent chunk ends inside an intent", chunk._tick );
            }
            if ( reader.hasFailed() )
                return Internal::reject( label, "intent chunk is cut", chunk._tick );
        }
        vector<ControlIntentTrack> listTrack;
        listTrack.reserve( listLoading.size() );
        for ( const Internal::LoadingTrack& loading : listLoading )
        {
            ControlIntentTrack& track = listTrack.emplace_back();
            const uint32        count = static_cast<uint32>( loading._listIntent.size() );
            track._pawnName           = loading._pawnName;
            track._kind               = loading._kind;
            track._firstTick          = loading._firstTick;
            track._lastTick           = count > 0 ? loading._firstTick + count - 1 : loading._firstTick;
            track._ring.initialize( static_cast<int32>( count > 0 ? count : 1 ) );
            for ( uint32 offset = 0; offset < count; ++offset )
            {
                track._ring.claim( loading._firstTick + offset ) = loading._listIntent[offset];
            }
        }
        _listTrack = std::move( listTrack );
        _mapComponentIDToTrack.clear(); // 읽은 트랙은 녹화 중인 폰과 이어지지 않는다
        return {};
    }

    expected<void> ControlIntentHistory::loadFromAsset( const AssetID& assetID )
    {
        vector<uint8> bytes;
        if ( AssetIO::readBinaryAsset( assetID, ByteRange::whole(), bytes ) == false )
            return unexpected( Error{ ErrorKind::NotFound, "the intent recording could not be read", assetID.view() } );
        return loadFromBytes( bytes, assetID.view() );
    }

    expected<void> ControlIntentHistory::loadFromBytes( const vector<uint8>& bytes, string_view label )
    {
        ReplayFile file;
        if ( file.read( bytes.data(), bytes.size(), nullopt, label ) == false ) // 빌드 id 를 대조하지 않는다
            return unexpected( Error{ ErrorKind::InvalidArgument, "the intent recording is not a readable replay file", label } );
        return readChunks( file, label );
    }

    optional<int32> ControlIntentHistory::findTrack( ControlIntentTrackKind kind, const hashed_string& name ) const
    {
        for ( size_t trackIndex = 0; trackIndex < _listTrack.size(); ++trackIndex )
        {
            const ControlIntentTrack& track = _listTrack[trackIndex];
            if ( track._kind == kind && track._pawnName == name )
                return static_cast<int32>( trackIndex );
        }
        return nullopt;
    }

    const ControlIntent* ControlIntentHistory::findIntent( int32 trackIndex, uint32 tick ) const
    {
        if ( trackIndex < 0 || getTrackCount() <= trackIndex )
            return nullptr;
        return _listTrack[static_cast<size_t>( trackIndex )]._ring.find( tick );
    }

    bool ControlIntentHistory::copyTrack( int32 trackIndex, vector<ControlIntent>& outListIntent ) const
    {
        outListIntent.clear();
        if ( trackIndex < 0 || getTrackCount() <= trackIndex )
            return false;
        const ControlIntentTrack& track = _listTrack[static_cast<size_t>( trackIndex )];
        if ( track._ring.getCount() == 0 )
            return true;
        const uint32 oldestTick = computeOldestTick( track );
        const uint32 tickSpan   = track._lastTick - oldestTick;
        outListIntent.reserve( static_cast<size_t>( tickSpan ) + 1 );
        // 64 비트로 센다 — 마지막 틱이 uint32 끝이면 32 비트 `<=` 반복은 0 으로 감겨 끝나지 않는다.
        for ( uint64 tick = oldestTick; tick <= track._lastTick; ++tick )
        {
            const ControlIntent* pIntent = track._ring.find( static_cast<uint32>( tick ) );
            if ( pIntent == nullptr )
            {
                outListIntent.clear();
                return false;
            }
            outListIntent.push_back( *pIntent );
        }
        return true;
    }

    uint32 ControlIntentHistory::computeOldestTick( const ControlIntentTrack& track )
    {
        const uint32 ringOldestTick = track._ring.computeOldest();
        return ringOldestTick > track._firstTick ? ringOldestTick : track._firstTick;
    }
} // namespace sw
