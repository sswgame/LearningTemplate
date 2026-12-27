#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Mark/PingBoard.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    PingBoard::PingBoard()
        : _marks{}
        , _cooldown{}
    {
    }

    MarkResult PingBoard::place( PingType type, const float3& position, const MarkRules& rules, const GameObjectHandle& target )
    {
        if ( _cooldown.isActive() )
            return MarkResult::TooSoon;
        _cooldown.start( rules._cooldown );
        const float32 radiusSquared = rules._toggleRadius * rules._toggleRadius;
        for ( size_t index = 0; index < _marks.size(); ++index )
        {
            const bool bHere = target.isValid() ? _marks[index]._target == target : float3::getDistanceSquared( position, _marks[index]._position ) <= radiusSquared;
            const bool bSame = _marks[index]._type == type && bHere;
            if ( bSame == false )
                continue;
            _marks.erase( _marks.begin() + static_cast<ptrdiff_t>( index ) );
            return MarkResult::Removed;
        }
        Mark mark{};
        mark._position = position;
        mark._type     = type;
        mark._target   = target;
        mark._remaining.start( rules._lifetime );
        VectorUtil::pushKeepingLast( _marks, mark, rules._maxMarks );
        return MarkResult::Placed;
    }

    bool PingBoard::updateTargetPosition( size_t index, const optional<float3>& position )
    {
        if ( index >= _marks.size() )
            return false;
        if ( position.has_value() )
        {
            _marks[index]._position = *position;
            return false;
        }
        _marks.erase( _marks.begin() + static_cast<ptrdiff_t>( index ) );
        return true;
    }

    bool PingBoard::advance( GameSeconds deltaTime )
    {
        (void)_cooldown.update( deltaTime );
        const size_t before = _marks.size();
        for ( Mark& mark : _marks )
        {
            (void)mark._remaining.update( deltaTime );
        }
        VectorUtil::removeIf( _marks, []( const Mark& mark )
        { return mark._remaining.isActive() == false; } );
        return _marks.size() != before;
    }
} // namespace sw
