// FrameSystemUserTest — 프레임 시스템을 쓰는 컴포넌트마다 등록이 사용자를 올리고 해제가 내리는지: 하나가 남으면 시스템이 살고 마지막이 떠나면 떨어진다(nogpu).
#include "pch.h"

#include "Unit/Game/Framework/Runtime/Base/FrameSystemUser.h"

SW_TEST_FILE_BEGIN( TestFrameSystemUser )

using namespace sw;

namespace
{
    constexpr FrameSystemUser kArrUser[] = {
        {       "CameraDirectorComponent",                "CameraSystem"},
        {        "CameraManagerComponent",                "CameraSystem"},
        {                 "PawnComponent",               "ControlSystem"},
        {     "PlayerControllerComponent",               "ControlSystem"},
        {     "InterpToMovementComponent",               "ControlSystem"},
        {  "CharacterAppearanceComponent",      "AppearanceReloadSystem"},
        {  "CharacterAppearanceComponent",         "AppearanceJobSystem"},
        {"CharacterBodyDynamicsComponent", "CharacterBodyDynamicsSystem"},
        {     "CharacterWetnessComponent",      "CharacterWetnessSystem"},
        {              "GimmickComponent",          "GimmickPlateSystem"},
        {         "CaptureFieldComponent",          "CaptureFieldSystem"},
        {       "GimmickTriggerComponent",               "OccupantIndex"},
        {              "GrabberComponent",               "OccupantIndex"},
        {             "InfectedComponent",              "InfectedSystem"},
        {          "UtilityGridComponent",           "UtilityGridSystem"},
        {           "VisionConeComponent",            "VisionConeSystem"},
        {          "VehicleSeatComponent",           "VehicleSeatSystem"},
        {           "ZoneVolumeComponent",                  "ZoneSystem"},
        {          "ZoneContactComponent",                  "ZoneSystem"},
        {   "RemoveStacksOnJumpComponent",                  "ZoneSystem"},
        {       "TagPostProcessComponent",                  "ZoneSystem"},
    };
} // namespace

/** @brief [FrameSystemUserTest] 같은 컴포넌트 둘 가운데 하나를 떼면 시스템이 남고, 마지막을 떼면 떨어진다 */
SW_TEST_CASE( FrameSystemUserTest, SystemDetachesWithItsLastComponent )
{
    for ( const FrameSystemUser& user : kArrUser )
    {
        user.expectDetachesWithLastComponent();
    }
}

/** @brief [FrameSystemUserTest] 형식이 다른 사용자도 한 수로 센다 — 폰이 떠나도 틱만 쓰는 바닥이 남아 있으면 조종 시스템이 산다 */
SW_TEST_CASE( FrameSystemUserTest, DifferentComponentTypesShareOneCount )
{
    GameObjectManager manager;
    GameObject*       pPawn  = manager.createGameObject( hashed_string( "Pawn" ) );
    GameObject*       pMover = manager.createGameObject( hashed_string( "Mover" ) );
    SW_REQUIRE_NOT_NULL( manager.addComponentByName( pPawn, hashed_string( "PawnComponent" ) ) );
    SW_REQUIRE_NOT_NULL( manager.addComponentByName( pMover, hashed_string( "InterpToMovementComponent" ) ) );
    FrameSystemUser::destroyNow( manager, pPawn );
    SW_EXPECT_TRUE( FrameSystemUser::hasFrameSystem( manager, "ControlSystem" ) );
    FrameSystemUser::destroyNow( manager, pMover );
    SW_EXPECT_FALSE( FrameSystemUser::hasFrameSystem( manager, "ControlSystem" ) );
}

SW_TEST_FILE_END()
