/**
 * @file RTSSimulationTestAccess.h
 * @brief 테스트가 `RTSSimulation` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Math/VectorMath.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSSimulation.h"

#if defined( SW_SHIPPING )
    #error "RTSSimulationTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct RTSSimulationTestAccess @brief `RTSSimulation` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RTSSimulationTestAccess
    {
        static bool             hasResearched( const RTSSimulation& self, int32 player, const hashed_string& researchID ) { return self.hasResearched( player, researchID ); }
        static bool             isLowPower( const RTSSimulation& self, int32 player ) { return self.isLowPower( player ); }
        static RTSCommandResult launchSuperweapon( RTSSimulation& self, RTSUnitID buildingID, const float3& target ) { return self.launchSuperweapon( buildingID, target ); }
        static float32          computeDamage( const RTSSimulation& self, const RTSUnit& unit ) { return self.computeDamage( unit ); }
        static float32          computeArmor( const RTSSimulation& self, const RTSUnit& unit ) { return self.computeArmor( unit ); }
        static float32          computeSpeed( const RTSSimulation& self, const RTSUnit& unit ) { return self.computeSpeed( unit ); }
        static RTSCommandResult issueMove( RTSSimulation& self, RTSUnitID unitID, const float3& target, bool bQueue = false ) { return self.issueMove( unitID, target, bQueue ); }
        static RTSCommandResult issueAttack( RTSSimulation& self, RTSUnitID unitID, RTSUnitID targetID, bool bQueue = false ) { return self.issueAttack( unitID, targetID, bQueue ); }
        static RTSCommandResult issueSmart( RTSSimulation& self, RTSUnitID unitID, const float3& position, RTSUnitID targetID, bool bQueue = false ) { return self.issueSmart( unitID, position, targetID, bQueue ); }
        static RTSCommandResult issueStance( RTSSimulation& self, RTSUnitID unitID, RTSStance stance ) { return self.issueStance( unitID, stance ); }
        static RTSCommandResult issueEnter( RTSSimulation& self, RTSUnitID unitID, RTSUnitID targetID, bool bQueue = false ) { return self.issueEnter( unitID, targetID, bQueue ); }
        static int32            unloadAll( RTSSimulation& self, RTSUnitID containerID ) { return self.unloadAll( containerID ); }
        static RTSCommandResult toggleGate( RTSSimulation& self, RTSUnitID gateID ) { return self.toggleGate( gateID ); }
        static int32            countPassengers( const RTSSimulation& self, RTSUnitID containerID ) { return self.countPassengers( containerID ); }
        static bool             cancelTrain( RTSSimulation& self, RTSUnitID buildingID ) { return self.cancelTrain( buildingID ); }
        static void             setRallyPoint( RTSSimulation& self, RTSUnitID buildingID, const float3& position ) { self.setRallyPoint( buildingID, position ); }
        static void             queryUnits( const RTSSimulation& self, const float3& center, float32 radius, vector<RTSUnitID>& outListUnit ) { self.queryUnits( center, radius, outListUnit ); }
        static bool             canPlaceBuilding( const RTSSimulation& self, const hashed_string& buildingID, const int2& cell, RTSUnitID ignoreUnit = RTSUnitID{} ) { return self.canPlaceBuilding( buildingID, cell, ignoreUnit ); }
        static RTSCommandResult trade( RTSSimulation& self, RTSUnitID marketID, const hashed_string& sell, const hashed_string& buy ) { return self.trade( marketID, sell, buy ); }
    };
} // namespace sw
