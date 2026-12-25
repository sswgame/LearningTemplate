#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Domain/DomainTree.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"

namespace sw
{
    expected<uint32> DomainTree::open( const DomainDef& def, GameObjectHandle caster, int32 maxDepth, int32 maxConcurrent )
    {
        if ( caster.isValid() == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "a domain needs a caster", def._id.c_str() } );
        if ( static_cast<int32>( _listDomain.size() ) >= maxConcurrent )
            return unexpected( Error{ ErrorKind::Conflict, "too many domains are open", def._id.c_str() } );
        const uint32 parentSerial = findHolder( caster );
        if ( computeDepth( parentSerial ) + 1 > maxDepth )
            return unexpected( Error{ ErrorKind::AccessDenied, "domains are nested too deep", def._id.c_str() } );
        for ( const DomainState& domain : _listDomain )
        {
            if ( domain._caster == caster && domain._phase == DomainPhase::Opening )
                return unexpected( Error{ ErrorKind::AlreadyExists, "the caster is already opening a domain", def._id.c_str() } );
        }

        uint32 slot = 0;
        while ( VectorUtil::containsBy<&DomainState::_slot>( _listDomain, slot ) )
        {
            ++slot;
        }

        DomainState state;
        state._defID        = def._id;
        state._caster       = caster;
        state._radius       = def._radius;
        state._serial       = ++_lastSerial;
        state._parentSerial = parentSerial;
        state._slot         = slot;
        state._priority     = def._priority;
        state._mode         = def._mode;
        state._bTimed       = def._duration > Duration::zero();
        state._remaining.start( def._duration );
        state._bExitAllowed = def._bExitAllowed;
        _listDomain.push_back( std::move( state ) );
        return _lastSerial;
    }

    bool DomainTree::canClaim( uint32 serial, GameObjectHandle object ) const
    {
        const DomainState* const pDomain = find( serial );
        if ( pDomain == nullptr || findWorld( object ) != findWorldOfDomain( pDomain->_parentSerial ) )
            return false;
        const uint32 holder   = findHolder( object );
        const bool   bUnbound = holder == 0 || object == pDomain->_caster;
        if ( bUnbound || isAncestor( holder, serial ) )
            return true;
        return find( holder )->_priority < pDomain->_priority;
    }

    void DomainTree::claim( uint32 serial, GameObjectHandle object, const float3& returnPosition, string_view returnWorld )
    {
        const uint32 holder       = findHolder( object );
        const bool   bOtherBranch = holder != 0 && isAncestor( holder, serial ) == false;
        if ( bOtherBranch && find( holder )->_mode == DomainMode::InPlace )
            removeMember( holder, object ); // 우선순위에 졌다. 새 세계 영역의 참가자는 `canClaim` 의 세계 판정이 이미 막았다
        DomainState* const pDomain = find( serial );
        if ( pDomain != nullptr )
            pDomain->_listMember.push_back( DomainMember{ object, returnPosition, string( returnWorld ) } );
    }

    void DomainTree::removeMember( uint32 serial, GameObjectHandle object )
    {
        for ( DomainState& domain : _listDomain )
        {
            if ( domain._serial == serial || isAncestor( serial, domain._serial ) )
            {
                VectorUtil::removeIf( domain._listMember, [object]( const DomainMember& member )
                { return member._object == object; } );
            }
        }
    }

    void DomainTree::collectCloseOrder( uint32 serial, vector<uint32>& outListSerial ) const
    {
        outListSerial.clear();
        for ( const DomainState& domain : _listDomain )
        {
            if ( domain._serial == serial || isAncestor( serial, domain._serial ) )
                outListSerial.push_back( domain._serial );
        }
        std::sort( outListSerial.begin(), outListSerial.end(), [this]( uint32 left, uint32 right )
        {
            const int32 leftDepth  = computeDepth( left );
            const int32 rightDepth = computeDepth( right );
            return leftDepth != rightDepth ? leftDepth > rightDepth : left < right;
        } );
    }

    void DomainTree::erase( uint32 serial )
    {
        VectorUtil::removeIf( _listDomain, [serial]( const DomainState& domain )
        { return domain._serial == serial; } );
    }

    DomainState* DomainTree::find( uint32 serial )
    {
        return VectorUtil::findBy<&DomainState::_serial>( _listDomain, serial );
    }

    const DomainState* DomainTree::find( uint32 serial ) const
    {
        return VectorUtil::findBy<&DomainState::_serial>( _listDomain, serial );
    }

    template <typename TMatch>
    uint32 DomainTree::findDeepestDomain( TMatch&& isMatch ) const
    {
        uint32 found      = 0;
        int32  foundDepth = 0;
        for ( const DomainState& domain : _listDomain )
        {
            const int32 depth = isMatch( domain ) ? computeDepth( domain._serial ) : 0;
            if ( depth > foundDepth )
            {
                found      = domain._serial;
                foundDepth = depth;
            }
        }
        return found;
    }

    uint32 DomainTree::findHolder( GameObjectHandle object ) const
    {
        return findDeepestDomain( [object]( const DomainState& domain )
        { return VectorUtil::containsBy<&DomainMember::_object>( domain._listMember, object ); } );
    }

    uint32 DomainTree::findWorld( GameObjectHandle object ) const
    {
        return findWorldOfDomain( findHolder( object ) );
    }

    uint32 DomainTree::findWorldOfDomain( uint32 serial ) const
    {
        for ( const DomainState* pDomain = find( serial ); pDomain != nullptr; pDomain = find( pDomain->_parentSerial ) )
        {
            if ( pDomain->_mode == DomainMode::NewWorld )
                return pDomain->_serial;
        }
        return 0;
    }

    void DomainTree::collectNestedWorldMembers( uint32 serial, vector<GameObjectHandle>& outListObject ) const
    {
        outListObject.clear();
        const uint32 world = findWorldOfDomain( serial );
        for ( const DomainState& domain : _listDomain )
        {
            if ( isAncestor( serial, domain._serial ) == false || findWorldOfDomain( domain._serial ) == world )
                continue;
            for ( const DomainMember& member : domain._listMember )
            {
                outListObject.push_back( member._object );
            }
        }
        std::sort( outListObject.begin(), outListObject.end() );
    }

    uint32 DomainTree::findByCaster( GameObjectHandle caster ) const
    {
        return findDeepestDomain( [caster]( const DomainState& domain )
        { return domain._caster == caster; } );
    }

    bool DomainTree::isCasterInside( uint32 serial ) const
    {
        const DomainState* const pDomain = find( serial );
        return pDomain != nullptr && VectorUtil::containsBy<&DomainMember::_object>( pDomain->_listMember, pDomain->_caster );
    }

    int32 DomainTree::computeDepth( uint32 serial ) const
    {
        int32 depth = 0;
        for ( const DomainState* pDomain = find( serial ); pDomain != nullptr; pDomain = find( pDomain->_parentSerial ) )
        {
            ++depth;
        }
        return depth;
    }

    bool DomainTree::isAncestor( uint32 ancestorSerial, uint32 serial ) const
    {
        const DomainState* pDomain = find( serial );
        while ( pDomain != nullptr && pDomain->_parentSerial != 0 )
        {
            if ( pDomain->_parentSerial == ancestorSerial )
                return true;
            pDomain = find( pDomain->_parentSerial );
        }
        return false;
    }
} // namespace sw
