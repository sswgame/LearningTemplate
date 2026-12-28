#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BossRaid/Component/BossRaidGameModeComponent.h"

#include "Core/Container/EnumArray.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidBuild.h"
#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidCatalog.h"
#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidSnapshot.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"

namespace sw
{
    namespace
    {
        struct BossRaidGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "BRAD" };
            static constexpr int64           kMillisecondsPerSecond = 1000;
            static constexpr size_t          kBossSlot              = BossRaidEncounter::kPartySize; ///< `NetPoseTrack` 의 칸. 그 앞은 공격대원 번호다

            static_assert( BossRaidSnapshot::kNoMember == BossRaidEncounter::kPartySize, "the snapshot's 'no member' value is the party size" );

            static int32 wrap( int32 value, int32 count ) { return count > 0 ? MathUtil::wrapIndex( value, count ) : 0; }

            /** @brief 공격대원 이름의 현지화 키입니다. */
            static const utf8* findMemberName( int32 index )
            {
                static constexpr const utf8* kNames[BossRaidEncounter::kPartySize] = { SW_LOCKEYREF( "BossRaid", "MemberPlayer" ), SW_LOCKEYREF( "BossRaid", "MemberAlly1" ),
                                                                                       SW_LOCKEYREF( "BossRaid", "MemberAlly2" ), SW_LOCKEYREF( "BossRaid", "MemberAlly3" ) };
                return 0 <= index && index < BossRaidEncounter::kPartySize ? kNames[index] : "";
            }
        };
    } // namespace

    /** @brief 준비 화면 칸 종류마다의 글 · 넘기기입니다. 글은 현지화 키 · 메시지로 돌려주고 글 위젯이 그릴 때 풉니다. */
    struct BossRaidGameModeComponent::RowOps
    {
        using Component = BossRaidGameModeComponent;

        struct Row
        {
            string ( *_findLabel )( const Component& self, const BossRaidRow& entry, const BossRaidClassDef& classDef );
            /** @brief 칸의 값을 @p step 방향으로 넘깁니다. 바뀐 것이 있어 고르기 소리를 낼 때 true 입니다. */
            bool ( *_change )( Component& self, const BossRaidRow& entry, int32 step );
        };

        static string findGateLabel( const Component& self, const BossRaidRow&, const BossRaidClassDef& )
        {
            const BossRaidGateDef& gate = self._pCatalog->getGates()[static_cast<size_t>( self._gateIndex )];
            switch ( self._progress.getEntry( *self._pCatalog, self._gateIndex ) )
            {
                case BossRaidEntryResult::Open:
                {
                    LocalizedMessage label = self._progress.isCleared( self._gateIndex ) ? SW_LOCALIZED_MESSAGE( "BossRaid", "RowGateCleared" ) : SW_LOCALIZED_MESSAGE( "BossRaid", "RowGate" );
                    return label.addKey( "name", gate._name.c_str() ).str();
                }
                case BossRaidEntryResult::ItemLevelTooLow:
                {
                    return SW_LOCALIZED_MESSAGE( "BossRaid", "RowGateItemLevel" ).addKey( "name", gate._name.c_str() ).addInteger( "level", gate._requiredItemLevel ).str();
                }
                case BossRaidEntryResult::PreviousGateNotCleared:
                {
                    return SW_LOCALIZED_MESSAGE( "BossRaid", "RowGatePrevious" ).addKey( "name", gate._name.c_str() ).str();
                }
            }
            return string{};
        }

        static string findClassLabel( const Component&, const BossRaidRow&, const BossRaidClassDef& classDef )
        {
            return SW_LOCALIZED_MESSAGE( "BossRaid", "RowClass" ).addKey( "name", classDef._name.c_str() ).str();
        }

        static string findTripodLabel( const Component& self, const BossRaidRow& entry, const BossRaidClassDef& classDef )
        {
            const BossRaidSkillDef&   skill  = classDef._skillList[static_cast<size_t>( entry._index )];
            const SkillTreeDef* const pTree  = self._pTrees->find( classDef._tripodTree );
            const hashed_string       picked = self._build.findSelectedSkillModifier( skill, *pTree, entry._group );
            const SkillDef* const     pNode  = picked.empty() ? nullptr : pTree->findSkill( picked );
            const utf8*               pPick  = SW_LOCKEYREF( "BossRaid", "None" );
            if ( pNode != nullptr )
                pPick = pNode->_name.empty() ? pNode->_id.c_str() : pNode->_name.c_str();
            return SW_LOCALIZED_MESSAGE( "BossRaid", "RowTripod" ).addKey( "skill", skill._name.c_str() ).addText( "group", entry._group.c_str() ).addKey( "choice", pPick ).str();
        }

        static string findEngravingLabel( const Component& self, const BossRaidRow& entry, const BossRaidClassDef& )
        {
            const BossRaidEngravingDef& engraving = self._pCatalog->getEngravings()[static_cast<size_t>( entry._index )];
            return SW_LOCALIZED_MESSAGE( "BossRaid", "RowEngraving" ).addKey( "name", engraving._name.c_str() ).addInteger( "level", self._build.getEngravingLevel( entry._index ) ).str();
        }

        static string findGemLabel( const Component& self, const BossRaidRow& entry, const BossRaidClassDef& classDef )
        {
            const utf8* const pGem = BossRaidGemRow::get( self._build.getGem( entry._index ) )._pLabelKey;
            return SW_LOCALIZED_MESSAGE( "BossRaid", "RowGem" ).addKey( "skill", classDef._skillList[static_cast<size_t>( entry._index )]._name.c_str() ).addKey( "gem", pGem ).str();
        }

        static string findStartLabel( const Component&, const BossRaidRow&, const BossRaidClassDef& ) { return string{ SW_LOCKEYREF( "BossRaid", "RowStart" ) }; }

        static bool changeGate( Component& self, const BossRaidRow&, int32 step )
        {
            self._gateIndex = BossRaidGameModeComponentInternal::wrap( self._gateIndex + step, static_cast<int32>( self._pCatalog->getGates().size() ) );
            return true;
        }

        static bool changeClass( Component& self, const BossRaidRow&, int32 step )
        {
            self._build.cycleClass( *self._pCatalog, step );
            return true;
        }

        static bool changeTripod( Component& self, const BossRaidRow& entry, int32 )
        {
            const BossRaidClassDef& classDef = self._pCatalog->getClasses()[static_cast<size_t>( self._build.getClassIndex() )];
            return self._build.cycleSkillModifier( *self._pCatalog, *self._pTrees->find( classDef._tripodTree ), entry._index, entry._group );
        }

        static bool changeEngraving( Component& self, const BossRaidRow& entry, int32 )
        {
            self._build.cycleEngraving( *self._pCatalog, entry._index );
            return true;
        }

        static bool changeGem( Component& self, const BossRaidRow& entry, int32 )
        {
            self._build.cycleGem( *self._pCatalog, entry._index );
            return true;
        }

        static bool changeStart( Component&, const BossRaidRow&, int32 ) { return false; }

        static const Row& getRow( BossRaidRowType type )
        {
            static constexpr EnumArray<BossRaidRowType, Row> kRows = EnumArray<BossRaidRowType, Row>::makeKeyed( {
                {     BossRaidRowType::Gate,           { &RowOps::findGateLabel, &RowOps::changeGate }},
                {    BossRaidRowType::Class,         { &RowOps::findClassLabel, &RowOps::changeClass }},
                {   BossRaidRowType::Tripod,       { &RowOps::findTripodLabel, &RowOps::changeTripod }},
                {BossRaidRowType::Engraving, { &RowOps::findEngravingLabel, &RowOps::changeEngraving }},
                {      BossRaidRowType::Gem,             { &RowOps::findGemLabel, &RowOps::changeGem }},
                {    BossRaidRowType::Start,         { &RowOps::findStartLabel, &RowOps::changeStart }},
            } );
            return kRows[type];
        }
    };

    BossRaidGameModeComponent::BossRaidGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _pCatalog{}
        , _pTrees{}
        , _encounter{}
        , _build{}
        , _row{ 0 }
        , _gateIndex{ 0 }
        , _command{}
        , _localMember{ 0 }
        , _bReady{ SW_FALSE }
        , _bPreparing{ SW_TRUE }
        , _bFollowingHost{ SW_FALSE }
        , _bSpectator{ SW_FALSE }
        , _bInputServed{ SW_FALSE }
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
        if ( _pTrees->validateStatNames( BossRaidStat::kSkillNames ) == false )
            return false;
        if ( openProgress() == false )
            return false;
        _encounter = BossRaidEncounter{};
        _build.reset( *_pCatalog );
        _row        = 0;
        _gateIndex  = 0;
        _bPreparing = SW_TRUE;
        _command    = BossRaidCommand{};
        _hostTrack.clear();
        _selfPose.reset();
        _inputAcks.fill( NetInputAck{} );
        _localMember    = 0;
        _bFollowingHost = SW_FALSE;
        _bSpectator     = SW_FALSE;
        _bInputServed   = SW_FALSE;
        _bReady         = SW_TRUE;
        return true;
    }

    vector<BossRaidRow> BossRaidGameModeComponent::collectRows() const
    {
        vector<BossRaidRow> rows;
        if ( hasRun() == false )
            return rows;
        rows.push_back( BossRaidRow{ hashed_string{}, 0, BossRaidRowType::Gate } );
        rows.push_back( BossRaidRow{ hashed_string{}, 0, BossRaidRowType::Class } );

        const BossRaidClassDef&   classDef = _pCatalog->getClasses()[static_cast<size_t>( _build.getClassIndex() )];
        const SkillTreeDef* const pTree    = _pTrees->find( classDef._tripodTree );
        vector<hashed_string>     groups;
        for ( int32 slot = 0; slot < static_cast<int32>( classDef._skillList.size() ); ++slot )
        {
            BossRaidBuild::collectTripodGroups( classDef._skillList[static_cast<size_t>( slot )], *pTree, groups );
            for ( const hashed_string& group : groups )
            {
                rows.push_back( BossRaidRow{ group, slot, BossRaidRowType::Tripod } );
            }
        }
        for ( int32 slot = 0; slot < static_cast<int32>( _pCatalog->getEngravings().size() ); ++slot )
        {
            rows.push_back( BossRaidRow{ hashed_string{}, slot, BossRaidRowType::Engraving } );
        }
        for ( int32 slot = 0; slot < static_cast<int32>( classDef._skillList.size() ); ++slot )
        {
            rows.push_back( BossRaidRow{ hashed_string{}, slot, BossRaidRowType::Gem } );
        }
        rows.push_back( BossRaidRow{ hashed_string{}, 0, BossRaidRowType::Start } );
        return rows;
    }

    string BossRaidGameModeComponent::findRowLabel( int32 row ) const
    {
        const vector<BossRaidRow> rows = collectRows();
        if ( row < 0 || row >= static_cast<int32>( rows.size() ) )
            return string{};
        const BossRaidRow&      entry    = rows[static_cast<size_t>( row )];
        const BossRaidClassDef& classDef = _pCatalog->getClasses()[static_cast<size_t>( _build.getClassIndex() )];
        return RowOps::getRow( entry._type )._findLabel( *this, entry, classDef );
    }

    void BossRaidGameModeComponent::moveRow( int32 step )
    {
        const bool bPreparing = hasRun() && _bPreparing == SW_TRUE;
        const bool bOwnScreen = bPreparing && _bFollowingHost == SW_FALSE;
        if ( bOwnScreen == false || step == 0 )
            return;
        _row = BossRaidGameModeComponentInternal::wrap( _row + step, static_cast<int32>( collectRows().size() ) );
    }

    void BossRaidGameModeComponent::changeRow( int32 step )
    {
        const vector<BossRaidRow> rows       = collectRows();
        const bool                bOwnScreen = _bPreparing == SW_TRUE && _bFollowingHost == SW_FALSE; // 호스트를 따르는 판의 준비 화면은 호스트가 고른다
        const bool                bEditable  = bOwnScreen && step != 0;
        const bool                bRowValid  = 0 <= _row && _row < static_cast<int32>( rows.size() );
        if ( bEditable == false || bRowValid == false )
            return;
        const BossRaidRow& entry = rows[static_cast<size_t>( _row )];
        if ( RowOps::getRow( entry._type )._change( *this, entry, step ) )
            getSoundQueue().queueEvent( _chooseSound );
    }

    void BossRaidGameModeComponent::confirm()
    {
        const vector<BossRaidRow> rows       = collectRows();
        const bool                bRowValid  = 0 <= _row && _row < static_cast<int32>( rows.size() );
        const bool                bOwnScreen = _bPreparing == SW_TRUE && _bFollowingHost == SW_FALSE;
        if ( bOwnScreen == false || bRowValid == false )
            return;
        if ( rows[static_cast<size_t>( _row )]._type == BossRaidRowType::Start )
            startRaid();
    }

    bool BossRaidGameModeComponent::openProgress()
    {
        _progress.reset( *_pCatalog );
        _refusalCount = 0;
        if ( PlayerStatsSubsystem::openProgress( *this, _progress ) == false )
            return false;
        _progress.advanceTo( *_pCatalog, DeterministicRunUtil::nowUnixMilliseconds().count() / BossRaidGameModeComponentInternal::kMillisecondsPerSecond );
        return true;
    }

    void BossRaidGameModeComponent::saveProgress() const
    {
        PlayerStatsSubsystem::saveProgress( *this, _progress );
    }

    void BossRaidGameModeComponent::resetProgress()
    {
        if ( hasRun() == false )
            return;
        _progress.reset( *_pCatalog );
        _progress.advanceTo( *_pCatalog, DeterministicRunUtil::nowUnixMilliseconds().count() / BossRaidGameModeComponentInternal::kMillisecondsPerSecond );
        PlayerStatsSubsystem::resetProgress( *this, _progress );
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
        if ( _encounter.start( *_pCatalog, *_pTrees, _build, _gateIndex, getSeed() ) == false )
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
        vector<string>   parts;
        LocalizedMessage summary = stage == BossRaidPhase::Cleared ? SW_LOCALIZED_MESSAGE( "BossRaid", "ResultCleared" ) : SW_LOCALIZED_MESSAGE( "BossRaid", "ResultWiped" );
        parts.push_back( summary.addKey( "mvp", BossRaidGameModeComponentInternal::findMemberName( _encounter.findMvpIndex() ) ).str() );
        for ( int32 index = 0; index < static_cast<int32>( _encounter.getMembers().size() ); ++index )
        {
            const BossRaidMember& member = _encounter.getMembers()[static_cast<size_t>( index )];
            parts.push_back( SW_LOCALIZED_MESSAGE( "BossRaid", "ResultRank" )
                                 .addInteger( "rank", _encounter.computeDamageRank( index ) )
                                 .addKey( "member", BossRaidGameModeComponentInternal::findMemberName( index ) )
                                 .addInteger( "damage", static_cast<int32>( member._damage ) )
                                 .str() );
        }
        return LocalizedMessage::join( "  ", parts );
    }

    void BossRaidGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        if ( hasRun() == false )
            return;
        for ( NetInputAck& ack : _inputAcks )
        {
            ack.advance( frameTime ); // 준비 화면 · 쓰러진 동안에도 센다 — 클라이언트의 예측 틱도 쉬지 않는다
        }
        if ( _bPreparing == SW_TRUE )
        {
            if ( consumeAutoPlayStep( frameTime ) )
                startRaid();
            return;
        }
        const BossRaidPhase before       = _encounter.getPhase();
        const int32         counterCount = _encounter.getCounterCount();
        const int32         staggerCount = _encounter.getStaggerCount();
        _encounter.update( frameTime.count(), _command, isAutoPlayOn() );
        _command.clearPresses(); // 누름은 한 걸음에만 쓴다
        settle( before, counterCount, staggerCount );
    }

    void BossRaidGameModeComponent::settle( BossRaidPhase before, int32 counterCount, int32 staggerCount )
    {
        const BossRaidPhase stage = _encounter.getPhase();
        if ( _encounter.getCounterCount() > counterCount )
            getSoundQueue().queueEvent( _counterSound );
        if ( _encounter.getStaggerCount() > staggerCount )
            getSoundQueue().queueEvent( _staggerSound );
        if ( stage != before && stage == BossRaidPhase::Gimmick )
            getSoundQueue().queueEvent( _gimmickSound );
        // 걸음 밖에서(개발 명령) 끝난 관문도 여기서 끝낸다. 끝난 판은 `updateMatch` 가 다시 돌지 않는다
        if ( stage == BossRaidPhase::Cleared || stage == BossRaidPhase::Wiped )
        {
            SW_LOG_INFO_ID( "BossRaid.Result", "[BossRaid] %#", LocalizedText::resolveNow( findResultLine() ).c_str() );
            // 호스트가 연 관문에 따라 들어온 사람도 제 입장 조건이 되어야 이번 주 보상을 받는다(혼자 하는 판은 출정에서 이미 봤다)
            const bool bFoughtClear = stage == BossRaidPhase::Cleared && _bSpectator == SW_FALSE;
            const bool bRewarded    = bFoughtClear && _progress.getEntry( *_pCatalog, _gateIndex ) == BossRaidEntryResult::Open;
            if ( bRewarded && _progress.settleClear( *_pCatalog, _gateIndex ) )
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
        return hasRun() && _bPreparing == SW_FALSE ? optional<int32>{ _encounter.computeDamageRank( _localMember ) } : nullopt;
    }

    optional<int32> BossRaidGameModeComponent::findRemoteMemberCount() const
    {
        return hasRun() ? optional<int32>{ _encounter.countRemoteMembers() } : nullopt;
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

    bool BossRaidGameModeComponent::tryMakeHostSnapshot( BossRaidSnapshot& outSnapshot )
    {
        if ( hasRun() == false )
            return false;
        Archive archive;
        {
            StateIO io( archive );
            (void)serializeRaid( io );
        }
        if ( archive.isOk() == false || archive.getSize() > BossRaidSnapshot::kMaxStateBytes )
        {
            SW_LOG_ERROR_ID( "BossRaid.SnapshotTooLarge", "[BossRaid] 판 상태 %# 바이트를 스냅샷(상한 %#)에 싣지 못했다", archive.getSize(), BossRaidSnapshot::kMaxStateBytes );
            return false;
        }
        outSnapshot._stateBytes.assign( archive.getData(), archive.getData() + archive.getSize() );
        outSnapshot._serverTick = getOwner().getManager()->getSubsystem<SceneNetContextSubsystem>().getServerTick();
        return true;
    }

    vector<uint32> BossRaidGameModeComponent::makeInputAcks() const
    {
        vector<uint32> acks;
        for ( const NetInputAck& ack : _inputAcks )
        {
            acks.push_back( ack.computeTick() );
        }
        return acks;
    }

    bool BossRaidGameModeComponent::applyHostSnapshot( const BossRaidSnapshot& snapshot, Duration sendInterval )
    {
        if ( hasRun() == false )
            return false;
        // 끝나는 걸음을 함께 본 판만 치른다 — 준비 화면이나 처음 받은 판은 견줄 앞 걸음이 없다
        const bool          bFought      = _bFollowingHost == SW_TRUE && _bPreparing == SW_FALSE;
        const BossRaidPhase before       = _encounter.getPhase();
        const int32         counterCount = _encounter.getCounterCount();
        const int32         staggerCount = _encounter.getStaggerCount();
        Archive             archive( snapshot._stateBytes.data(), snapshot._stateBytes.size() );
        bool                bApplied = false;
        {
            StateIO io( archive );
            bApplied = serializeRaid( io );
        }
        if ( bApplied == false )
        {
            SW_LOG_WARNING_ID( "BossRaid.HostStateRejected", "[BossRaid] 호스트가 보낸 판(%# 바이트)을 읽지 못했거나 이쪽 데이터와 맞지 않아 버렸다", snapshot._stateBytes.size() );
            return false;
        }
        const bool bSeated = 0 <= snapshot._localMember && snapshot._localMember < BossRaidEncounter::kPartySize;
        _localMember       = bSeated ? snapshot._localMember : 0; // 자리가 없으면 호스트의 자리를 구경한다
        _bSpectator        = bSeated ? SW_FALSE : SW_TRUE;
        _bFollowingHost    = SW_TRUE;
        if ( _bPreparing == SW_TRUE )
        {
            _hostTrack.clear(); // 다음 관문의 자리를 지난 판에서 이어 그리지 않는다
        }
        else if ( _hostTrack.beginSample( snapshot._serverTick, sendInterval ) )
        {
            const vector<BossRaidMember>& members = _encounter.getMembers();
            for ( size_t index = 0; index < members.size(); ++index )
            {
                const BossRaidMember&   member   = members[index];
                const BossRaidClassDef& classDef = _pCatalog->getClasses()[static_cast<size_t>( member._classIndex )];
                _hostTrack.observe( index, float3{ member._position._x, 0.0f, member._position._y }, 0.0f, classDef._speed );
            }
            const float2& boss   = _encounter.getBossPosition();
            const float2& facing = _encounter.getBossFacing();
            _hostTrack.observe( BossRaidGameModeComponentInternal::kBossSlot, float3::fromHorizontal( boss ), OrientationUtil::computeYaw( float3::fromHorizontal( facing ) ), BossRaidEncounter::kBossSpeed );
            const size_t local    = static_cast<size_t>( _localMember );
            const uint32 inputAck = bSeated ? snapshot._inputAck : 0u;
            _bInputServed         = inputAck != 0 ? SW_TRUE : SW_FALSE;
            const auto walk       = [this]( const float2& position, const float2& move, float32 seconds )
            { return _encounter.computeMove( _localMember, position, move, seconds ); };
            if ( inputAck != 0 )
                (void)_selfPose.reconcile( inputAck, members[local]._position, walk );
        }
        const bool bFighting = _bPreparing == SW_FALSE && isMatchEnded() == false;
        if ( bFought && bFighting )
            settle( before, counterCount, staggerCount );
        return true;
    }

    void BossRaidGameModeComponent::followServerClock()
    {
        SceneNetContextSubsystem& link = getOwner().getMutableManager()->getSubsystem<SceneNetContextSubsystem>();
        if ( link.isBound() )
            _hostTrack.follow( link.getServerClock() );
    }

    void BossRaidGameModeComponent::predictLocalMember( GameSeconds frameTime, const BossRaidMemberInput& sent )
    {
        if ( isMatchEnded() )
            _selfPose.clearPrediction(); // 이 프레임이 마지막이다 — 녹이다 만 보정이 결과 화면에 굳지 않는다
        // 호스트가 내 입력을 받기 전과 자동 플레이 중에는 동료 판단이 그 자리를 몬다
        const bool   bOpen    = isEncounterOpen();
        const bool   bDriving = _bInputServed == SW_TRUE && sent._bAutoPlay == SW_FALSE && _bSpectator == SW_FALSE;
        const bool   bPredict = bOpen && bDriving && isMatchEnded() == false && _encounter.canMove( _localMember );
        const float2 served   = bOpen ? _encounter.getMembers()[static_cast<size_t>( _localMember )]._position : float2{ 0.0f, 0.0f };
        const float2 tracked  = bOpen ? computeTrackedMemberPosition( _localMember ) : served;
        const auto   walk     = [this]( const float2& position, const float2& move, float32 seconds )
        { return _encounter.computeMove( _localMember, position, move, seconds ); };
        _selfPose.update( frameTime, bPredict, tracked, served, sent.computeMove(), walk );
    }

    float2 BossRaidGameModeComponent::computeShownMemberPosition( int32 index ) const
    {
        const float2 tracked = computeTrackedMemberPosition( index );
        const bool   bSelf   = _bFollowingHost == SW_TRUE && index == _localMember;
        return bSelf ? _selfPose.computeShown( tracked ) : tracked;
    }

    float2 BossRaidGameModeComponent::computeTrackedMemberPosition( int32 index ) const
    {
        const optional<NetTrackPose> pose = _hostTrack.findPose( static_cast<size_t>( index ) );
        return pose.has_value() ? float2{ pose->_position._x, pose->_position._z } : _encounter.getMembers()[static_cast<size_t>( index )]._position;
    }

    float2 BossRaidGameModeComponent::computeShownBossPosition() const
    {
        const optional<NetTrackPose> pose = _hostTrack.findPose( BossRaidGameModeComponentInternal::kBossSlot );
        return pose.has_value() ? float2{ pose->_position._x, pose->_position._z } : _encounter.getBossPosition();
    }

    float2 BossRaidGameModeComponent::computeShownBossFacing() const
    {
        const optional<NetTrackPose> pose = _hostTrack.findPose( BossRaidGameModeComponentInternal::kBossSlot );
        return pose.has_value() ? float2{ MathUtil::sin( pose->_yaw ), MathUtil::cos( pose->_yaw ) } : _encounter.getBossFacing();
    }

    void BossRaidGameModeComponent::applyMemberInput( int32 memberIndex, const BossRaidMemberInput& input )
    {
        if ( input._bAutoPlay == SW_TRUE )
        {
            releaseMember( memberIndex );
            return;
        }
        // 값의 범위는 메시지 본문의 `PROPERTY( Min · Max )` 가 걸렀고, 없는 칸 · 닿지 않는 거리는 판이 거절한다
        BossRaidCommand command;
        command._move      = float2{ input._moveX, input._moveY };
        command._skillSlot = static_cast<int32>( input._skill ) - 1;
        command._itemSlot  = static_cast<int32>( input._item ) - 1;
        command._bIdentity = input._bIdentity == SW_TRUE;
        command._bSummon   = input._bSummon == SW_TRUE;
        if ( _encounter.commandMember( memberIndex, command ) ) // 0 번 · 범위 밖은 받지 않는다
            _inputAcks[static_cast<size_t>( memberIndex )].receive( input._tick );
    }

    void BossRaidGameModeComponent::releaseMember( int32 memberIndex )
    {
        _encounter.releaseMember( memberIndex );
        if ( 0 <= memberIndex && memberIndex < BossRaidEncounter::kPartySize )
            _inputAcks[static_cast<size_t>( memberIndex )].reset();
    }

    BossRaidMemberInput BossRaidGameModeComponent::makeMemberInput() const
    {
        const float2        move   = _command._move.clampedToLength( 1.0f );
        const bool          bSkill = 0 <= _command._skillSlot && _command._skillSlot < BossRaidMemberInput::kMaxSkill;
        const bool          bItem  = 0 <= _command._itemSlot && _command._itemSlot < BossRaidMemberInput::kMaxItem;
        BossRaidMemberInput input;
        input._tick      = _selfPose.getTick();
        input._moveX     = move._x;
        input._moveY     = move._y;
        input._skill     = bSkill ? static_cast<uint8>( _command._skillSlot + 1 ) : uint8{ 0 };
        input._item      = bItem ? static_cast<uint8>( _command._itemSlot + 1 ) : uint8{ 0 };
        input._bIdentity = _command._bIdentity ? SW_TRUE : SW_FALSE;
        input._bSummon   = _command._bSummon ? SW_TRUE : SW_FALSE;
        input._bAutoPlay = isAutoPlayOn() ? SW_TRUE : SW_FALSE;
        return input;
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
        return isEncounterOpen() ? optional<float32>{ _encounter.getMembers()[static_cast<size_t>( _localMember )]._health.getHealthRatio() } : nullopt;
    }

    optional<float32> BossRaidGameModeComponent::findShield() const
    {
        return isEncounterOpen() ? optional<float32>{ 1.0f - _encounter.computePartyGuard() } : nullopt;
    }

    optional<float32> BossRaidGameModeComponent::findIdentityFill() const
    {
        if ( isEncounterOpen() == false )
            return nullopt;
        const BossRaidMember& player = _encounter.getMembers()[static_cast<size_t>( _localMember )];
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
        const BossRaidMember&           player = _encounter.getMembers()[static_cast<size_t>( _localMember )];
        const vector<BossRaidSkillDef>& skills = _pCatalog->getClasses()[static_cast<size_t>( player._classIndex )]._skillList;
        const bool                      bHas   = skills.empty() == false && skills.front()._damage > 0.0f;
        return bHas ? optional<float32>{ player._skillList.front()._damage / skills.front()._damage } : nullopt;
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
        (void)serializeRaid( io ); // 거절한 판은 버리고 지금 판을 잇는다(오류는 남겼다)
    }

    bool BossRaidGameModeComponent::serializeRaid( StateIO& io )
    {
        io.header( BossRaidGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return false;
        // 사본에 읽고 끝까지 맞을 때만 갈아 끼운다. 읽을 판은 빈 판에서 시작한다 — 지금 판의 관문 설정(보스 체력 상한)으로 다른 관문의 상태를 거르지 않는다.
        BossRaidEncounter encounter  = io.isReading() ? BossRaidEncounter{} : _encounter;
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
        if ( io.isReading() == false )
            return io.isOk();
        if ( io.isOk() == false || hasRun() == false )
            return false;
        const bool bGateValid  = 0 <= gateIndex && gateIndex < static_cast<int32>( _pCatalog->getGates().size() );
        const bool bClassValid = 0 <= build.getClassIndex() && build.getClassIndex() < static_cast<int32>( _pCatalog->getClasses().size() );
        bool       bValid      = bGateValid && bClassValid;
        if ( bValid && bPreparing == false )
            bValid = encounter.bind( *_pCatalog );
        if ( bValid == false )
        {
            SW_LOG_ERROR_ID( "BossRaid.StateRejected", "[BossRaid] 저장한 판이 지금 데이터와 맞지 않아 버린다" );
            return false;
        }
        _encounter  = std::move( encounter );
        _build      = std::move( build );
        _row        = row;
        _gateIndex  = gateIndex;
        _bPreparing = bPreparing ? SW_TRUE : SW_FALSE;
        return true;
    }
} // namespace sw
