#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionRogueRun.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionGrapplingHook.h"
#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionPlatformerCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunAccountProgress.h"

namespace sw
{
    namespace
    {
        struct ActionRogueRunInternal
        {
            static constexpr int32 kBoonCount = 3;

            static constexpr const utf8* kStartChoiceID = "start";
        };
    } // namespace

    void ActionRogueRun::serializeState( StateIO& io )
    {
        io.reflected( *this );
    }

    void ActionRogueRun::initialize( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades, uint32 seed )
    {
        *this = ActionRogueRun{};
        _random.setSeed( seed );
        _health = def._health;
        _mana   = def._mana;
        openPreparePhase( def, upgrades );
    }

    RunAccountProgress ActionRogueRun::captureProgress() const
    {
        RunAccountProgress progress;
        progress._permanent   = _permanent;
        progress._gold        = _gold;
        progress._runCount    = _runCount;
        progress._listRescued = _listRescued;
        return progress;
    }

    bool ActionRogueRun::applyProgress( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades, const RunAccountProgress& progress )
    {
        for ( const hashed_string& npcID : progress._listRescued )
        {
            if ( VectorUtil::containsBy<&ActionRogueFacilityDef::_npcID>( def._listFacility, npcID ) == false )
                return false;
        }
        _permanent   = progress._permanent;
        _gold        = progress._gold;
        _runCount    = progress._runCount;
        _listRescued = progress._listRescued;
        openPreparePhase( def, upgrades );
        return true;
    }

    bool ActionRogueRun::choose( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades, int32 slot )
    {
        if ( slot < 0 || slot >= static_cast<int32>( _listChoice.size() ) )
            return false;
        const hashed_string id = _listChoice[static_cast<size_t>( slot )];
        switch ( _phase )
        {
            case ActionRoguePhase::Prepare:
            {
                if ( slot == kStartSlot )
                {
                    startRun( def, upgrades );
                    return _phase == ActionRoguePhase::Path;
                }
                return _permanent.buy( upgrades, id, _gold );
            }
            case ActionRoguePhase::Path:
            {
                vector<int32> listNode;
                _map.collectChoices( listNode );
                if ( slot >= static_cast<int32>( listNode.size() ) || _map.moveTo( listNode[static_cast<size_t>( slot )] ) == false )
                    return false;
                _listChoice.clear();
                _roomSeed = DeterministicRandom32::deriveSeed( _random.getState(), static_cast<uint32>( _map.getCurrent() ) ); // 판의 수열을 쓰지 않는다 — 방의 모습이 바뀌어도 축복 · 지도가 그대로다
                _phase    = ActionRoguePhase::Room;
                return true;
            }
            case ActionRoguePhase::Boon:
            {
                if ( _build.take( upgrades, id ) == false )
                    return false;
                _health = MathUtil::min( _health, getMaxHealth( def, upgrades ) );
                _mana   = MathUtil::min( _mana, getMaxMana( def, upgrades ) );
                openPath( def, upgrades );
                return true;
            }
            case ActionRoguePhase::Room:
            case ActionRoguePhase::Won:
            {
                break;
            }
        }
        return false;
    }

    void ActionRogueRun::startRun( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades )
    {
        const bool bPools = def._listCombo.empty() == false && def._listSpell.empty() == false;
        if ( bPools == false || openChapter( def, 0 ) == false )
            return; // 준비 단계에 남는다. 까닭은 지도 · 카탈로그 읽기가 남긴다
        _build.clear();
        _listFood.clear();
        _satiety = 0;
        _comboID = def._listCombo[static_cast<size_t>( _random.nextInt( 0, static_cast<int32>( def._listCombo.size() ) - 1 ) )];
        _spellID = def._listSpell[static_cast<size_t>( _random.nextInt( 0, static_cast<int32>( def._listSpell.size() ) - 1 ) )];
        _health  = getMaxHealth( def, upgrades );
        _mana    = getMaxMana( def, upgrades );
        ++_runCount;
        openPath( def, upgrades );
    }

    void ActionRogueRun::openPreparePhase( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades )
    {
        vector<CatalogKey<RunUpgradeDef>> listLocked;
        for ( const ActionRogueFacilityDef& facility : def._listFacility )
        {
            if ( VectorUtil::contains( _listRescued, facility._npcID ) == false )
                listLocked.insert( listLocked.end(), facility._listUpgrade.begin(), facility._listUpgrade.end() );
        }
        _phase = ActionRoguePhase::Prepare;
        _listChoice.clear();
        _listChoice.push_back( hashed_string( ActionRogueRunInternal::kStartChoiceID ) );
        for ( const RunUpgradeDef& upgrade : upgrades.getAll() )
        {
            if ( upgrade._kind == RunUpgradeKind::Permanent && VectorUtil::contains( listLocked, CatalogKey<RunUpgradeDef>{ upgrade._id } ) == false )
                _listChoice.push_back( upgrade._id );
        }
    }

    bool ActionRogueRun::openChapter( const ActionRogueDef& def, int32 chapterIndex )
    {
        const ActionRogueChapterDef* const pChapter = VectorUtil::findAt( def._listChapter, chapterIndex );
        const uint32                       mapSeed  = _random.nextUint() | 1u; // 지도 시드는 0 이 아니어야 한다
        if ( pChapter == nullptr || _map.generate( pChapter->makeMapRules(), mapSeed ) == false )
            return false;
        _chapterIndex = chapterIndex;
        return true;
    }

    void ActionRogueRun::openPath( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades )
    {
        if ( _map.isFinished() && openChapter( def, _chapterIndex + 1 ) == false )
        {
            fail( def, upgrades ); // 카탈로그 읽기가 모든 챕터의 지도를 그어 봤다 — 갈 곳 없는 갈림길에 세우지 않는다
            return;
        }
        _phase = ActionRoguePhase::Path;
        _listChoice.clear();
        vector<int32> listNode;
        _map.collectChoices( listNode );
        for ( const int32 nodeIndex : listNode )
        {
            const RunNode* pNode = _map.findNode( nodeIndex );
            _listChoice.push_back( pNode != nullptr ? pNode->_kind : hashed_string{} );
        }
    }

    void ActionRogueRun::clearRoom( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades )
    {
        if ( _phase != ActionRoguePhase::Room )
            return;
        _gold += def._gold + getBonus( upgrades, hashed_string( ActionRogueStat::kGold ) );
        _build.clearRoom();
        _satiety = MathUtil::max( 0, _satiety - def._satietyPerRoom );
        // 방 하나에서 한 명만 구한다 — 같은 종류의 방에 적은 시설은 문서 순서로 하나씩 열린다.
        const hashed_string roomKind = getRoomKind();
        for ( const ActionRogueFacilityDef& facility : def._listFacility )
        {
            if ( facility._roomKind != roomKind || VectorUtil::contains( _listRescued, facility._npcID ) )
                continue;
            _listRescued.push_back( facility._npcID );
            break;
        }
        const bool bLastChapter = _chapterIndex + 1 >= static_cast<int32>( def._listChapter.size() );
        if ( bLastChapter && _map.isFinished() )
        {
            _listChoice.clear();
            _phase = ActionRoguePhase::Won;
            return;
        }
        _build.roll( upgrades, RunBuild::makeMask( RunUpgradeKind::Boon ), ActionRogueRunInternal::kBoonCount, _random, _listChoice );
        if ( _listChoice.empty() )
            openPath( def, upgrades );
        else
            _phase = ActionRoguePhase::Boon;
    }

    void ActionRogueRun::fail( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades )
    {
        _build.clear();
        _listFood.clear();
        _satiety = 0;
        openPreparePhase( def, upgrades );
    }

    void ActionRogueRun::hurt( const RunUpgradeCatalog& upgrades, int32 damage )
    {
        (void)DepletionUtil::take( _health, MathUtil::max( 0, damage + getBonus( upgrades, hashed_string( ActionRogueStat::kTaken ) ) ) );
    }

    bool ActionRogueRun::spendMana( int32 cost )
    {
        if ( _mana < cost )
            return false;
        _mana -= cost;
        return true;
    }

    void ActionRogueRun::gainMana( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades )
    {
        _mana = MathUtil::min( _mana + def._manaPerKill, getMaxMana( def, upgrades ) );
    }

    void ActionRogueRun::takeFood( const hashed_string& foodID )
    {
        _listFood.push_back( foodID );
    }

    const ActionFoodDef* ActionRogueRun::eatFood( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades, const ActionPlatformerCatalog& catalog )
    {
        if ( _phase == ActionRoguePhase::Prepare || _phase == ActionRoguePhase::Won )
            return nullptr;
        for ( size_t index = 0; index < _listFood.size(); ++index )
        {
            const ActionFoodDef* pFood = catalog.findFood( _listFood[index] );
            const bool           bFits = pFood != nullptr && _satiety + pFood->_satiety <= def._satietyMax;
            if ( bFits == false )
                continue;
            _listFood.erase( _listFood.begin() + static_cast<ptrdiff_t>( index ) );
            _satiety += pFood->_satiety;
            if ( pFood->_upgrade.empty() == false )
                (void)_build.take( upgrades, pFood->_upgrade.key() ); // 최대 랭크면 회복만 한다
            _health = MathUtil::min( _health + pFood->_heal, getMaxHealth( def, upgrades ) );
            _mana   = MathUtil::min( _mana, getMaxMana( def, upgrades ) );
            return pFood;
        }
        return nullptr;
    }

    int32 ActionRogueRun::getBonus( const RunUpgradeCatalog& upgrades, const hashed_string& stat ) const
    {
        StatBlock stats;
        _permanent.computeStats( upgrades, stats );
        _build.computeStats( upgrades, stats );
        return static_cast<int32>( stats.getValue( stat ) );
    }

    int32 ActionRogueRun::getMaxHealth( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades ) const
    {
        return MathUtil::max( 1, def._health + getBonus( upgrades, hashed_string( ActionRogueStat::kHealth ) ) );
    }

    int32 ActionRogueRun::getMaxMana( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades ) const
    {
        return MathUtil::max( 0, def._mana + getBonus( upgrades, hashed_string( ActionRogueStat::kMana ) ) );
    }

    void ActionRogueRun::describeChoices( const RunUpgradeCatalog& upgrades, vector<string>& outListText ) const
    {
        outListText.clear();
        for ( const hashed_string& choice : _listChoice )
        {
            const RunUpgradeDef* pDef = _phase == ActionRoguePhase::Path ? nullptr : upgrades.find( choice );
            if ( pDef == nullptr )
            {
                outListText.push_back( string( choice.c_str() ) );
                continue;
            }
            // 이름은 원문이 키다(`*.runupgrades.xml` 수집 규칙). 값 · 저주 문구는 메시지라 그릴 때 지금 언어로 풀린다.
            if ( pDef->_kind == RunUpgradeKind::Permanent )
                outListText.push_back( SW_LOCALIZED_MESSAGE( "ActionPlatformer", "ChoicePrice" ).addKey( "name", pDef->_name ).addInteger( "price", pDef->_price ).str() );
            else if ( pDef->_curseRooms > 0 )
                outListText.push_back( SW_LOCALIZED_MESSAGE( "ActionPlatformer", "ChoiceCursed" ).addKey( "name", pDef->_name ).addInteger( "rooms", pDef->_curseRooms ).str() );
            else
                outListText.push_back( pDef->_name );
        }
    }

    hashed_string ActionRogueRun::getRoomKind() const
    {
        const RunNode* pNode = _map.findNode( _map.getCurrent() );
        return pNode != nullptr ? pNode->_kind : hashed_string{};
    }

    int32 ActionRogueRun::getRoomVariant() const
    {
        const RunNode* pNode = _map.findNode( _map.getCurrent() );
        return pNode != nullptr ? pNode->_floor + pNode->_column : 0;
    }

    void ActionRogueRun::findSpellTargets( const ActionSpellDef& spell, const float2& origin, const float2& aim, float32 width, const vector<float2>& listPosition, vector<int32>& outListIndex )
    {
        outListIndex.clear();
        if ( spell._kind == ActionSpellKind::Nova )
        {
            for ( size_t index = 0; index < listPosition.size(); ++index )
            {
                if ( float2::getDistance( origin, listPosition[index] ) <= spell._range )
                    outListIndex.push_back( static_cast<int32>( index ) );
            }
            return;
        }
        const optional<int32> nearest = ActionGrapplingHook::findTarget( origin, aim, spell._range, width, true, listPosition );
        if ( nearest.has_value() )
            outListIndex.push_back( *nearest );
    }
} // namespace sw
