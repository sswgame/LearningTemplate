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
        struct BeastHuntGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "BHNT" };
            static constexpr float32         kPercent = 100.0f;

            static int32 next( int32 value, int32 count ) { return count > 0 ? ( value + 1 ) % count : 0; }
        };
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
        using Internal = BeastHuntGameModeComponentInternal;

        if ( isPreparing() == false )
            return;
        switch ( choice )
        {
            case BeastHuntChoice::Weapon:
            {
                _build._weapon = Internal::next( _build._weapon, static_cast<int32>( _pCatalog->getWeapons().size() ) );
                break;
            }
            case BeastHuntChoice::Loadout:
            {
                _build._loadout = Internal::next( _build._loadout, static_cast<int32>( _pCatalog->getLoadouts().size() ) );
                break;
            }
            case BeastHuntChoice::Meal:
            {
                _build._meal = Internal::next( _build._meal, static_cast<int32>( _pCatalog->getMeals().size() ) );
                break;
            }
            case BeastHuntChoice::Allies:
            {
                _build._allies = Internal::next( _build._allies, _pCatalog->getRules()._maxAllies + 1 );
                break;
            }
        }
        getSoundQueue().queueEvent( _chooseSound );
    }

    void BeastHuntGameModeComponent::openBoard()
    {
        if ( isPreparing() == false )
            return;
        const bool bResume = _board.findDef() != nullptr && _board.getResult() == BeastHuntBoardResult::Playing;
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

    void BeastHuntGameModeComponent::placeHunterByMonster( int32 bBehind )
    {
        if ( isEncounterOpen() )
            _encounter.placeHunter( bBehind != 0 ? HitZone::Back : HitZone::Front );
    }

    void BeastHuntGameModeComponent::weakenMonster( int32 percent )
    {
        if ( isEncounterOpen() )
            _encounter.weaken( static_cast<float32>( percent ) / BeastHuntGameModeComponentInternal::kPercent );
    }

    void BeastHuntGameModeComponent::placeMonster( int32 x, int32 z )
    {
        if ( isEncounterOpen() )
            _encounter.placeQuarry( float2{ static_cast<float32>( x ), static_cast<float32>( z ) } );
    }

    void BeastHuntGameModeComponent::hurtHunter( float32 damage )
    {
        if ( isEncounterOpen() == false )
            return;
        const float32 hunterHealth = _encounter.getHunterHealth().getHealth();
        _encounter.hurtHunter( damage );
        settle( _encounter.getMonsterHealth().getHealth(), hunterHealth, countRoars() );
    }

    bool BeastHuntGameModeComponent::chooseSeason( int32 season )
    {
        if ( isPreparing() == false )
            return false;
        const bool bInRange = 0 <= season && season < static_cast<int32>( _pCatalog->getSeasons().size() );
        if ( bInRange )
            _camp.setHuntCount( season );
        return bInRange;
    }

    optional<int32> BeastHuntGameModeComponent::findPotionCount() const
    {
        return isEncounterOpen() ? optional<int32>{ _encounter.getPotions() } : nullopt;
    }

    optional<float32> BeastHuntGameModeComponent::findSlowRemaining() const
    {
        return isEncounterOpen() ? optional<float32>{ _encounter.getSlowRemaining() } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findSeason() const
    {
        return isStarted() ? optional<int32>{ _camp.findSeasonIndex( *_pCatalog ) } : nullopt;
    }

    optional<BeastHuntBoardResult> BeastHuntGameModeComponent::findBoardResult() const
    {
        return isBoardOpen() ? optional<BeastHuntBoardResult>{ _board.getResult() } : nullopt;
    }

    optional<BeastHuntPhase> BeastHuntGameModeComponent::findStage() const
    {
        return isEncounterOpen() ? optional<BeastHuntPhase>{ _encounter.getPhase() } : nullopt;
    }

    optional<BeastHuntMonsterState> BeastHuntGameModeComponent::findMood() const
    {
        return isEncounterOpen() ? optional<BeastHuntMonsterState>{ _encounter.getMonsterState() } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findWeaponIndex() const
    {
        return isStarted() ? optional<int32>{ _build._weapon } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findLoadoutIndex() const
    {
        return isStarted() ? optional<int32>{ _build._loadout } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findMealIndex() const
    {
        return isStarted() ? optional<int32>{ _build._meal } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findMembers() const
    {
        return isStarted() ? optional<int32>{ _build._allies + 1 } : nullopt;
    }

    optional<float32> BeastHuntGameModeComponent::findMonsterMaxHealth() const
    {
        return isEncounterOpen() ? optional<float32>{ _encounter.getMonsterHealth().getSettings()._maxHealth } : nullopt;
    }

    optional<float32> BeastHuntGameModeComponent::findMonsterHealth() const
    {
        return isEncounterOpen() ? optional<float32>{ _encounter.getMonsterHealth().getHealthRatio() } : nullopt;
    }

    optional<float32> BeastHuntGameModeComponent::findHunterMaxHealth() const
    {
        return isEncounterOpen() ? optional<float32>{ _encounter.getHunterHealth().getSettings()._maxHealth } : nullopt;
    }

    optional<float32> BeastHuntGameModeComponent::findHunterHealth() const
    {
        return isEncounterOpen() ? optional<float32>{ _encounter.getHunterHealth().getHealthRatio() } : nullopt;
    }

    optional<float32> BeastHuntGameModeComponent::findAttackBonus() const
    {
        return isEncounterOpen() ? optional<float32>{ _encounter.getEffects()._attack } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findSharpness() const
    {
        return isEncounterOpen() ? optional<int32>{ _encounter.getSharpness() } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findAmmo() const
    {
        return isEncounterOpen() ? optional<int32>{ _encounter.getAmmo() } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findReloadCount() const
    {
        return isEncounterOpen() ? optional<int32>{ _encounter.getReloadCount() } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findSharpenCount() const
    {
        return isEncounterOpen() ? optional<int32>{ _encounter.getSharpenCount() } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findBounceCount() const
    {
        return isEncounterOpen() ? optional<int32>{ _encounter.getBounces() } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findBrokenCount() const
    {
        return isEncounterOpen() ? optional<int32>{ _encounter.countBrokenParts() } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findSeveredCount() const
    {
        return isEncounterOpen() ? optional<int32>{ _encounter.countSeveredParts() } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findWoundBurstCount() const
    {
        return isEncounterOpen() ? optional<int32>{ _encounter.getWoundBursts() } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findToppleCount() const
    {
        return isEncounterOpen() ? optional<int32>{ _encounter.getTopples() } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findTrapCatchCount() const
    {
        return isEncounterOpen() ? optional<int32>{ _encounter.getTrapCatches() } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findTurfWarCount() const
    {
        return isEncounterOpen() ? optional<int32>{ _encounter.getTurfWars() } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findFleeCount() const
    {
        return isEncounterOpen() ? optional<int32>{ _encounter.getFlees() } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findSleepCount() const
    {
        return isEncounterOpen() ? optional<int32>{ _encounter.getSleeps() } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findRageCount() const
    {
        return isEncounterOpen() ? optional<int32>{ _encounter.getRageCount() } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findFaintCount() const
    {
        return isEncounterOpen() ? optional<int32>{ _encounter.getFaints() } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findCarveCount() const
    {
        return isEncounterOpen() ? optional<int32>{ _encounter.getCarveCount() } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findHaulCount() const
    {
        return isEncounterOpen() ? optional<int32>{ static_cast<int32>( _encounter.getHaul().size() ) } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findAlerted() const
    {
        return isEncounterOpen() ? optional<int32>{ _encounter.isAlerted() ? 1 : 0 } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findScanCount() const
    {
        return isEncounterOpen() ? optional<int32>{ _encounter.getScanCount() } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findWireTriggerCount() const
    {
        return isEncounterOpen() ? optional<int32>{ _encounter.getWireTriggers() } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findHeavyAmmo() const
    {
        return isEncounterOpen() ? optional<int32>{ _encounter.getHeavyAmmo() } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findHeavyShotCount() const
    {
        return isEncounterOpen() ? optional<int32>{ _encounter.getHeavyShots() } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findElementProcCount() const
    {
        return isEncounterOpen() ? optional<int32>{ _encounter.getElementProcs() } : nullopt;
    }

    optional<float32> BeastHuntGameModeComponent::findElementThreshold() const
    {
        return isEncounterOpen() ? optional<float32>{ _encounter.getElementThreshold() } : nullopt;
    }

    optional<float32> BeastHuntGameModeComponent::findStunRemaining() const
    {
        return isEncounterOpen() ? optional<float32>{ _encounter.getStunRemaining() } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findDiving() const
    {
        return isEncounterOpen() ? optional<int32>{ _encounter.isDiving() ? 1 : 0 } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findGlideCount() const
    {
        return isEncounterOpen() ? optional<int32>{ _encounter.getGlideCount() } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findBoardOpen() const
    {
        return isStarted() ? optional<int32>{ isBoardOpen() ? 1 : 0 } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findBoardCursor() const
    {
        return isBoardOpen() ? optional<int32>{ _board.getCursorY() * _pCatalog->getBoard()._size + _board.getCursorX() } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findBoardSelected() const
    {
        return isBoardOpen() ? optional<int32>{ _board.findSelected().has_value() ? 1 : 0 } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findBoardTurnCount() const
    {
        return isBoardOpen() ? optional<int32>{ _board.getTurnCount() } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findFocusing() const
    {
        return isEncounterOpen() ? optional<int32>{ _encounter.isFocusing() ? 1 : 0 } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findOpenWoundCount() const
    {
        return isEncounterOpen() ? optional<int32>{ _encounter.countOpenWound() } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findHuntCount() const
    {
        return isStarted() ? optional<int32>{ _camp.getHuntCount() } : nullopt;
    }

    optional<int32> BeastHuntGameModeComponent::findMealReady() const
    {
        if ( isStarted() == false )
            return nullopt;
        return _camp.isMealReady( _pCatalog->getMeals()[static_cast<size_t>( _build._meal )] ) ? 1 : 0;
    }

    void BeastHuntGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( BeastHuntGameModeComponentInternal::kStateFormat );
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
