#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionPlatformerMotor.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Spatial/GridTopology.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/SerializePostReadEntry.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
        struct ActionPlatformerMotorInternal
        {
            static constexpr float32 kSkin       = 1.0e-3f; ///< 칸 가장자리에 붙일 때 남기는 틈
            static constexpr float32 kProbeExtra = 0.2f;    ///< 드릴 진입 때 몸 가장자리에서 이만큼 더 앞을 본다

            /** @brief 몸 상자가 벽 칸에 걸치는지 확인합니다(한쪽 발판과 사다리는 보지 않습니다). */
            static bool isBoxBlocked( const PlatformTileMap& map, const float2& center, const float2& half )
            {
                const int32 minX = map.computeTileX( center._x - half._x + kSkin );
                const int32 maxX = map.computeTileX( center._x + half._x - kSkin );
                const int32 minY = map.computeTileY( center._y - half._y + kSkin );
                const int32 maxY = map.computeTileY( center._y + half._y - kSkin );
                for ( int32 y = minY; y <= maxY; ++y )
                {
                    for ( int32 x = minX; x <= maxX; ++x )
                    {
                        if ( map.getTile( x, y ) == PlatformTile::Solid )
                            return true;
                    }
                }
                return false;
            }

            /** @brief 이보다 짧은 입력 · 속도는 방향이 없다(대신값을 쓴다). */
            static constexpr float32 kMinDirectionLength = 1.0e-2f;
        };
    } // namespace

    // ------------------------------------------------------------------------------
    // ActionTerrainGrid
    // ------------------------------------------------------------------------------
    ActionTerrainGrid::ActionTerrainGrid()
        : _listDirt{}
        , _listGrapplePoint{}
        , _origin{}
        , _tileSize{ 1.0f }
        , _topology{}
    {
    }

    bool ActionTerrainGrid::loadFromDetachedText( string_view text, float32 tileSize, const float2& origin, PlatformTileMap& outMap )
    {
        if ( outMap.loadFromDetachedText( text, tileSize, origin ) == false )
            return false;
        _origin   = origin;
        _tileSize = outMap.getTileSize();
        _topology = GridTopology{ outMap.getWidth(), outMap.getHeight() };
        _listDirt.assign( static_cast<size_t>( _topology.getCellCount() ), SW_FALSE );
        _listGrapplePoint.clear();

        // `PlatformTileMap::loadFromDetachedText` 와 같은 방식으로 줄을 나눈다(빈 줄과 끝의 CR 을 무시한다).
        const vector<string_view> listLine = StringUtil::split( text, "\r\n", StringUtil::kSplitDropEmpty );
        vector<int2>              listDirtCell;
        for ( size_t row = 0; row < listLine.size(); ++row )
        {
            const int32 y = _topology._height - 1 - static_cast<int32>( row );
            for ( size_t column = 0; column < listLine[row].size(); ++column )
            {
                const int32            x         = static_cast<int32>( column );
                const optional<size_t> cellIndex = _topology.findOffset( x, y ); // 줄 나누기가 맵의 줄 나누기와 어긋나도 격자 밖에 쓰지 않는다
                if ( listLine[row][column] == 'D' && cellIndex.has_value() )
                {
                    _listDirt[*cellIndex] = SW_TRUE;
                    listDirtCell.push_back( int2{ x, y } );
                }
                else if ( listLine[row][column] == 'O' )
                {
                    const float32 half = _tileSize * 0.5f;
                    _listGrapplePoint.push_back( float2{ outMap.getTileLeft( x ) + half, outMap.getTileBottom( y ) + half } );
                }
            }
        }
        outMap.setTiles( listDirtCell, PlatformTile::Solid );
        return true;
    }

    bool ActionTerrainGrid::isDirt( int32 x, int32 y ) const
    {
        const optional<size_t> cellIndex = _topology.findOffset( x, y );
        return cellIndex.has_value() && _listDirt[*cellIndex] == SW_TRUE;
    }

    bool ActionTerrainGrid::isDirtAt( const float2& worldPosition ) const
    {
        return isDirt( computeTileX( worldPosition._x ), computeTileY( worldPosition._y ) );
    }

    optional<int32> ActionTerrainGrid::findGrapplePoint( const float2& position, float32 minDistance, float32 maxDistance ) const
    {
        optional<int32> bestIndex;
        float32         bestDistance = 0.0f;
        for ( size_t index = 0; index < _listGrapplePoint.size(); ++index )
        {
            const float32 distance = float2::getDistance( position, _listGrapplePoint[index] );
            if ( distance < minDistance || distance > maxDistance )
                continue;
            if ( bestIndex.has_value() == false || distance < bestDistance )
            {
                bestIndex    = static_cast<int32>( index );
                bestDistance = distance;
            }
        }
        return bestIndex;
    }

    int32 ActionTerrainGrid::computeTileX( float32 worldX ) const
    {
        return GridTopology::floorToCoordinate( ( worldX - _origin._x ) / _tileSize );
    }

    int32 ActionTerrainGrid::computeTileY( float32 worldY ) const
    {
        return GridTopology::floorToCoordinate( ( worldY - _origin._y ) / _tileSize );
    }

    // ------------------------------------------------------------------------------
    // ActionPlatformerMotor
    // ------------------------------------------------------------------------------
    ActionPlatformerMotor::ActionPlatformerMotor()
        : _motorSettings{}
        , _settings{}
        , _events{ ActionMotorEvent::None }
    {
    }

    void ActionPlatformerMotor::initialize( const ActionPlatformerCatalog& catalog )
    {
        _motorSettings = catalog.getMotorSettings();
        _settings      = catalog.getActionMotorSettings();
        _motor.setSettings( _motorSettings );
        _mode   = ActionMoveMode::Normal;
        _events = ActionMotorEvent::None;
    }

    void ActionPlatformerMotor::leaveGlide()
    {
        if ( _mode == ActionMoveMode::Glide )
            setGlide( false );
    }

    void ActionPlatformerMotor::setPosition( const float2& position )
    {
        leaveGlide();
        _mode     = ActionMoveMode::Normal;
        _position = position;
        _velocity = float2{ 0.0f, 0.0f };
        _motor.setPosition( position );
    }

    float2 ActionPlatformerMotor::getPosition() const
    {
        return _mode == ActionMoveMode::Normal || _mode == ActionMoveMode::Glide ? _motor.getPosition() : _position;
    }

    float2 ActionPlatformerMotor::getVelocity() const
    {
        return _mode == ActionMoveMode::Normal || _mode == ActionMoveMode::Glide ? _motor.getVelocity() : _velocity;
    }

    void ActionPlatformerMotor::update( const PlatformTileMap& map, const ActionTerrainGrid& terrain, const ActionMotorInput& input, GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        _events                 = ActionMotorEvent::None;
        if ( deltaTime <= 0.0f )
            return;
        if ( _mode == ActionMoveMode::Grapple )
        {
            updateGrapple( map, input, deltaTime );
            return;
        }
        if ( _mode == ActionMoveMode::Drill )
        {
            updateDrill( map, terrain, input, frameTime );
            return;
        }

        if ( _mode == ActionMoveMode::WallRun && updateWallRun( map, input, frameTime ) )
            return;

        // 일반 모드와 활공 모드는 갈고리, 드릴, 활공 순서로 확인한다.
        if ( input._bGrapplePressed == SW_TRUE && tryAttachGrapple( map, terrain, input._motor._move._x ) )
        {
            updateGrapple( map, input, deltaTime );
            return;
        }
        if ( input._bDrillHeld == SW_TRUE && tryEnterDrill( terrain, input ) )
        {
            updateDrill( map, terrain, input, frameTime );
            return;
        }
        const bool bWantGlide = input._bGlideHeld == SW_TRUE && _motor.isGrounded() == false;
        if ( bWantGlide != ( _mode == ActionMoveMode::Glide ) )
            setGlide( bWantGlide );
        _motor.update( map, input._motor, frameTime );
        if ( _motor.isGrounded() )
        {
            leaveGlide();
            _bWallRunSpent = SW_FALSE;
            return;
        }
        tryStartWallRun( map, input );
    }

    void ActionPlatformerMotor::tryStartWallRun( const PlatformTileMap& map, const ActionMotorInput& input )
    {
        const float32 push      = input._motor._move._x;
        const bool    bWants    = _mode == ActionMoveMode::Normal && _settings._wallRunSpeed > 0.0f && _bWallRunSpent == SW_FALSE;
        const bool    bHolding  = input._motor._bJumpHeld == SW_TRUE && input._motor._bJumpPressed == SW_FALSE;
        const bool    bMoveHeld = MathUtil::abs( push ) > _motorSettings._moveDeadzone;
        const bool    bAtApex   = _motor.getVelocity()._y <= _settings._wallRunSpeed; // 점프의 오름이 다했다
        if ( bWants == false || bHolding == false )
            return;
        if ( bMoveHeld == false || bAtApex == false )
            return;
        const float2 probe = _motor.getPosition() + float2{ push > 0.0f ? ActionPlatformerMotorInternal::kProbeExtra : -ActionPlatformerMotorInternal::kProbeExtra, 0.0f };
        if ( ActionPlatformerMotorInternal::isBoxBlocked( map, probe, _motorSettings._halfExtents ) == false )
            return;
        _position      = _motor.getPosition();
        _velocity      = float2{ 0.0f, _settings._wallRunSpeed };
        _bWallRunSpent = SW_TRUE;
        _wallRunTimer.start( _settings._wallRunTime );
        _mode = ActionMoveMode::WallRun;
        _events |= ActionMotorEvent::WallRunStarted;
    }

    bool ActionPlatformerMotor::updateWallRun( const PlatformTileMap& map, const ActionMotorInput& input, GameSeconds frameTime )
    {
        const float32 push  = input._motor._move._x;
        const float32 side  = push > 0.0f ? 1.0f : -1.0f;
        const bool    bHeld = input._motor._bJumpHeld == SW_TRUE && MathUtil::abs( push ) > _motorSettings._moveDeadzone;
        if ( bHeld == false || input._motor._bJumpPressed == SW_TRUE )
        {
            returnToMotor( float2{ 0.0f, 0.0f } );
            return false;
        }
        _wallRunTimer.update( frameTime );
        const float2 next = _position + _velocity * frameTime.count();
        if ( _wallRunTimer.isActive() == false || ActionPlatformerMotorInternal::isBoxBlocked( map, next, _motorSettings._halfExtents ) )
        {
            returnToMotor( float2{ 0.0f, 0.0f } );
            return true;
        }
        _position = next;
        // 벽 끝을 넘었으면 벽 위로 올라서게 벽 쪽으로 밀어 준다.
        if ( ActionPlatformerMotorInternal::isBoxBlocked( map, next + float2{ side * ActionPlatformerMotorInternal::kProbeExtra, 0.0f }, _motorSettings._halfExtents ) == false )
            returnToMotor( float2{ side * _motorSettings._runSpeed * 0.5f, _settings._wallRunSpeed } );
        return true;
    }

    PlatformerSettings ActionPlatformerMotor::makeMotorSettings( bool bGlide ) const
    {
        PlatformerSettings settings = _motorSettings;
        if ( bGlide )
        {
            settings._maxFallSpeed     = MathUtil::min( settings._maxFallSpeed, _settings._glideFallSpeed );
            settings._fallGravityScale = settings._fallGravityScale * _settings._glideGravityScale;
        }
        return settings;
    }

    void ActionPlatformerMotor::setGlide( bool bGlide )
    {
        // 기반 몸의 설정을 바꿔 낙하 상한과 중력을 줄인다. 모드가 바뀔 때만 적용한다(setSettings 는 공중 점프와 대시 횟수를 다시 채운다).
        const PlatformerSettings settings = makeMotorSettings( bGlide );
        if ( bGlide )
        {
            _mode = ActionMoveMode::Glide;
            _events |= ActionMotorEvent::GlideStarted;
        }
        else
        {
            if ( _mode == ActionMoveMode::Glide )
                _events |= ActionMotorEvent::GlideEnded;
            _mode = ActionMoveMode::Normal;
        }
        const float2 velocity = _motor.getVelocity();
        _motor.changeTuning( settings );
        _motor.setVelocity( velocity );
    }

    optional<float2> ActionPlatformerMotor::findSurfaceAnchor( const PlatformTileMap& map, const float2& position, float32 aimX ) const
    {
        const float32 side      = aimX > 0.0f ? 1.0f : ( aimX < 0.0f ? -1.0f : 0.0f );
        const float2  direction = float2{ side, 1.0f }.normalized();
        const float32 stride    = map.getTileSize() * kSurfaceProbeTile;
        float2        previous  = position;
        for ( int32 probe = 1; static_cast<float32>( probe ) * stride <= _settings._grappleRange; ++probe )
        {
            const float2 point   = position + direction * ( static_cast<float32>( probe ) * stride );
            const int32  x       = map.computeTileX( point._x );
            const int32  y       = map.computeTileY( point._y );
            const bool   bInside = 0 <= x && x < map.getWidth() && 0 <= y && y < map.getHeight();
            if ( bInside && map.getTile( x, y ) == PlatformTile::Solid )
            {
                const bool bFarEnough = float2::getDistance( position, previous ) >= _settings._grappleMinLength;
                return bFarEnough ? optional<float2>{ previous } : nullopt;
            }
            previous = point;
        }
        return nullopt;
    }

    bool ActionPlatformerMotor::tryAttachGrapple( const PlatformTileMap& map, const ActionTerrainGrid& terrain, float32 aimX )
    {
        const float2          position = _motor.getPosition();
        const optional<int32> index    = terrain.findGrapplePoint( position, _settings._grappleMinLength, _settings._grappleRange );
        optional<float2>      anchor;
        if ( index.has_value() )
            anchor = terrain.getGrapplePoints()[static_cast<size_t>( *index )];
        else if ( _settings._bGrappleAnySurface )
            anchor = findSurfaceAnchor( map, position, aimX );
        if ( anchor.has_value() == false )
            return false;
        leaveGlide();
        _anchor     = *anchor;
        _ropeLength = float2::getDistance( position, _anchor );
        _position   = position;
        _velocity   = _motor.getVelocity();
        _mode       = ActionMoveMode::Grapple;
        _events |= ActionMotorEvent::GrappleAttached;
        return true;
    }

    bool ActionPlatformerMotor::tryEnterDrill( const ActionTerrainGrid& terrain, const ActionMotorInput& input )
    {
        const float2  position = _motor.getPosition();
        const float2  facing{ static_cast<float32>( _motor.getFacing() ), 0.0f };
        const float2  direction = input._motor._move.normalizedOr( _motor.getVelocity().normalizedOr( facing, ActionPlatformerMotorInternal::kMinDirectionLength ), ActionPlatformerMotorInternal::kMinDirectionLength );
        const float2  half      = _motorSettings._halfExtents;
        const float32 reach     = MathUtil::max( half._x, half._y ) + ActionPlatformerMotorInternal::kProbeExtra;
        if ( terrain.isDirtAt( position + direction * reach ) == false )
            return false;
        leaveGlide();
        _position = position;
        _velocity = direction * _settings._drillSpeed;
        _drillSearchTimer.start( _settings._drillEntryTime );
        _bInsideDirt = SW_FALSE;
        _mode        = ActionMoveMode::Drill;
        _events |= ActionMotorEvent::DrillEntered;
        return true;
    }

    void ActionPlatformerMotor::updateGrapple( const PlatformTileMap& map, const ActionMotorInput& input, float32 deltaTime )
    {
        if ( input._bGrappleHeld == SW_FALSE )
        {
            // 놓을 때는 진자의 속도를 그대로 가지고 기반 몸으로 돌아간다.
            returnToMotor( _velocity );
            _events |= ActionMotorEvent::GrappleReleased;
            return;
        }
        // 점프를 누르고 있으면 줄을 감는다 — 아래의 줄 길이 제약이 몸을 지점 쪽으로 당긴다(당겨 붙기).
        if ( input._motor._bJumpHeld == SW_TRUE )
            _ropeLength = MathUtil::max( _settings._grappleMinLength, _ropeLength - _settings._grappleReelSpeed * deltaTime );
        float2 velocity = _velocity;
        velocity._y -= _motor.getGravity() * deltaTime;
        const float2  rope   = _position - _anchor;
        const float32 length = rope.getLength();
        if ( length > MathUtil::kLooseEpsilon )
        {
            // 좌우 입력은 줄에 수직인 접선 방향으로 민다(오른쪽 입력이 +X 쪽 접선이다).
            const float2 radial = rope * ( 1.0f / length );
            float2       tangent{ -radial._y, radial._x };
            if ( tangent._x < 0.0f )
                tangent = -tangent;
            velocity += tangent * ( MathUtil::clamp( input._motor._move._x, -1.0f, 1.0f ) * _settings._grappleSwingAcceleration * deltaTime );
        }
        const float32 speed = velocity.getLength();
        if ( speed > _settings._grappleMaxSpeed )
            velocity = velocity * ( _settings._grappleMaxSpeed / speed );

        // 줄은 늘어나지 않는다. 넘친 위치를 줄 길이로 되돌리고 바깥으로 향하는 속도를 뺀다(접선 속도만 남는다).
        float2        next      = _position + velocity * deltaTime;
        const float2  toNext    = next - _anchor;
        const float32 nextRange = toNext.getLength();
        if ( nextRange > _ropeLength && nextRange > MathUtil::kLooseEpsilon )
        {
            const float2 normal   = toNext * ( 1.0f / nextRange );
            next                  = _anchor + normal * _ropeLength;
            const float32 outward = velocity.dot( normal );
            if ( outward > 0.0f )
                velocity -= normal * outward;
        }
        if ( ActionPlatformerMotorInternal::isBoxBlocked( map, next, _motorSettings._halfExtents ) )
        {
            velocity = float2{ 0.0f, 0.0f }; // 벽에 부딪혔으므로 그 자리에 매달린다
            next     = _position;
        }
        _position = next;
        _velocity = velocity;
    }

    void ActionPlatformerMotor::updateDrill( const PlatformTileMap& map, const ActionTerrainGrid& terrain, const ActionMotorInput& input, GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        // 방향은 입력으로 정한다(입력이 없으면 지금 진행 방향을 쓴다). 속도는 항상 일정하다.
        const float2 heading   = _velocity.normalizedOr( float2{ static_cast<float32>( _motor.getFacing() ), 0.0f }, ActionPlatformerMotorInternal::kMinDirectionLength );
        const float2 direction = input._motor._move.normalizedOr( heading, ActionPlatformerMotorInternal::kMinDirectionLength );
        _velocity              = direction * _settings._drillSpeed;
        const float2 previous  = _position;
        const float2 next      = _position + _velocity * deltaTime;
        const int32  nextX     = map.computeTileX( next._x );
        const int32  nextY     = map.computeTileY( next._y );
        const bool   bDirt     = terrain.isDirtAt( next );
        if ( bDirt == false && map.getTile( nextX, nextY ) == PlatformTile::Solid )
        {
            // 바위는 팔 수 없다(방향을 바꿀 때까지 멈춘다). 아직 흙에 닿지 못했으면 찾기 시간은 흐른다 — 멈추면 드릴 모드에 영영 갇힌다.
            if ( _bInsideDirt == SW_FALSE )
                updateDrillSearch( frameTime );
            return;
        }
        _position = next;
        if ( bDirt )
        {
            _bInsideDirt = SW_TRUE;
            return;
        }
        if ( _bInsideDirt == SW_FALSE )
        {
            updateDrillSearch( frameTime );
            return;
        }

        // 튀어나왔다. 몸 상자가 흙에 걸치지 않게, 빠져나온 쪽 칸 가장자리 밖으로 옮긴다.
        const float2 half      = _motorSettings._halfExtents;
        const int32  previousX = map.computeTileX( previous._x );
        const int32  previousY = map.computeTileY( previous._y );
        if ( nextY > previousY )
            _position._y = map.getTileBottom( previousY + 1 ) + half._y + ActionPlatformerMotorInternal::kSkin;
        else if ( nextY < previousY )
            _position._y = map.getTileBottom( previousY ) - half._y - ActionPlatformerMotorInternal::kSkin;
        if ( nextX > previousX )
            _position._x = map.getTileLeft( previousX + 1 ) + half._x + ActionPlatformerMotorInternal::kSkin;
        else if ( nextX < previousX )
            _position._x = map.getTileLeft( previousX ) - half._x - ActionPlatformerMotorInternal::kSkin;

        float2 exitVelocity = direction * _settings._drillExitSpeed;
        _events |= ActionMotorEvent::DrillExited;
        if ( input._motor._bJumpHeld == SW_TRUE || input._motor._bJumpPressed == SW_TRUE )
        {
            exitVelocity._y = MathUtil::max( exitVelocity._y, _settings._drillJumpSpeed );
            _events |= ActionMotorEvent::DrillJumped;
        }
        returnToMotor( exitVelocity );
    }

    void ActionPlatformerMotor::updateDrillSearch( GameSeconds frameTime )
    {
        _drillSearchTimer.update( frameTime );
        if ( _drillSearchTimer.isActive() )
            return;
        returnToMotor( _velocity * 0.5f );
        _events |= ActionMotorEvent::DrillAborted;
    }

    void ActionPlatformerMotor::returnToMotor( const float2& velocity )
    {
        _motor.setPosition( _position );
        _motor.setVelocity( velocity );
        _velocity    = velocity;
        _mode        = ActionMoveMode::Normal;
        _bInsideDirt = SW_FALSE;
    }

    void ActionPlatformerMotor::finishStateRead()
    {
        // 기반 몸의 설정은 모드가 정한다(활공이면 활공 설정). 공중 점프 · 대시 남은 수는 읽은 값을 두므로 `setSettings` 가 아니라 `changeTuning` 으로 건다.
        _motor.changeTuning( makeMotorSettings( _mode == ActionMoveMode::Glide ) );
        _events = ActionMotorEvent::None;
    }

    // 몸을 칸으로 든 형식의 상태 읽기도 기반 몸의 설정을 모드에 맞추게 형식에 단다.
    SW_SERIALIZE_POST_READ( sw::ActionPlatformerMotor, ActionPlatformerMotor, &sw::ActionPlatformerMotor::finishStateRead );
} // namespace sw
