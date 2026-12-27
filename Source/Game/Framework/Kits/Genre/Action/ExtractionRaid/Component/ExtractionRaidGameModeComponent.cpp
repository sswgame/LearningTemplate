#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ExtractionRaid/Component/ExtractionRaidGameModeComponent.h"

#include "Core/Base/Duration.h"
#include "Core/Log/Logger.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/ExtractionRaid/ExtractionRaidCatalog.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"

namespace sw
{
    namespace
    {
        struct ExtractionRaidGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "XRGM" };
        };
    } // namespace

    ExtractionRaidGameModeComponent::ExtractionRaidGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _pCatalog{}
        , _pItemCatalog{}
        , _run{}
        , _command{}
        , _bKeepStashFile{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    ExtractionRaidGameModeComponent::~ExtractionRaidGameModeComponent() = default;

    optional<ExtractionRaidRun> ExtractionRaidGameModeComponent::makeEmptyRun() const
    {
        return ExtractionRaidRun::make( *_pCatalog, ExtractionRaidStash{ *_pItemCatalog, _pCatalog->getRules() }, _seed );
    }

    bool ExtractionRaidGameModeComponent::startGame()
    {
        _run.reset(); // 다시 여는 판이 앞 판의 상태를 쥐지 않게 먼저 비운다. 열지 못하면 열리지 않은 채로 남는다
        if ( acquireBoundCatalog( _pCatalog ) == false || acquireRequired( _itemDataPath, _pItemCatalog ) == false )
            return false;
        if ( PlayerStatsSubsystem::findProgressFileName( *this ).empty() )
            return false; // 보관함을 남기는 판이라 진행 파일 이름 없이는 열지 않는다(까닭은 위 함수가 남겼다)
        // 보관함은 판을 넘어 남는다. 읽은 보관함으로 판을 열고, 읽지 못한 파일이면 빈 보관함으로 열되 그 파일은 덮지 않는다.
        ExtractionRaidStash stash{ *_pItemCatalog, _pCatalog->getRules() };
        _bKeepStashFile                 = stash.load( *this ) ? SW_TRUE : SW_FALSE;
        optional<ExtractionRaidRun> run = ExtractionRaidRun::make( *_pCatalog, std::move( stash ), _seed );
        if ( run.has_value() == false )
            return false;
        _run.emplace( std::move( *run ) );
        _command = ExtractionRaidCommand{};
        return true;
    }

    void ExtractionRaidGameModeComponent::saveStash() const
    {
        if ( _bKeepStashFile == SW_TRUE )
            getRun().getStash().save( *this );
    }

    void ExtractionRaidGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        ExtractionRaidRun&        run           = requireRun();
        const ExtractionRaidPhase phaseBefore   = run.getPhase();
        const float32             healthBefore  = run.getPlayer()._health.getHealth();
        const int32               shotsBefore   = run.getShotCount();
        const int32               carriedBefore = run.getStash().countCarriedItems();
        run.update( frameTime, isAutoPlayOn() ? run.makeBotCommand( frameTime ) : _command );
        // 누름은 한 걸음에만 쓴다(이동은 다음 입력까지 유지)
        const float2 move = _command._move;
        _command          = ExtractionRaidCommand{};
        _command._move    = move;

        if ( run.getShotCount() > shotsBefore )
            getSoundQueue().queueEvent( _fireSound );
        if ( run.getPlayer()._health.getHealth() < healthBefore )
            getSoundQueue().queueEvent( _hurtSound );
        const ExtractionRaidPhase phase = run.getPhase();
        if ( phase == ExtractionRaidPhase::Raid && run.getStash().countCarriedItems() > carriedBefore ) // 끼고 벗는 걸음은 든 수가 같아 울리지 않는다
            getSoundQueue().queueEvent( _lootSound );
        if ( phase == phaseBefore )
            return;
        // 판 안에서는 저장하지 않는다. 보관함 파일은 가방이 보관함을 떠난 걸음(출격)과 정산이 끝난 걸음에만 쓴다.
        saveStash();
        if ( phase != ExtractionRaidPhase::Settled )
        {
            SW_LOG_INFO_ID( "ExtractionRaid.Deployed", "[ExtractionRaid] 기지를 나섰다 - 가방 %# 개, 보관함 %# 개", run.getStash().countBagItems(), run.getStash().countVaultItems() );
            return;
        }
        const ExtractionRaidSettlement& settlement = run.getSettlement();
        SW_LOG_INFO_ID( "ExtractionRaid.Settled", "[ExtractionRaid] 결과 %# - 보관 %# 개(값 %#), 잃음 %# 개", static_cast<int32>( run.getResult() ), settlement._keptCount, settlement._keptValue,
                        settlement._lostCount );
        finishMatch( run.getResult() == ExtractionRaidResult::Extracted ? MatchResult::Win : MatchResult::Lose );
    }

    optional<float32> ExtractionRaidGameModeComponent::findPlayerHealth() const
    {
        return _run.transform( []( const ExtractionRaidRun& run )
        { return run.getPlayer()._health.getHealth(); } );
    }

    optional<float32> ExtractionRaidGameModeComponent::findPlayerX() const
    {
        return _run.transform( []( const ExtractionRaidRun& run )
        { return run.getPosition()._x; } );
    }

    optional<float32> ExtractionRaidGameModeComponent::findPlayerZ() const
    {
        return _run.transform( []( const ExtractionRaidRun& run )
        { return run.getPosition()._y; } );
    }

    optional<int32> ExtractionRaidGameModeComponent::findBleedCount() const
    {
        return _run.transform( []( const ExtractionRaidRun& run )
        { return run.getPlayer()._bleedCount; } );
    }

    optional<int32> ExtractionRaidGameModeComponent::findBagItemCount() const
    {
        return _run.transform( []( const ExtractionRaidRun& run )
        { return run.getStash().countBagItems(); } );
    }

    optional<int32> ExtractionRaidGameModeComponent::findStashItemCount() const
    {
        return _run.transform( []( const ExtractionRaidRun& run )
        { return run.getStash().countVaultItems(); } );
    }

    optional<int32> ExtractionRaidGameModeComponent::findKeptItemCount() const
    {
        return _run.transform( []( const ExtractionRaidRun& run )
        { return run.getSettlement()._keptCount; } );
    }

    optional<int32> ExtractionRaidGameModeComponent::findLostItemCount() const
    {
        return _run.transform( []( const ExtractionRaidRun& run )
        { return run.getSettlement()._lostCount; } );
    }

    void ExtractionRaidGameModeComponent::placePlayer( float32 x, float32 z )
    {
        if ( isMatchInProgress() )
            requireRun().placePlayer( float2{ x, z } );
    }

    void ExtractionRaidGameModeComponent::facePlayer( float32 x, float32 z )
    {
        if ( isMatchInProgress() )
            requireRun().facePlayer( float2{ x, z } );
    }

    void ExtractionRaidGameModeComponent::setPacified( int32 bPacified )
    {
        if ( isMatchInProgress() )
            requireRun().setPacified( bPacified != 0 );
    }

    void ExtractionRaidGameModeComponent::hurtPlayer( int32 damage )
    {
        if ( isMatchInProgress() )
            requireRun().hurtPlayer( static_cast<float32>( damage ) );
    }

    void ExtractionRaidGameModeComponent::setRaidClock( int32 remainingSeconds )
    {
        if ( isMatchInProgress() && remainingSeconds > 0 )
            requireRun().setRaidClock( Duration::fromSeconds( remainingSeconds ) );
    }

    void ExtractionRaidGameModeComponent::resetStash()
    {
        if ( isMatchInProgress() == false )
            return;
        optional<ExtractionRaidRun> run = makeEmptyRun();
        if ( run.has_value() == false )
            return;
        _run.emplace( std::move( *run ) );
        _bKeepStashFile                    = SW_TRUE; // 일부러 비웠으니 읽지 못한 파일도 덮는다
        PlayerStatsSubsystem* const pStats = game::findSubsystem<PlayerStatsSubsystem>();
        if ( pStats != nullptr )
            pStats->discardRefusedProgress( *this );
        saveStash();
    }

    void ExtractionRaidGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( ExtractionRaidGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 열린 판(`_run`)만 쓰고 읽는다. 읽을 때는 같은 카탈로그로 새로 만든 판에 읽어 끝까지 맞을 때만 갈아 끼운다.
        if ( io.validateFilled( _run ) == false )
            return;
        if ( io.optionalValue( _run, [this]()
        { return makeEmptyRun(); } ) == false )
            return;
        io.end();
    }
} // namespace sw
