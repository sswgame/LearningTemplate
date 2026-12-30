/**
 * @file RTSSimulationTestAccess.h
 * @brief 테스트가 `RTSSimulation` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Math/VectorMath.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSSimulation.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "RTSSimulationTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct RTSSimulationTestAccess @brief `RTSSimulation` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RTSSimulationTestAccess
    {
        static constexpr const utf8* kLaunchSuperweapon = "launchSuperweapon";
        static constexpr const utf8* kIssueMove = "issueMove";
        static constexpr const utf8* kIssueAttack = "issueAttack";
        static constexpr const utf8* kIssueSmart = "issueSmart";
        static constexpr const utf8* kIssueStance = "issueStance";
        static constexpr const utf8* kIssueEnter = "issueEnter";
        static constexpr const utf8* kUnloadAll = "unloadAll";
        static constexpr const utf8* kToggleGate = "toggleGate";
        static constexpr const utf8* kCancelTrain = "cancelTrain";
        static constexpr const utf8* kSetRallyPoint = "setRallyPoint";
        static constexpr const utf8* kQueryUnits = "queryUnits";
        static constexpr const utf8* kCanPlaceBuilding = "canPlaceBuilding";
        static constexpr const utf8* kTrade = "trade";

        static RTSCommandResult launchSuperweapon( RTSSimulation& self, RTSUnitID buildingID, const float3& target ) { return test::ReflectedMethod<RTSCommandResult( RTSUnitID, const float3& )>::call( self, kLaunchSuperweapon, buildingID, target ); }
        static RTSCommandResult issueMove( RTSSimulation& self, RTSUnitID unitID, const float3& target, bool bQueue = false ) { return test::ReflectedMethod<RTSCommandResult( RTSUnitID, const float3&, bool )>::call( self, kIssueMove, unitID, target, bQueue ); }
        static RTSCommandResult issueAttack( RTSSimulation& self, RTSUnitID unitID, RTSUnitID targetID, bool bQueue = false ) { return test::ReflectedMethod<RTSCommandResult( RTSUnitID, RTSUnitID, bool )>::call( self, kIssueAttack, unitID, targetID, bQueue ); }
        static RTSCommandResult issueSmart( RTSSimulation& self, RTSUnitID unitID, const float3& position, RTSUnitID targetID, bool bQueue = false ) { return test::ReflectedMethod<RTSCommandResult( RTSUnitID, const float3&, RTSUnitID, bool )>::call( self, kIssueSmart, unitID, position, targetID, bQueue ); }
        static RTSCommandResult issueStance( RTSSimulation& self, RTSUnitID unitID, RTSStance stance ) { return test::ReflectedMethod<RTSCommandResult( RTSUnitID, RTSStance )>::call( self, kIssueStance, unitID, stance ); }
        static RTSCommandResult issueEnter( RTSSimulation& self, RTSUnitID unitID, RTSUnitID targetID, bool bQueue = false ) { return test::ReflectedMethod<RTSCommandResult( RTSUnitID, RTSUnitID, bool )>::call( self, kIssueEnter, unitID, targetID, bQueue ); }
        static int32            unloadAll( RTSSimulation& self, RTSUnitID containerID ) { return test::ReflectedMethod<int32( RTSUnitID )>::call( self, kUnloadAll, containerID ); }
        static RTSCommandResult toggleGate( RTSSimulation& self, RTSUnitID gateID ) { return test::ReflectedMethod<RTSCommandResult( RTSUnitID )>::call( self, kToggleGate, gateID ); }
        static bool             cancelTrain( RTSSimulation& self, RTSUnitID buildingID ) { return test::ReflectedMethod<bool( RTSUnitID )>::call( self, kCancelTrain, buildingID ); }
        static void             setRallyPoint( RTSSimulation& self, RTSUnitID buildingID, const float3& position ) { test::ReflectedMethod<void( RTSUnitID, const float3& )>::call( self, kSetRallyPoint, buildingID, position ); }
        static void             queryUnits( const RTSSimulation& self, const float3& center, float32 radius, vector<RTSUnitID>& outListUnit ) { test::ReflectedMethod<void( const float3&, float32, vector<RTSUnitID>& )>::call( self, kQueryUnits, center, radius, outListUnit ); }
        static bool             canPlaceBuilding( const RTSSimulation& self, const hashed_string& buildingID, const int2& cell, RTSUnitID ignoreUnit = RTSUnitID{} ) { return test::ReflectedMethod<bool( const hashed_string&, const int2&, RTSUnitID )>::call( self, kCanPlaceBuilding, buildingID, cell, ignoreUnit ); }
        static RTSCommandResult trade( RTSSimulation& self, RTSUnitID marketID, const hashed_string& sell, const hashed_string& buy ) { return test::ReflectedMethod<RTSCommandResult( RTSUnitID, const hashed_string&, const hashed_string& )>::call( self, kTrade, marketID, sell, buy ); }
    };
} // namespace sw
