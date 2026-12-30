#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BeastHunt/Component/BeastHuntGameModeComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/BeastHunt/BeastHuntCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"

namespace sw
{
    namespace
    {
        constexpr StateFormatDesc kBeastHuntStateFormat{ "BHNT" };

        int32 nextWrappedIndex( int32 value, int32 count )
        {
            return count > 0 ? ( value + 1 ) % count : 0;
        }
    } // namespace

    BeastHuntGameModeComponent::BeastHuntGameModeComponent( GameObject& owner )
        : PreparedMatchGameModeComponent{ owner }
        , _pCatalog{}
        , _pLoot{}
        , _encounter{}
        , _build{}
        , _board{}
        , _camp{}
        , _command{}
        , _bBoard{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    BeastHuntGameModeComponent::~BeastHuntGameModeComponent() = default;

    bool BeastHuntGameModeComponent::startGame()
    {
        if ( followBoundCatalog( _pCatalog ) == false || loadRequired( _lootPath.path(), _pLoot ) == false )
            return false;
        const bool bComplete = _pCatalog->findMonster( _monster ) != nullptr && _pCatalog->getWeapons().empty() == false && _pCatalog->getLoadouts().empty() == false &&
                               _pCatalog->getMeals().empty() == false;
        if ( bComplete == false )
        {
            SW_LOG_ERROR_ID( "BeastHunt.IncompleteData", "[BeastHunt] 괴물 '%#' 이나 무기 · 장비 · 식사가 데이터에 없어 판을 열지 않는다", _monster.c_str() );
            return false;
        }
        _camp.reset( *_pCatalog ); // 저장이 없거나 거절되면 첫 야영지다
        if ( PlayerStatsSubsystem::openProgress( *this, _camp ) == false )
            return false;
        _encounter = BeastHuntEncounter{};
        _build     = BeastHuntBuild{};
        _board     = BeastHuntBoard{};
        _command   = BeastHuntCommand{};
        return true;
    }

    void BeastHuntGameModeComponent::cycleChoice( BeastHuntChoice choice )
    {
        if ( isPreparing() == false )
            return;
        switch ( choice )
        {
            case BeastHuntChoice::Weapon:
            {
                _build._weapon = nextWrappedIndex( _build._weapon, static_cast<int32>( _pCatalog->getWeapons().size() ) );
                break;
            }
            case BeastHuntChoice::Loadout:
            {
                _build._loadout = nextWrappedIndex( _build._loadout, static_cast<int32>( _pCatalog->getLoadouts().size() ) );
                break;
            }
            case BeastHuntChoice::Meal:
            {
                _build._meal = nextWrappedIndex( _build._meal, static_cast<int32>( _pCatalog->getMeals().size() ) );
                break;
            }
            case BeastHuntChoice::Allies:
            {
                _build._allies = nextWrappedIndex( _build._allies, _pCatalog->getRules()._maxAllies + 1 );
                break;
            }
        }
        getSoundQueue().queueEvent( _chooseSound );
    }

    void BeastHuntGameModeComponent::openBoard()
    {
        if ( isPreparing() == false )
            return;
        const bool bResume = _board.findDef() != nullptr && _board.getResult() == MatchResult::Ongoing;
        if ( bResume == false && _board.start( _pCatalog->getBoard() ) == false )
            return; // 이 사냥터에는 말판이 없다
        _bBoard = SW_TRUE;
        getSoundQueue().queueEvent( _chooseSound );
    }

    void BeastHuntGameModeComponent::moveBoardCursor( int32 stepX, int32 stepY )
    {
        if ( isBoardOpen() )
            _board.moveCursor( stepX, stepY );
    }

    void BeastHuntGameModeComponent::confirmBoard()
    {
        if ( isBoardOpen() == false )
            return;
        _board.confirm();
        getSoundQueue().queueEvent( _chooseSound );
    }

    void BeastHuntGameModeComponent::endBoardTurn()
    {
        if ( isBoardOpen() == false )
            return;
        _board.endTurn();
        getSoundQueue().queueEvent( _chooseSound );
    }

    bool BeastHuntGameModeComponent::startEncounter()
    {
        const BeastHuntMealDef& meal = _pCatalog->getMeals()[static_cast<size_t>( _build._meal )];
        if ( _camp.isMealReady( meal ) == false )
        {
            SW_LOG_INFO_ID( "BeastHunt.MealNotCooked", "[BeastHunt] 식사 '%#' 를 요리하지 않아 출발하지 않는다", meal._id.c_str() );
            return false;
        }
        _build._season   = _camp.findSeasonIndex( *_pCatalog );
        _build._mealTime = _camp.findMealTime( meal );
        if ( _encounter.start( *_pCatalog, *_pLoot, _monster, _build, getSeed() ) == false )
        {
            SW_LOG_ERROR_ID( "BeastHunt.HuntRefused", "[BeastHunt] 괴물 '%#' 사냥을 열지 못했다(데이터 확인)", _monster.c_str() );
            return false;
        }
        _command = BeastHuntCommand{};
        getSoundQueue().queueEvent( _roarSound );
        return true;
    }

    void BeastHuntGameModeComponent::cookMeal()
    {
        if ( isPreparing() == false )
            return;
        const BeastHuntMealDef& meal = _pCatalog->getMeals()[static_cast<size_t>( _build._meal )];
        if ( _camp.cook( meal ) == false )
        {
            SW_LOG_INFO_ID( "BeastHunt.CookRefused", "[BeastHunt] 식사 '%#' 는 요리할 것이 없거나 재료가 모자란다", meal._id.c_str() );
            return;
        }
        saveCamp();
        getSoundQueue().queueEvent( _chooseSound );
    }

    void BeastHuntGameModeComponent::saveCamp() const
    {
        PlayerStatsSubsystem::saveProgress( *this, _camp );
    }

    int32 BeastHuntGameModeComponent::countRoars() const
    {
        return _encounter.getRageCount() + _encounter.getFlees() + _encounter.getTurfWars();
    }

    void BeastHuntGameModeComponent::updateEncounter( GameSeconds frameTime )
    {
        const float32 quarryHealth = _encounter.getMonsterHealth().getHealth();
        const float32 hunterHealth = _encounter.getHunterHealth().getHealth();
        const int32   roarCount    = countRoars();
        _encounter.setPacified( isBotHeld() ); // 개발 명령 `gamemode.holdbots` — 괴물을 세워 둔다
        _encounter.update( frameTime, isAutoPlayOn() ? _encounter.makeBotCommand() : _command );
        // 누름은 한 걸음에만 쓴다(이동은 다음 입력까지 유지)
        const float2 move   = _command._move;
        const bool   bFocus = _command._bFocus;
        _command            = BeastHuntCommand{};
        _command._move      = move;
        _command._bFocus    = bFocus;
        settle( quarryHealth, hunterHealth, roarCount );
    }

    void BeastHuntGameModeComponent::settle( float32 quarryHealth, float32 hunterHealth, int32 roarCount )
    {
        const BeastHuntPhase stage = _encounter.getPhase();
        if ( _encounter.getMonsterHealth().getHealth() < quarryHealth )
            getSoundQueue().queueEvent( _hitSound );
        if ( _encounter.getHunterHealth().getHealth() < hunterHealth )
            getSoundQueue().queueEvent( _hurtSound );
        if ( countRoars() > roarCount )
            getSoundQueue().queueEvent( _roarSound );
        // 걸음 밖에서(개발 명령) 끝난 사냥도 여기서 끝낸다. 끝난 판은 `updateEncounter` 가 다시 돌지 않는다
        const bool bWon = stage == BeastHuntPhase::Slain || stage == BeastHuntPhase::Captured;
        if ( bWon == false && stage != BeastHuntPhase::Failed )
            return;
        _camp.settleHunt( *_pCatalog, *_pLoot, _pCatalog->getMeals()[static_cast<size_t>( _build._meal )], _encounter.getMealTimeLeft(), _encounter.getHaul(), bWon, getSeed() );
        saveCamp();
        SW_LOG_INFO_ID( "BeastHunt.Result", "[BeastHunt] 단계 %# · 전리품 %# · 쓰러짐 %#", static_cast<int32>( stage ), static_cast<int32>( _encounter.getHaul().size() ), _encounter.getFaints() );
        finishMatch( bWon ? MatchResult::Win : MatchResult::Lose );
    }

    void BeastHuntGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( kBeastHuntStateFormat );
        if ( io.isOk() == false )
            return;
        io.reflected( _encounter );
        io.value( _build._weapon );
        io.value( _build._loadout );
        io.value( _build._meal );
        io.value( _build._allies );
        io.reflected( _board );
        io.end();
        const bool bLoaded = io.isReading() && io.isOk();
        if ( bLoaded == false )
            return;
        const auto isInside = []( int32 index, size_t count )
        { return 0 <= index && static_cast<size_t>( index ) < count; };
        const bool bGear = isInside( _build._weapon, _pCatalog->getWeapons().size() ) && isInside( _build._loadout, _pCatalog->getLoadouts().size() );
        if ( bGear == false || isInside( _build._meal, _pCatalog->getMeals().size() ) == false )
        {
            SW_LOG_ERROR_ID( "BeastHunt.BuildRejected", "[BeastHunt] 저장한 준비가 지금 데이터와 맞지 않아 버린다" );
            io.fail();
            return;
        }
        if ( isEncounterOpen() && _encounter.bind( *_pCatalog, *_pLoot ) == false )
        {
            SW_LOG_ERROR_ID( "BeastHunt.StateRejected", "[BeastHunt] 저장한 판이 지금 데이터와 맞지 않아 버린다" );
            io.fail();
            return;
        }
        if ( _bBoard == SW_TRUE && _board.bind( _pCatalog->getBoard() ) == false )
        {
            SW_LOG_ERROR_ID( "BeastHunt.BoardRejected", "[BeastHunt] 저장한 말판이 지금 데이터와 맞지 않아 버린다" );
            io.fail();
        }
    }
} // namespace sw
