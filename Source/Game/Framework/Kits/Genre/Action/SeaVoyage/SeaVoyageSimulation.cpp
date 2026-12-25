#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/SeaVoyage/SeaVoyageSimulation.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Kits/Genre/Action/SeaVoyage/SeaVoyageSnapshot.h"
#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"

namespace sw
{
    namespace
    {
        struct SeaVoyageSimulationInternal
        {
            static constexpr float32 kCrewSideRatio     = 0.6f;  ///< 선원이 서는 현(갑판 반폭의 비율)
            static constexpr float32 kCrewSpreadRatio   = 1.6f;  ///< 선원이 퍼지는 길이(갑판 반길이의 비율)
            static constexpr float32 kBailStartFlood    = 0.05f; ///< 이보다 차면 물을 푼다
            static constexpr float32 kSinkFillRate      = 0.2f;  ///< 가라앉는 배의 칸이 초당 차는 양
            static constexpr float32 kMinFlightTime     = 0.1f;
            static constexpr float32 kSightRadiusScale  = 6.0f; ///< 지점이 해도에 오르는 거리(반경의 배수)
            static constexpr float32 kDrownDamage       = 25.0f;
            static constexpr float32 kBreathRecovery    = 4.0f; ///< 물 위에서 숨이 다 차는 시간(초)
            static constexpr float32 kWakeMinSpeed      = 0.5f;
            static constexpr float32 kHelmFarRatio      = 0.6f; ///< 사거리의 이 비율 밖이면 다가간다
            static constexpr float32 kBroadsideThrottle = 0.4f;
            static constexpr float32 kBoarderSpeedRatio = 0.6f; ///< 싸우며 걷는 속력(걷기의 비율)
            static constexpr float32 kCloseRatio        = 0.8f; ///< 칼이 닿는 거리의 이 비율까지 다가간다
            static constexpr float32 kStrikeReach       = 0.5f; ///< 플레이어 칼이 선원보다 더 닿는 거리(m)
            static constexpr float32 kGroundDamageRate  = 0.1f; ///< 얹힌 채 밀 때 선수 칸이 초당 입는 피해
            static constexpr float32 kBackOffThrottle   = 0.5f; ///< 얹힌 배를 조타 AI 가 빼는 후진 추력
            static constexpr float32 kShoalClearRatio   = 2.0f; ///< 후진하던 배가 여울을 벗어났다고 보는 수심(흘수의 배수)

            static float32 computeIslandDepth( const SeaIslandDef& island, const float2& position )
            {
                const float32 offshore = float2::getDistance( position, float2{ island._x, island._z } ) - island._radius;
                return MathUtil::max( 0.0f, offshore * island._slope );
            }

            static_assert( SeaShipSnapshot::kMaxSections == SeaShip::kSectionCount, "snapshot section cap must match the hull" );

            static SeaFighterSnapshot makeFighter( const SeaFighter& fighter )
            {
                SeaFighterSnapshot out;
                out._deckX     = fighter._deck._x;
                out._deckY     = fighter._deck._y;
                out._velocityX = fighter._velocity._x;
                out._velocityY = fighter._velocity._y;
                out._facingX   = fighter._facing._x;
                out._facingY   = fighter._facing._y;
                out._health    = fighter._health;
                return out;
            }

            static SeaFighter makeFighter( const SeaFighterSnapshot& in )
            {
                SeaFighter fighter;
                fighter._deck     = float2{ in._deckX, in._deckY };
                fighter._velocity = float2{ in._velocityX, in._velocityY };
                fighter._facing   = float2{ in._facingX, in._facingY };
                fighter._health   = in._health;
                return fighter;
            }

            static void writeFighters( const vector<SeaFighter>& listFighter, vector<SeaFighterSnapshot>& outList )
            {
                for ( const SeaFighter& fighter : listFighter )
                {
                    if ( outList.size() == SeaShipSnapshot::kMaxCrew )
                        break;
                    outList.push_back( makeFighter( fighter ) );
                }
            }

            static void readFighters( const vector<SeaFighterSnapshot>& listIn, vector<SeaFighter>& outList )
            {
                outList.clear();
                for ( const SeaFighterSnapshot& in : listIn )
                {
                    outList.push_back( makeFighter( in ) );
                }
            }

            /** @brief 갑판 위의 사람을 @p deck 으로 옮기고 이번 걸음의 속도 · 방향을 남깁니다. */
            static void moveTo( SeaFighter& fighter, const float2& deck, float32 deltaTime )
            {
                if ( deltaTime > 0.0f )
                    fighter._velocity = float2{ ( deck._x - fighter._deck._x ) / deltaTime, ( deck._y - fighter._deck._y ) / deltaTime };
                fighter._deck = deck;
                face( fighter, fighter._velocity );
            }

            /** @brief @p direction 쪽을 봅니다. 길이가 없으면 보던 쪽 그대로다. */
            static void face( SeaFighter& fighter, const float2& direction )
            {
                const float32 length = direction.getLength();
                if ( length > MathUtil::kEpsilon )
                    fighter._facing = float2{ direction._x / length, direction._y / length };
            }

            /** @brief @p fighter 를 @p to 쪽으로 @p step 만큼 다가가되 @p stop 안으로는 들지 않고 @p to 를 봅니다. */
            static void approach( SeaFighter& fighter, const float2& to, float32 step, float32 stop, float32 deltaTime )
            {
                const float2  from     = fighter._deck;
                const float32 distance = float2::getDistance( from, to );
                if ( distance > stop )
                {
                    const float32 move = MathUtil::min( step, distance - stop ) / distance;
                    moveTo( fighter, float2{ from._x + ( to._x - from._x ) * move, from._y + ( to._y - from._y ) * move }, deltaTime );
                }
                face( fighter, float2{ to._x - fighter._deck._x, to._y - fighter._deck._y } );
            }

            static int32 findNearest( const vector<SeaFighter>& listFighter, const float2& deck )
            {
                int32   best         = SeaVoyageSimulation::kNone;
                float32 bestDistance = 0.0f;
                for ( int32 index = 0; index < static_cast<int32>( listFighter.size() ); ++index )
                {
                    const float32 distance = float2::getDistance( deck, listFighter[index]._deck );
                    if ( best < 0 || distance < bestDistance )
                    {
                        best         = index;
                        bestDistance = distance;
                    }
                }
                return best;
            }

            static void removeFallen( vector<SeaFighter>& listFighter )
            {
                VectorUtil::removeIf( listFighter, []( const SeaFighter& fighter )
                { return fighter._health <= 0.0f; } );
            }

            static void placeCrew( SeaShip& ship )
            {
                ship._listCrew.clear();
                const int32 count = ship._pDef->_crewCount + ship._crewBonus;
                for ( int32 index = 0; index < count; ++index )
                {
                    const float32 side = index % 2 == 0 ? kCrewSideRatio : -kCrewSideRatio;
                    const float32 row  = count > 1 ? static_cast<float32>( index ) / static_cast<float32>( count - 1 ) - 0.5f : 0.0f;
                    SeaFighter    fighter;
                    fighter._deck   = float2{ side * ship._pDef->_deckHalfWidth, row * ship._pDef->_deckHalfLength * kCrewSpreadRatio };
                    fighter._health = ship._pDef->_crewHealth;
                    ship._listCrew.push_back( fighter );
                }
            }
        };
    } // namespace

    float32 SeaShip::computeFlood() const
    {
        float32 sum = 0.0f;
        for ( const float32 water : _arrWater )
        {
            sum += water;
        }
        return sum / static_cast<float32>( kSectionCount );
    }

    float32 SeaShip::computeHull() const
    {
        float32 sum = 0.0f;
        for ( const float32 damage : _arrDamage )
        {
            sum += damage;
        }
        return 1.0f - sum / static_cast<float32>( kSectionCount );
    }

    bool SeaShip::isSunk() const
    {
        return _pDef != nullptr && computeFlood() >= _pDef->_sinkRatio;
    }

    float2 SeaVoyageSimulation::toWorld( const SeaPose& pose, const float2& deck )
    {
        const float2 right = computeRight( pose._forward );
        return float2{ pose._position._x + right._x * deck._x + pose._forward._x * deck._y, pose._position._y + right._y * deck._x + pose._forward._y * deck._y };
    }

    float2 SeaVoyageSimulation::toDeck( const SeaPose& pose, const float2& world )
    {
        const float2 offset{ world._x - pose._position._x, world._y - pose._position._y };
        return float2{ offset.dot( computeRight( pose._forward ) ), offset.dot( pose._forward ) };
    }

    int32 SeaVoyageSimulation::findBearingSide( const SeaPose& shooter, const SeaPose& target, float32 range )
    {
        const float2  deck     = toDeck( shooter, target._position );
        const float32 distance = deck.getLength();
        const bool    bInRange = 0.0f < distance && distance <= range;
        if ( bInRange == false || MathUtil::abs( deck._x ) / distance < kBroadsideCos )
            return kNone;
        return deck._x > 0.0f ? 0 : 1;
    }

    void SeaVoyageSimulation::computeHelm( const SeaPose& self, const SeaPose& target, float32 range, float32& outRudder, float32& outThrottle )
    {
        const float2  deck     = toDeck( self, target._position );
        const float32 distance = deck.getLength();
        outRudder              = 0.0f;
        outThrottle            = 1.0f;
        if ( distance <= 0.0f )
            return;
        const float32 side = deck._x >= 0.0f ? 1.0f : -1.0f;
        // 멀면 뱃머리를 표적에(deck._x 를 0 으로), 사거리 안이면 현측에(deck._y 를 0 으로) 맞춘다. 표적이 뒤에 있으면 표적이 있는 쪽으로 돈다.
        if ( distance > range * SeaVoyageSimulationInternal::kHelmFarRatio )
        {
            outRudder = deck._y < 0.0f ? side : MathUtil::clamp( 2.0f * deck._x / distance, -1.0f, 1.0f );
            return;
        }
        outRudder   = MathUtil::clamp( -side * 2.0f * deck._y / distance, -1.0f, 1.0f );
        outThrottle = SeaVoyageSimulationInternal::kBroadsideThrottle;
    }

    SeaCrewTasks SeaVoyageSimulation::assignCrew( const SeaShip& ship, int32 crew, bool bBoarding )
    {
        SeaCrewTasks tasks;
        if ( bBoarding )
        {
            tasks._fight = crew;
            return tasks;
        }
        int32 breaches = 0;
        for ( const float32 damage : ship._arrDamage )
        {
            breaches += damage > 0.0f ? 1 : 0;
        }
        tasks._repair = MathUtil::min( crew, breaches );
        tasks._bail   = ship.computeFlood() > SeaVoyageSimulationInternal::kBailStartFlood ? MathUtil::min( crew - tasks._repair, 2 ) : 0;
        tasks._gun    = crew - tasks._repair - tasks._bail;
        return tasks;
    }

    float32 SeaVoyageSimulation::computeDepth( const float2& position ) const
    {
        float32 depth = kOpenDepth;
        for ( const SeaIslandDef& island : _listIsland )
        {
            depth = MathUtil::min( depth, SeaVoyageSimulationInternal::computeIslandDepth( island, position ) );
        }
        return depth;
    }

    void SeaVoyageSimulation::steerOffShoal( SeaShip& ship, float32 previousThrottle ) const
    {
        using Internal                 = SeaVoyageSimulationInternal;
        const float2        position   = ship._pose._position;
        const float32       clearDepth = ship._pDef->_draft * ( previousThrottle < 0.0f ? Internal::kShoalClearRatio : 1.0f );
        const SeaIslandDef* pShoal     = nullptr;
        float32             minDepth   = clearDepth;
        for ( const SeaIslandDef& island : _listIsland )
        {
            const float32 depth = Internal::computeIslandDepth( island, position );
            if ( depth < minDepth )
            {
                minDepth = depth;
                pShoal   = &island;
            }
        }
        if ( pShoal == nullptr )
            return;
        const float2  shoal     = toDeck( ship._pose, float2{ pShoal->_x, pShoal->_z } );
        const float32 deepSide  = shoal._x <= 0.0f ? 1.0f : -1.0f;
        const bool    bBackward = shoal._y > 0.0f;
        ship._rudder            = bBackward ? -deepSide : deepSide; // 후진하면 키가 거꾸로 듣는다
        ship._throttle          = bBackward ? -Internal::kBackOffThrottle : 1.0f;
    }

    bool SeaVoyageSimulation::isAground( int32 ship ) const
    {
        const SeaShip& state = _arrShip[ship];
        return state._pDef != nullptr && computeDepth( state._pose._position ) < state._pDef->_draft;
    }

    void SeaVoyageSimulation::setPlayerFlood( float32 water )
    {
        for ( float32& section : _arrShip[kPlayerShip]._arrWater )
        {
            section = MathUtil::saturate( water );
        }
    }

    void SeaVoyageSimulation::stepFishing( const SeaVoyageCommand& orders, float32 deltaTime )
    {
        const bool bStill   = MathUtil::abs( _arrShip[kPlayerShip]._pose._speed ) <= kDockSpeed;
        const bool bCanFish = bStill && isBoarding() == false && isDiving() == false;
        if ( bCanFish == false )
        {
            _bFishing = SW_FALSE;
            _bBiting  = SW_FALSE;
            return;
        }
        (void)_fishTimer.update( GameSeconds{ deltaTime } ); // 끝난 걸음인지는 isActive 로 본다
        if ( _bFishing == SW_FALSE )
        {
            if ( orders._bFish == SW_TRUE )
            {
                _bFishing = SW_TRUE;
                _fishTimer.start( kBiteDelay );
            }
            return;
        }
        if ( orders._bFish == SW_TRUE )
        {
            _fishCount += isBiting() ? 1 : 0; // 입질 전에 채면 놓친다
            _bFishing = SW_FALSE;
            _bBiting  = SW_FALSE;
            return;
        }
        if ( _fishTimer.isActive() )
            return;
        if ( isBiting() )
        {
            _bFishing = SW_FALSE;
            _bBiting  = SW_FALSE;
            return;
        }
        _bBiting = SW_TRUE;
        _fishTimer.start( kBiteWindow );
    }

    void SeaVoyageSimulation::initialize( const SeaShipDef& playerShip, const SeaShipDef& enemyShip, const hashed_string& currency, const vector<SeaSiteDef>& listSite, const vector<SeaIslandDef>& listIsland,
                                          const vector<SeaUpgradeDef>& listUpgrade )
    {
        *this                       = SeaVoyageSimulation{};
        _arrShip[kPlayerShip]._pDef = &playerShip;
        _arrShip[kEnemyShip]._pDef  = &enemyShip;
        for ( SeaShip& ship : _arrShip )
        {
            SeaVoyageSimulationInternal::placeCrew( ship );
        }
        _currency    = currency;
        _listSite    = listSite;
        _listIsland  = listIsland;
        _listUpgrade = listUpgrade;
        _listCharted.resize( listSite.size(), SW_FALSE );
        _listLooted.resize( listSite.size(), SW_FALSE );
        _player._health = kPlayerHealth;
    }

    void SeaVoyageSimulation::step( const SeaVoyageCommand& orders, float32 deltaTime )
    {
        SeaShip& player = _arrShip[kPlayerShip];
        SeaShip& enemy  = _arrShip[kEnemyShip];
        if ( player._pDef == nullptr )
            return;
        // 이번 걸음에 걷지 않은 사람은 서 있다.
        _player._velocity = float2{};
        for ( vector<SeaFighter>* pList : { &player._listCrew, &enemy._listCrew, &_listBoarder } )
        {
            for ( SeaFighter& fighter : *pList )
            {
                fighter._velocity = float2{};
            }
        }
        for ( SeaShip& ship : _arrShip )
        {
            stepShip( ship, deltaTime );
            stepWake( ship, deltaTime );
        }

        const bool    bBothAfloat = player.isSunk() == false && enemy.isSunk() == false;
        const float32 gap         = float2::getDistance( player._pose._position, enemy._pose._position );
        const bool    bGrapple    = gap <= kBoardRange && MathUtil::abs( player._pose._speed - enemy._pose._speed ) <= kBoardSpeed;
        const bool    bMayBoard   = isBoarding() == false && isCaptured() == false;
        const bool    bOnDeck     = isDiving() == false;
        const bool    bCanGrapple = bBothAfloat && bGrapple && bOnDeck;
        if ( bCanGrapple && bMayBoard )
        {
            // 갈고리를 걸면 붙으러 온 쪽이 상대 배의 맞닿은 현으로 건너간다. 내가 건너가면 플레이어도 함께 간다.
            const bool     bRaid = isClosingIn() && enemy._listCrew.empty() == false;
            SeaShip&       deck  = bRaid ? player : enemy;
            const SeaShip& from  = bRaid ? enemy : player;
            const float32  side  = toDeck( deck._pose, from._pose._position )._x >= 0.0f ? 1.0f : -1.0f;
            _bBoarding           = SW_TRUE;
            _bRaided             = bRaid ? SW_TRUE : SW_FALSE;
            _listBoarder         = from._listCrew;
            for ( SeaFighter& boarder : _listBoarder )
            {
                boarder._deck._x = side * deck._pDef->_deckHalfWidth;
            }
            if ( bRaid )
                enemy._listCrew.clear();
            else
                _player._deck = float2{ side * enemy._pDef->_deckHalfWidth, 0.0f };
        }

        if ( isBoarding() )
            stepBoarding( orders, deltaTime );
        else if ( isDiving() == false )
            walkPlayer( orders._move, *player._pDef, deltaTime );

        const bool bGunsFree = bBothAfloat && isBoarding() == false && isCaptured() == false;
        if ( bGunsFree )
        {
            const int32 playerSide = findBearingSide( player._pose, enemy._pose, player._pDef->_cannonRange );
            const bool  bOrdered   = orders._bFire == SW_TRUE && isDiving() == false;
            if ( bOrdered && playerSide >= 0 )
                fire( kPlayerShip, playerSide );
            const int32 enemySide = findBearingSide( enemy._pose, player._pose, enemy._pDef->_cannonRange );
            if ( enemySide >= 0 )
                fire( kEnemyShip, enemySide );
        }
        _engageTime += deltaTime;
        const float32 enemyThrottle  = enemy._throttle;
        const float32 playerThrottle = player._throttle;
        computeHelm( enemy._pose, player._pose, isClosingIn() ? 0.0f : enemy._pDef->_cannonRange, enemy._rudder, enemy._throttle ); // 사거리 0 이면 뱃머리를 표적에 둔다
        if ( isClosingIn() && gap <= 2.0f * kBoardRange )
            enemy._throttle = SeaVoyageSimulationInternal::kBroadsideThrottle; // 갈고리를 걸 수 있게 속력을 줄인다
        computeHelm( player._pose, enemy._pose, player._pDef->_cannonRange, player._rudder, player._throttle );
        steerOffShoal( enemy, enemyThrottle );
        steerOffShoal( player, playerThrottle );
        stepBalls( deltaTime );
        stepSites( orders, deltaTime );
        stepFishing( orders, deltaTime );
    }

    void SeaVoyageSimulation::stepShip( SeaShip& ship, float32 deltaTime )
    {
        const SeaShipDef& def = *ship._pDef;
        ship._tasks           = assignCrew( ship, static_cast<int32>( ship._listCrew.size() ), isBoarding() );
        if ( ship.isSunk() )
        {
            for ( float32& water : ship._arrWater )
            {
                water = MathUtil::min( 1.0f, water + SeaVoyageSimulationInternal::kSinkFillRate * deltaTime ); // 가라앉기 시작하면 남은 칸도 찬다
            }
            return;
        }
        float32 repair = def._repairRate * static_cast<float32>( ship._tasks._repair ) * deltaTime;
        for ( uint32 section = 0; section < SeaShip::kSectionCount; ++section )
        {
            const float32 fixed = MathUtil::min( repair, ship._arrDamage[section] );
            ship._arrDamage[section] -= fixed;
            repair -= fixed;
            ship._arrWater[section] = MathUtil::min( 1.0f, ship._arrWater[section] + def._leakRate * ship._leakScale * ship._arrDamage[section] * deltaTime );
        }
        const bool bScraping = computeDepth( ship._pose._position ) < def._draft && MathUtil::abs( ship._pose._speed ) > SeaVoyageSimulationInternal::kWakeMinSpeed;
        if ( bScraping )
        {
            ship._arrDamage[0] = MathUtil::min( 1.0f, ship._arrDamage[0] + SeaVoyageSimulationInternal::kGroundDamageRate * deltaTime );
            ship._arrDamage[1] = MathUtil::min( 1.0f, ship._arrDamage[1] + SeaVoyageSimulationInternal::kGroundDamageRate * deltaTime );
        }
        float32 bail = def._bailRate * static_cast<float32>( ship._tasks._bail ) * deltaTime;
        for ( float32& water : ship._arrWater )
        {
            const float32 drained = MathUtil::min( bail, water );
            water -= drained;
            bail -= drained;
        }
        const float32 gunCrew    = def._cannonsPerSide > 0 ? MathUtil::min( 1.0f, static_cast<float32>( ship._tasks._gun ) / static_cast<float32>( def._cannonsPerSide ) ) : 0.0f;
        const float32 reloadTime = def._reloadTime.toSecondsFloat32();
        for ( float32& reload : ship._arrReload )
        {
            reload = MathUtil::max( 0.0f, reload - gunCrew * deltaTime / reloadTime );
        }
    }

    void SeaVoyageSimulation::stepWake( SeaShip& ship, float32 deltaTime )
    {
        for ( SeaWakePoint& point : ship._listWake )
        {
            point._age += deltaTime;
        }
        VectorUtil::removeIf( ship._listWake, []( const SeaWakePoint& point )
        { return point._age > kWakeLife.toSecondsFloat32(); } );
        // 선미 끝에서 남긴다.
        const float2 stern = toWorld( ship._pose, float2{ 0.0f, -ship._pDef->_deckHalfLength } );
        const bool   bFar  = ship._listWake.empty() || float2::getDistance( ship._listWake.back()._position, stern ) >= kWakeSpacing;
        if ( bFar && MathUtil::abs( ship._pose._speed ) > SeaVoyageSimulationInternal::kWakeMinSpeed )
            ship._listWake.push_back( SeaWakePoint{ stern, 0.0f } );
    }

    void SeaVoyageSimulation::fire( int32 shooter, int32 side )
    {
        SeaShip&   ship   = _arrShip[shooter];
        const bool bEmpty = ship._pDef->_cannonsPerSide <= 0 || ship._tasks._gun <= 0;
        if ( bEmpty || ship._arrReload[side] > 0.0f )
            return;
        ship._arrReload[side]     = 1.0f;
        const int32    target     = 1 - shooter;
        const SeaPose& targetPose = _arrShip[target]._pose;
        const float2   from       = toDeck( targetPose, ship._pose._position );
        const uint32   sideOffset = from._x >= 0.0f ? 0u : 1u;
        for ( int32 cannon = 0; cannon < ship._pDef->_cannonsPerSide; ++cannon )
        {
            SeaBall ball;
            ball._from       = ship._pose._position;
            ball._to         = targetPose._position;
            ball._flightTime = MathUtil::max( SeaVoyageSimulationInternal::kMinFlightTime, float2::getDistance( ball._from, ball._to ) / ship._pDef->_ballSpeed );
            ball._damage     = ship._pDef->_cannonDamage + ship._damageBonus;
            ball._target     = target;
            ball._section    = static_cast<int32>( static_cast<uint32>( cannon % 3 ) * 2u + sideOffset ); // 맞은 현의 선수 · 중앙 · 선미
            _listBall.push_back( ball );
        }
    }

    void SeaVoyageSimulation::stepBalls( float32 deltaTime )
    {
        for ( SeaBall& ball : _listBall )
        {
            ball._time += deltaTime;
            if ( ball._time < ball._flightTime )
                continue;
            SeaShip& target = _arrShip[ball._target];
            if ( float2::getDistance( target._pose._position, ball._to ) <= target._pDef->_deckHalfLength + 1.0f )
            {
                target._arrDamage[ball._section] = MathUtil::min( 1.0f, target._arrDamage[ball._section] + ball._damage );
                _hitCount += ball._target == kEnemyShip ? 1 : 0;
            }
        }
        VectorUtil::removeIf( _listBall, []( const SeaBall& ball )
        { return ball._time >= ball._flightTime; } );
    }

    bool SeaVoyageSimulation::isClosingIn() const
    {
        const SeaShipDef* const pDef = _arrShip[kEnemyShip]._pDef;
        return pDef != nullptr && _engageTime >= pDef->_closeInDelay.toSecondsFloat32() && isCaptured() == false;
    }

    void SeaVoyageSimulation::walkPlayer( const float2& move, const SeaShipDef& deck, float32 deltaTime )
    {
        const float2 next{ MathUtil::clamp( _player._deck._x + move._x * kWalkSpeed * deltaTime, -deck._deckHalfWidth, deck._deckHalfWidth ),
                           MathUtil::clamp( _player._deck._y + move._y * kWalkSpeed * deltaTime, -deck._deckHalfLength, deck._deckHalfLength ) };
        SeaVoyageSimulationInternal::moveTo( _player, next, deltaTime );
    }

    void SeaVoyageSimulation::stepBoarding( const SeaVoyageCommand& orders, float32 deltaTime )
    {
        using Internal  = SeaVoyageSimulationInternal;
        SeaShip& player = _arrShip[kPlayerShip];
        SeaShip& enemy  = _arrShip[kEnemyShip];
        walkPlayer( orders._move, isRaided() ? *player._pDef : *enemy._pDef, deltaTime );
        // 방어하는 갑판이 어느 쪽이든 아군과 적의 목록만 바뀐다.
        vector<SeaFighter>& listAlly = isRaided() ? player._listCrew : _listBoarder;
        vector<SeaFighter>& listFoe  = isRaided() ? _listBoarder : enemy._listCrew;
        if ( _strikeCooldown.updateRepeat( GameSeconds{ deltaTime }, kStrikeTime, orders._bAttack == SW_TRUE ) )
        {
            const int32 foe = Internal::findNearest( listFoe, _player._deck );
            if ( foe >= 0 && float2::getDistance( _player._deck, listFoe[foe]._deck ) <= kMeleeRange + Internal::kStrikeReach )
                (void)DepletionUtil::take( listFoe[foe]._health, kPlayerStrike ); // 쓰러진 사람은 아래에서 뺀다
        }
        const float32 stepLength = kWalkSpeed * Internal::kBoarderSpeedRatio * deltaTime;
        for ( SeaFighter& ally : listAlly )
        {
            const int32 foe = Internal::findNearest( listFoe, ally._deck );
            if ( foe < 0 )
                break;
            Internal::approach( ally, listFoe[foe]._deck, stepLength, kMeleeRange * Internal::kCloseRatio, deltaTime );
            if ( float2::getDistance( ally._deck, listFoe[foe]._deck ) <= kMeleeRange )
                (void)DepletionUtil::take( listFoe[foe]._health, player._pDef->_crewDamage * deltaTime );
        }
        for ( SeaFighter& attacker : listFoe )
        {
            // 적 선원은 플레이어와 아군 선원 가운데 가까운 쪽에 붙는다.
            const int32 ally    = Internal::findNearest( listAlly, attacker._deck );
            const bool  bPlayer = ally < 0 || float2::getDistance( attacker._deck, _player._deck ) < float2::getDistance( attacker._deck, listAlly[ally]._deck );
            SeaFighter& target  = bPlayer ? _player : listAlly[ally];
            Internal::approach( attacker, target._deck, stepLength, kMeleeRange * Internal::kCloseRatio, deltaTime );
            if ( float2::getDistance( attacker._deck, target._deck ) <= kMeleeRange )
                (void)DepletionUtil::take( target._health, enemy._pDef->_crewDamage * deltaTime );
        }
        Internal::removeFallen( listAlly );
        Internal::removeFallen( listFoe );
        if ( listFoe.empty() )
        {
            // 적 선원이 모두 쓰러졌다 — 건너가서 이겼든 막아 냈든 적선에는 싸울 사람이 없다.
            _bCaptured = SW_TRUE;
            _bBoarding = SW_FALSE;
            if ( isRaided() == false )
            {
                player._listCrew = _listBoarder;
                _player._deck    = float2{};
            }
            _listBoarder.clear();
        }
    }

    int32 SeaVoyageSimulation::findSiteAround( float32 radiusScale ) const
    {
        int32   best         = kNone;
        float32 bestDistance = 0.0f;
        for ( int32 index = 0; index < static_cast<int32>( _listSite.size() ); ++index )
        {
            const SeaSiteDef& site     = _listSite[index];
            const float32     distance = float2::getDistance( _arrShip[kPlayerShip]._pose._position, float2{ site._x, site._z } );
            const bool        bNearer  = best < 0 || distance < bestDistance;
            if ( distance <= site._radius * radiusScale && bNearer )
            {
                best         = index;
                bestDistance = distance;
            }
        }
        return best;
    }

    int32 SeaVoyageSimulation::getChartedCount() const
    {
        int32 count = 0;
        for ( const uint8 charted : _listCharted )
        {
            count += charted != 0 ? 1 : 0;
        }
        return count;
    }

    void SeaVoyageSimulation::stepSites( const SeaVoyageCommand& orders, float32 deltaTime )
    {
        const int32 sighted = findSiteAround( SeaVoyageSimulationInternal::kSightRadiusScale );
        if ( sighted >= 0 )
            _listCharted[sighted] = SW_TRUE;
        if ( isDiving() )
        {
            _breath           = MathUtil::max( 0.0f, _breath - deltaTime / kBreathTime.toSecondsFloat32() );
            const int32 wreck = findSiteAround( 1.0f );
            if ( wreck >= 0 )
            {
                const SeaSiteDef& site  = _listSite[wreck];
                const float32     floor = computeDepth( float2{ site._x, site._z } );
                _diveDepth              = MathUtil::min( floor, _diveDepth + kDiveSpeed * deltaTime );
                const bool bUntouched   = _listLooted[wreck] == SW_FALSE && site._treasure > 0;
                if ( bUntouched && _diveDepth >= floor )
                {
                    _listLooted[wreck] = SW_TRUE;
                    (void)_wallet.add( _currency, site._treasure ); // 보물은 카탈로그가 0 보다 크다고 본 값이다
                }
            }
            // 숨이 다하면 떠오르고 다친다.
            const bool bOutOfBreath = _breath <= 0.0f;
            if ( bOutOfBreath )
                (void)DepletionUtil::take( _player._health, SeaVoyageSimulationInternal::kDrownDamage );
            if ( bOutOfBreath || orders._bDive == SW_TRUE )
            {
                _bDiving   = SW_FALSE;
                _diveDepth = 0.0f;
            }
            return;
        }
        _breath = MathUtil::min( 1.0f, _breath + deltaTime / SeaVoyageSimulationInternal::kBreathRecovery );

        const int32 here = findSiteAround( 1.0f );
        if ( here < 0 || isBoarding() )
            return;
        const SeaSiteDef& site    = _listSite[here];
        const bool        bStill  = MathUtil::abs( _arrShip[kPlayerShip]._pose._speed ) <= kDockSpeed;
        const bool        bMoored = doesAnchorHold() && bStill;
        if ( bMoored == false )
            return;
        if ( site._treasure > 0 )
        {
            if ( orders._bDive == SW_TRUE )
                _bDiving = SW_TRUE;
            return;
        }
        if ( orders._bUpgrade == SW_TRUE )
            buyNextUpgrade();
        if ( orders._bDock == SW_FALSE )
            return;
        SeaShip& player = _arrShip[kPlayerShip];
        for ( uint32 section = 0; section < SeaShip::kSectionCount; ++section )
        {
            player._arrDamage[section] = 0.0f;
            player._arrWater[section]  = 0.0f;
        }
        SeaVoyageSimulationInternal::placeCrew( player );
        _player._health = kPlayerHealth;
        ++_dockCount;
    }

    const SeaUpgradeDef* SeaVoyageSimulation::findNextUpgrade() const
    {
        return _upgradeCount < static_cast<int32>( _listUpgrade.size() ) ? &_listUpgrade[static_cast<size_t>( _upgradeCount )] : nullptr;
    }

    bool SeaVoyageSimulation::isInPort() const
    {
        const int32 here = findSiteAround( 1.0f );
        return here >= 0 && _listSite[here]._treasure == 0;
    }

    void SeaVoyageSimulation::buyNextUpgrade()
    {
        const SeaUpgradeDef* const pUpgrade = findNextUpgrade();
        if ( pUpgrade == nullptr || _wallet.trySpend( _currency, pUpgrade->_cost ) == false )
            return;
        ++_upgradeCount;
        applyUpgrades();
        if ( pUpgrade->_crew > 0 )
            SeaVoyageSimulationInternal::placeCrew( _arrShip[kPlayerShip] ); // 고용한 선원을 갑판에 다시 세운다
    }

    void SeaVoyageSimulation::applyUpgrades()
    {
        SeaShip& player     = _arrShip[kPlayerShip];
        player._damageBonus = 0.0f;
        player._leakScale   = 1.0f;
        player._crewBonus   = 0;
        for ( int32 index = 0; index < _upgradeCount; ++index )
        {
            const SeaUpgradeDef& upgrade = _listUpgrade[static_cast<size_t>( index )];
            player._damageBonus += upgrade._cannonDamage;
            player._leakScale *= upgrade._leakScale;
            player._crewBonus += upgrade._crew;
        }
    }

    bool SeaVoyageSimulation::acceptReadState()
    {
        const bool bSites  = _listCharted.size() == _listSite.size() && _listLooted.size() == _listSite.size();
        const bool bShaped = bSites && _upgradeCount <= static_cast<int32>( _listUpgrade.size() );
        if ( _arrShip[kPlayerShip]._pDef == nullptr || bShaped == false )
            return false;
        for ( const SeaBall& ball : _listBall )
        {
            // 떨어지는 걸음이 표적 배와 칸을 번호로 읽고(`stepBalls`), 그리는 쪽은 비행 시간으로 나눈다.
            const bool bTarget  = ball._target == kPlayerShip || ball._target == kEnemyShip;
            const bool bSection = 0 <= ball._section && ball._section < static_cast<int32>( SeaShip::kSectionCount );
            const bool bFlight  = ball._flightTime >= SeaVoyageSimulationInternal::kMinFlightTime;
            const bool bUsable  = bTarget && bSection && bFlight;
            if ( bUsable == false )
                return false;
        }
        applyUpgrades(); // 강화 값(화력 · 누수 · 선원)은 산 수에서 나오므로 싣지 않았다
        return true;
    }

    void SeaVoyageSimulation::stepWake( float32 deltaTime )
    {
        for ( SeaShip& ship : _arrShip )
        {
            if ( ship._pDef != nullptr )
                stepWake( ship, deltaTime );
        }
    }

    void SeaVoyageSimulation::makeSnapshot( SeaVoyageSnapshot& outSnapshot ) const
    {
        using Internal                 = SeaVoyageSimulationInternal;
        const uint32 tick              = outSnapshot._tick;
        outSnapshot                    = SeaVoyageSnapshot{};
        outSnapshot._tick              = tick;
        SeaShipSnapshot* pArrShipOut[] = { &outSnapshot._player, &outSnapshot._enemy };
        for ( int32 ship = 0; ship < 2; ++ship )
        {
            const SeaShip&   state    = _arrShip[ship];
            SeaShipSnapshot& outValue = *pArrShipOut[ship];
            outValue._x               = state._pose._position._x;
            outValue._z               = state._pose._position._y;
            outValue._forwardX        = state._pose._forward._x;
            outValue._forwardZ        = state._pose._forward._y;
            outValue._speed           = state._pose._speed;
            for ( uint32 section = 0; section < SeaShip::kSectionCount; ++section )
            {
                SeaSectionSnapshot hull;
                hull._damage = state._arrDamage[section];
                hull._water  = state._arrWater[section];
                outValue._listSection.push_back( hull );
            }
            Internal::writeFighters( state._listCrew, outValue._listCrew );
        }
        Internal::writeFighters( _listBoarder, outSnapshot._listBoarder );
        for ( const SeaBall& ball : _listBall )
        {
            if ( outSnapshot._listBall.size() == SeaVoyageSnapshot::kMaxBalls )
                break;
            SeaBallSnapshot out;
            out._fromX      = ball._from._x;
            out._fromZ      = ball._from._y;
            out._toX        = ball._to._x;
            out._toZ        = ball._to._y;
            out._time       = ball._time;
            out._flightTime = ball._flightTime;
            outSnapshot._listBall.push_back( out );
        }
        outSnapshot._fighter      = Internal::makeFighter( _player );
        outSnapshot._breath       = _breath;
        outSnapshot._diveDepth    = _diveDepth;
        outSnapshot._gold         = getGold();
        outSnapshot._upgradeCount = _upgradeCount;
        outSnapshot._bBoarding    = _bBoarding;
        outSnapshot._bRaided      = _bRaided;
        outSnapshot._bCaptured    = _bCaptured;
        outSnapshot._bDiving      = _bDiving;
        outSnapshot._bBiting      = _bBiting;
    }

    bool SeaVoyageSimulation::applySnapshot( const SeaVoyageSnapshot& snapshot )
    {
        using Internal                      = SeaVoyageSimulationInternal;
        const SeaShipSnapshot* pArrShipIn[] = { &snapshot._player, &snapshot._enemy };
        const bool             bSections    = snapshot._player._listSection.size() == SeaShip::kSectionCount && snapshot._enemy._listSection.size() == SeaShip::kSectionCount;
        const bool             bUpgrades    = 0 <= snapshot._upgradeCount && snapshot._upgradeCount <= static_cast<int32>( _listUpgrade.size() );
        const bool             bShaped      = bSections && bUpgrades;
        if ( _arrShip[kPlayerShip]._pDef == nullptr || bShaped == false )
            return false;
        for ( int32 ship = 0; ship < 2; ++ship )
        {
            const SeaShipSnapshot& in    = *pArrShipIn[ship];
            SeaShip&               state = _arrShip[ship];
            state._pose._position        = float2{ in._x, in._z };
            state._pose._forward         = float2{ in._forwardX, in._forwardZ };
            state._pose._speed           = in._speed;
            for ( uint32 section = 0; section < SeaShip::kSectionCount; ++section )
            {
                state._arrDamage[section] = in._listSection[section]._damage;
                state._arrWater[section]  = in._listSection[section]._water;
            }
            Internal::readFighters( in._listCrew, state._listCrew );
        }
        Internal::readFighters( snapshot._listBoarder, _listBoarder );
        _listBall.clear();
        for ( const SeaBallSnapshot& in : snapshot._listBall )
        {
            SeaBall ball;
            ball._from       = float2{ in._fromX, in._fromZ };
            ball._to         = float2{ in._toX, in._toZ };
            ball._time       = in._time;
            ball._flightTime = MathUtil::max( Internal::kMinFlightTime, in._flightTime ); // 그리는 쪽이 나눈다
            _listBall.push_back( ball );
        }
        _player       = Internal::makeFighter( snapshot._fighter );
        _breath       = snapshot._breath;
        _diveDepth    = snapshot._diveDepth;
        _upgradeCount = snapshot._upgradeCount;
        applyUpgrades(); // 강화 값(화력 · 누수 · 선원)은 목록 순서로 산 수에서 나오므로 와이어에 따로 싣지 않는다
        _wallet.setBalance( _currency, snapshot._gold );
        _bBoarding = snapshot._bBoarding;
        _bRaided   = snapshot._bRaided;
        _bCaptured = snapshot._bCaptured;
        _bDiving   = snapshot._bDiving;
        _bBiting   = snapshot._bBiting;
        return true;
    }
} // namespace sw
