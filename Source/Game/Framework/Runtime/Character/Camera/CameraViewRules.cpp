#include "pch.h"

#include "Game/Framework/Runtime/Character/Camera/CameraViewRules.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"

namespace sw
{
    void CameraViewSelection::clear()
    {
        _listAllowed.clear();
        _preset = CatalogKey<CameraPresetDef>{};
        _bFixed = false;
    }

    void CameraViewSelection::apply( const CatalogKey<CameraPresetDef>& preset, const vector<CatalogKey<CameraPresetDef>>& listAllowed )
    {
        if ( listAllowed.empty() )
        {
            const bool bInOuterList = _listAllowed.empty() || VectorUtil::contains( _listAllowed, preset );
            if ( preset.empty() || bInOuterList == false )
                return;
            _preset = preset;
            _bFixed = true;
            return;
        }
        const auto isInner = [&listAllowed]( const CatalogKey<CameraPresetDef>& allowed )
        { return VectorUtil::contains( listAllowed, allowed ); };
        if ( _listAllowed.empty() )
        {
            _listAllowed.assign( listAllowed.begin(), listAllowed.end() );
        }
        else
        {
            if ( ContainerUtil::containsIf( _listAllowed, isInner ) == false )
                return;
            VectorUtil::removeIf( _listAllowed, [&isInner]( const CatalogKey<CameraPresetDef>& allowed )
            { return isInner( allowed ) == false; } );
        }
        _preset = preset;
        _bFixed = false;
    }

    bool CameraViewSelection::isAllowed( const hashed_string& id ) const
    {
        const CatalogKey<CameraPresetDef> key( id );
        if ( _bFixed )
            return key == _preset;
        return _listAllowed.empty() || VectorUtil::contains( _listAllowed, key );
    }

    hashed_string CameraViewSelection::choose( const hashed_string& selected, const hashed_string& restrictedChoice ) const
    {
        if ( isRestricted() == false )
            return selected;
        if ( _bFixed )
            return _preset.key();
        for ( const hashed_string* pCandidate : { &restrictedChoice, &selected, &_preset.key() } )
        {
            if ( isAllowed( *pCandidate ) )
                return *pCandidate;
        }
        return _listAllowed.front().key();
    }
} // namespace sw
