#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/PartyArena/Component/PartyGameModeComponent.h"

#include "Core/Serialization/BitWriter.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Casual/PartyArena/TrampolineArena.h"
#include "Game/Framework/Runtime/Base/Presentation/GameSound.h"
#include "Game/Framework/Runtime/Base/Random/GameRandom.h"

namespace sw
{
    namespace
    {
        struct PartyGameModeComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "PTGM" };
        };
    } // namespace

    PartyGameModeComponent::PartyGameModeComponent()
        : _pCatalog{}
        , _pItems{}
        , _pItemCatalog{}
        , _series{}
        , _arena{}
        , _listArenaEvent{}
        , _listItemEvent{}
        , _listSeriesEvent{}
    {
    }

    PartyGameModeComponent::~PartyGameModeComponent() = default;

    optional<PartySeriesProgress> PartyGameModeComponent::makeSeries() const
    {
        // 진행은 공유 카탈로그를 빌려 읽는다(우승 점수는 카탈로그 읽기가 1 이상으로 본다).
        optional<PartySeriesProgress> series = PartySeriesProgress::make( *_pCatalog, _botCount + 1 );
        if ( series.has_value() == false )
            SW_LOG_ERROR_ID( "PartyArena.SeriesUnusable", "Party game mode: the series catalog has no round or no usable win score - the series does not open" );
        return series;
    }

    bool PartyGameModeComponent::startRound( const PartySeriesProgress& series, TrampolineArena& outArena ) const
    {
        const PartyRoundDef& round = series.getCurrentRound();
        // 라운드마다 다른 아이템 순서가 나오게 씨앗을 라운드 번호만큼 민다.
        return outArena.initialize( _arenaSettings, series.getPlayerCount(), round._timeLimit, round._scoreLimit, _seed + static_cast<uint32>( series.getRoundNumber() ), _pItemCatalog.get(),
                                    _pItems.get() );
    }

    bool PartyGameModeComponent::startGame()
    {
        _series.reset(); // 다시 여는 판이 앞 판의 시리즈를 쥐지 않게 먼저 비운다. 열지 못하면 열리지 않은 채로 남는다
        if ( acquireBoundCatalog( _pCatalog ) == false )
            return false;
        const bool bItemDataBound = _items.empty() || ( acquireRequired( _items, _pItems ) && acquireBoundCatalog( _pItemCatalog ) );
        if ( bItemDataBound == false )
            return false;
        optional<PartySeriesProgress> series = makeSeries();
        TrampolineArena               arena;
        if ( series.has_value() == false || startRound( *series, arena ) == false )
            return false;
        _series.emplace( std::move( *series ) );
        _arena = std::move( arena );
        _arena.start();
        _phaseTimer.clear();
        return true;
    }

    void PartyGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "PartyArena.Started", "[PartyArena] %# players, first to %# points, %# rounds at most - the player input arrives as commands (move, jump, attack, pound)",
                        requireSeries().getPlayerCount(), requireSeries().getWinScore(), _roundLimit );
    }

    bool PartyGameModeComponent::isAcceptingInput() const
    {
        return isStarted() && _phase == PartyGamePhase::Round && isAutoPlayOn() == false;
    }

    bool PartyGameModeComponent::submitPlayerInput( const TrampolineInput& input )
    {
        // 사람의 입력도 락스텝 와이어가 나르는 값(`TrampolineArena::quantizeInput`)으로 들인다 — 다른 자리가 받는 값과 이 자리가 쓰는 값이 같아야 두 판이 같다. 프레임마다 바이트 버퍼를 잡지 않는다.
        if ( isAcceptingInput() == false )
            return false;
        _arena.setInput( kLocalPlayer, TrampolineArena::quantizeInput( input ) );
        return true;
    }

    bool PartyGameModeComponent::submitEncodedInput( int32 player, const vector<uint8>& bytes )
    {
        if ( isAcceptingInput() == false )
            return false;
        BitReader             reader( bytes.data(), static_cast<int32>( bytes.size() ) );
        const TrampolineInput input = TrampolineArena::readInput( reader );
        if ( reader.readEnd() == false )
        {
            SW_LOG_WARNING_ID( "PartyArena.InputUnreadable", "Party game mode: the %# bytes of input for player %# are broken or too long - the input is dropped", bytes.size(), player );
            return false;
        }
        _arena.setInput( player, input );
        return true;
    }

    AbsolutePosition PartyGameModeComponent::getPlayerPosition( int32 player ) const
    {
        const TrampolinePlayer* const pPlayer = _arena.findPlayer( player );
        return AbsolutePosition{ pPlayer != nullptr ? pPlayer->_position : float3{} };
    }

    float32 PartyGameModeComponent::getPlayerX() const
    {
        return getPlayerPosition( kLocalPlayer )._value._x;
    }

    int32 PartyGameModeComponent::getPlayerRoundScore() const
    {
        const MatchTeam* const pTeam = _arena.getMatch().findTeam( kLocalPlayer ); // 사람마다 팀 하나(`TrampolineArena::initialize`)
        return pTeam != nullptr ? pTeam->_score : 0;
    }

    void PartyGameModeComponent::reportEvents()
    {
        _listArenaEvent.clear();
        _arena.pollEvents( _listArenaEvent );
        const GameObjectManager* const pManager = findManager();
        for ( const TrampolineEvent& event : _listArenaEvent )
        {
            if ( pManager != nullptr )
                getSoundQueue().queueEvent( _arrEventSound[event._kind], pManager->getWorldOrigin().toLocal( getPlayerPosition( event._player ) ) );
            if ( event._kind != TrampolineEvent::Kind::RingOut )
                continue;
            _playerRingOutCount += event._player == kLocalPlayer ? 1 : 0;
            SW_LOG_INFO_ID( "PartyArena.RingOut", "[PartyArena] player %# fell, point to %#", event._player, event._other.has_value() ? *event._other : kNoWinner );
        }
        _listItemEvent.clear();
        PartyItemSpawnProgress* const pItemSpawner = _arena.findItemSpawner(); // 아이템 없는 판은 아이템 알림이 없다
        if ( pItemSpawner != nullptr )
            pItemSpawner->pollEvents( _listItemEvent );
        for ( const PartyItemEvent& event : _listItemEvent )
        {
            const hashed_string& itemSound = event._kind == PartyItemEvent::Kind::Spawned ? _itemSpawnedSound : _itemExpiredSound;
            if ( pManager != nullptr )
                getSoundQueue().queueEvent( itemSound, pManager->getWorldOrigin().toLocal( AbsolutePosition{ event._position } ) );
        }
        _listSeriesEvent.clear();
        requireSeries().pollEvents( _listSeriesEvent );
        for ( const PartySeriesEvent& event : _listSeriesEvent )
        {
            if ( event._kind == PartySeriesEvent::Kind::RoundStarted )
            {
                getSoundQueue().queueEvent( _roundSound );
                SW_LOG_INFO_ID( "PartyArena.Round", "[PartyArena] round %#", event._value );
            }
            else if ( event._kind == PartySeriesEvent::Kind::RoundRanked && event._player.has_value() )
            {
                SW_LOG_INFO_ID( "PartyArena.Ranked", "[PartyArena] player %# took place %# for %# points", *event._player, event._value, event._points );
            }
        }
    }

    int32 PartyGameModeComponent::findLeader() const
    {
        int32                      leader = kNoWinner;
        int32                      best   = 0;
        const PartySeriesProgress& series = requireSeries();
        for ( int32 player = 0; player < series.getPlayerCount(); ++player )
        {
            const int32 total = series.getTotal( player );
            if ( player > 0 && total == best )
            {
                leader = kNoWinner;
            }
            else if ( player == 0 || total > best )
            {
                leader = player;
                best   = total;
            }
        }
        return leader;
    }

    void PartyGameModeComponent::finishSeries( int32 winner )
    {
        _winner = winner;
        _phase  = PartyGamePhase::Finished;
        finishMatch( _winner == kLocalPlayer ? MatchResult::Win : MatchResult::Lose );
        SW_LOG_INFO_ID( "PartyArena.Finished", "[PartyArena] the series is over - winner %#", _winner );
    }

    void PartyGameModeComponent::settleRound()
    {
        PartySeriesProgress& series      = requireSeries();
        const int32          playedRound = series.getRoundNumber();
        vector<int32>        listScore;
        _arena.computeRoundScores( listScore );
        if ( series.reportRound( listScore ) == false )
        {
            SW_LOG_ERROR_ID( "PartyArena.RoundRefused", "Party game mode: round %# was refused by the series - the match ends without a winner", playedRound );
            finishSeries( kNoWinner );
            return;
        }
        if ( series.isFinished() )
        {
            finishSeries( series.getWinner() );
            return;
        }
        if ( playedRound + 1 >= _roundLimit )
        {
            finishSeries( findLeader() );
            return;
        }
        _phase = PartyGamePhase::Intermission;
        _phaseTimer.start( _intermission );
    }

    void PartyGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        switch ( _phase )
        {
            case PartyGamePhase::Round:
            {
                for ( int32 player = isAutoPlayOn() ? kLocalPlayer : kLocalPlayer + 1; player < _arena.getPlayerCount(); ++player )
                {
                    _arena.setInput( player, _arena.computeBotInput( player ) );
                }
                (void)_arena.update( frameTime ); // 걸음 수는 쓰지 않는다
                reportEvents();
                if ( _arena.isRoundOver() )
                    settleRound();
                return;
            }
            case PartyGamePhase::Intermission:
            {
                if ( _phaseTimer.update( frameTime ) == false )
                    return;
                TrampolineArena arena;
                if ( startRound( requireSeries(), arena ) == false ) // 첫 라운드를 같은 설정으로 열었으므로 라운드 데이터가 틀린 것이다 — 까닭은 무대가 남겼다
                {
                    finishSeries( kNoWinner );
                    return;
                }
                _arena = std::move( arena );
                _arena.start();
                _phase = PartyGamePhase::Round;
                reportEvents();
                return;
            }
            case PartyGamePhase::Finished:
            {
                return; // 끝난 판에는 걸음이 오지 않는다(`finishMatch`)
            }
        }
    }

    void PartyGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( PartyGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 열린 판(`_series`)만 쓰고 읽는다. 열리지 않은 판은 시리즈도 카탈로그도 없어 어느 쪽이든 거절이다.
        if ( io.validateFilled( _series ) == false )
            return;
        // 시리즈는 같은 카탈로그 · 같은 사람 수로, 무대는 읽은 시리즈의 라운드로 연 뒤에 읽는다(키트 계약).
        // `StateIO::valueInitialized` 는 기본 생성을 요구해 시리즈에는 못 쓴다 — 기본 생성자가 없어 만들기를 직접 쓴다.
        if ( io.isWriting() )
        {
            io.value( *_series );
            io.value( _arena );
        }
        else
        {
            optional<PartySeriesProgress> made = makeSeries();
            if ( io.check( made.has_value() ) == false )
                return;
            io.value( *made );
            if ( io.isOk() == false )
                return;
            _series.emplace( std::move( *made ) );
            if ( io.valueInitialized( _arena, [this]( TrampolineArena& arena )
            { return startRound( *_series, arena ); } ) == false )
                return;
        }
        io.end();
    }
} // namespace sw
