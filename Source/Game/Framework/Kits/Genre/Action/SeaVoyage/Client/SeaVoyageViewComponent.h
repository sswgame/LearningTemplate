/**
 * @file SeaVoyageViewComponent.h
 * @brief 항해의 클라이언트 몫 — 입력 · 갑판 위의 사람 · 포탄 · 해도 지점 · 카메라 · HUD 입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewPool.h"
#include "Game/Framework/Kits/Genre/Action/SeaVoyage/Component/SeaVoyageGameModeComponent.h"

#include "sw/config/CommonInputActions.gen.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class SeaVoyageViewComponent
     * @brief 항해 한 판의 클라이언트 쪽입니다. 갑판 위의 것은 배의 기준 틀에 얹어 보이고, 카메라는 배를 따라가며 잠수하면 물 아래로 내려갑니다.
     * @details 사람은 배 틀에 얹은 스켈레탈 몸이라 발 디딤 IK(`PoseModifier` 의 `Feet`)가 흔들리는 갑판을 딛는다.
     *          걷는 속도는 갑판 로컬 속도를 애니메이터에 넣는다 — 월드 속도(`MoveAnimationComponent`)면 배가 달릴 때 서 있는 사람이 뛴다.
     */
    REFLECT( Category = "SeaVoyage", DisplayName = "Sea Voyage View", Tooltip = "Client side of a sea voyage: sends input to the director, shows deck crew, cannon balls, chart sites and the HUD, and carries the camera on the ship" )
    class SW_KIT_CLIENT_API SeaVoyageViewComponent : public GameModeViewComponent
    {
    public:
        REFLECT_BODY();

        /// 갑판 위의 몸은 배(물리 강체)가 이번 프레임 자리로 간 뒤에 얹는다 — 애니메이션 앞에서 얹으면 몸이 배보다 한 프레임 늦어 배 속도 × 프레임 시간만큼 갑판에서 밀린다.
        /// 발 디딤 리그는 애니메이션 단계에서 지난 프레임의 몸 · 선체 짝으로 풀리지만, 둘이 같은 물리 걸음에 함께 옮겨지므로 푼 발 높이가 그대로 맞는다(남는 차는 한 프레임에 갑판이 기운 만큼이다).
        /// 리그의 대상이 애니메이션 앞에 먼저 움직이는 몸(`ShooterViewComponent` 의 시점 총)은 반대로 몸도 애니메이션 앞에 옮긴다.
        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        static constexpr float32 kDeckHeight = 0.35f; ///< 선체 원점에서 갑판까지(m)

        explicit SeaVoyageViewComponent( GameObject& owner );
        ~SeaVoyageViewComponent() override;

    private:
        static constexpr float32 kBallSize         = 0.3f;
        static constexpr float32 kBallArc          = 4.0f; ///< 포물선 꼭대기 높이(m)
        static constexpr float32 kMarkerHeight     = 3.0f;
        static constexpr float32 kMarkerWidth      = 0.6f;
        static constexpr float32 kCameraBack       = 16.0f;
        static constexpr float32 kCameraUp         = 9.0f;
        static constexpr float32 kCameraPitch      = 0.45f; ///< 내려다보는 각(rad)
        static constexpr float32 kTrimStep         = 0.05f;
        static constexpr float32 kInputDeadZone    = 0.5f;
        static constexpr float32 kDegreesPerRadian = 180.0f / MathUtil::kPi;
        static constexpr float32 kFullTurnDegrees  = 360.0f;
        static constexpr float32 kBallBaseHeight   = 1.0f; ///< 포탄이 나가고 떨어지는 높이(m)
        static constexpr float32 kDiveHeadroom     = 1.0f; ///< 잠수 카메라가 수면 아래로 먼저 들어가는 깊이(m)
        static constexpr float32 kIslandHeight     = 2.0f;
        static constexpr float32 kIslandSink       = 1.2f; ///< 섬 상자가 수면 아래로 잠기는 깊이(m)
        static constexpr float32 kIslandWidthRatio = 1.6f; ///< 물가 반지름에 대한 상자 한 변(원과 넓이가 비슷하다)

        void        updateView( GameObjectManager& manager, SeaVoyageGameModeComponent& director );
        void        submitInput( const GameModeInput& input, SeaVoyageGameModeComponent& director );
        void        showVoyage( GameObjectManager& manager, const SeaVoyageGameModeComponent& director );
        GameObject* showPerson( GameObjectManager& manager, PrefabViewPool& views, const AssetRef<PrefabAsset>& prefab, const SeaVoyageGameModeComponent::ShipFrame& frame, const SeaFighter& fighter );
        void        updateCamera( GameObjectManager& manager, const SeaVoyageGameModeComponent& director );
        void        updateHUD( const SeaVoyageGameModeComponent& director );

    private:
        PROPERTY( Category = "Input", DisplayName = "Walk Action", Tooltip = "InputMap 2D action that walks on the deck" )
        hashed_string _walkAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Helm Action", Tooltip = "InputMap 2D action: x rudder, y throttle" )
        hashed_string _helmAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Fire Action" )
        hashed_string _fireAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Attack Action" )
        hashed_string _attackAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Anchor Action" )
        hashed_string _anchorAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Dock Action" )
        hashed_string _dockAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Dive Action" )
        hashed_string _diveAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Fish Action" )
        hashed_string _fishAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Trim Action", Tooltip = "InputMap 2D action: y lets the sail boom out or hauls it in" )
        hashed_string _trimAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Upgrade Action", Tooltip = "InputMap action that buys the next ship upgrade in a harbour" )
        hashed_string _upgradeAction{};
        PROPERTY( Required, Category = "Scene", DisplayName = "Camera", Tooltip = "Camera object carried by the ship" )
        GameObjectHandle _camera{};
        PROPERTY( Required, Category = "View", DisplayName = "Box Prefab", Tooltip = "Unit cube used for balls, islands and markers" )
        AssetRef<PrefabAsset> _boxPrefab;
        PROPERTY( Required, Category = "View", DisplayName = "Player Body", Tooltip = "Skeletal character with foot IK shown for the player" )
        AssetRef<PrefabAsset> _playerBody;
        PROPERTY( Required, Category = "View", DisplayName = "Crew Body" )
        AssetRef<PrefabAsset> _crewBody;
        PROPERTY( Required, Category = "View", DisplayName = "Enemy Body" )
        AssetRef<PrefabAsset> _enemyBody;
        PROPERTY( Required, Category = "View", DisplayName = "Ball Color" )
        SRGBColor _ballColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Port Color" )
        SRGBColor _portColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Wreck Color" )
        SRGBColor _wreckColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Island Color" )
        SRGBColor _islandColor{};
        PROPERTY( DefaultName, Category = "Bodies", DisplayName = "Feet Node", Tooltip = "Foot IK node of the player body's rig" )
        hashed_string _feetNode{ "Feet" };
        PROPERTY( DefaultName, Category = "Bodies", DisplayName = "Ground Hits Output", Tooltip = "Output of the foot IK node that counts the feet standing on the deck" )
        hashed_string _groundHitsOutput{ "ground_hits" };
        PROPERTY( DefaultName, Category = "Bodies", DisplayName = "Speed Parameter", Tooltip = "Animator parameter that takes the walking speed of a body" )
        hashed_string _speedParameter{ "Speed" };

        PROPERTY( NoSave )
        PrefabViewPool _boxViews;
        PROPERTY( NoSave )
        PrefabViewPool _playerViews;
        PROPERTY( NoSave )
        PrefabViewPool _crewViews;
        PROPERTY( NoSave )
        PrefabViewPool _enemyViews;
        PROPERTY( NoSave )
        GameObjectHandle _playerObject{}; ///< 지금 보이는 플레이어 몸(발 IK 감시 값)
    };
} // namespace sw
