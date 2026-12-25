#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BossRaid/Component/BossRaidGameModeComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/WallClock.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidCatalog.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"

namespace sw
{
    namespace
    {
        struct BossRaidGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "BRAD" };
            static constexpr const utf8*     kProgressFile          = "bossraid.progress"; ///< 플랫폼 클라우드 저장의 파일 이름
            static constexpr int64           kMillisecondsPerSecond = 1000;

            static int32 wrap( int32 value, int32 count ) { return count > 0 ? MathUtil::wrapIndex( value, count ) : 0; }

            static const utf8* findMemberName( int32 index )
            {
                static constexpr const utf8* kArrName[BossRaidEncounter::kPartySize] = { "플레이어", "동료 1", "동료 2", "동료 3" };
                return 0 <= index && index < BossRaidEncounter::kPartySize ? kArrName[index] : "";
            }
        };
    } // namespace

    BossRaidGameModeComponent::BossRaidGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _pCatalog{}
        , _pTrees{}
        , _encounter{}
        , _build{}
        , _row{ 0 }
        , _gateIndex{ 0 }
        , _command{}
        , _bReady{ SW_FALSE }
        , _bPreparing{ SW_TRUE }
        , _reserved{ 0 }
    {
    }

    BossRaidGameModeComponent::~BossRaidGameModeComponent() = default;

    bool BossRaidGameModeComponent::startGame()
    {
        _bReady = SW_FALSE;
        if ( acquireBoundCatalog( _pCatalog ) == false || acquireRequiredSnapshot( _tripodTreePath.path(), _pTrees ) == false )
            return false;
        if ( _pCatalog->getGates().empty() || _pCatalog->getClasses().empty() )
        {
            SW_LOG_ERROR_ID( "BossRaid.EmptyCatalog", "[BossRaid] 카탈로그에 관문이나 직업이 없어 판을 열지 않는다" );
            return false;
        }
        for ( const BossRaidClassDef& classDef : _pCatalog->getClasses() )
        {
            if ( _pTrees->find( classDef._tripodTree ) == nullptr )
            {
                SW_LOG_ERROR_ID( "BossRaid.MissingTripodTree", "[BossRaid] 직업 '%#' 의 트라이포드 트리 '%#' 가 없다", classDef._id.c_str(), classDef._tripodTree.c_str() );
                return false;
            }
        }
        _encounter = BossRaidEncounter{};
        _build.reset( *_pCatalog );
        openProgress();
        _row        = 0;
        _gateIndex  = 0;
        _bPreparing = SW_TRUE;
        _command    = BossRaidCommand{};
        _bReady     = SW_TRUE;
        _autoPlayTimer.start( _autoPlayInterval );
        return true;
    }

    vector<BossRaidRow> BossRaidGameModeComponent::collectRows() const
    {
        vector<BossRaidRow> listRow;
        if ( hasRun() == false )
            return listRow;
        listRow.push_back( BossRaidRow{ hashed_string{}, 0, BossRaidRowKind::Gate } );
        listRow.push_back( BossRaidRow{ hashed_string{}, 0, BossRaidRowKind::Class } );

        const BossRaidClassDef&   classDef = _pCatalog->getClasses()[static_cast<size_t>( _build.getClassIndex() )];
        const SkillTreeDef* const pTree    = _pTrees->find( classDef._tripodTree );
        vector<hashed_string>     listGroup;
        for ( int32 slot = 0; slot < static_cast<int32>( classDef._listSkill.size() ); ++slot )
        {
            BossRaidBuild::collectTripodGroups( classDef._listSkill[static_cast<size_t>( slot )], *pTree, listGroup );
            for ( const hashed_string& group : listGroup )
            {
                listRow.push_back( BossRaidRow{ group, slot, BossRaidRowKind::Tripod } );
            }
        }
        for ( int32 slot = 0; slot < static_cast<int32>( _pCatalog->getEngravings().size() ); ++slot )
        {
            listRow.push_back( BossRaidRow{ hashed_string{}, slot, BossRaidRowKind::Engraving } );
        }
        for ( int32 slot = 0; slot < static_cast<int32>( classDef._listSkill.size() ); ++slot )
        {
            listRow.push_back( BossRaidRow{ hashed_string{}, slot, BossRaidRowKind::Gem } );
        }
        listRow.push_back( BossRaidRow{ hashed_string{}, 0, BossRaidRowKind::Start } );
        return listRow;
    }

    string BossRaidGameModeComponent::findRowLabel( int32 row ) const
    {
        const vector<BossRaidRow> listRow = collectRows();
        if ( row < 0 || row >= static_cast<int32>( listRow.size() ) )
            return string{};
        const BossRaidRow&      entry    = listRow[static_cast<size_t>( row )];
        const BossRaidClassDef& classDef = _pCatalog->getClasses()[static_cast<size_t>( _build.getClassIndex() )];
        StringBuilder           label;
        switch ( entry._kind )
        {
            case BossRaidRowKind::Gate:
            {
                const BossRaidGateDef& gate = _pCatalog->getGates()[static_cast<size_t>( _gateIndex )];
                label.append( "관문 " ).append( gate._name.c_str() );
                switch ( _progress.getEntry( *_pCatalog, _gateIndex ) )
                {
                    case BossRaidEntryResult::Open:
                    {
                        label.append( _progress.isCleared( _gateIndex ) ? " (이번 주 보상 받음)" : "" );
                        break;
                    }
                    case BossRaidEntryResult::ItemLevelTooLow:
                    {
                        label.append( " (아이템 레벨 " ).append( gate._requiredItemLevel ).append( " 필요)" );
                        break;
                    }
                    case BossRaidEntryResult::PreviousGateNotCleared:
                    {
                        label.append( " (앞 관문을 먼저)" );
                        break;
                    }
                }
                break;
            }
            case BossRaidRowKind::Class:
            {
                label.append( "직업 " ).append( classDef._name.c_str() );
                break;
            }
            case BossRaidRowKind::Tripod:
            {
                const BossRaidSkillDef&   skill  = classDef._listSkill[static_cast<size_t>( entry._index )];
                const SkillTreeDef* const pTree  = _pTrees->find( classDef._tripodTree );
                const hashed_string       picked = _build.findSelectedSkillModifier( skill, *pTree, entry._group );
                const SkillDef* const     pNode  = picked.empty() ? nullptr : pTree->findSkill( picked );
                label.append( skill._name.c_str() ).append( " [" ).append( entry._group.c_str() ).append( "] " );
                label.append( pNode == nullptr ? "없음" : ( pNode->_name.empty() ? pNode->_id.c_str() : pNode->_name.c_str() ) );
                break;
            }
            case BossRaidRowKind::Engraving:
            {
                const BossRaidEngravingDef& engraving = _pCatalog->getEngravings()[static_cast<size_t>( entry._index )];
                label.append( "각인 " ).append( engraving._name.c_str() ).append( ' ' ).append( _build.getEngravingLevel( entry._index ) );
                break;
            }
            case BossRaidRowKind::Gem:
            {
                const BossRaidGemKind gem = _build.getGem( entry._index );
                label.append( "보석 " ).append( classDef._listSkill[static_cast<size_t>( entry._index )]._name.c_str() ).append( ' ' );
                label.append( gem == BossRaidGemKind::None ? "없음" : ( gem == BossRaidGemKind::Damage ? "멸화(피해)" : "홍염(재사용)" ) );
                break;
            }
            case BossRaidRowKind::Start:
            {
                label.append( "출정" );
                break;
            }
        }
        return label.toString();
    }

    void BossRaidGameModeComponent::moveRow( int32 step )
    {
        const bool bIdle = hasRun() == false || _bPreparing == SW_FALSE;
        if ( bIdle || step == 0 )
            return;
        _row = BossRaidGameModeComponentInternal::wrap( _row + step, static_cast<int32>( collectRows().size() ) );
    }

    void BossRaidGameModeComponent::changeRow( int32 step )
    {
        const vector<BossRaidRow> listRow   = collectRows();
        const bool                bEditable = _bPreparing == SW_TRUE && step != 0;
        const bool                bRowValid = 0 <= _row && _row < static_cast<int32>( listRow.size() );
        if ( bEditable == false || bRowValid == false )
            return;
        const BossRaidRow& entry = listRow[static_cast<size_t>( _row )];
        switch ( entry._kind )
        {
            case BossRaidRowKind::Gate:
            {
                _gateIndex = BossRaidGameModeComponentInternal::wrap( _gateIndex + step, static_cast<int32>( _pCatalog->getGates().size() ) );
                break;
            }
            case BossRaidRowKind::Class:
            {
                _build.cycleClass( *_pCatalog, step );
                break;
            }
            case BossRaidRowKind::Tripod:
            {
                const BossRaidClassDef& classDef = _pCatalog->getClasses()[static_cast<size_t>( _build.getClassIndex() )];
                if ( _build.cycleSkillModifier( *_pCatalog, *_pTrees->find( classDef._tripodTree ), entry._index, entry._group ) == false )
                    return;
                break;
            }
            case BossRaidRowKind::Engraving:
            {
                _build.cycleEngraving( *_pCatalog, entry._index );
                break;
            }
            case BossRaidRowKind::Gem:
            {
                _build.cycleGem( *_pCatalog, entry._index );
                break;
            }
            case BossRaidRowKind::Start:
            {
                return;
            }
        }
        getSoundQueue().queueEvent( _chooseSound );
    }

    void BossRaidGameModeComponent::confirm()
    {
        const vector<BossRaidRow> listRow   = collectRows();
        const bool                bRowValid = 0 <= _row && _row < static_cast<int32>( listRow.size() );
        if ( _bPreparing == SW_FALSE || bRowValid == false )
            return;
        if ( listRow[static_cast<size_t>( _row )]._kind == BossRaidRowKind::Start )
            startRaid();
    }

    void BossRaidGameModeComponent::openProgress()
    {
        using Internal = BossRaidGameModeComponentInternal;

        _progress.reset( *_pCatalog );
        _refusalCount                      = 0;
        PlayerStatsSubsystem* const pStats = game::findSubsystem<PlayerStatsSubsystem>();
        if ( pStats != nullptr && pStats->readProgress( Internal::kProgressFile, _progress ) == false )
            SW_LOG_ERROR_ID( "BossRaid.ProgressRefused", "[BossRaid] 저장한 진행 '%#' 을 읽지 못해 처음부터 시작한다", Internal::kProgressFile );
        _progress.advanceTo( *_pCatalog, WallClock::nowUnixMilliseconds().count() / Internal::kMillisecondsPerSecond );
    }

    void BossRaidGameModeComponent::saveProgress() const
    {
        PlayerStatsSubsystem* const pStats = game::findSubsystem<PlayerStatsSubsystem>();
        const bool                  bSaved = pStats != nullptr && pStats->writeProgress( BossRaidGameModeComponentInternal::kProgressFile, _progress );
        if ( bSaved == false )
            SW_LOG_WARNING_ID( "BossRaid.ProgressNotSaved", "[BossRaid] 진행을 저장하지 못했다 — 게임을 끄면 사라진다" );
    }

    void BossRaidGameModeComponent::resetProgress()
    {
        if ( hasRun() == false )
            return;
        _progress.reset( *_pCatalog );
        _progress.advanceTo( *_pCatalog, WallClock::nowUnixMilliseconds().count() / BossRaidGameModeComponentInternal::kMillisecondsPerSecond );
        saveProgress();
    }

    void BossRaidGameModeComponent::clearSelectedGate()
    {
        if ( hasRun() && _progress.settleClear( *_pCatalog, _gateIndex ) )
            saveProgress();
    }

    void BossRaidGameModeComponent::startRaid()
    {
        if ( _progress.getEntry( *_pCatalog, _gateIndex ) != BossRaidEntryResult::Open )
        {
            ++_refusalCount;
            SW_LOG_INFO_ID( "BossRaid.EntryRefused", "[BossRaid] 관문 %# 의 입장 조건이 안 된다", _gateIndex );
            return;
        }
        if ( _encounter.start( *_pCatalog, *_pTrees, _build, _gateIndex, _seed ) == false )
        {
            SW_LOG_ERROR_ID( "BossRaid.RaidRefused", "[BossRaid] 관문 %# 을 열지 못했다(데이터 확인)", _gateIndex );
            return;
        }
        _bPreparing = SW_FALSE;
        _command    = BossRaidCommand{};
        getSoundQueue().queueEvent( _chooseSound );
    }

    string BossRaidGameModeComponent::findResultLine() const
    {
        const BossRaidPhase stage = _encounter.getPhase();
        const bool          bOver = stage == BossRaidPhase::Cleared || stage == BossRaidPhase::Wiped;
        if ( _bPreparing == SW_TRUE || bOver == false )
            return string{};
        const int32   mvp = _encounter.findMvpIndex();
        StringBuilder line;
        line.append( stage == BossRaidPhase::Cleared ? "토벌 성공" : "전멸" );
        line.append( "  최우수 " ).append( BossRaidGameModeComponentInternal::findMemberName( mvp ) );
        for ( int32 index = 0; index < static_cast<int32>( _encounter.getMembers().size() ); ++index )
        {
            const BossRaidMember& member = _encounter.getMembers()[static_cast<size_t>( index )];
            line.append( "  " ).append( _encounter.computeDamageRank( index ) ).append( "위 " ).append( BossRaidGameModeComponentInternal::findMemberName( index ) );
            line.append( ' ' ).append( static_cast<int32>( member._damage ) );
        }
        return line.toString();
    }

    void BossRaidGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        if ( hasRun() == false )
            return;
        if ( _bPreparing == SW_TRUE )
        {
            if ( isAutoPlayOn() && _autoPlayTimer.update( frameTime ) )
                startRaid();
            return;
        }
        const BossRaidPhase before       = _encounter.getPhase();
        const int32         counterCount = _encounter.getCounterCount();
        const int32         staggerCount = _encounter.getStaggerCount();
        _encounter.update( frameTime.count(), _command, isAutoPlayOn() );
        // 누름은 한 걸음에만 쓴다(이동은 다음 입력까지 유지)
        const float2 move = _command._move;
        _command          = BossRaidCommand{};
        _command._move    = move;
        settle( before, counterCount, staggerCount );
    }

    void BossRaidGameModeComponent::settle( BossRaidPhase before, int32 counterCount, int32 staggerCount )
    {
        const BossRaidPhase stage = _encounter.getPhase();
        if ( _encounter.getCounterCount() > counterCount )
            getSoundQueue().queueEvent( _counterSound );
        if ( _encounter.getStaggerCount() > staggerCount )
            getSoundQueue().queueEvent( _staggerSound );
        if ( stage == before )
            return;
        if ( stage == BossRaidPhase::Gimmick )
            getSoundQueue().queueEvent( _gimmickSound );
        if ( stage == BossRaidPhase::Cleared || stage == BossRaidPhase::Wiped )
        {
            SW_LOG_INFO_ID( "BossRaid.Result", "[BossRaid] %#", findResultLine().c_str() );
            if ( stage == BossRaidPhase::Cleared && _progress.settleClear( *_pCatalog, _gateIndex ) )
                saveProgress();
            finishMatch( stage == BossRaidPhase::Cleared ? MatchResult::Win : MatchResult::Lose );
        }
    }

    optional<int32> BossRaidGameModeComponent::findPreparing() const
    {
        return hasRun() ? optional<int32>{ _bPreparing == SW_TRUE ? 1 : 0 } : nullopt;
    }

    optional<BossRaidPhase> BossRaidGameModeComponent::findStage() const
    {
        return hasRun() && _bPreparing == SW_FALSE ? optional<BossRaidPhase>{ _encounter.getPhase() } : nullopt;
    }

    optional<int32> BossRaidGameModeComponent::findRow() const
    {
        return hasRun() ? optional<int32>{ _row } : nullopt;
    }

    optional<float32> BossRaidGameModeComponent::findBossHealth() const
    {
        return hasRun() && _bPreparing == SW_FALSE ? optional<float32>{ _encounter.getBossHealth().getHealthRatio() } : nullopt;
    }

    optional<int32> BossRaidGameModeComponent::findCounterCount() const
    {
        return hasRun() ? optional<int32>{ _encounter.getCounterCount() } : nullopt;
    }

    optional<int32> BossRaidGameModeComponent::findStaggerCount() const
    {
        return hasRun() ? optional<int32>{ _encounter.getStaggerCount() } : nullopt;
    }

    optional<int32> BossRaidGameModeComponent::findGimmickCount() const
    {
        return hasRun() ? optional<int32>{ _encounter.getPassedGimmickCount() } : nullopt;
    }

    optional<int32> BossRaidGameModeComponent::findBrokenPartCount() const
    {
        return hasRun() ? optional<int32>{ _encounter.getBrokenPartCount() } : nullopt;
    }

    optional<int32> BossRaidGameModeComponent::findEnraged() const
    {
        return hasRun() && _bPreparing == SW_FALSE ? optional<int32>{ _encounter.isEnraged() ? 1 : 0 } : nullopt;
    }

    optional<int32> BossRaidGameModeComponent::findPlayerRank() const
    {
        return hasRun() && _bPreparing == SW_FALSE ? optional<int32>{ _encounter.computeDamageRank( 0 ) } : nullopt;
    }

    optional<int32> BossRaidGameModeComponent::findTripodCount() const
    {
        return hasRun() ? optional<int32>{ static_cast<int32>( _build.getSkillModifiers().size() ) } : nullopt;
    }

    optional<int32> BossRaidGameModeComponent::findGold() const
    {
        return hasRun() ? optional<int32>{ _progress.getGold() } : nullopt;
    }

    optional<int32> BossRaidGameModeComponent::findItemLevel() const
    {
        return hasRun() ? optional<int32>{ _progress.getItemLevel() } : nullopt;
    }

    optional<BossRaidEntryResult> BossRaidGameModeComponent::findEntry() const
    {
        return hasRun() ? optional<BossRaidEntryResult>{ _progress.getEntry( *_pCatalog, _gateIndex ) } : nullopt;
    }

    optional<int32> BossRaidGameModeComponent::findRefusalCount() const
    {
        return hasRun() ? optional<int32>{ _refusalCount } : nullopt;
    }

    optional<int32> BossRaidGameModeComponent::findRevivesLeft() const
    {
        return isEncounterOpen() ? optional<int32>{ _encounter.getRevivesLeft() } : nullopt;
    }

    optional<int32> BossRaidGameModeComponent::findAliveCount() const
    {
        return isEncounterOpen() ? optional<int32>{ _encounter.countAliveMembers() } : nullopt;
    }

    optional<float32> BossRaidGameModeComponent::findPlayerHealth() const
    {
        return isEncounterOpen() ? optional<float32>{ _encounter.getMembers().front()._health.getHealthRatio() } : nullopt;
    }

    optional<float32> BossRaidGameModeComponent::findShield() const
    {
        return isEncounterOpen() ? optional<float32>{ 1.0f - _encounter.computePartyGuard() } : nullopt;
    }

    optional<float32> BossRaidGameModeComponent::findIdentityFill() const
    {
        if ( isEncounterOpen() == false )
            return nullopt;
        const BossRaidMember& player = _encounter.getMembers().front();
        return player._identity.getFill( _pCatalog->getClasses()[static_cast<size_t>( player._classIndex )]._identity );
    }

    optional<float32> BossRaidGameModeComponent::findSummonGauge() const
    {
        return isEncounterOpen() ? optional<float32>{ _encounter.getSummonRatio() } : nullopt;
    }

    optional<float32> BossRaidGameModeComponent::findStaggerGauge() const
    {
        const HealthStateMachine& boss = _encounter.getBossHealth();
        const bool                bHas = isEncounterOpen() && boss.getSettings()._poiseMax > 0.0f;
        return bHas ? optional<float32>{ boss.getPoise() / boss.getSettings()._poiseMax } : nullopt;
    }

    optional<float32> BossRaidGameModeComponent::findPartDamage() const
    {
        return isEncounterOpen() ? optional<float32>{ _encounter.computePartDamage() } : nullopt;
    }

    optional<float32> BossRaidGameModeComponent::findAttackScale() const
    {
        if ( isEncounterOpen() == false )
            return nullopt;
        const BossRaidMember&           player    = _encounter.getMembers().front();
        const vector<BossRaidSkillDef>& listSkill = _pCatalog->getClasses()[static_cast<size_t>( player._classIndex )]._listSkill;
        const bool                      bHas      = listSkill.empty() == false && listSkill.front()._damage > 0.0f;
        return bHas ? optional<float32>{ player._listSkill.front()._damage / listSkill.front()._damage } : nullopt;
    }

    bool BossRaidGameModeComponent::setRaidTime( float32 seconds )
    {
        if ( isEncounterOpen() == false )
            return false;
        _encounter.setElapsed( seconds );
        return true;
    }

    bool BossRaidGameModeComponent::openGimmick( const hashed_string& gimmickID )
    {
        return isEncounterOpen() && _encounter.openGimmick( gimmickID );
    }

    bool BossRaidGameModeComponent::hurtMember( int32 index, float32 damage )
    {
        return isEncounterOpen() && _encounter.hurtMember( index, damage );
    }

    bool BossRaidGameModeComponent::fillSummonGauge()
    {
        if ( isEncounterOpen() == false )
            return false;
        _encounter.fillSummonGauge();
        return true;
    }

    void BossRaidGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( BossRaidGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 사본에 읽고 끝까지 맞을 때만 갈아 끼운다.
        BossRaidEncounter encounter  = _encounter;
        BossRaidBuild     build      = _build;
        int32             row        = _row;
        int32             gateIndex  = _gateIndex;
        bool              bPreparing = _bPreparing == SW_TRUE;
        io.reflected( encounter );
        io.reflected( build );
        io.value( row );
        io.value( gateIndex );
        io.value( bPreparing );
        io.end();
        const bool bLoaded = io.isReading() && io.isOk();
        if ( bLoaded == false || hasRun() == false )
            return;
        const bool bGateValid  = 0 <= gateIndex && gateIndex < static_cast<int32>( _pCatalog->getGates().size() );
        const bool bClassValid = 0 <= build.getClassIndex() && build.getClassIndex() < static_cast<int32>( _pCatalog->getClasses().size() );
        bool       bValid      = bGateValid && bClassValid;
        if ( bValid && bPreparing == false )
            bValid = encounter.bind( *_pCatalog );
        if ( bValid == false )
        {
            SW_LOG_ERROR_ID( "BossRaid.StateRejected", "[BossRaid] 저장한 판이 지금 데이터와 맞지 않아 버린다" );
            return;
        }
        _encounter  = std::move( encounter );
        _build      = std::move( build );
        _row        = row;
        _gateIndex  = gateIndex;
        _bPreparing = bPreparing ? SW_TRUE : SW_FALSE;
    }
} // namespace sw
