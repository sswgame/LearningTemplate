#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/MonsterHuntMutagens.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/MonsterHuntCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    MonsterHuntMutagens::MonsterHuntMutagens( const MonsterHuntCatalog& catalog, int32 characterLevel )
        : _pCatalog{ &catalog }
        , _characterLevel{ characterLevel }
    {
        for ( const MonsterHuntSlotGroupDef& def : catalog.getSlotGroups() )
        {
            Group group;
            group._skillList.resize( static_cast<size_t>( def._slotCount ) );
            _groupList.push_back( group );
        }
    }

    MonsterHuntSlotResult MonsterHuntMutagens::equipSkill( int32 group, int32 slot, const hashed_string& skillID )
    {
        if ( isValidSlot( group, slot ) == false )
            return MonsterHuntSlotResult::InvalidSlot;
        if ( isGroupOpen( group ) == false )
            return MonsterHuntSlotResult::Locked;
        for ( int32 groupIndex = 0; groupIndex < getGroupCount(); ++groupIndex )
        {
            const vector<hashed_string>& skills = _groupList[static_cast<size_t>( groupIndex )]._skillList;
            for ( int32 slotIndex = 0; slotIndex < static_cast<int32>( skills.size() ); ++slotIndex )
            {
                const bool bSameSlot          = groupIndex == group && slotIndex == slot;
                const bool bDuplicateEquipped = bSameSlot == false && skillID.empty() == false && skills[static_cast<size_t>( slotIndex )] == skillID;
                if ( bDuplicateEquipped )
                    return MonsterHuntSlotResult::AlreadyEquipped;
            }
        }
        _groupList[static_cast<size_t>( group )]._skillList[static_cast<size_t>( slot )] = skillID;
        return MonsterHuntSlotResult::Ok;
    }

    MonsterHuntSlotResult MonsterHuntMutagens::equipMutagen( int32 group, const hashed_string& mutagenID )
    {
        if ( group < 0 || group >= getGroupCount() )
            return MonsterHuntSlotResult::InvalidSlot;
        if ( isGroupOpen( group ) == false )
            return MonsterHuntSlotResult::Locked;
        const bool bNamed        = mutagenID.empty() == false;
        const bool bKnownMutagen = bNamed && _pCatalog->findMutagen( mutagenID ) != nullptr;
        if ( bNamed && bKnownMutagen == false )
            return MonsterHuntSlotResult::UnknownMutagen;
        _groupList[static_cast<size_t>( group )]._mutagenID = mutagenID;
        return MonsterHuntSlotResult::Ok;
    }

    void MonsterHuntMutagens::clearSlot( int32 group, int32 slot )
    {
        if ( isValidSlot( group, slot ) )
            _groupList[static_cast<size_t>( group )]._skillList[static_cast<size_t>( slot )] = hashed_string{};
    }

    bool MonsterHuntMutagens::isGroupOpen( int32 group ) const
    {
        const MonsterHuntSlotGroupDef* const pGroup = VectorUtil::findAt( _pCatalog->getSlotGroups(), group );
        return pGroup != nullptr && _characterLevel >= pGroup->_requiredLevel;
    }

    hashed_string MonsterHuntMutagens::getSkill( int32 group, int32 slot ) const
    {
        return isValidSlot( group, slot ) ? _groupList[static_cast<size_t>( group )]._skillList[static_cast<size_t>( slot )] : hashed_string{};
    }

    hashed_string MonsterHuntMutagens::getMutagen( int32 group ) const
    {
        return 0 <= group && group < getGroupCount() ? _groupList[static_cast<size_t>( group )]._mutagenID : hashed_string{};
    }

    int32 MonsterHuntMutagens::countMatches( int32 group ) const
    {
        const hashed_string          mutagenID = getMutagen( group );
        const MonsterHuntMutagenDef* pMutagen  = mutagenID.empty() == false ? _pCatalog->findMutagen( mutagenID ) : nullptr;
        if ( pMutagen == nullptr || pMutagen->_color.empty() )
            return 0;
        return ContainerUtil::countIf( _groupList[static_cast<size_t>( group )]._skillList, [this, pMutagen]( const hashed_string& skillID )
        { return skillID.empty() == false && _pCatalog->getSkillColor( skillID ) == pMutagen->_color; } );
    }

    void MonsterHuntMutagens::addStats( StatBlock& inoutStats ) const
    {
        for ( int32 group = 0; group < getGroupCount(); ++group )
        {
            const hashed_string          mutagenID    = getMutagen( group );
            const MonsterHuntMutagenDef* pMutagen     = mutagenID.empty() ? nullptr : _pCatalog->findMutagen( mutagenID );
            const bool                   bSkipMutagen = pMutagen == nullptr || pMutagen->_statID.empty() || isGroupOpen( group ) == false;
            if ( bSkipMutagen )
                continue;
            inoutStats.addValue( pMutagen->_statID, pMutagen->_value + static_cast<float32>( countMatches( group ) ) * pMutagen->_matchValue );
        }
    }

    void MonsterHuntMutagens::collectEquippedSkills( vector<hashed_string>& outSkills ) const
    {
        outSkills.clear();
        for ( int32 group = 0; group < getGroupCount(); ++group )
        {
            if ( isGroupOpen( group ) == false )
                continue;
            for ( const hashed_string& skillID : _groupList[static_cast<size_t>( group )]._skillList )
            {
                if ( skillID.empty() == false )
                    outSkills.push_back( skillID );
            }
        }
    }

    bool MonsterHuntMutagens::isValidSlot( int32 group, int32 slot ) const
    {
        return 0 <= group && group < getGroupCount() && 0 <= slot && slot < static_cast<int32>( _groupList[static_cast<size_t>( group )]._skillList.size() );
    }

    void MonsterHuntMutagens::serializeState( StateIO& io )
    {
        // 그룹 수 · 그룹마다 칸 수는 카탈로그(설정)가 정하므로 저장한 그룹을 읽은 뒤 지금 구성의 같은 자리에 맞춘다(감사 A-6). 줄어 밖에 남은 칸의 장착은 풀린다 —
        // 장착은 가진 스킬 · 변이를 가리키는 선택일 뿐이라 풀어도 잃는 것이 없다(가진 것은 이 상태 밖에 있다). 늘어난 칸은 비어 있다.
        const vector<Group> layouts = io.isReading() ? _groupList : vector<Group>{};
        io.reflected( *this );
        if ( io.isWriting() || io.isOk() == false )
            return;
        vector<hashed_string> seenSkills;
        for ( const Group& saved : _groupList )
        {
            for ( const hashed_string& skillID : saved._skillList )
            {
                if ( skillID.empty() )
                    continue;
                if ( io.validate( VectorUtil::addUnique( seenSkills, skillID ) ) == false ) // `equipSkill` 의 `AlreadyEquipped` 와 같은 약속 — 겹치면 색 맞춤을 두 번 센다
                    return;
            }
            if ( io.validate( saved._mutagenID.empty() || _pCatalog->findMutagen( saved._mutagenID ) != nullptr ) == false )
                return;
        }
        vector<Group> fittedList;
        fittedList.reserve( layouts.size() );
        for ( size_t groupIndex = 0; groupIndex < layouts.size(); ++groupIndex )
        {
            Group fitted{ vector<hashed_string>( layouts[groupIndex]._skillList.size() ), hashed_string{} };
            if ( groupIndex < _groupList.size() )
            {
                const Group& saved = _groupList[groupIndex];
                for ( size_t slot = 0; slot < saved._skillList.size() && slot < fitted._skillList.size(); ++slot )
                {
                    fitted._skillList[slot] = saved._skillList[slot];
                }
                fitted._mutagenID = saved._mutagenID;
            }
            fittedList.push_back( std::move( fitted ) );
        }
        _groupList = std::move( fittedList );
    }

} // namespace sw
