#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Estate/EstateState.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/ScopedRollback.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Kits/Feature/World/Estate/EstateCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/LifeSkillComponent.h"

namespace sw
{
    namespace
    {
        struct EstateStateInternal
        {
            /** @brief 마을에서 @p listNode 만 지나 닿는 거점입니다. 마을 자신도 든다. */
            static vector<hashed_string> collectReachable( const EstateCatalog& catalog, const vector<hashed_string>& listNode )
            {
                vector<hashed_string> listReached;
                for ( const EstateNodeDef& node : catalog.getNodes() )
                {
                    if ( node._town == node._id )
                        listReached.push_back( node._id );
                }
                for ( size_t index = 0; index < listReached.size(); ++index )
                {
                    const hashed_string current = listReached[index];
                    for ( const EstateLinkDef& link : catalog.getLinks() )
                    {
                        const bool bFrom = link._from == current;
                        if ( bFrom == false && link._to != current )
                            continue;
                        const hashed_string& next = bFrom ? link._to : link._from;
                        if ( VectorUtil::contains( listNode, next ) )
                            (void)VectorUtil::addUnique( listReached, next );
                    }
                }
                return listReached;
            }

            /**
             * @brief 창고가 받는 꼴(보통 묶음 — 품질 0 · 개체 상태 없음 · 닳지 않음)의 @p item @p count 개입니다. `deposit` 이 빼고 `countPlain` 이 세는 조각이다.
             * @details 창고는 id 와 수만 적고(`EstateStock`) 찾을 때 보통 새것으로 돌려준다 — 품질 묶음 · 개체 상태가 있는 것 · 닳은 것을 받으면 그 값이 사라진다.
             */
            static InventorySlot makePlainPiece( const hashed_string& item, int32 count )
            {
                InventorySlot plain;
                plain._itemID = item;
                plain._count  = count;
                return plain;
            }

            /** @brief 재고 · 수요 목록에서 마을과 물건이 같은 칸입니다(없으면 nullptr). */
            template <typename TList>
            static auto findByTownItem( TList& list, const hashed_string& town, const hashed_string& item )
            {
                return VectorUtil::findIf( list, [&town, &item]( const auto& entry )
                { return entry._town == town && entry._item == item; } );
            }
        };
    } // namespace

    bool EstateState::isConnected( const EstateCatalog& catalog, const hashed_string& node ) const
    {
        const EstateNodeDef* const pNode = catalog.findNode( node );
        return pNode != nullptr && ( pNode->_town == pNode->_id || VectorUtil::contains( _listNode, node ) );
    }

    int32 EstateState::computeUsedContribution( const EstateCatalog& catalog ) const
    {
        int32 used = 0;
        for ( const hashed_string& id : _listNode )
        {
            const EstateNodeDef* const pNode = catalog.findNode( id );
            used += pNode != nullptr ? pNode->_cost : 0;
        }
        return used;
    }

    int32 EstateState::getStock( const hashed_string& town, const hashed_string& item ) const
    {
        const EstateStock* const pStock = EstateStateInternal::findByTownItem( _listStock, town, item );
        return pStock != nullptr ? pStock->_count : 0;
    }

    int32 EstateState::getAffinity( const hashed_string& person ) const
    {
        const EstateBond* const pBond = VectorUtil::findBy<&EstateBond::_person>( _listBond, person );
        return pBond != nullptr ? pBond->_affinity : 0;
    }

    bool EstateState::hasKnowledge( const hashed_string& topic ) const
    {
        return VectorUtil::contains( _listKnowledge, topic );
    }

    int32 EstateState::computePrice( const EstateCatalog& catalog, const hashed_string& town, const hashed_string& item, const LifeSkillComponent* pLifeSkill ) const
    {
        const EstateGoodDef* const pGood = catalog.findGood( item );
        if ( pGood == nullptr )
            return 0;
        const EstateDemand* const pDemand  = EstateStateInternal::findByTownItem( _listDemand, town, item );
        const float32             factor   = pDemand != nullptr ? pDemand->_factor : 1.0f;
        const EstateRootDef&      root     = catalog.getRoot();
        const float32             distance = 1.0f + pGood->_perKm * catalog.computeDistance( pGood->_origin, town );
        const float32             affinity = 1.0f + root._affinityBonus * static_cast<float32>( getAffinity( root._trader ) );
        const int32               level    = pLifeSkill != nullptr ? pLifeSkill->getYieldBonus( LifeSkillType::Trading ) : 0;
        const float32             skill    = 1.0f + root._tradeBonus * static_cast<float32>( level );
        return static_cast<int32>( MathUtil::round( static_cast<float32>( pGood->_price ) * distance * affinity * skill * factor ) );
    }

    EstateResult EstateState::connect( const EstateCatalog& catalog, const hashed_string& node )
    {
        const EstateNodeDef* const pNode = catalog.findNode( node );
        if ( pNode == nullptr )
            return EstateResult::Unknown;
        if ( isConnected( catalog, node ) )
            return EstateResult::Already;
        bool bLinked = false;
        for ( const EstateLinkDef& link : catalog.getLinks() )
        {
            bLinked = bLinked || ( link._from == node && isConnected( catalog, link._to ) ) || ( link._to == node && isConnected( catalog, link._from ) );
        }
        if ( bLinked == false )
            return EstateResult::NotLinked;
        if ( computeUsedContribution( catalog ) + pNode->_cost > catalog.getRoot()._contribution )
            return EstateResult::NoContribution;
        _listNode.push_back( node );
        learn( pNode->_knowledge );
        return EstateResult::Ok;
    }

    EstateResult EstateState::disconnect( const EstateCatalog& catalog, const hashed_string& node )
    {
        if ( VectorUtil::contains( _listNode, node ) == false )
            return EstateResult::NotConnected;
        if ( VectorUtil::findBy<&EstateHiredWorker::_node>( _listHire, node ) != nullptr )
            return EstateResult::InUse;
        vector<hashed_string> listRest = _listNode;
        VectorUtil::removeIf( listRest, [&node]( const hashed_string& id )
        { return id == node; } );
        const vector<hashed_string> listReached = EstateStateInternal::collectReachable( catalog, listRest );
        for ( const hashed_string& id : listRest )
        {
            if ( VectorUtil::contains( listReached, id ) == false )
                return EstateResult::InUse;
        }
        _listNode = std::move( listRest );
        return EstateResult::Ok;
    }

    EstateResult EstateState::hire( const EstateCatalog& catalog, const hashed_string& worker, const hashed_string& node, Wallet& wallet )
    {
        const EstateWorkerDef* const pWorker = catalog.findWorker( worker );
        const EstateNodeDef* const   pNode   = catalog.findNode( node );
        const bool                   bKnown  = pWorker != nullptr && pNode != nullptr && pNode->_product.key().empty() == false;
        if ( bKnown == false )
            return EstateResult::Unknown;
        if ( isConnected( catalog, node ) == false )
            return EstateResult::NotConnected;
        if ( VectorUtil::findBy<&EstateHiredWorker::_worker>( _listHire, worker ) != nullptr )
            return EstateResult::Already;
        if ( pWorker->_person.empty() == false && getAffinity( pWorker->_person ) < pWorker->_affinity )
            return EstateResult::NoAffinity;
        if ( pWorker->_hire > 0 && wallet.trySpend( catalog.getRoot()._currency, pWorker->_hire ) == false )
            return EstateResult::NoMoney;
        _listHire.push_back( EstateHiredWorker{ worker, node, 0.0f, pWorker->_stamina } );
        return EstateResult::Ok;
    }

    EstateResult EstateState::dismiss( const hashed_string& worker )
    {
        const size_t removedCount = VectorUtil::removeIf( _listHire, [&worker]( const EstateHiredWorker& hired )
        { return hired._worker == worker; } );
        return removedCount > 0 ? EstateResult::Ok : EstateResult::Unknown;
    }

    EstateResult EstateState::feed( const EstateCatalog& catalog, const hashed_string& worker, const hashed_string& food, Inventory& bag )
    {
        EstateHiredWorker* const     pHire = VectorUtil::findBy<&EstateHiredWorker::_worker>( _listHire, worker );
        const EstateWorkerDef* const pDef  = catalog.findWorker( worker );
        if ( pHire == nullptr || pDef == nullptr )
            return EstateResult::Unknown;
        for ( const ItemStaminaDef& def : catalog.getFoods() )
        {
            if ( def._item.key() != food )
                continue;
            if ( pHire->_stamina >= pDef->_stamina )
                return EstateResult::Already;
            if ( bag.consumeItem( food, 1 ) == false )
                return EstateResult::NoItems;
            DepletionUtil::restore( pHire->_stamina, def._stamina, pDef->_stamina );
            return EstateResult::Ok;
        }
        return EstateResult::Unknown;
    }

    void EstateState::advanceHours( const EstateCatalog& catalog, int32 hours )
    {
        for ( int32 hour = 0; hour < hours; ++hour )
        {
            for ( EstateHiredWorker& hired : _listHire )
            {
                const EstateWorkerDef* const pWorker  = catalog.findWorker( hired._worker );
                const EstateNodeDef* const   pNode    = catalog.findNode( hired._node );
                const bool                   bResting = pWorker == nullptr || pNode == nullptr || hired._stamina <= 0;
                if ( bResting )
                    continue;
                hired._progress += pWorker->_speed;
                const float32 need = static_cast<float32>( pNode->_jobHours );
                while ( hired._progress >= need && hired._stamina > 0 )
                {
                    hired._progress -= need;
                    --hired._stamina;
                    addStock( pNode->_town, pNode->_product.key(), pNode->_amount );
                }
                if ( hired._stamina <= 0 )
                    hired._progress = 0.0f;
            }
            for ( EstateShipment& shipment : _listShipment )
            {
                if ( --shipment._left <= 0 )
                    addStock( shipment._to, shipment._item, shipment._count );
            }
            VectorUtil::removeIf( _listShipment, []( const EstateShipment& shipment )
            { return shipment._left <= 0; } );
            for ( EstateDemand& demand : _listDemand )
            {
                const EstateGoodDef* const pGood = catalog.findGood( demand._item );
                if ( pGood != nullptr )
                    demand._factor = MathUtil::min( 1.0f, demand._factor + pGood->_recovery );
            }
        }
    }

    EstateResult EstateState::ship( const EstateCatalog& catalog, const hashed_string& from, const hashed_string& to, const hashed_string& item, int32 count )
    {
        const EstateNodeDef* const pFrom = catalog.findNode( from );
        const EstateNodeDef* const pTo   = catalog.findNode( to );
        const bool                 bTown = pFrom != nullptr && pTo != nullptr && pFrom->_town == from && pTo->_town == to && from != to;
        if ( bTown == false )
            return EstateResult::Unknown;
        if ( count <= 0 || getStock( from, item ) < count )
            return EstateResult::NoItems;
        addStock( from, item, -count );
        const float32 travel = catalog.computeDistance( from, to ) / catalog.getRoot()._transportSpeed;
        const int32   hours  = MathUtil::max( 1, static_cast<int32>( MathUtil::ceil( travel ) ) );
        _listShipment.push_back( EstateShipment{ to, item, count, hours } );
        return EstateResult::Ok;
    }

    EstateResult EstateState::withdraw( const hashed_string& town, const hashed_string& item, int32 count, Inventory& bag )
    {
        if ( count <= 0 || getStock( town, item ) < count )
            return EstateResult::NoItems;
        if ( bag.tryAddItem( item, count ) == false )
            return EstateResult::NoRoom;
        addStock( town, item, -count );
        return EstateResult::Ok;
    }

    EstateResult EstateState::deposit( const EstateCatalog& catalog, const hashed_string& town, const hashed_string& item, int32 count, Inventory& bag )
    {
        const EstateNodeDef* const pTown = catalog.findNode( town );
        if ( pTown == nullptr || pTown->_town != town )
            return EstateResult::Unknown;
        if ( count <= 0 )
            return EstateResult::NoItems;
        if ( bag.removeStack( EstateStateInternal::makePlainPiece( item, count ) ) == false )
            return bag.getItemCount( item ) >= count ? EstateResult::NotPlain : EstateResult::NoItems;
        addStock( town, item, count );
        return EstateResult::Ok;
    }

    int32 EstateState::countPlain( const Inventory& bag, const hashed_string& item )
    {
        return bag.countRemovable( EstateStateInternal::makePlainPiece( item, 1 ) );
    }

    EstateResult EstateState::sell( const EstateCatalog& catalog, const hashed_string& town, const hashed_string& item, int32 count, Wallet& wallet, LifeSkillComponent* pLifeSkill )
    {
        const EstateGoodDef* const pGood  = catalog.findGood( item );
        const EstateNodeDef* const pTown  = catalog.findNode( town );
        const bool                 bKnown = pGood != nullptr && pTown != nullptr && pTown->_town == town;
        if ( bKnown == false )
            return EstateResult::Unknown;
        if ( count <= 0 || getStock( town, item ) < count )
            return EstateResult::NoItems;
        EstateDemand* pDemand = EstateStateInternal::findByTownItem( _listDemand, town, item );
        if ( pDemand == nullptr )
        {
            _listDemand.push_back( EstateDemand{ town, item, 1.0f } );
            pDemand = &_listDemand.back();
        }
        const float32 factorBefore = pDemand->_factor;
        int64         total        = 0;
        for ( int32 sold = 0; sold < count; ++sold )
        {
            total += computePrice( catalog, town, item, pLifeSkill );
            pDemand->_factor = MathUtil::max( 0.0f, pDemand->_factor - pGood->_drop );
        }
        if ( total > 0 && wallet.add( catalog.getRoot()._currency, total ) == false )
        {
            pDemand->_factor = factorBefore; // 팔리지 않았다 — 값을 매기며 깎은 시세를 되돌린다
            return EstateResult::NoRoom;
        }
        addStock( town, item, -count );
        if ( pLifeSkill != nullptr )
            (void)pLifeSkill->gain( LifeSkillType::Trading, static_cast<int64>( catalog.getRoot()._tradeXP ) * count );
        return EstateResult::Ok;
    }

    EstateResult EstateState::runJob( const EstateCatalog& catalog, const hashed_string& job, Inventory& bag, LifeSkillComponent& lifeSkill )
    {
        const EstateCatalog::JobDef* const pJob = catalog.findJob( job );
        if ( pJob == nullptr )
            return EstateResult::Unknown;
        if ( bag.hasItems( pJob->_inputs ) == false )
            return EstateResult::NoItems;
        ScopedRollback<Inventory> rollback{ bag }; // 산출이 둘이면 앞 것이 뒤 것의 칸을 쓴다 - 모두 담을 때만 받아들인다
        for ( const ItemStack& input : pJob->_inputs.getItems() )
        {
            (void)bag.consumeItem( input._itemID, input._count ); // 위에서 hasItems 를 봤다
        }
        const int32           bonus = lifeSkill.getYieldBonus( pJob->_params._skill );
        vector<InventorySlot> listOutput;
        for ( const ItemStack& output : pJob->_outputs.getItems() )
        {
            InventorySlot stack;
            stack._itemID = output._itemID;
            stack._count  = output._count + bonus;
            listOutput.push_back( stack );
        }
        if ( bag.addStacks( listOutput, rollback ) == false )
            return EstateResult::NoRoom;
        if ( lifeSkill.trySpendEnergy( pJob->_params._energy ) == false )
            return EstateResult::NoEnergy;
        rollback.commit();
        (void)lifeSkill.gain( pJob->_params._skill, pJob->_params._xp );
        return EstateResult::Ok;
    }

    EstateResult EstateState::startTalk( const EstateCatalog& catalog, const hashed_string& person, LifeSkillComponent& lifeSkill )
    {
        const EstatePersonDef* const pPerson = catalog.findPerson( person );
        if ( pPerson == nullptr )
            return EstateResult::Unknown;
        // 차례가 남은 대화는 새로 말을 걸면 버린다. 끝내는 길이 따로 없어, 남은 채로 막으면 대화 도중 자리를 뜬 뒤의 모든 대화가 거절된다.
        if ( lifeSkill.trySpendEnergy( pPerson->_energy ) == false )
            return EstateResult::NoEnergy;
        learn( pPerson->_knowledge );
        _talkPerson   = person;
        _talkGroup    = hashed_string{};
        _talkInterest = 0;
        _talkTurns    = pPerson->_turns;
        _listUsedTopic.clear();
        return EstateResult::Ok;
    }

    EstateResult EstateState::pickTopic( const EstateCatalog& catalog, const hashed_string& topic )
    {
        const EstatePersonDef* const pPerson = catalog.findPerson( _talkPerson );
        if ( _talkTurns <= 0 || pPerson == nullptr )
            return EstateResult::NotTalking;
        const EstateTopicDef* const pTopic = catalog.findTopic( topic );
        if ( pTopic == nullptr )
            return EstateResult::Unknown;
        if ( hasKnowledge( topic ) == false )
            return EstateResult::NoKnowledge;
        if ( VectorUtil::contains( _listUsedTopic, topic ) )
            return EstateResult::Already;
        _listUsedTopic.push_back( topic );
        _talkInterest += pTopic->_interest;
        if ( _talkInterest >= pPerson->_need )
        {
            EstateBond* pBond = VectorUtil::findBy<&EstateBond::_person>( _listBond, _talkPerson );
            if ( pBond == nullptr )
            {
                _listBond.push_back( EstateBond{ _talkPerson, 0 } );
                pBond = &_listBond.back();
            }
            pBond->_affinity += pTopic->_affinity + ( pTopic->_group == _talkGroup ? pPerson->_combo : 0 );
        }
        _talkGroup = pTopic->_group;
        --_talkTurns;
        return EstateResult::Ok;
    }

    void EstateState::addStock( const hashed_string& town, const hashed_string& item, int32 count )
    {
        if ( EstateStock* const pStock = EstateStateInternal::findByTownItem( _listStock, town, item ) )
            pStock->_count += count;
        else
            _listStock.push_back( EstateStock{ town, item, count } );
    }

    void EstateState::learn( const hashed_string& topic )
    {
        if ( topic.empty() == false )
            (void)VectorUtil::addUnique( _listKnowledge, topic );
    }
} // namespace sw
