#include "pch.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Runtime/Base/Save/GameStateSnapshot.h"
#include "Game/Framework/Runtime/Base/Save/SaveBlockList.h"

namespace sw
{
    namespace
    {
        struct MinigameStackInternal
        {
            static constexpr uint32 kMinBytesPerFrame  = sizeof( uint32 ) + sizeof( uint8 );     ///< 이름 길이 + 갈래 번호
            static constexpr uint32 kMinBytesPerResult = sizeof( uint32 ) * 4;                   ///< 씬 · 미니게임 · 결과 이름 길이 + 값 수
            static constexpr uint32 kMinBytesPerValue  = sizeof( uint32 ) * 2 + sizeof( int64 ); ///< 이름 · 받기 이름의 길이 + 수

            /** @brief 씬을 GUID 참조로 놓습니다 — 세이브가 남은 뒤 씬을 옮겨도 풀린다. 읽을 때 풀리지 않거나 빈 씬이면 거절합니다. */
            static void serializeScene( StateIO& io, string& inoutScenePath )
            {
                string reference = io.isWriting() ? AssetIndex::makeIndexedReferenceText( inoutScenePath ) : string{};
                io.value( reference );
                if ( io.isWriting() || io.isOk() == false )
                    return;
                expected<AssetReferenceTarget> scene = AssetIndex::readReferenceText( reference );
                if ( io.validate( scene.has_value() && scene->_path.empty() == false ) )
                    inoutScenePath = std::move( scene->_path );
            }

            /** @brief 넘기지 못한 결과 하나입니다. */
            static void serializeResult( StateIO& io, MinigameStack::PendingResult& inoutPending )
            {
                serializeScene( io, inoutPending._scenePath );
                io.value( inoutPending._result._minigame );
                io.value( inoutPending._result._resultName );
                io.list( inoutPending._result._listValue, kMinBytesPerValue, [&io]( MinigameResultValue& value )
                {
                    io.value( value._name );
                    io.value( value._amount );
                    io.value( value._claimKey );
                } );
            }

            /** @brief 찍은 씬은 세이브 봉투만 싣는다(스냅숏 목적의 봉투는 같은 실행 안에서만 쓴다). 안에 든 옛 판 봉투는 바깥 봉투처럼 한 번 올린다. */
            static void serializePoint( StateIO& io, MinigameSuspendedScene& inoutSuspended )
            {
                serializeScene( io, inoutSuspended._scenePath );
                if ( io.isWriting() )
                {
                    io.getArchive().writeSection( inoutSuspended._saveSnapshot.data(), inoutSuspended._saveSnapshot.size() );
                    return;
                }
                if ( io.validate( io.getArchive().readSection( inoutSuspended._saveSnapshot ) && inoutSuspended._saveSnapshot.empty() == false ) )
                    io.validate( GameStateSnapshot::upgradeEnvelope( inoutSuspended._saveSnapshot ) ); // 실패 까닭은 판 올림이 남겼다
            }
            static void serializePoint( StateIO& io, MinigameSubLevelReturn& inoutSubLevel )
            {
                serializeScene( io, inoutSubLevel._scenePath );
                io.value( inoutSubLevel._subLevelName );
                io.validate( inoutSubLevel._subLevelName.empty() == false );
            }
            static void serializePoint( StateIO& /*io*/, MinigameEntranceReturn& /*inoutEntrance*/ ) {}

            /** @brief 갈래 번호 @p type 의 빈 값을 @p outPoint 에 놓습니다. 갈래를 더해도 고칠 곳이 없다. */
            template <size_t kIndex = 0>
            static void emplaceType( MinigameReturnPoint& outPoint, size_t type )
            {
                if constexpr ( kIndex < std::variant_size_v<MinigameReturnPoint> )
                {
                    if ( type == kIndex )
                    {
                        outPoint.emplace<kIndex>();
                        return;
                    }
                    emplaceType<kIndex + 1>( outPoint, type );
                }
            }

            /** @brief 칸 하나입니다 — 미니게임 이름, 돌아올 자리의 갈래 번호와 그 값. 빈 이름 · 모르는 갈래는 거절합니다. */
            static void serializeFrame( StateIO& io, MinigameSavedFrame& inoutFrame )
            {
                io.value( inoutFrame._minigame );
                uint8 type = static_cast<uint8>( inoutFrame._returnPoint.index() );
                io.value( type );
                if ( io.validate( inoutFrame._minigame.empty() == false && type < std::variant_size_v<MinigameReturnPoint> ) == false )
                    return;
                if ( io.isReading() )
                    emplaceType( inoutFrame._returnPoint, type );
                std::visit( [&io]( auto& value )
                { serializePoint( io, value ); }, inoutFrame._returnPoint );
            }

            /** @brief 세이브에 싣는 돌아올 자리입니다. 찍은 씬은 스냅숏 목적의 봉투를 빼고 옮긴다(`serializePoint` 가 싣지 않는다). */
            static MinigameReturnPoint makeSavedReturnPoint( const MinigameReturnPoint& returnPoint )
            {
                const MinigameSuspendedScene* const pSuspended = std::get_if<MinigameSuspendedScene>( &returnPoint );
                if ( pSuspended == nullptr )
                    return returnPoint;
                MinigameSuspendedScene saved;
                saved._scenePath    = pSuspended->_scenePath;
                saved._saveSnapshot = pSuspended->_saveSnapshot;
                saved._bServerWorld = pSuspended->_bServerWorld;
                return MinigameReturnPoint{ std::move( saved ) };
            }
        };
    } // namespace

    void MinigameResultValue::addCumulative( vector<MinigameResultValue>& outListValue, const hashed_string& claimKey, const hashed_string& name, int64 total )
    {
        if ( total <= 0 )
            return;
        for ( MinigameResultValue& value : outListValue )
        {
            if ( value._claimKey != claimKey || value._name != name )
                continue;
            value._amount += total;
            return;
        }
        outListValue.push_back( MinigameResultValue{ name, total, claimKey } );
    }

    bool MinigameFrame::canSave() const
    {
        if ( _definition._bSaveAllowed == false )
            return false;
        const MinigameSuspendedScene* const pSuspended = std::get_if<MinigameSuspendedScene>( &_returnPoint );
        return pSuspended == nullptr || pSuspended->_saveSnapshot.empty() == false;
    }

    void MinigameFrame::updateSaveBlock( SaveBlockList& saveBlockList )
    {
        if ( canSave() )
            _saveBlock.reset();
        else if ( _saveBlock.isActive() == false )
            _saveBlock = saveBlockList.block( hashed_string( kSaveBlockReason ) );
    }

    void MinigameStack::SavedState::serializeState( StateIO& io )
    {
        io.list( _listFrame, MinigameStackInternal::kMinBytesPerFrame, [&io]( MinigameSavedFrame& frame )
        { MinigameStackInternal::serializeFrame( io, frame ); } );
        io.list( _listResult, MinigameStackInternal::kMinBytesPerResult, [&io]( MinigameStack::PendingResult& pending )
        { MinigameStackInternal::serializeResult( io, pending ); } );
        io.end();
    }

    bool MinigameStack::writeSaveState( vector<uint8>& outBytes ) const
    {
        outBytes.clear();
        if ( _listFrame.empty() && _listResult.empty() )
            return true;
        SavedState state;
        state._listFrame.reserve( _listFrame.size() );
        for ( const MinigameFrame& frame : _listFrame )
        {
            state._listFrame.push_back( MinigameSavedFrame{ frame._definition._name, MinigameStackInternal::makeSavedReturnPoint( frame._returnPoint ) } );
        }
        state._listResult = _listResult;
        return StateIO::writeBytes( state, outBytes );
    }

    bool MinigameStack::readSaveState( const vector<uint8>& bytes, SavedState& outState )
    {
        SavedState state;
        if ( bytes.empty() == false )
        {
            Archive    arch( bytes.data(), bytes.size() );
            const bool bRead = state.readState( arch );
            // 빈 스택은 바이트를 쓰지 않는다(`writeSaveState`) — 칸도 결과도 없는 바이트는 깨진 것이다.
            const bool bEmptyState = state._listFrame.empty() && state._listResult.empty();
            if ( bRead == false || bEmptyState )
            {
                SW_LOG_ERROR_ID( "MinigameStack.SaveStateNotRead", "The minigames this save was made in could not be read - the save is not used" );
                return false;
            }
        }
        outState = std::move( state );
        return true;
    }

    bool MinigameStack::matches( const vector<MinigameSavedFrame>& listFrame ) const
    {
        if ( listFrame.size() != _listFrame.size() )
            return false;
        for ( size_t index = 0; index < listFrame.size(); ++index )
        {
            if ( listFrame[index]._minigame != _listFrame[index]._definition._name || listFrame[index]._returnPoint.index() != _listFrame[index]._returnPoint.index() )
                return false;
        }
        return true;
    }

    void MinigameStack::applyReturnPoints( vector<MinigameSavedFrame> listFrame, SaveBlockList& saveBlockList )
    {
        SW_ASSERT( matches( listFrame ) );
        for ( size_t index = 0; index < listFrame.size(); ++index )
        {
            _listFrame[index]._returnPoint = std::move( listFrame[index]._returnPoint );
            _listFrame[index].updateSaveBlock( saveBlockList );
        }
    }

    void MinigameFrame::removeMatchScore( vector<MinigameResultValue>& inoutListValue ) const
    {
        if ( _matchID == 0 )
            return;
        VectorUtil::removeIf( inoutListValue, [this]( const MinigameResultValue& value )
        { return value._name == _definition._matchScore; } );
    }

    void MinigameStack::pushResult( const string& scenePath, MinigameResult result )
    {
        _listResult.push_back( MinigameStack::PendingResult{ scenePath, std::move( result ) } );
    }

    vector<MinigameResult> MinigameStack::takeResults( const string& scenePath )
    {
        vector<MinigameResult> listTaken;
        for ( MinigameStack::PendingResult& pending : _listResult )
        {
            if ( pending._scenePath == scenePath )
                listTaken.push_back( std::move( pending._result ) );
        }
        VectorUtil::removeIf( _listResult, [&scenePath]( const MinigameStack::PendingResult& pending )
        { return pending._scenePath == scenePath; } );
        return listTaken;
    }

    void MinigameStack::push( MinigameFrame frame, SaveBlockList& saveBlockList )
    {
        _listFrame.emplace_back( std::move( frame ) ).updateSaveBlock( saveBlockList );
    }

    bool MinigameStack::pop( MinigameFrame& outFrame )
    {
        if ( _listFrame.empty() )
            return false;
        outFrame = std::move( _listFrame.back() );
        _listFrame.pop_back();
        return true;
    }

    uint64 MinigameStack::findMatchID() const
    {
        const MinigameFrame* const pMatch = VectorUtil::findIf( _listFrame, []( const MinigameFrame& frame )
        { return frame._matchID != 0; } );
        return pMatch != nullptr ? pMatch->_matchID : 0;
    }
} // namespace sw
