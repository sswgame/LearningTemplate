#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionGrapplingHook.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    ActionGrapplingHook::ActionGrapplingHook() = default;

    float2 ActionGrapplingHook::toAimSpace( const float2& offset, const float2& aim )
    {
        return float2{ offset.dot( aim ), MathUtil::abs( offset._x * aim._y - offset._y * aim._x ) };
    }

    optional<int32> ActionGrapplingHook::findTarget( const float2& origin, const float2& aim, float32 range, float32 width, bool bIncludeBeside, const vector<float2>& listPosition )
    {
        optional<int32> best;
        float32         bestDistance = range;
        for ( size_t index = 0; index < listPosition.size(); ++index )
        {
            const float2  local    = toAimSpace( listPosition[index] - origin, aim );
            const float32 distance = float2::getDistance( origin, listPosition[index] );
            const bool    bAhead   = bIncludeBeside ? 0.0f <= local._x : 0.0f < local._x;
            const bool    bInReach = bAhead && local._y <= width && distance <= bestDistance;
            if ( bInReach == false )
                continue;
            best         = static_cast<int32>( index );
            bestDistance = distance;
        }
        return best;
    }

    float2 ActionGrapplingHook::computeDashPosition( const float2& target, int32 facing, const ActionGrapplingHookDef& def )
    {
        return target - float2{ static_cast<float32>( facing ) * def._holdDistance * 0.5f, 0.0f };
    }

    ActionGrapplingHook::ThrowStep ActionGrapplingHook::stepThrow( const float2& position, float32 step, float32 leftRange, float32 radius, const vector<float2>& listOther, const PlatformTileMap& map )
    {
        ThrowStep result;
        result._position = position;
        const float2 next{ position._x + step, position._y };
        for ( size_t index = 0; index < listOther.size(); ++index )
        {
            if ( float2::getDistance( listOther[index], next ) > radius * 2.0f )
                continue;
            result._hitIndex = static_cast<int32>( index );
            result._bEnded   = true;
            return result;
        }
        const float32 front = next._x + ( step > 0.0f ? radius : -radius );
        const bool    bWall = map.getTile( map.computeTileX( front ), map.computeTileY( next._y ) ) == PlatformTile::Solid;
        if ( bWall == false )
            result._position = next;
        result._bEnded = bWall || leftRange <= MathUtil::abs( step );
        return result;
    }

    void ActionGrapplingHook::attachEnemy( int32 enemyIndex, const float2& position )
    {
        _target     = ActionGrapplingHookTarget::Enemy;
        _enemyIndex = enemyIndex;
        _position   = position;
    }

    void ActionGrapplingHook::attachShot( const float2& position, float32 damage )
    {
        _target     = ActionGrapplingHookTarget::Shot;
        _shotDamage = damage;
        _position   = position;
    }

    bool ActionGrapplingHook::pull( const float2& player, int32 facing, const ActionGrapplingHookDef& def, float32 deltaTime )
    {
        const float2  goal     = player + float2{ static_cast<float32>( facing ) * def._holdDistance, 0.0f };
        const float2  toGoal   = goal - _position;
        const float32 distance = toGoal.getLength();
        const float32 step     = def._pullSpeed * deltaTime;
        if ( distance <= step || distance <= MathUtil::kLooseEpsilon )
        {
            _position = goal;
            return true;
        }
        _position = _position + toGoal * ( step / distance );
        return false;
    }

    void ActionGrapplingHook::release()
    {
        _target = ActionGrapplingHookTarget::None;
    }

    float32 ActionGrapplingHook::updateAim( bool bAimActive, const ActionGrapplingHookDef& def, float32 deltaTime )
    {
        if ( bAimActive == false )
        {
            _aimLeft = MathUtil::min( def._aimTime.toSecondsFloat32(), _aimLeft + def._aimRecover * deltaTime );
            return 1.0f;
        }
        if ( _aimLeft <= 0.0f )
            return 1.0f;
        _aimLeft = MathUtil::max( 0.0f, _aimLeft - deltaTime );
        return def._aimScale;
    }

    void ActionGrapplingHook::reset( const ActionGrapplingHookDef& def )
    {
        release();
        _aimLeft = def._aimTime.toSecondsFloat32();
    }
} // namespace sw
