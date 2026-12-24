#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Mark/MarkBoard.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    MarkBoard::MarkBoard()
        : _listMark{}
        , _cooldown{}
    {
    }

    MarkResult MarkBoard::place( MarkKind kind, const float3& position, const MarkRules& rules, const GameObjectHandle& target )
    {
        if ( _cooldown.isActive() )
            return MarkResult::TooSoon;
        _cooldown.start( rules._cooldown );
        const float32 radiusSquared = rules._toggleRadius * rules._toggleRadius;
        for ( size_t index = 0; index < _listMark.size(); ++index )
        {
            const float32 x     = _listMark[index]._position._x - position._x;
            const float32 y     = _listMark[index]._position._y - position._y;
            const float32 z     = _listMark[index]._position._z - position._z;
            const bool    bHere = target.isValid() ? _listMark[index]._target == target : x * x + y * y + z * z <= radiusSquared;
            const bool    bSame = _listMark[index]._kind == kind && bHere;
            if ( bSame == false )
                continue;
            _listMark.erase( _listMark.begin() + static_cast<ptrdiff_t>( index ) );
            return MarkResult::Removed;
        }
        const size_t maxMarks = static_cast<size_t>( MathUtil::max( rules._maxMarks, 1 ) );
        while ( _listMark.size() >= maxMarks )
        {
            _listMark.erase( _listMark.begin() );
        }
        Mark mark{};
        mark._position = position;
        mark._kind     = kind;
        mark._target   = target;
        mark._remaining.start( rules._lifetime );
        _listMark.push_back( mark );
        return MarkResult::Placed;
    }

    bool MarkBoard::updateTargetPosition( size_t index, const optional<float3>& position )
    {
        if ( index >= _listMark.size() )
            return false;
        if ( position.has_value() )
        {
            _listMark[index]._position = *position;
            return false;
        }
        _listMark.erase( _listMark.begin() + static_cast<ptrdiff_t>( index ) );
        return true;
    }

    bool MarkBoard::advance( GameSeconds deltaTime )
    {
        (void)_cooldown.update( deltaTime );
        const size_t before = _listMark.size();
        for ( Mark& mark : _listMark )
        {
            (void)mark._remaining.update( deltaTime );
        }
        VectorUtil::removeIf( _listMark, []( const Mark& mark )
        { return mark._remaining.isActive() == false; } );
        return _listMark.size() != before;
    }
} // namespace sw
