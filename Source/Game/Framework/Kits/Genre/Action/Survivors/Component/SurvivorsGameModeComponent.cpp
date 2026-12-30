#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/Survivors/Component/SurvivorsGameModeComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunAccountProgress.h"

namespace sw
{
    namespace
    {
        constexpr StateFormatDesc kSurvivorsGameModeStateFormat{ "SVRN" };
        constexpr Duration        kAutoPlayTurn = Duration::fromSeconds( 4 ); ///< 자동 플레이가 한 바퀴 도는 시간
    } // namespace

    SurvivorsGameModeComponent::SurvivorsGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _pCatalog{}
        , _run{}
        , _move{}
    {
    }

    SurvivorsGameModeComponent::~SurvivorsGameModeComponent() = default;

    bool SurvivorsGameModeComponent::startGame()
    {
        _move = float2{};
        if ( followBoundCatalog( _pCatalog ) == false )
            return false;
        return _run.initialize( *_pCatalog, _rules, getSeed() ) && openProgress();
    }

    const RunUpgradeDef* SurvivorsGameModeComponent::findChoiceDef( int32 slot ) const
    {
        if ( isStarted() == false )
            return nullptr;
        const hashed_string* pID = VectorUtil::findAt( _run.getChoices(), slot );
        return pID != nullptr ? _pCatalog->find( *pID ) : nullptr;
    }

    string SurvivorsGameModeComponent::findSlotLabel( int32 slot ) const
    {
        const RunUpgradeDef* pDef = findChoiceDef( slot );
        if ( pDef != nullptr && pDef->_name.empty() == false )
            return pDef->_name;
        const hashed_string* pID = isStarted() ? VectorUtil::findAt( _run.getChoices(), slot ) : nullptr;
        return pID != nullptr ? string( pID->c_str() ) : string{};
    }

    string SurvivorsGameModeComponent::findDialogueLine() const
    {
        const bool             bFallen = isStarted() && _run.getPhase() == SurvivorsPhase::Fallen;
        const RunDialogueLine* pLine   = bFallen ? _pCatalog->findDeathDialogue( _run.getDeathCount() ) : nullptr;
        return pLine != nullptr ? pLine->_text : string{};
    }

    bool SurvivorsGameModeComponent::choose( int32 slot )
    {
        if ( isAwaitingPlayerCommand() == false )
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
        return isAwaitingPlayerCommand() && _run.reroll( *_pCatalog );
    }

    bool SurvivorsGameModeComponent::banish( int32 slot )
    {
        return isAwaitingPlayerCommand() && _run.banish( *_pCatalog, slot );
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

    bool SurvivorsGameModeComponent::openProgress()
    {
        RunAccountProgress progress;
        if ( progress.open( *_pCatalog, *this ) == false )
            return false;
        _run.applyProgress( *_pCatalog, progress );
        return true;
    }

    void SurvivorsGameModeComponent::saveProgress() const
    {
        PlayerStatsSubsystem::saveProgress( *this, _run.captureProgress() );
    }

    void SurvivorsGameModeComponent::stepAutoPlay( GameSeconds frameTime )
    {
        if ( _run.getPhase() == SurvivorsPhase::Playing )
        {
            // 원을 그리며 돈다(보석이 떨어진 자리를 다시 지난다).
            const float32 angle = MathUtil::kTwoPi * _run.getElapsed() / kAutoPlayTurn.toSecondsFloat32();
            _move               = float2{ MathUtil::cos( angle ), MathUtil::sin( angle ) };
            return;
        }
        if ( consumeAutoPlayStep( frameTime ) )
            (void)_run.choose( *_pCatalog, _rules, 0 );
    }

    void SurvivorsGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        const SurvivorsPhase before = _run.getPhase();
        if ( isAutoPlayOn() )
            stepAutoPlay( frameTime );
        _run.update( *_pCatalog, _rules, frameTime.count(), _move );
        settle( before );
    }

    void SurvivorsGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( kSurvivorsGameModeStateFormat );
        if ( io.isOk() == false )
            return;
        io.value( _run );
        io.end();
    }
} // namespace sw
