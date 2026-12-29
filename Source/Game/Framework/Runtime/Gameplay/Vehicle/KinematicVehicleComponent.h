/**
 * @file KinematicVehicleComponent.h
 * @brief 바디 없는 탈것(카트 · 썰매 · 수레 · 호버 · 광산 수레) 폰의 이동입니다. 의도를 `KinematicVehicleMotor` 에 전달하고 루트를 옮깁니다.
 *        땅 높이는 물리 광선, 표면(구름 저항 · 그립)은 공통 표면 질의(`SurfaceSample` — 표면 종류 표)에서 읽습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/DeferredStateRestore.h"
#include "Engine/World/Object/Component/SceneTeleportCursor.h"
#include "Engine/World/Physics/PhysicsBodyDesc.h"

#include "Game/Framework/Runtime/Character/Movement/IBoostable.h"
#include "Game/Framework/Runtime/Character/Movement/KinematicVehicleMotor.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct ControlIntent;
    struct SurfaceTypeCatalog;

    /**
     * @class KinematicVehicleComponent
     * @brief 탈것 오브젝트(폰, 좌석, 이 컴포넌트)의 이동입니다. 의도는 "가고 싶은 월드 방향"(조종 요 기준 이동 축)이고, 차 기준으로 투영해서 앞 성분은 가속, 브레이크, 후진으로,
     *        옆 성분은 조향(썰매 · 보드는 기울임)으로 바꿉니다(`toVehicleInput`). 말과 같은 규칙이므로 플레이어가 W 로 몰든 AI 가 목적지로 몰든 같은 궤적이 나옵니다.
     * @details 수치는 튜닝 데이터(`_tuning`, `*.vehicle.xml` — 프리셋 · 변형은 `_base` 상속, 배치는 변형 파일을 가리킨다)이고 이 컴포넌트에 속도 칸을 두지 않는다.
     *          튜닝 · 표면 종류 표 · (레일 모듈이면) 레일 곡선이 없으면 오류를 남기고 움직이지 않는다 — 다른 값으로 대신 달리지 않는다.
     *          버튼은 폰 스키마의 이름이다(`_driftButton` 은 누름, `_boostButton` 과 `_jumpButton` 은 발동). 튜닝이 켠 모듈의 버튼만 적고, 켠 모듈의 이름이 비면 오류를 남기고 움직이지 않는다. 고정 스텝은 모터 안의 `FixedStepTimer` 가 센다.
     *          땅은 씬 물리의 아래 방향 광선으로 구하고(`_bUsePhysicsGround`), 끄거나 맞지 않으면 시작 높이의 평면(표면 없음 — 구름 저항 0)이다. 벽이나 차끼리의 충돌은 처리하지 않는다(모터와 같음).
     *          모터가 낸 일(드리프트, 미니터보, 니트로, 레일 끝)은 틱마다 `getFrameEvents` 로 꺼내 볼 수 있으며, 다음 틱에 비운다.
     */
    REFLECT( Category = "Vehicle", DisplayName = "Kinematic Vehicle", Tooltip = "Control intent -> KinematicVehicleMotor: drive, slope, rolling and air resistance, handling modules, without a physics body" )
    class SW_GAME_API KinematicVehicleComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PrePhysics;

        explicit KinematicVehicleComponent( GameObject& owner );
        ~KinematicVehicleComponent() override;

        /** @brief 튜닝을 읽고 모터를 지금 루트의 위치와 요에서 시작하며, 버튼 인덱스와 레일을 찾습니다. PrePhysics 에서 틱합니다. */
        void onBeginPlay() override;
        void onTick( TickContext& context ) override;
        /** @brief 모터의 자리를 옮깁니다 — 모터가 자리를 정하고 트랜스폼은 따라간다. */
        void onWorldOriginShifted( const float3& delta ) override;
        /** @brief `IBoostable` 포트의 몸통입니다 — @p duration 동안 모터의 부스트(`KinematicVehicleMotor::startBoost`)를 겁니다. 시간이 0 이하이거나 튜닝이 부스트 모듈을 쓰지 않으면 false 입니다. */
        [[nodiscard]] bool receiveBoost( Duration duration );
        /** @brief 모터 상태(속도 · 드리프트 · 부스트 …, 자리는 절대)입니다. 튜닝을 읽은 뒤(`onBeginPlay`)에 되돌린다. */
        SW_DECLARE_STATE_IO_IN_PLACE();
        SW_DEFERRED_STATE_RESTORE( _restore );

        /**
         * @brief 의도를 모터 입력으로 바꿉니다. 의도의 월드 이동을 차 방향(@p vehicleYaw)으로 투영해서, 앞 성분은 가속(음수이면 브레이크나 후진), 옆 성분은 조향으로 씁니다.
         * @param driftIndex 폰 스키마의 드리프트 버튼 인덱스입니다. 없으면 비어 있습니다.
         * @param boostIndex 폰 스키마의 부스트 버튼 인덱스입니다. 없으면 비어 있습니다.
         * @param jumpIndex 폰 스키마의 점프 버튼 인덱스입니다. 없으면 비어 있습니다.
         */
        static KinematicVehicleInput toVehicleInput( const ControlIntent& intent, float32 vehicleYaw, optional<int32> driftIndex, optional<int32> boostIndex, optional<int32> jumpIndex );

        /** @brief 바닥이 실어 나른 거리를 모터 자리에 더합니다(컨베이어). 자리는 모터의 것이라 루트만 옮기면 다음 틱이 되돌린다. 속도는 그대로입니다. */
        void carryBy( const float3& offset );

        const KinematicVehicleMotor&         getMotor() const { return _motor; }
        KinematicVehicleMotor&               getMotor() { return _motor; }
        const vector<KinematicVehicleEvent>& getFrameEvents() const { return _listFrameEvent; }
        /** @brief 이번 틱에 모터에 넣은 운전 입력입니다(램프가 읽는다). */
        const KinematicVehicleInput& getLastInput() const { return _lastInput; }
        /** @brief 조종 의도 대신 이 운전 입력으로 몹니다(통행 AI). 다음에 부를 때까지 유지합니다. */
        void setAutoInput( const KinematicVehicleInput& input ) { _autoInput = input; }
        /** @brief 통행 AI 의 입력을 거두고 다시 조종 의도로 몹니다. */
        void clearAutoInput() { _autoInput.reset(); }
        /** @brief 부위 손상이 운전 입력에 먹이는 값을 정합니다(게임 스레드, 틱 밖). */
        void setDriveModifier( const VehicleDriveModifier& modifier ) { _driveModifier = modifier; }
        FUNCTION( Watch = "Vehicle.RailDistance", Tooltip = "Distance (m) the kinematic vehicle on target has run along its rail" )
        float32 getRailDistance() const { return _motor.getRailDistance(); }

    private:
        /** @brief 씬 물리의 아래 방향 광선으로 높이를, 표면 질의로 표면 종류를 답하는 땅입니다. 광선이 맞지 않으면 시작 높이의 평면(표면 없음)입니다. */
        class PhysicsGround final : public IVehicleGround
        {
        public:
            GameObjectManager*                 _pManager;       ///< 이 차의 씬(등록된 동안). nullptr 이면 평면이다
            SharedAssetRef<SurfaceTypeCatalog> _pSurfaceTable;  ///< 표면 종류 표(시작에서 받는다)
            uint64                             _ownerID;        ///< 광선이 건너뛸 이 차의 오브젝트
            float32                            _fallbackHeight; ///< 맞지 않을 때의 높이
            float32                            _probeTop;       ///< 광선을 쏘는 높이(차 위)

            PhysicsGround();
            float32        sampleHeight( float32 x, float32 z ) const override;
            VehicleSurface sampleSurface( float32 x, float32 z ) const override;
        };

        /** @brief `_rail` 오브젝트의 스플라인 월드 곡선입니다. 오브젝트 · 스플라인이 없거나 점이 둘 미만이면 nullptr 입니다. 지금 호출 안에서만 쓴다. */
        [[nodiscard]] const SplinePath* findRailPath() const;
        /** @brief 레일 모듈이면 `_rail` 오브젝트의 스플라인 월드 곡선을 모터에 겁니다(가장 가까운 거리로 올라탄다). 없으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool attachRail();
        /**
         * @brief 레일 모듈이면 걸음 전에 곡선을 다시 찾아 모터에 겁니다(레일 위 거리는 그대로). 레일 모듈이 아니면 true 입니다.
         * @details 레일 오브젝트가 사라졌으면 오류를 남기고 멈춘다(`_bReady` 를 끈다) — 모터가 지운 오브젝트의 곡선을 읽지 않게 한다.
         */
        [[nodiscard]] bool rebindRail();

    private:
        PROPERTY( Category = "Vehicle", DisplayName = "Tuning", Required, Tooltip = "Vehicle tuning data (*.vehicle.xml): mass, drive, resistances, handling modules" )
        AssetRef<KinematicVehicleSettings> _tuning;
        PROPERTY( Category = "Vehicle", DisplayName = "Rail", Tooltip = "Object with the spline the rail module rides (rail tuning only)" )
        GameObjectHandle _rail{};
        PROPERTY( Category = "Vehicle", DisplayName = "Drift Button", Tooltip = "Intent button held to drift (needed while the tuning's drift module is on)" )
        hashed_string _driftButton{};
        PROPERTY( Category = "Vehicle", DisplayName = "Boost Button", Tooltip = "Intent button that fires a nitro (needed while the tuning's boost module is on)" )
        hashed_string _boostButton{};
        PROPERTY( Category = "Vehicle", DisplayName = "Jump Button", Tooltip = "Intent button that hops (needed while the tuning's air control module is on)" )
        hashed_string _jumpButton{};

        PROPERTY( CustomState )
        KinematicVehicleMotor _motor;
        PROPERTY( CustomState )
        DeferredStateRestore _restore; ///< 튜닝을 읽기 전에 받은 복원 바이트
        PROPERTY( Transient )
        PhysicsGround _ground;
        PROPERTY( Transient )
        SceneTeleportCursor _teleport; ///< 바깥의 순간이동을 모터에 옮긴다(모터가 자리를 쥔다)
        PROPERTY( Transient )
        vector<KinematicVehicleEvent> _listFrameEvent; ///< 이번 틱에 모터가 낸 일
        PROPERTY( Transient )
        KinematicVehicleInput _lastInput;
        PROPERTY( Transient )
        optional<KinematicVehicleInput> _autoInput; ///< 통행 AI 의 입력(있으면 의도 대신)
        PROPERTY( Transient )
        VehicleDriveModifier _driveModifier; ///< 손상 컴포넌트가 복원 때 다시 넣는다
        PROPERTY( Category = "Vehicle", DisplayName = "Use Physics Ground", Tooltip = "Ground height and surface from a downward physics ray (off: flat at the start height, no surface)" )
        uint8 _bUsePhysicsGround : 1;
        PROPERTY( Transient )
        uint8 _bReady : 1; ///< 튜닝 · 땅 · 레일을 갖춰 달리는 중이다(시작이 오류였으면 꺼짐). 런타임만 읽어 getter 가 없고 테스트는 반사 칸으로 읽는다

        PROPERTY( Interface = IBoostable )
        BoostReceiverPort<KinematicVehicleComponent> _boostReceiverPort{ *this };
    };
} // namespace sw
