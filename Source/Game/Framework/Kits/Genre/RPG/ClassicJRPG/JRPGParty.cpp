#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/JRPGParty.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"

#include "Foundation/Reflection/ReflectTypeName.h"

#include <utility>

namespace sw
{
    namespace
    {
        /** @brief 틱마다 쓰는 이름입니다. 리터럴을 매번 intern 하지 않도록 한 번만 만듭니다. */
        struct JRPGPartyInternal
        {
            static constexpr int32 kNoProficiency = -1; ///< 비급을 막 얻었을 때의 '이전 숙련도' — 숙련도 0 에 풀리는 기술도 새로 푼 것으로 알린다

            static const hashed_string& getAttackName()
            {
                static const hashed_string s_name{ JRPGGearStat::kAttack };
                return s_name;
            }

            static const hashed_string& getGuardWindowName()
            {
                static const hashed_string s_name{ JRPGGearStat::kGuardWindow };
                return s_name;
            }

            static const hashed_string& getDefenseName()
            {
                static const hashed_string s_name{ JRPGGearStat::kDefense };
                return s_name;
            }
        };
    } // namespace

    bool JRPGMember::hasLearnedSpell( const hashed_string& spellID ) const
    {
        return VectorUtil::contains( _spells, spellID );
    }

    optional<int32> JRPGMember::findProficiency( const hashed_string& manualID ) const
    {
        const JRPGSkillBookProgress* pProgress = VectorUtil::findBy<&JRPGSkillBookProgress::_manualID>( _manualList, manualID );
        return pProgress != nullptr ? optional<int32>{ pProgress->_proficiency } : nullopt;
    }

    bool JRPGMember::isStateValid( const JRPGCatalog& catalog ) const
    {
        const bool bKnown          = _id.empty() == false && catalog.findClass( _classID ) != nullptr && _level.getLevel() <= catalog.getCurve().getMaxLevel();
        const bool bKnownAndUnique = bKnown && VectorUtil::findDuplicate( _spells ) == nullptr && VectorUtil::findDuplicateBy<&JRPGSkillBookProgress::_manualID>( _manualList ) == nullptr;
        if ( bKnownAndUnique == false )
            return false;
        const bool bSubClassValid = _subClassID.empty() || ( _subClassID != _classID && catalog.findClass( _subClassID ) != nullptr );
        if ( bSubClassValid == false || VectorUtil::findDuplicate( _passiveList ) != nullptr )
            return false;
        for ( const hashed_string& passiveID : _passiveList )
        {
            if ( catalog.findPassive( passiveID ) == nullptr )
                return false;
        }
        for ( const hashed_string& spellID : _spells )
        {
            if ( catalog.findSpell( spellID ) == nullptr )
                return false;
        }
        for ( const JRPGSkillBookProgress& progress : _manualList )
        {
            if ( catalog.findSkillBook( progress._manualID ) == nullptr )
                return false;
        }
        if ( VectorUtil::findDuplicateBy<&NamedCount::_id>( _pastClasses ) != nullptr )
            return false;
        for ( const NamedCount& past : _pastClasses )
        {
            const bool bLevelInCurve = 1 <= past._count && past._count <= catalog.getCurve().getMaxLevel();
            if ( catalog.findClass( past._id ) == nullptr || bLevelInCurve == false )
                return false;
        }
        // 칸마다의 하한(음수 거절)은 `PROPERTY( Min = 0 )` 이 읽을 때 지킨다(C 배열 `_stats` 은 원소마다). 여기는 칸 사이 상한만 본다.
        return getStat( JRPGStat::MaxHP ) >= 1 && _hp <= getStat( JRPGStat::MaxHP ) && _mp <= getStat( JRPGStat::MaxMP ) && _inner <= JRPGParty::kInnerMax;
    }

    JRPGParty::JRPGParty( const JRPGCatalog& catalog, const ItemCatalog& itemCatalog, Inventory& inventory, Wallet& wallet, string_view equipLayout )
        : _eventBuffer{}
        , _equipLayout{ string( equipLayout ) }
        , _pCatalog{ &catalog }
        , _pItemCatalog{ &itemCatalog }
        , _pInventory{ &inventory }
        , _pWallet{ &wallet }
    {
    }

    expected<int32> JRPGParty::addMember( const hashed_string& memberID, string_view name, const hashed_string& classID, int32 level )
    {
        const JRPGClassDef* pClass           = _pCatalog->findClass( classID );
        const bool          bCannotAddMember = pClass == nullptr || memberID.empty() || static_cast<int32>( _members.size() ) >= kMaxMembers || findMemberIndex( memberID ).has_value();
        if ( bCannotAddMember )
            return unexpected( Error{ ErrorType::InvalidArgument, "empty or duplicate member id, unknown class, or the party is full" } );

        JRPGMember member;
        member._id      = memberID;
        member._classID = classID;
        member._name    = string( name );
        member._equipment.emplace( *_pItemCatalog, _equipLayout, nullptr, nullptr );
        for ( int32 index = 0; index < kJRPGStatCount; ++index )
        {
            member._stats[index] = pClass->_base.get( static_cast<JRPGStat>( index ) );
        }
        const int32 targetLevel = MathUtil::clamp( level, 1, _pCatalog->getCurve().getMaxLevel() );
        member._level.setLevel( _pCatalog->getCurve(), targetLevel );
        _members.push_back( member );

        const int32 memberIndex = static_cast<int32>( _members.size() ) - 1;
        learnSpellsAtLevel( memberIndex, *pClass, 1 );
        for ( int32 grownLevel = 2; grownLevel <= targetLevel; ++grownLevel )
        {
            growOneLevel( memberIndex, *pClass );
            learnSpellsAtLevel( memberIndex, *pClass, grownLevel );
        }
        if ( pClass->_manualID.empty() == false )
            learnSkillBook( memberIndex, pClass->_manualID );
        JRPGMember& added = _members.back();
        added._hp         = added.getStat( JRPGStat::MaxHP );
        added._mp         = added.getStat( JRPGStat::MaxMP );
        _eventBuffer.clear(); // 처음 만든 멤버의 성장은 알리지 않는다
        return memberIndex;
    }

    JRPGClassChangeResult JRPGParty::changeClass( int32 memberIndex, const hashed_string& classID, int32 minLevel )
    {
        if ( VectorUtil::isValidIndex( _members, memberIndex ) == false )
            return JRPGClassChangeResult::UnknownMember;
        const JRPGClassDef* pClass = _pCatalog->findClass( classID );
        if ( pClass == nullptr )
            return JRPGClassChangeResult::UnknownClass;
        JRPGMember& member = _members[static_cast<size_t>( memberIndex )];
        if ( member._classID == classID )
            return JRPGClassChangeResult::SameClass;
        if ( member.isAlive() == false )
            return JRPGClassChangeResult::Dead;
        if ( member._level.getLevel() < minLevel )
            return JRPGClassChangeResult::LevelTooLow;
        if ( pClass->_requiredItem.empty() == false && _pInventory->hasItem( pClass->_requiredItem.key() ) == false )
            return JRPGClassChangeResult::MissingItem;
        vector<NamedCount> pastClasses = member._pastClasses;
        int32&             pastLevel   = NamedCount::edit( pastClasses, member._classID );
        pastLevel                      = MathUtil::max( pastLevel, member._level.getLevel() );
        if ( JobTree::isMet( pClass->_requires, pastClasses ) == false )
            return JRPGClassChangeResult::MissingRequirement;

        member._pastClasses = std::move( pastClasses );
        member._classID     = classID;
        if ( member._subClassID == classID )
            member._subClassID = hashed_string{};
        for ( int32& stat : member._stats )
        {
            stat /= 2;
        }
        member._stats[static_cast<size_t>( JRPGStat::MaxHP )] = MathUtil::max( 1, member.getStat( JRPGStat::MaxHP ) );
        member._hp                                            = MathUtil::clamp( member._hp, 1, member.getStat( JRPGStat::MaxHP ) );
        member._mp                                            = MathUtil::clamp( member._mp, 0, member.getStat( JRPGStat::MaxMP ) );
        member._level.setLevel( _pCatalog->getCurve(), 1 );
        pushEvent( JRPGPartyEvent::Type::ClassChanged, memberIndex, 1, classID );
        learnSpellsAtLevel( memberIndex, *pClass, 1 );
        if ( pClass->_manualID.empty() == false )
            learnSkillBook( memberIndex, pClass->_manualID );
        return JRPGClassChangeResult::Ok;
    }

    JRPGClassChangeResult JRPGParty::setSubClass( int32 memberIndex, const hashed_string& classID )
    {
        if ( VectorUtil::isValidIndex( _members, memberIndex ) == false )
            return JRPGClassChangeResult::UnknownMember;
        const JRPGClassDef* pClass = _pCatalog->findClass( classID );
        if ( pClass == nullptr )
            return JRPGClassChangeResult::UnknownClass;
        JRPGMember& member = _members[static_cast<size_t>( memberIndex )];
        if ( member._classID == classID || member._subClassID == classID )
            return JRPGClassChangeResult::SameClass;
        if ( member.isAlive() == false )
            return JRPGClassChangeResult::Dead;
        if ( pClass->_requiredItem.empty() == false && _pInventory->hasItem( pClass->_requiredItem.key() ) == false )
            return JRPGClassChangeResult::MissingItem;
        vector<NamedCount> pastClasses = member._pastClasses;
        int32&             mainLevel   = NamedCount::edit( pastClasses, member._classID );
        mainLevel                      = MathUtil::max( mainLevel, member._level.getLevel() );
        if ( JobTree::isMet( pClass->_requires, pastClasses ) == false )
            return JRPGClassChangeResult::MissingRequirement;
        member._subClassID = classID;
        pushEvent( JRPGPartyEvent::Type::ClassChanged, memberIndex, 1, classID );
        return JRPGClassChangeResult::Ok;
    }

    void JRPGParty::setPassive( int32 memberIndex, const vector<hashed_string>& passiveIDs )
    {
        if ( VectorUtil::isValidIndex( _members, memberIndex ) )
            _members[static_cast<size_t>( memberIndex )]._passiveList = passiveIDs;
    }

    void JRPGParty::collectTrainingPassive( int32 memberIndex, vector<hashed_string>& outPassiveList ) const
    {
        if ( VectorUtil::isValidIndex( _members, memberIndex ) == false )
            return;
        const JRPGMember& member = _members[static_cast<size_t>( memberIndex )];
        for ( const PassiveDef& rule : _pCatalog->getPassiveRules()._passiveList )
        {
            const JRPGPassiveDef& passive = *_pCatalog->findPassive( rule._id ); // 표와 정의는 같은 읽기가 채운다
            bool                  bGiven  = passive._classID == member._classID || ( member._subClassID.empty() == false && passive._classID == member._subClassID );
            for ( const EquipmentSlot& slot : member.requireEquipment().getSlots() )
            {
                bGiven = bGiven || ( passive._item.empty() == false && slot._item.isEmpty() == false && slot._item._itemID == passive._item.key() );
            }
            if ( bGiven )
                outPassiveList.push_back( passive._id );
        }
    }

    float32 JRPGParty::sumPassive( int32 memberIndex, JRPGPassiveEffect effect ) const
    {
        if ( VectorUtil::isValidIndex( _members, memberIndex ) == false )
            return 0.0f;
        const JRPGMember&     member = _members[static_cast<size_t>( memberIndex )];
        vector<hashed_string> activeList;
        collectTrainingPassive( memberIndex, activeList );
        // 직업이 주는 것은 끼우기 전에는 효과가 없다(옥토패스 서포트 어빌리티). 장비가 주는 것만 남긴다.
        VectorUtil::removeIf( activeList, [this]( const hashed_string& passiveID )
        { return _pCatalog->findPassive( passiveID )->_item.empty(); } );
        for ( const hashed_string& passiveID : member._passiveList )
        {
            if ( VectorUtil::contains( activeList, passiveID ) == false )
                activeList.push_back( passiveID );
        }
        float32 sum = 0.0f;
        for ( const hashed_string& passiveID : activeList )
        {
            const JRPGPassiveDef* pPassive = _pCatalog->findPassive( passiveID );
            sum += pPassive != nullptr && pPassive->_effect == effect ? pPassive->_value : 0.0f;
        }
        return sum;
    }

    int32 JRPGParty::addXP( int32 memberIndex, int64 amount )
    {
        const bool bCannotAddExp = VectorUtil::isValidIndex( _members, memberIndex ) == false || amount <= 0;
        if ( bCannotAddExp )
            return 0;
        const JRPGClassDef* pClass = _pCatalog->findClass( _members[static_cast<size_t>( memberIndex )]._classID );
        if ( pClass == nullptr )
            return 0;
        const int32 startLevel = _members[static_cast<size_t>( memberIndex )]._level.getLevel();
        const int32 gained     = _members[static_cast<size_t>( memberIndex )]._level.addXP( _pCatalog->getCurve(), amount );
        for ( int32 step = 1; step <= gained; ++step )
        {
            growOneLevel( memberIndex, *pClass );
            pushEvent( JRPGPartyEvent::Type::LevelUp, memberIndex, startLevel + step );
            learnSpellsAtLevel( memberIndex, *pClass, startLevel + step );
        }
        return gained;
    }

    int64 JRPGParty::distributeRewards( int64 exp, int64 gold )
    {
        if ( gold > 0 )
            _pWallet->add( _pCatalog->getCurrency(), gold );
        const int32 aliveCount = countAlive();
        if ( aliveCount <= 0 || exp <= 0 )
            return 0;
        const int64 share = exp / aliveCount;
        for ( int32 memberIndex = 0; memberIndex < getMemberCount(); ++memberIndex )
        {
            if ( _members[static_cast<size_t>( memberIndex )].isAlive() == false )
                continue;
            pushEvent( JRPGPartyEvent::Type::ExpGained, memberIndex, static_cast<int32>( share ) );
            (void)addXP( memberIndex, share );
        }
        return share;
    }

    bool JRPGParty::restAtInn( int64 pricePerMember )
    {
        const int64 price = MathUtil::max<int64>( 0, pricePerMember ) * countAlive();
        if ( price > 0 && _pWallet->trySpend( _pCatalog->getCurrency(), price ) == false )
            return false;
        for ( JRPGMember& member : _members )
        {
            if ( member.isAlive() == false )
                continue;
            member._hp = member.getStat( JRPGStat::MaxHP );
            member._mp = member.getStat( JRPGStat::MaxMP );
        }
        pushEvent( JRPGPartyEvent::Type::Rested, nullopt, static_cast<int32>( price ) );
        return true;
    }

    bool JRPGParty::reviveAtChurch( int32 memberIndex, int64 pricePerLevel )
    {
        if ( VectorUtil::isValidIndex( _members, memberIndex ) == false )
            return false;
        JRPGMember& member = _members[static_cast<size_t>( memberIndex )];
        if ( member.isAlive() )
            return false;
        const int64 price = MathUtil::max<int64>( 0, pricePerLevel ) * member._level.getLevel();
        if ( price > 0 && _pWallet->trySpend( _pCatalog->getCurrency(), price ) == false )
            return false;
        member._hp = member.getStat( JRPGStat::MaxHP );
        pushEvent( JRPGPartyEvent::Type::Revived, memberIndex, static_cast<int32>( price ) );
        return true;
    }

    void JRPGParty::learnSkillBook( int32 memberIndex, const hashed_string& manualID )
    {
        const bool bCannotLearnManual = VectorUtil::isValidIndex( _members, memberIndex ) == false || _pCatalog->findSkillBook( manualID ) == nullptr;
        if ( bCannotLearnManual )
            return;
        JRPGMember& member = _members[static_cast<size_t>( memberIndex )];
        if ( member.findProficiency( manualID ).has_value() )
            return;
        member._manualList.push_back( JRPGSkillBookProgress{ manualID, 0 } );
        pushUnlockedTechniques( memberIndex, *_pCatalog->findSkillBook( manualID ), JRPGPartyInternal::kNoProficiency, 0 );
    }

    void JRPGParty::addProficiency( int32 memberIndex, const hashed_string& manualID, int32 amount )
    {
        if ( VectorUtil::isValidIndex( _members, memberIndex ) == false || amount <= 0 )
            return;
        const JRPGSkillBookDef* pManual = _pCatalog->findSkillBook( manualID );
        if ( pManual == nullptr )
            return;
        for ( JRPGSkillBookProgress& progress : _members[static_cast<size_t>( memberIndex )]._manualList )
        {
            if ( progress._manualID != manualID )
                continue;
            const int32 before = progress._proficiency;
            progress._proficiency += amount;
            pushUnlockedTechniques( memberIndex, *pManual, before, progress._proficiency );
            return;
        }
    }

    void JRPGParty::pushUnlockedTechniques( int32 memberIndex, const JRPGSkillBookDef& manual, int32 before, int32 after )
    {
        for ( const JRPGSkillBookLevel& stage : manual._stages )
        {
            if ( before < stage._proficiency && stage._proficiency <= after )
                pushEvent( JRPGPartyEvent::Type::TechniqueUnlocked, memberIndex, stage._proficiency, stage._techniqueID );
        }
    }

    void JRPGParty::pollEvents( vector<JRPGPartyEvent>& outEvents )
    {
        _eventBuffer.takeAll( outEvents );
    }

    void JRPGParty::serializeState( StateIO& io )
    {
        io.reflected( *this );
        if ( io.isOk() == false )
            return;
        // 장비는 리플렉션 밖 값이다 — 멤버마다 낀 칸(칸 이름 + 아이템 인스턴스)을 싣는다(id 만 쓰면 닳은 장비가 새것이 된다). 슬롯 구성은 만들 때 받은 것이다.
        vector<EquipmentSlot> wornList;
        for ( JRPGMember& member : _members )
        {
            if ( io.isReading() )
                member._equipment.emplace( *_pItemCatalog, _equipLayout, nullptr, nullptr );
            Equipment& equipment = member.requireEquipment();
            equipment.serializeWorn( io, wornList );
            if ( io.isOk() == false )
                return;
            if ( io.isWriting() )
                continue;
            Inventory refused{ *_pItemCatalog, 0 }; // 칸이 없는 가방 — 지금 슬롯 구성에 낄 수 없는 것이 하나라도 있으면 깨진 상태다
            equipment.restoreWorn( wornList, refused );
            if ( io.validate( refused.getOverflow().empty() ) == false )
                return;
            // 카탈로그 · 칸 사이 검사만 손으로 — 칸마다의 범위는 `PROPERTY( Min )` 이 지킨다(레벨 칸은 안쪽 구조체라 그 형식의 손 검사를 여기서 한다)
            io.validate( member.isStateValid( *_pCatalog ) && member._level.getXP() <= member._level.getTotalXP() );
        }
        if ( io.isWriting() || io.isOk() == false )
            return;
        io.validate( _members.size() <= static_cast<size_t>( kMaxMembers ) && VectorUtil::findDuplicateBy<&JRPGMember::_id>( _members ) == nullptr );
        _eventBuffer.clear();
    }

    bool JRPGParty::canUseSpell( int32 memberIndex, const hashed_string& spellID ) const
    {
        if ( VectorUtil::isValidIndex( _members, memberIndex ) == false )
            return false;
        const JRPGMember& member = _members[static_cast<size_t>( memberIndex )];
        if ( member.hasLearnedSpell( spellID ) || isTechniqueUnlocked( memberIndex, spellID ) )
            return true;
        const JRPGClassDef* pSubClass = member._subClassID.empty() ? nullptr : _pCatalog->findClass( member._subClassID );
        if ( pSubClass == nullptr )
            return false;
        const int32 subLevel = MathUtil::max( 1, NamedCount::get( member._pastClasses, member._subClassID ) ); // 거친 적 없는 부직업은 1 레벨 주문까지
        for ( const JRPGLearnEntry& learn : pSubClass->_learns )
        {
            if ( learn._spellID == spellID && learn._level <= subLevel )
                return true;
        }
        return false;
    }

    bool JRPGParty::isTechniqueUnlocked( int32 memberIndex, const hashed_string& techniqueID ) const
    {
        if ( VectorUtil::isValidIndex( _members, memberIndex ) == false )
            return false;
        const JRPGSpellDef* pSpell = _pCatalog->findSpell( techniqueID );
        if ( pSpell == nullptr || pSpell->_manualID.empty() )
            return false;
        const JRPGSkillBookDef* pManual     = _pCatalog->findSkillBook( pSpell->_manualID );
        const optional<int32>   proficiency = _members[static_cast<size_t>( memberIndex )].findProficiency( pSpell->_manualID );
        if ( pManual == nullptr || proficiency.has_value() == false )
            return false;
        for ( const JRPGSkillBookLevel& stage : pManual->_stages )
        {
            if ( stage._techniqueID == techniqueID )
                return *proficiency >= stage._proficiency;
        }
        return false;
    }

    int32 JRPGParty::computeAttack( int32 memberIndex ) const
    {
        if ( VectorUtil::isValidIndex( _members, memberIndex ) == false )
            return 0;
        const JRPGMember& member = _members[static_cast<size_t>( memberIndex )];
        return member.getStat( JRPGStat::Strength ) + static_cast<int32>( member.requireEquipment().sumStat( JRPGPartyInternal::getAttackName() ) );
    }

    int32 JRPGParty::computeDefense( int32 memberIndex ) const
    {
        if ( VectorUtil::isValidIndex( _members, memberIndex ) == false )
            return 0;
        const JRPGMember& member = _members[static_cast<size_t>( memberIndex )];
        return member.getStat( JRPGStat::Vitality ) / 2 + static_cast<int32>( member.requireEquipment().sumStat( JRPGPartyInternal::getDefenseName() ) );
    }

    float32 JRPGParty::computeGuardWindowScale( int32 memberIndex ) const
    {
        if ( VectorUtil::isValidIndex( _members, memberIndex ) == false )
            return 1.0f;
        return 1.0f + _members[static_cast<size_t>( memberIndex )].requireEquipment().sumStat( JRPGPartyInternal::getGuardWindowName() );
    }

    int32 JRPGParty::countAlive() const
    {
        return ContainerUtil::countIf( _members, []( const JRPGMember& member )
        { return member.isAlive(); } );
    }

    optional<int32> JRPGParty::findMemberIndex( const hashed_string& memberID ) const
    {
        return VectorUtil::findIndexBy<&JRPGMember::_id, int32>( _members, memberID );
    }

    void JRPGParty::growOneLevel( int32 memberIndex, const JRPGClassDef& classDef )
    {
        JRPGMember& member = _members[static_cast<size_t>( memberIndex )];
        for ( int32 index = 0; index < kJRPGStatCount; ++index )
        {
            member._stats[index] += classDef._growth.get( static_cast<JRPGStat>( index ) );
        }
        // 오른 최대치만큼 지금 HP 와 MP 도 오른다(쓰러진 멤버는 그대로 둔다).
        if ( member.isAlive() )
        {
            DepletionUtil::restore( member._hp, classDef._growth._maxHP, member.getStat( JRPGStat::MaxHP ) );
            DepletionUtil::restore( member._mp, classDef._growth._maxMP, member.getStat( JRPGStat::MaxMP ) );
        }
    }

    void JRPGParty::learnSpellsAtLevel( int32 memberIndex, const JRPGClassDef& classDef, int32 level )
    {
        JRPGMember& member = _members[static_cast<size_t>( memberIndex )];
        for ( const JRPGLearnEntry& learn : classDef._learns )
        {
            // 모르는 주문은 카탈로그 읽기가 이미 오류로 알렸다. 배우면 세이브가 읽히지 않는다.
            const bool bNewAtLevel = learn._level == level && member.hasLearnedSpell( learn._spellID ) == false;
            if ( bNewAtLevel == false || _pCatalog->findSpell( learn._spellID ) == nullptr )
                continue;
            member._spells.push_back( learn._spellID );
            pushEvent( JRPGPartyEvent::Type::LearnedSpell, memberIndex, level, learn._spellID );
        }
    }

    void JRPGParty::pushEvent( JRPGPartyEvent::Type type, optional<int32> memberIndex, int32 value, const hashed_string& id )
    {
        JRPGPartyEvent event;
        event._type        = type;
        event._memberIndex = memberIndex;
        event._value       = value;
        event._id          = id;
        _eventBuffer.push( event );
    }
} // namespace sw
