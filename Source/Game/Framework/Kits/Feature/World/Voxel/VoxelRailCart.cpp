#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelRailCart.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/Ray.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelWorld.h"

namespace sw
{
    /** @brief 레일 칸 @p cell 에서 @p heading 쪽으로 이어지는 다음 칸과 그때의 방향입니다. */
    struct VoxelRailCart::Step
    {
        VoxelCoord _cell{};
        int32      _heading{ 0 };
    };

    namespace
    {
        struct VoxelRailCartInternal
        {
            static constexpr int32   kHeadingCount = 4;
            static constexpr int32   kTurnRight    = 1;
            static constexpr int32   kTurnLeft     = 3;
            static constexpr int32   kTurnBack     = 2;
            static constexpr float32 kDriveDead    = 0.1f;         ///< 이보다 짧은 입력은 밀지 않는 것이다
            static constexpr int32   kRiseOrder[]  = { 0, 1, -1 }; ///< 같은 높이, 위, 아래 차례로 찾는다

            static VoxelCoord computeOffset( int32 heading )
            {
                constexpr int32 kOffsetX[kHeadingCount] = { 1, 0, -1, 0 };
                constexpr int32 kOffsetZ[kHeadingCount] = { 0, 1, 0, -1 };
                return VoxelCoord{ kOffsetX[heading], 0, kOffsetZ[heading] };
            }

            static int32 computeHeading( const float3& drive )
            {
                if ( MathUtil::abs( drive._x ) >= MathUtil::abs( drive._z ) )
                    return drive._x > 0.0f ? 0 : 2;
                return drive._z > 0.0f ? 1 : 3;
            }

            static float3 computeFloor( const VoxelCoord& cell ) { return float3{ static_cast<float32>( cell._x ) + 0.5f, static_cast<float32>( cell._y ), static_cast<float32>( cell._z ) + 0.5f }; }

            static void valueCoord( StateIO& io, VoxelCoord& inoutCoord )
            {
                io.value( inoutCoord._x );
                io.value( inoutCoord._y );
                io.value( inoutCoord._z );
            }
        };
    } // namespace

    VoxelRailCart::VoxelRailCart()
        : _rules{}
        , _from{}
        , _to{}
        , _progress{ 0.0f }
        , _speed{ 0.0f }
        , _distance{ 0.0f }
        , _heading{ 0 }
        , _bPlaced{ SW_FALSE }
        , _bRidden{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void VoxelRailCart::initialize( const VoxelRailCartRules& rules )
    {
        *this  = VoxelRailCart{};
        _rules = rules;
    }

    bool VoxelRailCart::place( const VoxelWorld& world, VoxelBlockIndex rail, const VoxelCoord& cell )
    {
        if ( isPlaced() || world.getBlock( cell ) != rail )
            return false;
        _from    = cell;
        _bPlaced = SW_TRUE;
        _bRidden = SW_FALSE;
        stop();
        return true;
    }

    bool VoxelRailCart::remove()
    {
        if ( isPlaced() == false )
            return false;
        _bPlaced = SW_FALSE;
        _bRidden = SW_FALSE;
        return true;
    }

    bool VoxelRailCart::board()
    {
        if ( isPlaced() == false || isRidden() )
            return false;
        _bRidden = SW_TRUE;
        return true;
    }

    void VoxelRailCart::stop()
    {
        _to       = _from;
        _progress = 0.0f;
        _speed    = 0.0f;
    }

    void VoxelRailCart::reverse()
    {
        std::swap( _from, _to );
        _progress = 1.0f - _progress;
        _heading  = ( _heading + VoxelRailCartInternal::kTurnBack ) % VoxelRailCartInternal::kHeadingCount;
    }

    optional<VoxelRailCart::Step> VoxelRailCart::findNext( const VoxelWorld& world, VoxelBlockIndex rail, const VoxelCoord& cell, int32 heading, const float3* pForward )
    {
        for ( const int32 turn : { 0, VoxelRailCartInternal::kTurnLeft, VoxelRailCartInternal::kTurnRight } )
        {
            const int32      next   = ( heading + turn ) % VoxelRailCartInternal::kHeadingCount;
            const VoxelCoord offset = VoxelRailCartInternal::computeOffset( next );
            for ( const int32 rise : VoxelRailCartInternal::kRiseOrder )
            {
                const VoxelCoord target = cell + VoxelCoord{ offset._x, rise, offset._z };
                const bool       bAhead = pForward == nullptr || static_cast<float32>( offset._x ) * pForward->_x + static_cast<float32>( offset._z ) * pForward->_z > 0.0f;
                if ( bAhead && world.getBlock( target ) == rail )
                    return Step{ target, next };
            }
        }
        return nullopt;
    }

    void VoxelRailCart::depart( const VoxelWorld& world, VoxelBlockIndex rail, const float3& drive )
    {
        const optional<Step> next = findNext( world, rail, _from, VoxelRailCartInternal::computeHeading( drive ), &drive );
        if ( next.has_value() == false )
            return;
        _to      = next->_cell;
        _heading = next->_heading;
    }

    void VoxelRailCart::update( const VoxelWorld& world, VoxelBlockIndex rail, const float3& drive, float32 deltaTime )
    {
        if ( isPlaced() == false || world.isAwaitingChunk( _from._x, _from._z ) )
            return;
        // 지나는 레일이 걷히면 남은 쪽 칸에 선다.
        const bool bMoving = _to != _from;
        if ( bMoving && world.getBlock( _to ) != rail )
        {
            stop();
        }
        else if ( bMoving && world.getBlock( _from ) != rail )
        {
            _from = _to;
            stop();
        }
        const bool bPush = isRidden() && drive.getLength() > VoxelRailCartInternal::kDriveDead;
        if ( _to == _from )
        {
            if ( bPush )
                depart( world, rail, drive );
            if ( _to == _from )
                return;
        }
        const VoxelCoord offset       = VoxelRailCartInternal::computeOffset( _heading );
        const float32    along        = drive._x * static_cast<float32>( offset._x ) + drive._z * static_cast<float32>( offset._z );
        const bool       bBraking     = bPush && along < 0.0f;
        const float32    push         = bBraking ? -_rules._pushAcceleration : _rules._pushAcceleration;
        const int32      rise         = _to._y - _from._y;
        const float32    acceleration = ( bPush ? push : -_rules._friction ) - _rules._slopeAcceleration * static_cast<float32>( rise );
        _speed                        = MathUtil::clamp( _speed + acceleration * deltaTime, 0.0f, _rules._maxSpeed );
        if ( _speed <= 0.0f )
        {
            // 오르막에서 힘이 다하면 뒤로 구르고, 거꾸로 밀면 멈춘 뒤 돌아선다.
            const bool bTurnsBack = acceleration < 0.0f && ( bBraking || rise > 0 );
            if ( bTurnsBack )
                reverse();
            return;
        }
        _progress += _speed * deltaTime;
        _distance += _speed * deltaTime;
        while ( _progress >= 1.0f )
        {
            _progress -= 1.0f;
            _from                     = _to;
            const optional<Step> next = findNext( world, rail, _from, _heading, nullptr );
            if ( next.has_value() == false )
            {
                stop();
                return;
            }
            _to      = next->_cell;
            _heading = next->_heading;
        }
    }

    float3 VoxelRailCart::getPosition() const
    {
        const float3 from = VoxelRailCartInternal::computeFloor( _from );
        return from + ( VoxelRailCartInternal::computeFloor( _to ) - from ) * _progress;
    }

    optional<float32> VoxelRailCart::findHitDistance( const float3& origin, const float3& direction, float32 reach ) const
    {
        if ( isPlaced() == false )
            return nullopt;
        const float3 halfExtent{ kHalfWidth, 0.0f, kHalfWidth };
        const float3 feet = getPosition();
        float32      distance{ 0.0f };
        if ( Ray::intersectAABB( Ray{ origin, direction }, feet - halfExtent, feet + halfExtent + float3{ 0.0f, kHeight, 0.0f }, reach, distance ) == false )
            return nullopt;
        return distance;
    }

    float3 VoxelRailCart::findDismountPosition( const VoxelWorld& world ) const
    {
        const VoxelCoord& cell = _progress < 0.5f ? _from : _to;
        for ( int32 heading = 0; heading < VoxelRailCartInternal::kHeadingCount; ++heading )
        {
            const VoxelCoord side = VoxelRailCartInternal::computeOffset( heading );
            for ( const int32 rise : VoxelRailCartInternal::kRiseOrder )
            {
                const VoxelCoord feet      = cell + VoxelCoord{ side._x, rise, side._z };
                const bool       bHasFloor = world.isSolid( feet._x, feet._y - 1, feet._z );
                const bool       bHasRoom  = world.isSolid( feet._x, feet._y, feet._z ) == false && world.isSolid( feet._x, feet._y + 1, feet._z ) == false;
                const bool       bCanStand = bHasFloor && bHasRoom;
                if ( bCanStand )
                    return VoxelRailCartInternal::computeFloor( feet );
            }
        }
        return getPosition();
    }

    void VoxelRailCart::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        VoxelCoord from     = _from;
        VoxelCoord to       = _to;
        float32    progress = _progress;
        float32    speed    = _speed;
        int32      heading  = _heading;
        uint8      bPlaced  = static_cast<uint8>( _bPlaced );
        uint8      bRidden  = static_cast<uint8>( _bRidden );
        io.flag( bPlaced );
        io.flag( bRidden );
        VoxelRailCartInternal::valueCoord( io, from );
        VoxelRailCartInternal::valueCoord( io, to );
        io.value( progress );
        io.value( speed );
        io.value( heading );
        io.end();
        if ( io.isWriting() || io.isOk() == false )
            return;
        const bool bProgressValid = 0.0f <= progress && progress <= 1.0f;
        const bool bHeadingValid  = 0 <= heading && heading < VoxelRailCartInternal::kHeadingCount;
        if ( io.validate( bProgressValid && bHeadingValid ) == false )
            return;
        _from     = from;
        _to       = to;
        _progress = progress;
        _speed    = speed;
        _heading  = heading;
        _bPlaced  = bPlaced;
        _bRidden  = bRidden;
    }
} // namespace sw
