#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/Fighting/FightingMatchSetup.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/DeterministicRandom32.h"

#include "Game/Framework/Kits/Genre/Action/Fighting/FighterCatalog.h"

namespace sw
{
    namespace
    {
        struct FightingMatchSetupInternal
        {
            /** @brief 차례 글 @p turns 로 팀 @p teamCount 개의 후보 @p listPool 밴픽을 @p outDraft 에 엽니다. 비면 열지 않고 true 입니다. */
            [[nodiscard]] static bool openDraft( const string& turns, const vector<hashed_string>& listPool, Duration turnDuration, uint32 seed, optional<DraftState>& outDraft,
                                                 int32 teamCount = FightingMatchSetup::kTeamCount )
            {
                outDraft.reset();
                if ( turns.empty() )
                    return true;
                DraftState::Rules rules;
                rules._turnDuration = turnDuration;
                rules._teamCount    = teamCount;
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
        _turnDuration    = turnDuration;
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
        if ( bStage == false || FightingMatchSetupInternal::openDraft( fighterTurns, _listFighterID, turnDuration, seed, _fighterDraft ) == false )
            return false;
        if ( isActive() == false )
            openStyleDraft( 0 );
        return true;
    }

    const FighterDef* FightingMatchSetup::findFighter( int32 team ) const
    {
        return _pCatalog->find( _arrPickedID[team].empty() ? _arrDefaultID[team] : _arrPickedID[team] );
    }

    void FightingMatchSetup::openStyleDraft( int32 team )
    {
        _styleDraft.reset();
        _listStyleID.clear();
        for ( ; team < kTeamCount; ++team )
        {
            const FighterDef* const pFighter   = findFighter( team );
            const bool              bHasStyles = pFighter != nullptr && pFighter->isStyleFighter();
            if ( bHasStyles == false || pFighter->_listWeapon.size() < 2 )
                continue;
            for ( const FighterWeaponDef& style : pFighter->_listWeapon )
            {
                _listStyleID.push_back( style._id );
            }
            _styleTeam = team;
            // 후보가 둘 이상이라 실패는 제한 시간이 0 이하일 때뿐이고, 그때는 오류가 남고 첫 스타일로 연다.
            (void)FightingMatchSetupInternal::openDraft( "p0", _listStyleID, _turnDuration, _seed, _styleDraft, 1 );
            return;
        }
    }

    bool FightingMatchSetup::initializeMatch( FightingMatch& outMatch ) const
    {
        const FighterDef* pPlayer   = findFighter( 0 );
        const FighterDef* pOpponent = findFighter( 1 );
        if ( pPlayer == nullptr || pOpponent == nullptr )
        {
            const hashed_string& playerID   = _arrPickedID[0].empty() ? _arrDefaultID[0] : _arrPickedID[0];
            const hashed_string& opponentID = _arrPickedID[1].empty() ? _arrDefaultID[1] : _arrPickedID[1];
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
        if ( outMatch.initialize( *pPlayer, *pOpponent, rules ) == false ) // 규칙이 범위 밖이면 대전이 오류를 남긴다
            return false;
        for ( int32 team = 0; team < kTeamCount; ++team )
        {
            if ( _arrPickedStyle[team].empty() || outMatch.selectStyle( team, _arrPickedStyle[team] ) )
                continue;
            SW_LOG_ERROR_ID( "Fighting.UnknownStyle", "Fighting game mode: fighter of team %# has no style '%#' - the match does not open", team, _arrPickedStyle[team].c_str() );
            return false;
        }
        return true;
    }

    void FightingMatchSetup::cancel()
    {
        _stageDraft.reset();
        _fighterDraft.reset();
        _styleDraft.reset();
        _pickedStage = hashed_string{};
        for ( int32 team = 0; team < kTeamCount; ++team )
        {
            _arrPickedID[team]    = hashed_string{};
            _arrPickedStyle[team] = hashed_string{};
        }
    }

    const DraftState* FightingMatchSetup::findDraft() const
    {
        if ( _stageDraft.has_value() )
            return &*_stageDraft;
        if ( _fighterDraft.has_value() )
            return &*_fighterDraft;
        return _styleDraft.has_value() ? &*_styleDraft : nullptr;
    }

    optional<int32> FightingMatchSetup::findTurnTeam() const
    {
        const DraftState* const       pDraft = findDraft();
        const DraftState::Turn* const pTurn  = pDraft != nullptr ? pDraft->findTurn() : nullptr;
        if ( pTurn == nullptr )
            return nullopt;
        return _styleDraft.has_value() ? _styleTeam : pTurn->_team; // 스타일 차례표는 팀 하나짜리다
    }

    int32 FightingMatchSetup::computeTurnKey() const
    {
        constexpr int32 kPhaseStride = 100; // 단계끼리 차례 번호가 겹치지 않게 한다
        if ( _stageDraft.has_value() )
            return kPhaseStride + _stageDraft->getTurnIndex();
        if ( _fighterDraft.has_value() )
            return 2 * kPhaseStride + _fighterDraft->getTurnIndex();
        return _styleDraft.has_value() ? 3 * kPhaseStride + _styleTeam : 0;
    }

    const FighterWeaponDef* FightingMatchSetup::findStyle( const hashed_string& id ) const
    {
        const FighterDef* const pFighter = _styleDraft.has_value() ? findFighter( _styleTeam ) : nullptr;
        return pFighter != nullptr ? VectorUtil::findBy<&FighterWeaponDef::_id>( pFighter->_listWeapon, id ) : nullptr;
    }

    const vector<hashed_string>& FightingMatchSetup::getChoices() const
    {
        if ( _stageDraft.has_value() )
            return _listStageID;
        return _styleDraft.has_value() ? _listStyleID : _listFighterID;
    }

    bool FightingMatchSetup::isAvailable( int32 team, const hashed_string& choice ) const
    {
        const optional<int32> turnTeam = findTurnTeam();
        if ( turnTeam.has_value() == false || *turnTeam != team )
            return false;
        return findDraft()->isAvailable( _styleDraft.has_value() ? 0 : team, choice );
    }

    DraftResult FightingMatchSetup::submit( int32 team, const hashed_string& choice )
    {
        if ( _stageDraft.has_value() )
            return _stageDraft->submit( team, choice );
        if ( _fighterDraft.has_value() )
            return _fighterDraft->submit( team, choice );
        if ( _styleDraft.has_value() == false )
            return DraftResult::Finished;
        return team == _styleTeam ? _styleDraft->submit( 0, choice ) : DraftResult::NotYourTurn;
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
            if ( isActive() == false )
                openStyleDraft( 0 );
            return true;
        }
        if ( _fighterDraft.has_value() )
        {
            _fighterDraft->update( deltaSeconds );
            if ( _fighterDraft->isFinished() == false )
                return false;
            for ( int32 team = 0; team < kTeamCount; ++team )
            {
                _arrPickedID[team] = _fighterDraft->findPick( team, team, 0 );
            }
            _fighterDraft.reset();
            openStyleDraft( 0 );
            return true;
        }
        if ( _styleDraft.has_value() == false )
            return false;
        _styleDraft->update( deltaSeconds );
        if ( _styleDraft->isFinished() == false )
            return false;
        _arrPickedStyle[_styleTeam] = _styleDraft->findPick( 0, 0, 0 );
        openStyleDraft( _styleTeam + 1 );
        return true;
    }
} // namespace sw
