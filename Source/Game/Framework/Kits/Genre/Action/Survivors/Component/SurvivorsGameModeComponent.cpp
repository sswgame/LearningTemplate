#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/Survivors/Component/SurvivorsGameModeComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunAccountProgress.h"

namespace sw
{
    namespace
    {
        struct SurvivorsGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "SVRN" };
            static constexpr Duration        kAutoPlayTurn = Duration::fromSeconds( 4 ); ///< 자동 플레이가 한 바퀴 도는 시간
        };
    } // namespace

    SurvivorsGameModeComponent::SurvivorsGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _pCatalog{}
        , _run{}
        , _move{}
        , _bReady{ SW_FALSE }
        , _bKeepProgress{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    SurvivorsGameModeComponent::~SurvivorsGameModeComponent() = default;

    bool SurvivorsGameModeComponent::startGame()
    {
        _bReady = SW_FALSE;
        _move   = float2{};
        if ( acquireBoundCatalog( _pCatalog ) == false )
            return false;
        if ( PlayerStatsSubsystem::findProgressFileName( *this ).empty() )
            return false; // 계정 진행을 남기는 판이라 진행 파일 이름 없이는 열지 않는다(까닭은 위 함수가 남겼다)
        if ( _run.initialize( *_pCatalog, _rules, _seed ) == false )
            return false;
        openProgress();
        _bReady = SW_TRUE;
        _autoPlayTimer.start( _autoPlayInterval );
        return true;
    }

    const RunUpgradeDef* SurvivorsGameModeComponent::findChoiceDef( int32 slot ) const
    {
        if ( hasRun() == false )
            return nullptr;
        const hashed_string* pID = VectorUtil::findAt( _run.getChoices(), slot );
        return pID != nullptr ? _pCatalog->find( *pID ) : nullptr;
    }

    string SurvivorsGameModeComponent::findSlotLabel( int32 slot ) const
    {
        const RunUpgradeDef* pDef = findChoiceDef( slot );
        if ( pDef != nullptr && pDef->_name.empty() == false )
            return pDef->_name;
        const hashed_string* pID = hasRun() ? VectorUtil::findAt( _run.getChoices(), slot ) : nullptr;
        return pID != nullptr ? string( pID->c_str() ) : string{};
    }

    string SurvivorsGameModeComponent::findDialogueLine() const
    {
        const bool             bFallen = hasRun() && _run.getPhase() == SurvivorsPhase::Fallen;
        const RunDialogueLine* pLine   = bFallen ? _pCatalog->findDeathDialogue( _run.getDeathCount() ) : nullptr;
        return pLine != nullptr ? pLine->_text : string{};
    }

    optional<SurvivorsPhase> SurvivorsGameModeComponent::findPhase() const
    {
        if ( hasRun() == false )
            return nullopt;
        return optional<SurvivorsPhase>{ _run.getPhase() };
    }

    optional<int32> SurvivorsGameModeComponent::findLevel() const
    {
        if ( hasRun() == false )
            return nullopt;
        return optional<int32>{ _run.getLevel() };
    }

    optional<int32> SurvivorsGameModeComponent::findKillCount() const
    {
        if ( hasRun() == false )
            return nullopt;
        return optional<int32>{ _run.getKillCount() };
    }

    optional<int32> SurvivorsGameModeComponent::findEnemyCount() const
    {
        if ( hasRun() == false )
            return nullopt;
        return optional<int32>{ _run.getEnemyCount() };
    }

    optional<int32> SurvivorsGameModeComponent::findDeathCount() const
    {
        if ( hasRun() == false )
            return nullopt;
        return optional<int32>{ _run.getDeathCount() };
    }

    optional<int32> SurvivorsGameModeComponent::findKeepsakeRank() const
    {
        if ( hasRun() == false )
            return nullopt;
        return optional<int32>{ _run.getKeepsakeRank() };
    }

    optional<int32> SurvivorsGameModeComponent::findGold() const
    {
        if ( hasRun() == false )
            return nullopt;
        return optional<int32>{ _run.getGold() };
    }

    void SurvivorsGameModeComponent::grantGold( int32 amount )
    {
        if ( hasRun() == false )
            return;
        _run.addGold( amount );
        saveProgress();
    }

    optional<int32> SurvivorsGameModeComponent::findChoiceCount() const
    {
        if ( hasRun() == false )
            return nullopt;
        return optional<int32>{ static_cast<int32>( _run.getChoices().size() ) };
    }

    bool SurvivorsGameModeComponent::choose( int32 slot )
    {
        const bool bReady = isAwaitingCommand() && hasRun();
        if ( bReady == false )
            return false;
        const SurvivorsPhase before = _run.getPhase();
        if ( _run.choose( *_pCatalog, _rules, slot ) == false )
        {
            getSoundQueue().queueEvent( _refusedSound );
            return false;
        }
        getSoundQueue().queueEvent( _chooseSound );
        settle( before );
        if ( before == SurvivorsPhase::Prepare )
            saveProgress(); // 산 강화 · 건 조건 · 장신구
        return true;
    }

    bool SurvivorsGameModeComponent::reroll()
    {
        const bool bReady = isAwaitingCommand() && hasRun();
        return bReady && _run.reroll( *_pCatalog );
    }

    bool SurvivorsGameModeComponent::banish( int32 slot )
    {
        const bool bReady = isAwaitingCommand() && hasRun();
        return bReady && _run.banish( *_pCatalog, slot );
    }

    void SurvivorsGameModeComponent::settle( SurvivorsPhase before )
    {
        const SurvivorsPhase phase = _run.getPhase();
        if ( phase == before )
            return;
        if ( phase == SurvivorsPhase::LevelUp )
            getSoundQueue().queueEvent( _levelUpSound );
        if ( phase == SurvivorsPhase::Fallen )
        {
            const RunDialogueLine* pLine = _pCatalog->findDeathDialogue( _run.getDeathCount() );
            SW_LOG_INFO_ID( "Survivors.Fallen", "[Survivors] death %# at level %# with %# kills and %# gold: %#", _run.getDeathCount(), _run.getLevel(), _run.getKillCount(), _run.getGold(),
                            pLine != nullptr ? pLine->_text.c_str() : "" );
        }
        if ( phase == SurvivorsPhase::Victory )
            finishMatch( MatchResult::Win );
        if ( phase == SurvivorsPhase::Fallen || phase == SurvivorsPhase::Victory )
            saveProgress();
    }

    void SurvivorsGameModeComponent::openProgress()
    {
        RunAccountProgress progress;
        _bKeepProgress = progress.load( *_pCatalog, *this ) ? SW_TRUE : SW_FALSE;
        _run.applyProgress( *_pCatalog, progress );
    }

    void SurvivorsGameModeComponent::saveProgress() const
    {
        if ( _bKeepProgress == SW_TRUE )
            _run.captureProgress().save( *this );
    }

    void SurvivorsGameModeComponent::resetProgress()
    {
        if ( hasRun() == false || _run.initialize( *_pCatalog, _rules, _seed ) == false )
            return;
        _bKeepProgress                     = SW_TRUE;
        PlayerStatsSubsystem* const pStats = game::findSubsystem<PlayerStatsSubsystem>();
        if ( pStats != nullptr )
            pStats->discardRefusedProgress( *this ); // 일부러 비웠으니 읽지 못한 파일도 덮는다
        saveProgress();
    }

    void SurvivorsGameModeComponent::reloadProgress()
    {
        if ( hasRun() == false || _run.initialize( *_pCatalog, _rules, _seed ) == false )
            return;
        openProgress();
    }

    optional<int32> SurvivorsGameModeComponent::findHeat() const
    {
        if ( hasRun() == false )
            return nullopt;
        return optional<int32>{ _run.getHeat( *_pCatalog ) };
    }

    optional<float32> SurvivorsGameModeComponent::findPlayerHealth() const
    {
        if ( hasRun() == false )
            return nullopt;
        return optional<float32>{ _run.getPlayerHP() };
    }

    optional<float32> SurvivorsGameModeComponent::findEnemyHealth() const
    {
        if ( hasRun() == false || _run.getEnemies().empty() )
            return nullopt;
        return optional<float32>{ _run.getEnemies().front()._hp };
    }

    optional<int32> SurvivorsGameModeComponent::findFloor() const
    {
        if ( hasRun() == false )
            return nullopt;
        return optional<int32>{ _run.getFloor() };
    }

    optional<hashed_string> SurvivorsGameModeComponent::findNodeType() const
    {
        if ( hasRun() == false )
            return nullopt;
        return optional<hashed_string>{ _run.getNodeType() };
    }

    optional<int32> SurvivorsGameModeComponent::findRerollCount() const
    {
        if ( hasRun() == false )
            return nullopt;
        return optional<int32>{ _run.getRerollLeft() };
    }

    optional<int32> SurvivorsGameModeComponent::findBanishCount() const
    {
        if ( hasRun() == false )
            return nullopt;
        return optional<int32>{ _run.getBanishLeft() };
    }

    optional<int32> SurvivorsGameModeComponent::findRank( const hashed_string& upgradeID ) const
    {
        if ( hasRun() == false )
            return nullopt;
        return optional<int32>{ _run.getBuild().getRank( upgradeID ) };
    }

    bool SurvivorsGameModeComponent::devSetSeed( int32 seed )
    {
        if ( hasRun() == false || seed <= 0 )
            return false;
        _seed = static_cast<uint32>( seed );
        reloadProgress();
        return true;
    }

    bool SurvivorsGameModeComponent::devTake( const hashed_string& upgradeID, int32 rankCount )
    {
        return hasRun() && _run.takeUpgrade( *_pCatalog, _rules, upgradeID, rankCount );
    }

    bool SurvivorsGameModeComponent::devEndSegment()
    {
        return hasRun() && _run.skipSegment( _rules );
    }

    bool SurvivorsGameModeComponent::devHurt( float32 damage )
    {
        return hasRun() && _run.hurtPlayer( damage );
    }

    bool SurvivorsGameModeComponent::devSpawn( int32 count, float32 distance )
    {
        if ( hasRun() == false || count <= 0 )
            return false;
        const float2 player = _run.getPlayerPosition();
        for ( int32 index = 0; index < count; ++index )
        {
            const float32 angle = MathUtil::kTwoPi * static_cast<float32>( index ) / static_cast<float32>( count );
            const float2  position{ player._x + MathUtil::cos( angle ) * distance, player._y + MathUtil::sin( angle ) * distance };
            if ( _run.spawnEnemy( _rules, position, false ) == false )
                return false;
        }
        return true;
    }

    void SurvivorsGameModeComponent::stepAutoPlay( GameSeconds frameTime )
    {
        if ( _run.getPhase() == SurvivorsPhase::Playing )
        {
            // 원을 그리며 돈다(보석이 떨어진 자리를 다시 지난다).
            const float32 angle = MathUtil::kTwoPi * _run.getElapsed() / SurvivorsGameModeComponentInternal::kAutoPlayTurn.toSecondsFloat32();
            _move               = float2{ MathUtil::cos( angle ), MathUtil::sin( angle ) };
            return;
        }
        if ( _autoPlayTimer.updateRepeat( frameTime, _autoPlayInterval, true ) )
            (void)_run.choose( *_pCatalog, _rules, 0 );
    }

    void SurvivorsGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        if ( hasRun() == false )
            return;
        const SurvivorsPhase before = _run.getPhase();
        if ( isAutoPlayOn() )
            stepAutoPlay( frameTime );
        _run.update( *_pCatalog, _rules, frameTime.count(), _move );
        settle( before );
    }

    void SurvivorsGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( SurvivorsGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 사본에 읽고 끝까지 맞을 때만 갈아 끼운다.
        SurvivorsRun staged = _run;
        io.value( staged );
        io.end();
        if ( io.isReading() && io.isOk() )
            _run = std::move( staged );
    }
} // namespace sw
