#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidBuild.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/SkillTreeCatalog.h"

namespace sw
{
    namespace
    {
        struct BossRaidBuildInternal
        {
            /** @brief 고른 갈래를 스킬 트리 규칙(선행 · 층 · 배타 그룹)으로 배울 수 있고 점수 상한 안인지 답합니다. */
            static bool isAllowed( const SkillTreeDef& tree, const vector<hashed_string>& listTripod, int32 skillPoints )
            {
                vector<SkillRank> listRank;
                for ( const hashed_string& nodeID : listTripod )
                {
                    listRank.push_back( SkillRank{ nodeID, 1 } );
                }
                SkillTreeState state;
                state.initialize( &tree );
                return state.restoreRankList( listRank, 0, 0 ) && state.getSpentPoints() <= skillPoints;
            }
        };

        constexpr EnumArray<BossRaidGemType, BossRaidGemRow> kArrBossRaidGemRow = EnumArray<BossRaidGemType, BossRaidGemRow>::makeKeyed( {
            {    BossRaidGemType::None,                                { SW_LOCKEYREF( "BossRaid", "None" ), nullptr, nullptr }},
            {  BossRaidGemType::Damage,        { SW_LOCKEYREF( "BossRaid", "GemDamage" ), &BossRaidRules::_gemDamage, nullptr }},
            {BossRaidGemType::Cooldown, { SW_LOCKEYREF( "BossRaid", "GemCooldown" ), nullptr, &BossRaidRules::_gemCooldownCut }},
        } );
    } // namespace

    const BossRaidGemRow& BossRaidGemRow::get( BossRaidGemType type )
    {
        return kArrBossRaidGemRow[type];
    }

    void BossRaidBuild::reset( const BossRaidCatalog& catalog )
    {
        _classIndex = 0;
        _listTripod.clear();
        _listEngravingLevel.assign( catalog.getEngravings().size(), 0 );
        _listGem.clear();
        if ( catalog.getClasses().empty() == false )
            _listGem.assign( catalog.getClasses().front()._listSkill.size(), BossRaidGemType::None );
    }

    void BossRaidBuild::cycleClass( const BossRaidCatalog& catalog, int32 step )
    {
        const int32 count = static_cast<int32>( catalog.getClasses().size() );
        if ( count == 0 )
            return;
        _classIndex = MathUtil::wrapIndex( _classIndex + step, count );
        _listTripod.clear();
        _listGem.assign( catalog.getClasses()[static_cast<size_t>( _classIndex )]._listSkill.size(), BossRaidGemType::None );
    }

    void BossRaidBuild::collectTripodGroups( const BossRaidSkillDef& skill, const SkillTreeDef& tree, vector<hashed_string>& outListGroup )
    {
        outListGroup.clear();
        for ( const hashed_string& nodeID : skill._listTripod )
        {
            const SkillDef* const pNode = tree.findSkill( nodeID );
            if ( pNode != nullptr && VectorUtil::contains( outListGroup, pNode->_group ) == false )
                outListGroup.push_back( pNode->_group );
        }
    }

    hashed_string BossRaidBuild::findSelectedSkillModifier( const BossRaidSkillDef& skill, const SkillTreeDef& tree, const hashed_string& group ) const
    {
        for ( const hashed_string& nodeID : skill._listTripod )
        {
            const SkillDef* const pNode    = tree.findSkill( nodeID );
            const bool            bInGroup = pNode != nullptr && pNode->_group == group;
            if ( bInGroup && VectorUtil::contains( _listTripod, nodeID ) )
                return nodeID;
        }
        return hashed_string{};
    }

    bool BossRaidBuild::cycleSkillModifier( const BossRaidCatalog& catalog, const SkillTreeDef& tree, int32 skillIndex, const hashed_string& group )
    {
        const BossRaidClassDef& classDef = catalog.getClasses()[static_cast<size_t>( _classIndex )];
        if ( skillIndex < 0 || skillIndex >= static_cast<int32>( classDef._listSkill.size() ) )
            return false;
        const BossRaidSkillDef& skill = classDef._listSkill[static_cast<size_t>( skillIndex )];

        // 선택지: 없음 + 이 묶음의 마디(스킬이 적은 순서)
        vector<hashed_string> listChoice{ hashed_string{} };
        for ( const hashed_string& nodeID : skill._listTripod )
        {
            const SkillDef* const pNode = tree.findSkill( nodeID );
            if ( pNode != nullptr && pNode->_group == group )
                listChoice.push_back( nodeID );
        }
        const hashed_string picked  = findSelectedSkillModifier( skill, tree, group );
        size_t              current = 0;
        for ( size_t index = 1; index < listChoice.size(); ++index )
        {
            if ( listChoice[index] == picked )
                current = index;
        }
        for ( size_t offset = 1; offset < listChoice.size(); ++offset )
        {
            const hashed_string&  next = listChoice[( current + offset ) % listChoice.size()];
            vector<hashed_string> listCandidate;
            for ( const hashed_string& nodeID : _listTripod )
            {
                if ( picked.empty() || nodeID != picked )
                    listCandidate.push_back( nodeID );
            }
            if ( next.empty() == false )
                listCandidate.push_back( next );
            if ( BossRaidBuildInternal::isAllowed( tree, listCandidate, catalog.getRules()._skillPoints ) )
            {
                _listTripod = std::move( listCandidate );
                return true;
            }
        }
        return false;
    }

    void BossRaidBuild::cycleEngraving( const BossRaidCatalog& catalog, int32 engravingIndex )
    {
        if ( engravingIndex < 0 || engravingIndex >= static_cast<int32>( _listEngravingLevel.size() ) )
            return;
        int32 others = 0;
        for ( int32 index = 0; index < static_cast<int32>( _listEngravingLevel.size() ); ++index )
        {
            others += index == engravingIndex ? 0 : _listEngravingLevel[static_cast<size_t>( index )];
        }
        const int32 maxLevel = catalog.getEngravings()[static_cast<size_t>( engravingIndex )]._maxLevel;
        int32&      level    = _listEngravingLevel[static_cast<size_t>( engravingIndex )];
        const bool  bRoom    = level < maxLevel && others + level + 1 <= catalog.getRules()._engravingPoints;
        level                = bRoom ? level + 1 : 0;
    }

    void BossRaidBuild::cycleGem( const BossRaidCatalog& catalog, int32 skillIndex )
    {
        if ( skillIndex < 0 || skillIndex >= static_cast<int32>( _listGem.size() ) )
            return;
        BossRaidGemType& gem  = _listGem[static_cast<size_t>( skillIndex )];
        int32            used = 0;
        for ( const BossRaidGemType type : _listGem )
        {
            used += type == BossRaidGemType::None ? 0 : 1;
        }
        if ( gem == BossRaidGemType::None && used >= catalog.getRules()._gemCount )
            return;
        gem = EnumRange<BossRaidGemType>::getNextWrapped( gem );
    }

    int32 BossRaidBuild::getEngravingLevel( int32 index ) const
    {
        return 0 <= index && index < static_cast<int32>( _listEngravingLevel.size() ) ? _listEngravingLevel[static_cast<size_t>( index )] : 0;
    }

    BossRaidGemType BossRaidBuild::getGem( int32 skillIndex ) const
    {
        return 0 <= skillIndex && skillIndex < static_cast<int32>( _listGem.size() ) ? _listGem[static_cast<size_t>( skillIndex )] : BossRaidGemType::None;
    }
} // namespace sw
