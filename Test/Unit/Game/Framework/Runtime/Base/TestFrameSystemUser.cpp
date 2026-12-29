// FrameSystemUserTest — 프레임 시스템을 쓰는 컴포넌트마다 등록이 사용자를 올리고 해제가 내리는지: 하나가 남으면 시스템이 살고 마지막이 떠나면 떨어진다(nogpu).
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/ISceneFrameSystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Object/GameObject/ObjectDestructionTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestFrameSystemUser )

using namespace sw;

namespace
{
    /** @brief 컴포넌트 형식과 그것이 쥐는 프레임 시스템의 키(`kFrameSystemKey`)입니다. 시스템 형식이 .cpp 안에 있는 것이 많아 이름으로 찾는다. */
    struct FrameSystemUser
    {
        const utf8* _pComponentType{ nullptr };
        const utf8* _pSystemKey{ nullptr };
    };

    constexpr FrameSystemUser kArrUser[] = {
        {       "CameraDirectorComponent",                "CameraSystem"},
        {        "CameraManagerComponent",                "CameraSystem"},
        {                 "PawnComponent",               "ControlSystem"},
        {     "PlayerControllerComponent",               "ControlSystem"},
        {     "InterpToMovementComponent",               "ControlSystem"},
        {  "CharacterAppearanceComponent",      "AppearanceReloadSystem"},
        {"CharacterBodyDynamicsComponent", "CharacterBodyDynamicsSystem"},
        {     "CharacterWetnessComponent",      "CharacterWetnessSystem"},
        {              "GimmickComponent",          "GimmickPlateSystem"},
        {         "CaptureFieldComponent",          "CaptureFieldSystem"},
        {       "GimmickTriggerComponent",               "OccupantIndex"},
        {              "GrabberComponent",               "OccupantIndex"},
        {             "BombSiteComponent",              "BombSiteSystem"},
        {             "HideSeekComponent",              "HideSeekSystem"},
        {             "InfectedComponent",              "InfectedSystem"},
        {          "UtilityGridComponent",           "UtilityGridSystem"},
        {           "VisionConeComponent",            "VisionConeSystem"},
        {          "VehicleSeatComponent",           "VehicleSeatSystem"},
        {           "ZoneVolumeComponent",                  "ZoneSystem"},
        {          "ZoneContactComponent",                  "ZoneSystem"},
        {   "RemoveStacksOnJumpComponent",                  "ZoneSystem"},
        {       "TagPostProcessComponent",                  "ZoneSystem"},
    };

    /** @brief 키로 붙은 프레임 시스템이 있는지 봅니다(`GameObjectManager` 의 비공개 찾기). */
    bool hasFrameSystem( const GameObjectManager& manager, const utf8* pKey )
    {
        return test::ReflectedMethod<ISceneFrameSystem*( const hashed_string& )>::call( manager, "findFrameSystemByKey", hashed_string( pKey ) ) != nullptr;
    }

    void destroyNow( GameObjectManager& manager, GameObject* pObject )
    {
        manager.destroyGameObject( pObject );
        manager.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
    }
} // namespace

/**
 * @brief [FrameSystemUserTest] 같은 컴포넌트 둘 가운데 하나를 떼면 시스템이 남고, 마지막을 떼면 떨어진다
 * @details 변이: 등록에서 올리지 않으면(`getOrCreateFrameSystem`) 해제의 단언이 지고, 해제에서 내리지 않으면 끝까지 붙어 있다.
 */
SW_TEST_CASE( FrameSystemUserTest, SystemDetachesWithItsLastComponent )
{
    for ( const FrameSystemUser& user : kArrUser )
    {
        GameObjectManager manager;
        SW_EXPECT_FALSE( hasFrameSystem( manager, user._pSystemKey ) );
        GameObject* pFirst  = manager.createGameObject( hashed_string( "First" ) );
        GameObject* pSecond = manager.createGameObject( hashed_string( "Second" ) );
        SW_REQUIRE_NOT_NULL( manager.addComponentByName( pFirst, hashed_string( user._pComponentType ) ) );
        SW_REQUIRE_NOT_NULL( manager.addComponentByName( pSecond, hashed_string( user._pComponentType ) ) );
        SW_EXPECT_TRUE( hasFrameSystem( manager, user._pSystemKey ) );
        destroyNow( manager, pFirst );
        SW_EXPECT_TRUE( hasFrameSystem( manager, user._pSystemKey ) );
        destroyNow( manager, pSecond );
        SW_EXPECT_FALSE( hasFrameSystem( manager, user._pSystemKey ) );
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
    destroyNow( manager, pPawn );
    SW_EXPECT_TRUE( hasFrameSystem( manager, "ControlSystem" ) );
    destroyNow( manager, pMover );
    SW_EXPECT_FALSE( hasFrameSystem( manager, "ControlSystem" ) );
}

SW_TEST_FILE_END()
