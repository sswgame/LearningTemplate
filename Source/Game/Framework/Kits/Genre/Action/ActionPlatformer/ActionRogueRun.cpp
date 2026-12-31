#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionRogueRun.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionGrapplingHook.h"
#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionPlatformerCatalog.h"
#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionPlatformerCombatSimulation.h"
#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunAccountProgress.h"

namespace sw
{
    namespace
    {
        constexpr int32 kActionRogueRunRewardChoiceCount = 3; ///< 한 번에 펴는 축복 · 가면 수(HUD 의 고르기 칸 수)

        constexpr const utf8* kStartChoiceID = "start";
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
                if ( _build.take( upgrades, id, &_permanent ) == false )
                    return false;
                clampVitals( def, upgrades );
                openPath( def, upgrades );
                return true;
            }
            case ActionRoguePhase::Mask:
            {
                if ( def.findMask( id ) == nullptr )
                    return false;
                if ( static_cast<int32>( _listMask.size() ) >= kMaskSlotCount )
                {
                    // 칸 순서가 쓴 가면 · 남는 가면 · 새 가면이다.
                    _listChoice.clear();
                    for ( const SkillRank& held : _listMask )
                    {
                        _listChoice.push_back( held._id );
                    }
                    _listChoice.push_back( id );
                    _phase = ActionRoguePhase::Discard;
                    return true;
                }
                _listMask.push_back( SkillRank{ id, 1 } );
                wearMask( def, upgrades ); // 첫 가면이면 바로 쓴다
                openBoonPhase( def, upgrades );
                return true;
            }
            case ActionRoguePhase::Discard:
            {
                // 든 가면을 버리면 그 칸에 새 가면(랭크 1)이 들어가고, 새 가면(마지막 칸)을 버리면 그대로다. 버린 가면은 남은 든 가면의 랭크를 하나씩 올린다.
                if ( def.findMask( _listChoice.back() ) == nullptr )
                    return false;
                for ( int32 heldSlot = 0; heldSlot < static_cast<int32>( _listMask.size() ); ++heldSlot )
                {
                    SkillRank& held = _listMask[static_cast<size_t>( heldSlot )];
                    if ( heldSlot == slot )
                    {
                        held = SkillRank{ _listChoice.back(), 1 };
                        continue;
                    }
                    const ActionMaskDef* const pKept = def.findMask( held._id );
                    if ( pKept != nullptr )
                        held._rank = MathUtil::min( held._rank + 1, pKept->_maxRank );
                }
                wearMask( def, upgrades );
                openBoonPhase( def, upgrades );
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
        const ActionMaskDef* const pStartMask = def.findMask( def._startMask );
        const bool                 bPools     = def._listCombo.empty() == false && def._listSpell.empty() == false;
        const bool                 bLoadout   = pStartMask != nullptr || bPools;
        if ( bLoadout == false || openChapter( def, 0 ) == false )
            return; // 준비 단계에 남는다. 까닭은 지도 · 카탈로그 읽기가 남긴다
        _build.clear();
        _listFood.clear();
        _listMask.clear();
        _satiety = 0;
        if ( pStartMask != nullptr )
        {
            _listMask.push_back( SkillRank{ pStartMask->_id, 1 } );
            wearMask( def, upgrades );
        }
        else
        {
            _comboID = def._listCombo[static_cast<size_t>( _random.nextInt( 0, static_cast<int32>( def._listCombo.size() ) - 1 ) )];
            _spellID = def._listSpell[static_cast<size_t>( _random.nextInt( 0, static_cast<int32>( def._listSpell.size() ) - 1 ) )];
        }
        _health = getMaxHealth( def, upgrades );
        _mana   = getMaxMana( def, upgrades );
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
        _listChoice.push_back( hashed_string( kStartChoiceID ) );
        for ( const RunUpgradeDef& upgrade : upgrades.getAll() )
        {
            if ( upgrade._type == RunUpgradeType::Permanent && VectorUtil::contains( listLocked, CatalogKey<RunUpgradeDef>{ upgrade._id } ) == false )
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
            _listChoice.push_back( pNode != nullptr ? pNode->_type : hashed_string{} );
        }
    }

    void ActionRogueRun::clearRoom( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades )
    {
        if ( _phase != ActionRoguePhase::Room )
            return;
        _gold += def._gold + getBonus( def, upgrades, hashed_string( ActionRogueRun::kGoldStat ) );
        _build.clearRoom();
        DepletionUtil::take( _satiety, def._satietyPerRoom );
        // 방 하나에서 한 명만 구한다 — 같은 종류의 방에 적은 시설은 문서 순서로 하나씩 열린다.
        const hashed_string roomType = getRoomType();
        for ( const ActionRogueFacilityDef& facility : def._listFacility )
        {
            if ( facility._roomType != roomType || VectorUtil::contains( _listRescued, facility._npcID ) )
                continue;
            _listRescued.push_back( facility._npcID );
            break;
        }
        const bool bLastChapter = _chapterIndex + 1 >= static_cast<int32>( def._listChapter.size() );
        if ( bLastChapter && _map.isFinished() )
        {
            _listChoice.clear();
            _gold  = def.capReturnGold( _gold );
            _phase = ActionRoguePhase::Won;
            return;
        }
        const bool bMaskOffered = VectorUtil::contains( def._listMaskRoom, roomType ) && openMaskPhase( def );
        if ( bMaskOffered == false )
            openBoonPhase( def, upgrades );
    }

    void ActionRogueRun::openBoonPhase( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades )
    {
        _build.roll( upgrades, RunBuild::makeMask( RunUpgradeType::Boon ), kActionRogueRunRewardChoiceCount, _random, _listChoice, &_permanent );
        if ( _listChoice.empty() )
            openPath( def, upgrades );
        else
            _phase = ActionRoguePhase::Boon;
    }

    bool ActionRogueRun::openMaskPhase( const ActionRogueDef& def )
    {
        vector<hashed_string> listOffer;
        for ( const ActionMaskDef& mask : def._listMask )
        {
            if ( VectorUtil::containsBy<&SkillRank::_id>( _listMask, mask._id ) == false )
                listOffer.push_back( mask._id );
        }
        if ( listOffer.empty() )
            return false;
        _random.shuffle( listOffer );
        listOffer.resize( MathUtil::min( listOffer.size(), static_cast<size_t>( kActionRogueRunRewardChoiceCount ) ) );
        _listChoice = std::move( listOffer );
        _phase      = ActionRoguePhase::Mask;
        return true;
    }

    void ActionRogueRun::wearMask( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades )
    {
        const ActionMaskDef* const pMask = findWornMask( def );
        if ( pMask == nullptr )
            return;
        _comboID = pMask->_comboID;
        _spellID = pMask->_spellID;
        clampVitals( def, upgrades );
    }

    void ActionRogueRun::clampVitals( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades )
    {
        _health = MathUtil::min( _health, getMaxHealth( def, upgrades ) );
        _mana   = MathUtil::min( _mana, getMaxMana( def, upgrades ) );
    }

    const ActionMaskDef* ActionRogueRun::swapMask( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades, ActionPlatformerCombatSimulation& combat )
    {
        const bool                 bBothHeld = _phase == ActionRoguePhase::Room && static_cast<int32>( _listMask.size() ) == kMaskSlotCount;
        const ActionMaskDef* const pSpare    = bBothHeld ? def.findMask( _listMask.back()._id ) : nullptr;
        if ( pSpare == nullptr || combat.switchCombo( pSpare->_comboID ) == false )
            return nullptr;
        std::swap( _listMask.front(), _listMask.back() );
        wearMask( def, upgrades );
        return pSpare;
    }

    const ActionMaskDef* ActionRogueRun::findWornMask( const ActionRogueDef& def ) const
    {
        return _listMask.empty() ? nullptr : def.findMask( _listMask.front()._id );
    }

    bool ActionRogueRun::isMaskStateValid( const ActionRogueDef& def ) const
    {
        if ( static_cast<int32>( _listMask.size() ) > kMaskSlotCount || VectorUtil::findDuplicateBy<&SkillRank::_id>( _listMask ) != nullptr )
            return false;
        for ( const SkillRank& held : _listMask )
        {
            const ActionMaskDef* const pMask   = def.findMask( held._id );
            const bool                 bRanked = pMask != nullptr && 1 <= held._rank && held._rank <= pMask->_maxRank;
            if ( bRanked == false )
                return false;
        }
        return true;
    }

    void ActionRogueRun::fail( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades )
    {
        _build.clear();
        _listFood.clear();
        _listMask.clear();
        _satiety = 0;
        _gold    = def.capReturnGold( _gold );
        openPreparePhase( def, upgrades );
    }

    void ActionRogueRun::hurt( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades, int32 damage )
    {
        (void)DepletionUtil::take( _health, MathUtil::max( 0, damage + getBonus( def, upgrades, hashed_string( ActionRogueRun::kTakenStat ) ) ) );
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
        DepletionUtil::restore( _mana, def._manaPerKill, getMaxMana( def, upgrades ) );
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
                (void)_build.take( upgrades, pFood->_upgrade.key(), &_permanent ); // 최대 랭크면 회복만 한다
            clampVitals( def, upgrades );
            DepletionUtil::restore( _health, pFood->_heal, getMaxHealth( def, upgrades ) );
            return pFood;
        }
        return nullptr;
    }

    int32 ActionRogueRun::getBonus( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades, const hashed_string& stat ) const
    {
        float32 value = 0.0f; // HUD 가 프레임마다 읽는다 — 블록을 짓지 않고 이름 하나만 더한다
        _permanent.addStat( upgrades, stat, value );
        _build.addStat( upgrades, stat, value );
        const ActionMaskDef* const pMask = findWornMask( def );
        if ( pMask != nullptr )
            pMask->addStat( _listMask.front()._rank, stat, value );
        return static_cast<int32>( value );
    }

    int32 ActionRogueRun::getMaxHealth( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades ) const
    {
        static const hashed_string s_healthStat( ActionRogueRun::kHealthStat );
        return MathUtil::max( 1, def._health + getBonus( def, upgrades, s_healthStat ) );
    }

    int32 ActionRogueRun::getMaxMana( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades ) const
    {
        static const hashed_string s_manaStat( ActionRogueRun::kManaStat );
        return MathUtil::max( 0, def._mana + getBonus( def, upgrades, s_manaStat ) );
    }

    void ActionRogueRun::describeChoices( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades, vector<string>& outListText ) const
    {
        outListText.clear();
        const bool bMasks    = _phase == ActionRoguePhase::Mask || _phase == ActionRoguePhase::Discard;
        const bool bUpgrades = bMasks == false && _phase != ActionRoguePhase::Path;
        for ( const hashed_string& choice : _listChoice )
        {
            // 이름은 원문이 키다(`*.actionplatformer.xml` · `*.runupgrades.xml` 수집 규칙). 버리기 · 값 · 저주 문구는 메시지라 그릴 때 지금 언어로 풀린다.
            const ActionMaskDef* const pMask = bMasks ? def.findMask( choice ) : nullptr;
            if ( pMask != nullptr )
            {
                if ( _phase == ActionRoguePhase::Discard )
                    outListText.push_back( SW_LOCALIZED_MESSAGE( "ActionPlatformer", "ChoiceDrop" ).addKey( "name", pMask->_name ).str() );
                else
                    outListText.push_back( pMask->_name );
                continue;
            }
            const RunUpgradeDef* pDef = bUpgrades ? upgrades.find( choice ) : nullptr;
            if ( pDef == nullptr )
            {
                outListText.push_back( string( choice.c_str() ) );
                continue;
            }
            if ( pDef->_type == RunUpgradeType::Permanent )
                outListText.push_back( SW_LOCALIZED_MESSAGE( "ActionPlatformer", "ChoicePrice" ).addKey( "name", pDef->_name ).addInteger( "price", pDef->_price ).str() );
            else if ( pDef->_curseRooms > 0 )
                outListText.push_back( SW_LOCALIZED_MESSAGE( "ActionPlatformer", "ChoiceCursed" ).addKey( "name", pDef->_name ).addInteger( "rooms", pDef->_curseRooms ).str() );
            else
                outListText.push_back( pDef->_name );
        }
    }

    hashed_string ActionRogueRun::getRoomType() const
    {
        const RunNode* pNode = _map.findNode( _map.getCurrent() );
        return pNode != nullptr ? pNode->_type : hashed_string{};
    }

    int32 ActionRogueRun::getRoomVariant() const
    {
        const RunNode* pNode = _map.findNode( _map.getCurrent() );
        return pNode != nullptr ? pNode->_floor + pNode->_column : 0;
    }

    void ActionRogueRun::findSpellTargets( const ActionSpellDef& spell, const float2& origin, const float2& aim, float32 width, const vector<float2>& listPosition, vector<int32>& outListIndex )
    {
        outListIndex.clear();
        if ( spell._type == ActionSpellType::Nova )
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
