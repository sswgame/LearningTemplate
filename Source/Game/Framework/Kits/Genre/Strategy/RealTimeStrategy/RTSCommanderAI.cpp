#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSCommanderAI.h"

#include "Core/Algorithm/NearestList.h"
#include "Core/Base/Constants.h"
#include "Core/Base/ScopedRollback.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Gameplay/Behavior/ActionRegistry.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
        constexpr BlackboardKey<float3> kRTSCommanderAIThreatKey{ "Threat" }; ///< 본진 가까이에서 공격받은 자리(지키면 지운다)
    } // namespace

    RTSCommanderAI::RTSCommanderAI()
        : _tree{}
        , _runner{}
        , _blackboard{}
        , _settings{}
        , _units{}
        , _pWorld{ nullptr }
        , _player{ constant::InvalidIndex::kInt32 }
    {
        _blackboard.declare( kRTSCommanderAIThreatKey );
    }

    void RTSCommanderAI::initialize( RTSSimulation* pWorld, int32 player, const RTSCommanderAIRules& settings, const RTSCommanderUnits& units, const BehaviorTree& tree )
    {
        SW_ASSERT( tree.isValid() && "the commander behavior tree must be read from data (BehaviorTreeAsset) before the AI starts" );
        const bool bKeysDeclared = tree.validateBlackboard( _blackboard, "commander" ); // 틀린 키마다 오류를 남긴다
        SW_ASSERT( bKeysDeclared && "the commander behavior tree names a blackboard key the AI does not declare" );
        _pWorld   = pWorld;
        _player   = player;
        _settings = settings;
        _units    = units;
        _thinkTimer.clear();
        _attackWaveCount = 0;
        _blackboard.clear();
        _tree = tree; // 러너는 이 객체의 트리를 가리킨다 - 데이터 객체가 먼저 사라져도 된다
        _runner.initialize( &_tree );
    }

    void RTSCommanderAI::update( GameSeconds frameTime )
    {
        if ( _pWorld == nullptr )
            return;
        const RTSSimulation::Player* pPlayer = _pWorld->findPlayer( _player );
        if ( pPlayer == nullptr || pPlayer->_bDefeated )
            return;
        if ( _thinkTimer.updateRepeat( frameTime, _settings._thinkInterval, true ) == false ) // 늦음을 다음 간격으로 넘겨 생각 빈도가 프레임률에 매이지 않는다
            return;
        SW_PROFILE_SCOPE( "GT.RTS.commanderThink" );
        _runner.tick( _blackboard, this, _settings._thinkInterval.toSecondsFloat32() );
    }

    void RTSCommanderAI::notify( const RTSEvent& event )
    {
        if ( event._type != RTSEvent::Type::UnderAttack || event._player != _player )
            return;
        const RTSUnit* pDepot = _pWorld->findUnit( findDepot() );
        if ( pDepot != nullptr && float3::getHorizontalDistance( pDepot->_position, event._position ) > _settings._defendRadius )
            return;
        _blackboard.set( kRTSCommanderAIThreatKey, event._position );
    }

    void RTSCommanderAI::serializeState( StateIO& io )
    {
        // 끝까지 맞을 때만 바꾼다
        ScopedRollback<int32>     attackWaveRollback{ _attackWaveCount };
        ScopedRollback<Countdown> thinkTimerRollback{ _thinkTimer };
        io.reflected( *this ); // 공격 횟수의 범위는 `PROPERTY( Min )` 이 지킨다
        if ( io.isOk() )
        {
            attackWaveRollback.commit();
            thinkTimerRollback.commit();
        }
    }

    RTSUnitID RTSCommanderAI::findDepot() const
    {
        RTSUnitID depotID{};
        _pWorld->forEachUnit( [&]( const RTSUnit& unit )
        {
            const bool bDepotCandidate = depotID.isValid() == false && unit._owner == _player && unit._pDef->_id == _units._depotID.key() && unit.isConstructed();
            if ( bDepotCandidate )
                depotID = unit._id;
        } );
        return depotID;
    }

    void RTSCommanderAI::collectArmy( vector<RTSUnitID>& outListUnit ) const
    {
        _pWorld->collectUnits( [&]( const RTSUnit& unit )
        { return unit._owner == _player && unit.isArmy(); }, outListUnit );
    }

    bool RTSCommanderAI::orderConstruction( const hashed_string& buildingID )
    {
        const RTSUnit*    pDepot = _pWorld->findUnit( findDepot() );
        const RTSUnitDef* pDef   = _pWorld->getCatalog().find( buildingID );
        if ( pDepot == nullptr || pDef == nullptr )
            return false;
        // 자리 찾기는 반지름 안 수백 칸을 훑는다. 낼 수 없거나 보낼 일꾼이 없으면 찾지 않는다 — 자원이 모자란 동안 생각마다 되풀이해 훑었다.
        if ( _pWorld->evaluateCost( _player, *pDef ) != RTSCommandResult::Ok )
            return false;
        // 짐 없이 노는 일꾼을 먼저, 광물로 가는 일꾼을 그다음에 고른다.
        RTSUnitID workerID{};
        int32     bestScore = 3;
        _pWorld->forEachUnit( [&]( const RTSUnit& unit )
        {
            if ( unit._owner != _player || unit._pDef->_id != _units._workerID.key() )
                return;
            const RTSOrder* pOrder                   = unit.findOrder();
            int32           score                    = 3;
            const bool      bGatheringWithEmptyCargo = pOrder != nullptr && pOrder->_type == RTSOrderType::Gather && unit._cargoAmount == 0;
            if ( pOrder == nullptr )
                score = 0;
            else if ( bGatheringWithEmptyCargo && unit._gatherPhase != RTSGatherPhase::Harvesting )
                score = 1;
            else if ( bGatheringWithEmptyCargo )
                score = 2;
            if ( score < bestScore )
            {
                bestScore = score;
                workerID  = unit._id;
            }
        } );
        if ( workerID.isValid() == false )
            return false;
        int2 cell{};
        if ( _pWorld->tryGetBuildSite( buildingID, pDepot->_position, _settings._buildSiteMinRadius, _settings._buildSiteMaxRadius, cell ) == false )
            return false;
        if ( _pWorld->issueBuild( workerID, buildingID, cell ) != RTSCommandResult::Ok )
            return false;
        // 다 지으면 다시 캐러 간다.
        const RTSUnitID mineralID = _pWorld->findNearestResource( pDepot->_position, _pWorld->getSettings()._listResource.front(), _settings._resourceSearchRadius );
        if ( mineralID.isValid() )
            (void)_pWorld->issueGather( workerID, mineralID, true );
        return true;
    }

    // ------------------------------------------------------------------------------
    // 작업
    // ------------------------------------------------------------------------------
    ActionResult RTSCommanderAI::taskDefend( ActionContext& context, const EmptyParams& /*params*/ )
    {
        RTSCommanderAI&        self   = *static_cast<RTSCommanderAI*>( context._pOwner );
        Blackboard&            board  = *context._world.find<BlackboardWriteContextKey>(); // 러너가 틱마다 채운다
        const optional<float3> threat = board.get( kRTSCommanderAIThreatKey );
        if ( threat.has_value() == false )
            return ActionResult::Failed; // 위협 자리가 없으면 막을 곳이 없다
        vector<RTSUnitID> listArmy;
        self.collectArmy( listArmy );
        if ( listArmy.empty() == false )
            (void)self._pWorld->issueGroupMove( listArmy, *threat, true );
        board.clearValue( kRTSCommanderAIThreatKey );
        return ActionResult::Succeeded;
    }

    ActionResult RTSCommanderAI::taskGatherIdle( ActionContext& context, const EmptyParams& /*params*/ )
    {
        RTSCommanderAI& self   = *static_cast<RTSCommanderAI*>( context._pOwner );
        RTSSimulation&  world  = *self._pWorld;
        const RTSUnit*  pDepot = world.findUnit( self.findDepot() );
        if ( pDepot == nullptr )
            return ActionResult::Failed;
        vector<RTSUnitID> listIdle;
        world.collectUnits( [&]( const RTSUnit& unit )
        { return unit._owner == self._player && unit._pDef->_bWorker == SW_TRUE && unit.isIdle(); }, listIdle );
        if ( listIdle.empty() )
            return ActionResult::Succeeded;
        const RTSUnitID mineralID = world.findNearestResource( pDepot->_position, world.getSettings()._listResource.front(), self._settings._resourceSearchRadius ); // 일꾼마다 같은 물음이다
        if ( mineralID.isValid() == false )
            return ActionResult::Failed;
        for ( const RTSUnitID workerID : listIdle )
        {
            (void)world.issueGather( workerID, mineralID );
        }
        return ActionResult::Succeeded;
    }

    ActionResult RTSCommanderAI::taskTrainWorkers( ActionContext& context, const EmptyParams& /*params*/ )
    {
        RTSCommanderAI& self               = *static_cast<RTSCommanderAI*>( context._pOwner );
        RTSSimulation&  world              = *self._pWorld;
        const RTSUnit*  pDepot             = world.findUnit( self.findDepot() );
        const bool      bCannotTrainWorker = pDepot == nullptr || pDepot->_listProduction.empty() == false || world.countPlanned( self._player, self._units._workerID.key() ) >= self._settings._workerTarget;
        if ( bCannotTrainWorker )
            return ActionResult::Failed;
        return world.train( pDepot->_id, self._units._workerID.key() ) == RTSCommandResult::Ok ? ActionResult::Succeeded : ActionResult::Failed;
    }

    ActionResult RTSCommanderAI::taskBuildSupply( ActionContext& context, const EmptyParams& /*params*/ )
    {
        RTSCommanderAI&              self    = *static_cast<RTSCommanderAI*>( context._pOwner );
        RTSSimulation&               world   = *self._pWorld;
        const RTSSimulation::Player* pPlayer = world.findPlayer( self._player );
        if ( pPlayer->_supplyCap >= world.getCatalog().getSupplyMax() || pPlayer->_supplyCap - pPlayer->_supplyUsed > self._settings._supplyMargin )
            return ActionResult::Failed;
        // 짓고 있거나 지으러 가는 보급 건물이 있으면 기다린다.
        if ( world.countPlanned( self._player, self._units._supplyID.key() ) > world.countUnits( self._player, self._units._supplyID.key(), false ) )
            return ActionResult::Failed;
        return self.orderConstruction( self._units._supplyID.key() ) ? ActionResult::Succeeded : ActionResult::Failed;
    }

    ActionResult RTSCommanderAI::taskBuildProduction( ActionContext& context, const EmptyParams& /*params*/ )
    {
        RTSCommanderAI& self  = *static_cast<RTSCommanderAI*>( context._pOwner );
        RTSSimulation&  world = *self._pWorld;
        if ( world.countPlanned( self._player, self._units._productionID.key() ) >= self._settings._productionTarget )
            return ActionResult::Failed;
        // 일꾼을 어느 정도 모은 뒤에 시작한다.
        if ( world.countUnits( self._player, self._units._workerID.key(), false ) < self._settings._workerTarget / 2 )
            return ActionResult::Failed;
        return self.orderConstruction( self._units._productionID.key() ) ? ActionResult::Succeeded : ActionResult::Failed;
    }

    ActionResult RTSCommanderAI::taskTrainArmy( ActionContext& context, const EmptyParams& /*params*/ )
    {
        RTSCommanderAI&   self  = *static_cast<RTSCommanderAI*>( context._pOwner );
        RTSSimulation&    world = *self._pWorld;
        vector<RTSUnitID> listIdleProducer;
        world.collectUnits(
            [&]( const RTSUnit& unit )
        { return unit._owner == self._player && unit._pDef->_id == self._units._productionID.key() && unit.isConstructed() && unit._listProduction.empty(); },
            listIdleProducer );
        bool bTrained = false;
        for ( const RTSUnitID producerID : listIdleProducer )
        {
            bTrained = world.train( producerID, self._units._armyUnitID.key() ) == RTSCommandResult::Ok || bTrained;
        }
        return bTrained ? ActionResult::Succeeded : ActionResult::Failed;
    }

    ActionResult RTSCommanderAI::taskAttack( ActionContext& context, const EmptyParams& /*params*/ )
    {
        RTSCommanderAI&   self  = *static_cast<RTSCommanderAI*>( context._pOwner );
        RTSSimulation&    world = *self._pWorld;
        vector<RTSUnitID> listArmy;
        self.collectArmy( listArmy );
        vector<RTSUnitID> listIdle;
        for ( const RTSUnitID unitID : listArmy )
        {
            const RTSUnit* pUnit         = world.findUnit( unitID );
            const bool     bIdleAttacker = pUnit != nullptr && pUnit->isIdle() && pUnit->_attackTarget.isValid() == false;
            if ( bIdleAttacker )
                listIdle.push_back( unitID );
        }
        if ( static_cast<int32>( listIdle.size() ) < self._settings._attackArmySize )
            return ActionResult::Failed;
        // 가장 가까운 적 플레이어의 시작 지점으로 간다.
        const RTSSimulation::Player* pSelf = world.findPlayer( self._player );
        NearestList<float3, 1>       nearest; // 같은 거리면 플레이어 번호가 작은 쪽
        for ( int32 player = 0; player < world.getPlayerCount(); ++player )
        {
            const RTSSimulation::Player* pOther = world.findPlayer( player );
            if ( pOther->_bDefeated || world.isEnemy( self._player, player ) == false )
                continue;
            nearest.offer( float3::getHorizontalDistance( pSelf->_startPosition, pOther->_startPosition ), pOther->_startPosition );
        }
        if ( nearest.getBest().has_value() == false )
            return ActionResult::Failed;
        (void)world.issueGroupMove( listIdle, *nearest.getBest(), true );
        ++self._attackWaveCount;
        return ActionResult::Succeeded;
    }

    // 지휘관 트리 데이터(`commander.bt.xml`)가 `task` 속성으로 가리키는 이름이다.
    SW_GAME_ACTION( RTSDefend, "rts.defend", EmptyParams, &RTSCommanderAI::taskDefend );
    SW_GAME_ACTION( RTSGatherIdle, "rts.gatherIdle", EmptyParams, &RTSCommanderAI::taskGatherIdle );
    SW_GAME_ACTION( RTSTrainWorkers, "rts.trainWorkers", EmptyParams, &RTSCommanderAI::taskTrainWorkers );
    SW_GAME_ACTION( RTSBuildSupply, "rts.buildSupply", EmptyParams, &RTSCommanderAI::taskBuildSupply );
    SW_GAME_ACTION( RTSBuildProduction, "rts.buildProduction", EmptyParams, &RTSCommanderAI::taskBuildProduction );
    SW_GAME_ACTION( RTSTrainArmy, "rts.trainArmy", EmptyParams, &RTSCommanderAI::taskTrainArmy );
    SW_GAME_ACTION( RTSAttack, "rts.attack", EmptyParams, &RTSCommanderAI::taskAttack );
} // namespace sw
