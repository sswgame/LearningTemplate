#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Growth/EvolutionDef.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Time/Duration.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"

namespace sw
{
    bool EvolutionDef::hasMaterials( const Inventory* pBag, bool bItemFromBag ) const
    {
        const bool bNeedsItem     = bItemFromBag && _itemID.empty() == false;
        const bool bNeedsMaterial = _materialID.empty() == false;
        if ( bNeedsItem == false && bNeedsMaterial == false )
            return true;
        if ( pBag == nullptr )
            return false;
        const int32 sameItem      = bNeedsItem && _materialID.key() == _itemID.key() ? 1 : 0; // 계기와 재료가 같은 아이템이면 함께 센다
        const bool  bHasItem      = bNeedsItem == false || pBag->hasItem( _itemID.key() );
        const bool  bHasMaterials = bNeedsMaterial == false || pBag->hasItem( _materialID.key(), _materialCount + sameItem );
        return bHasItem && bHasMaterials;
    }

    const utf8* EvolutionDef::findUnsupportedCondition( EvolutionCondition supportedMask ) const
    {
        const auto isRefused = [supportedMask]( EvolutionCondition bit, bool bWritten )
        { return bWritten && EnumUtil::hasAnyFlag( supportedMask, bit ) == false; };
        if ( isRefused( EvolutionCondition::Item, _itemID.empty() == false ) )
            return "item";
        if ( isRefused( EvolutionCondition::Level, _level > 0 ) )
            return "level";
        if ( isRefused( EvolutionCondition::Friendship, _friendship > 0 ) )
            return "friendship";
        if ( isRefused( EvolutionCondition::Time, _timeOfDay.empty() == false ) )
            return "time";
        if ( isRefused( EvolutionCondition::Place, _place.empty() == false ) )
            return "place";
        if ( isRefused( EvolutionCondition::Trade, _bTrade ) )
            return "trade";
        if ( isRefused( EvolutionCondition::Material, _materialID.empty() == false ) )
            return "material";
        return nullptr;
    }

    const EvolutionDef* EvolutionDef::findChoice( const vector<EvolutionDef>& listEvolution, const EvolutionContext& context, const hashed_string& targetID, const Inventory* pBag )
    {
        for ( const EvolutionDef& evolution : listEvolution )
        {
            if ( evolution._targetID != targetID )
                continue;
            // 가방에서 골라 쓰는 쪽은 계기 아이템을 비우고 부른다 — 가방에 든 것이 그 계기가 된다.
            const bool       bItemFromBag = context._itemID.empty() && pBag != nullptr && evolution._itemID.empty() == false;
            EvolutionContext attempt      = context;
            if ( bItemFromBag )
                attempt._itemID = evolution._itemID.key();
            if ( evolution.isMet( attempt ) && evolution.hasMaterials( pBag, bItemFromBag ) )
                return &evolution;
        }
        return nullptr;
    }

    void EvolutionDef::collectMet( const vector<EvolutionDef>& listEvolution, const EvolutionContext& context, const Inventory* pBag, vector<hashed_string>& outListTarget )
    {
        outListTarget.clear();
        for ( const EvolutionDef& evolution : listEvolution )
        {
            if ( findChoice( listEvolution, context, evolution._targetID, pBag ) != nullptr )
                (void)VectorUtil::addUnique( outListTarget, evolution._targetID ); // 이미 있으면 그대로다
        }
    }

    bool EvolutionRecord::commit( const EvolutionDef& chosen, const hashed_string& currentID, Inventory* pBag, bool bItemFromBag )
    {
        if ( chosen.hasMaterials( pBag, bItemFromBag ) == false )
            return false;
        const bool bSpendItem = bItemFromBag && chosen._itemID.empty() == false;
        if ( bSpendItem && pBag->consumeItem( chosen._itemID.key(), 1 ) == false )
            return false;
        if ( chosen._materialID.empty() == false && pBag->consumeItem( chosen._materialID.key(), chosen._materialCount ) == false )
            return false;
        if ( chosen._bRevertible )
            _listPastForm.push_back( currentID );
        else
            _listPastForm.clear();
        return true;
    }

    optional<hashed_string> EvolutionRecord::revert()
    {
        if ( _listPastForm.empty() )
            return nullopt;
        const hashed_string formID = _listPastForm.back();
        _listPastForm.pop_back();
        return formID;
    }

    bool PendingEvolution::start( const vector<EvolutionDef>& listEvolution, const EvolutionContext& context, const Inventory* pBag )
    {
        cancel();
        EvolutionDef::collectMet( listEvolution, context, pBag, _listTarget );
        if ( _listTarget.empty() )
            return false;
        _itemID = context._itemID;
        _bTrade = context._bTrade;
        return true;
    }

    optional<hashed_string> PendingEvolution::advance( float32 deltaTime, Duration showTime )
    {
        if ( _listTarget.size() != 1 )
            return nullopt;
        _elapsed += deltaTime;
        if ( _elapsed < showTime.toSecondsFloat32() )
            return nullopt;
        return _listTarget.front();
    }
} // namespace sw
