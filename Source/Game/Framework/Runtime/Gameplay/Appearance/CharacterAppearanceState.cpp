#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterAppearanceState.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"

namespace sw
{
    CharacterAppearanceState::CharacterAppearanceState()
        : _spec{}
        , _resolved{}
        , _listPendingEvent{}
        , _databaseID{}
        , _pLastEquipment{ nullptr }
        , _specRevision{ 1 }
        , _resolvedSpecRevision{ 0 }
        , _resolvedDatabaseRevision{ 0 }
        , _resolvedEquipmentRevision{ 0 }
        , _resolveCount{ 0 }
        , _resolvedSerial{ 0 }
    {
    }

    bool CharacterAppearanceState::usesDatabase( const AppearanceDatabase& database ) const
    {
        return _databaseID.isValid() && _databaseID == database.getInstanceID();
    }

    void CharacterAppearanceState::initialize( const AppearanceDatabase& database, const ExpandedAppearance& spec )
    {
        _databaseID   = database.getInstanceID();
        _spec         = spec;
        _resolved     = ResolvedAppearance{};
        _resolveCount = 0;
        ++_resolvedSerial;
        _listPendingEvent.clear();
        ++_specRevision;
    }

    void CharacterAppearanceState::setSpec( const ExpandedAppearance& spec )
    {
        // 조립(`CharacterAppearanceComponent::assemble`)은 바뀐 것이 없어도 사양을 다시 펼쳐 넘긴다 — 같은 값이면 판을 올리지 않아 `update` 가 다시 해석하지 않는다.
        if ( _spec == spec )
            return;
        _spec = spec;
        ++_specRevision;
    }

    void CharacterAppearanceState::setVisibleVisual( const hashed_string& slot, const hashed_string& visualID )
    {
        AppearanceSlotRequest* pRequest = _spec.findSlot( slot );
        if ( pRequest == nullptr || pRequest->_visibleVisual == visualID )
            return;
        pRequest->_visibleVisual = visualID;
        ++_specRevision;
    }

    void CharacterAppearanceState::setSlotState( const hashed_string& slot, const hashed_string& state )
    {
        AppearanceSlotRequest* pRequest = _spec.findSlot( slot );
        if ( pRequest == nullptr || pRequest->_state == state )
            return;
        pRequest->_state = state;
        ++_specRevision;
    }

    void CharacterAppearanceState::setCustomization( const CustomizationValueSet& values )
    {
        if ( _spec._customization == values )
            return;
        _spec._customization = values;
        ++_specRevision;
    }

    bool CharacterAppearanceState::update( const AppearanceDatabase& database, const Equipment* pEquipment )
    {
        if ( usesDatabase( database ) == false )
        {
            SW_LOG_ERROR_ID( "Appearance.CharacterAppearanceStateUpdateGotDifferent", "CharacterAppearanceState::update got a different AppearanceDatabase than initialize - call initialize with it first" );
            return false;
        }
        const uint32 equipmentRevision = pEquipment != nullptr ? pEquipment->getRevision() : 0;
        const bool   bUnchanged        = _resolveCount > 0 && _resolvedSpecRevision == _specRevision && _resolvedDatabaseRevision == database.getRevision() && _pLastEquipment == pEquipment && _resolvedEquipmentRevision == equipmentRevision;
        if ( bUnchanged )
            return false;
        ExpandedAppearance input = _spec;
        if ( pEquipment != nullptr )
            input.applyEquipment( *pEquipment );
        ResolvedAppearance resolved;
        ResolvedAppearance::resolve( database, input, resolved );
        if ( _resolveCount > 0 )
            collectDetachEvents( _resolved, resolved );
        _resolved                  = std::move( resolved );
        _resolvedSpecRevision      = _specRevision;
        _resolvedDatabaseRevision  = database.getRevision();
        _resolvedEquipmentRevision = equipmentRevision;
        _pLastEquipment            = pEquipment;
        ++_resolveCount;
        ++_resolvedSerial;
        return true;
    }

    void CharacterAppearanceState::collectDetachEvents( const ResolvedAppearance& previous, const ResolvedAppearance& current )
    {
        for ( const ResolvedDetachedPart& detached : current._listDetachedPart )
        {
            const ResolvedPart* pBefore      = previous.findPart( detached._owner, detached._partName );
            const bool          bWasAttached = pBefore != nullptr && pBefore->_itemID == detached._itemID;
            if ( bWasAttached )
                _listPendingEvent.push_back( AppearanceDetachEvent{ detached } );
        }
    }

    void CharacterAppearanceState::takeDetachEvents( vector<AppearanceDetachEvent>& outListEvent )
    {
        outListEvent = std::move( _listPendingEvent );
        _listPendingEvent.clear();
    }
} // namespace sw
