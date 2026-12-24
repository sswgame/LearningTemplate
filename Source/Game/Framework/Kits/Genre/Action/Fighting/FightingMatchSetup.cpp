#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/Fighting/FightingMatchSetup.h"

#include "Core/Math/DeterministicRandom32.h"

#include "Game/Framework/Kits/Genre/Action/Fighting/FighterCatalog.h"

namespace sw
{
    namespace
    {
        struct FightingMatchSetupInternal
        {
            /** @brief 차례 글 @p turns 로 후보 @p listPool 의 밴픽을 @p outDraft 에 엽니다. 비면 열지 않고 true 입니다. */
            [[nodiscard]] static bool openDraft( const string& turns, const vector<hashed_string>& listPool, Duration turnDuration, uint32 seed, optional<DraftState>& outDraft )
            {
                outDraft.reset();
                if ( turns.empty() )
                    return true;
                DraftRules rules;
                rules._turnDuration = turnDuration;
                outDraft.emplace();
                if ( rules.parseTurns( turns ) && outDraft->start( rules, listPool, seed ) )
                    return true;
                SW_LOG_ERROR_ID( "Fighting.BadDraft", "Fighting game mode: the draft turns '%#' cannot open with %# choices", turns.c_str(), static_cast<int32>( listPool.size() ) );
                outDraft.reset();
                return false;
            }
        };
    } // namespace

    bool FightingMatchSetup::start( const FighterCatalog& catalog, const FightingRules& rules, const hashed_string& defaultPlayer, const hashed_string& defaultOpponent,
                                    const string& stageTurns, const string& fighterTurns, Duration turnDuration, uint32 seed )
    {
        cancel();
        _pCatalog        = &catalog;
        _rules           = rules;
        _arrDefaultID[0] = defaultPlayer;
        _arrDefaultID[1] = defaultOpponent;
        _seed            = seed;
        _listStageID.clear();
        for ( const FighterStageDef& stage : catalog.getStages() )
        {
            _listStageID.push_back( stage._id );
        }
        _listFighterID.clear();
        for ( const FighterDef& fighter : catalog.getAll() )
        {
            _listFighterID.push_back( fighter._id );
        }
        const bool bStage = FightingMatchSetupInternal::openDraft( stageTurns, _listStageID, turnDuration, seed, _stageDraft );
        return bStage && FightingMatchSetupInternal::openDraft( fighterTurns, _listFighterID, turnDuration, seed, _fighterDraft );
    }

    bool FightingMatchSetup::initializeMatch( FightingMatch& outMatch ) const
    {
        const hashed_string& playerID   = _arrPickedID[0].empty() ? _arrDefaultID[0] : _arrPickedID[0];
        const hashed_string& opponentID = _arrPickedID[1].empty() ? _arrDefaultID[1] : _arrPickedID[1];
        const FighterDef*    pPlayer    = _pCatalog->find( playerID );
        const FighterDef*    pOpponent  = _pCatalog->find( opponentID );
        if ( pPlayer == nullptr || pOpponent == nullptr )
        {
            SW_LOG_ERROR_ID( "Fighting.UnknownFighter", "Fighting game mode: fighter '%#' or '%#' is not in the catalog - the match does not open", playerID.c_str(), opponentID.c_str() );
            return false;
        }
        FightingRules          rules  = _rules;
        const FighterStageDef* pStage = _pickedStage.empty() ? nullptr : _pCatalog->findStage( _pickedStage );
        if ( pStage != nullptr )
        {
            rules._stageHalfSize = pStage->_halfSize;
            rules._startDistance = pStage->_startDistance;
        }
        return outMatch.initialize( *pPlayer, *pOpponent, rules ); // 규칙이 범위 밖이면 대전이 오류를 남긴다
    }

    void FightingMatchSetup::cancel()
    {
        _stageDraft.reset();
        _fighterDraft.reset();
        _pickedStage = hashed_string{};
        for ( hashed_string& picked : _arrPickedID )
        {
            picked = hashed_string{};
        }
    }

    const DraftState* FightingMatchSetup::findDraft() const
    {
        if ( _stageDraft.has_value() )
            return &*_stageDraft;
        return _fighterDraft.has_value() ? &*_fighterDraft : nullptr;
    }

    bool FightingMatchSetup::isAvailable( int32 team, const hashed_string& choice ) const
    {
        const DraftState* const pDraft = findDraft();
        if ( pDraft == nullptr )
            return false;
        const DraftTurn* const pTurn = pDraft->findTurn();
        return pTurn != nullptr && pTurn->_team == team && pDraft->isAvailable( team, choice );
    }

    DraftResult FightingMatchSetup::submit( int32 team, const hashed_string& choice )
    {
        if ( _stageDraft.has_value() )
            return _stageDraft->submit( team, choice );
        return _fighterDraft.has_value() ? _fighterDraft->submit( team, choice ) : DraftResult::Finished;
    }

    bool FightingMatchSetup::update( float32 deltaSeconds )
    {
        if ( _stageDraft.has_value() )
        {
            _stageDraft->update( deltaSeconds );
            if ( _stageDraft->isFinished() == false )
                return false;
            // 두 표 중 하나를 고른다(배틀필드 맵 투표의 동률 처리). 시간이 다 된 표도 남은 무대에서 채워져 있다.
            DeterministicRandom32 random( _seed );
            const int32           winner = random.nextInt( 0, kTeamCount - 1 );
            _pickedStage                 = _stageDraft->findPick( winner, winner, 0 );
            _stageDraft.reset();
            return isActive() == false;
        }
        if ( _fighterDraft.has_value() == false )
            return false;
        _fighterDraft->update( deltaSeconds );
        if ( _fighterDraft->isFinished() == false )
            return false;
        for ( int32 team = 0; team < kTeamCount; ++team )
        {
            _arrPickedID[team] = _fighterDraft->findPick( team, team, 0 );
        }
        _fighterDraft.reset();
        return true;
    }
} // namespace sw
