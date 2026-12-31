/**
 * @file VehicleSeatComponent.h
 * @brief 탈것의 좌석 하나입니다. 소켓, 하차 위치, 탑승 중 자세를 가집니다. 운전석이면 앉은 쪽의 조종자가 탈것 폰을 쥡니다.
 *        좌석은 탈것 가속도(앞뒤 · 옆 G · 수직 충격)를 재어 탑승 가속감(탑승자 기울임 · 카메라 · 소리)을 냅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/Math.h"
#include "Core/Math/Radians.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneTeleportCursor.h"
#include "Engine/World/Object/GameObject/ComponentHandle.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Game/Framework/Runtime/Character/Camera/CameraViewRules.h"
#include "Game/Framework/Runtime/Character/Movement/CharacterTraversalDef.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 타기의 결과입니다. */
    ENUM()
    enum class MountResult : uint8
    {
        Mounted = 0,   ///< 탔다
        SeatTaken,     ///< 누가 앉아 있거나, 탑승자가 이미 어딘가에 앉아 있다
        TooFar,        ///< 좌석의 타는 거리 밖이다
        NoSocket,      ///< 탈것 외형에 좌석 소켓이 없거나 붙일 수 없다
        NotPossessed,  ///< 운전석인데 탑승자를 쥔 조종자가 없다. 넘겨줄 빙의가 없는 경우이다
        NoVehiclePawn, ///< 운전석인데 탈것에 폰이 없다
        NotAllowed,    ///< 다른 탑승자에게 내준 좌석이다(`setReservedRider`)
        Destroyed,     ///< 탈것이 터졌다(같은 오브젝트의 `ExplosiveBarrelComponent`)
    };

    struct GameObjectUnloadInfo;

    class CameraDirectorComponent;
    class PawnComponent;
    class VehicleSeatComponent;

    /**
     * @brief 탑승 가속감의 반응 곡선입니다. 좌석 가속도(탈것 기준 — x 오른쪽, y 위, z 앞, m/s²)를 탑승자 기울임 · 카메라 · 소리로 바꿉니다.
     * @details 탈것 종류와 상관없이 같다(바디 없는 탈것 · 바퀴 차 · 말 · 배). 좌석이 자기 월드 위치의 2 차 차분으로 재므로 탈것의 이동 방식을 모른다.
     *          탑승자는 가속도를 거슬러 기운다 — 급정거면 앞으로, 가속이면 뒤로, 오른쪽으로 돌면(가속도가 안쪽 +x) 바깥(왼쪽)으로.
     *          기울임은 좌석 소켓 변환에 더하는 회전(가산 — 애니메이션 위에 얹힌다)이고, 애니메이터 파라미터로도 낸다(가산 기울임 클립을 섞는 그래프용).
     *          언리얼 Chaos Vehicle 의 운전자 IK 기울임 · Cinemachine Impulse 의 착지 충격과 같은 자리다(기억에 의존).
     */
    REFLECT()
    struct SW_GAME_API RideFeelSettings
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Tooltip = "Smoothing time of the seat acceleration (filters frame noise)", Units = s )
        Duration _smoothingTime{ Duration::fromMilliseconds( 120 ) };
        PROPERTY( Min = 0.0, Tooltip = "Rider lean per m/s2 of seat acceleration (rad per m/s2); the rider leans against the acceleration" )
        float32 _leanPerAcceleration{ 0.025f };
        PROPERTY( Min = 0.0, Tooltip = "Largest rider lean", Meta = "Shape=None" )
        Radians _maxLean{ Radians::fromRadians( 0.35f ) };
        PROPERTY( Tooltip = "Animator float on the rider set to the forward lean (-1 back .. 1 forward); empty = none" )
        hashed_string _leanForwardParameter;
        PROPERTY( Tooltip = "Animator float on the rider set to the side lean (-1 left .. 1 right); empty = none" )
        hashed_string _leanSideParameter;
        PROPERTY( Min = 0.0, Units = "m/s2", Tooltip = "Forward acceleration that kicks the camera field of view wider once (0 = never)" )
        float32 _fieldOfViewKickAcceleration{ 12.0f };
        PROPERTY( Tooltip = "Field of view kick amount (ratio; + wider)" )
        float32 _fieldOfViewKickAmount{ 0.08f };
        PROPERTY( Min = 0.0, Units = "m/s2", Tooltip = "Vertical acceleration that shakes the camera once (landing, bump; 0 = never)" )
        float32 _bumpAcceleration{ 25.0f };
        PROPERTY( Min = 0.0, Tooltip = "Camera shake amplitude (m) per m/s2 above the bump threshold" )
        float32 _bumpShakePerAcceleration{ 0.004f };
        PROPERTY( Tooltip = "Sound parameter on the vehicle's emitters set to the seat speed (m/s — wind); empty = none" )
        hashed_string _speedSoundParameter;
        PROPERTY( Tooltip = "Sound parameter on the vehicle's emitters set to the side acceleration size (m/s2 — skid, runner friction); empty = none" )
        hashed_string _slipSoundParameter;

        /** @brief 가속도 @p localAcceleration(탈것 기준)에 대한 기울임입니다. x 는 앞으로 숙임(rad, + 앞), y 는 옆 기울임(rad, + 왼쪽)이고 `_maxLean` 으로 자릅니다. */
        float2 computeLean( const float3& localAcceleration ) const;
    };

    class ControllerComponent;

    /**
     * @class VehicleSeatComponent
     * @brief 탈것 오브젝트의 좌석 하나입니다. 운전석 하나와 승객석 여럿을 둘 수 있습니다. 운전석이 있으면 탈것 오브젝트에 `PawnComponent` 가 있어야 합니다.
     * @details 타기와 내리기는 `VehicleSeatComponent` 이 처리한다. 탑승자는 소켓에 붙고(`SocketAttachmentComponent`, 붙어 있는 동안 비용이 0), 이동이 멈추며, 운전석이면
     *          탑승자의 조종자가 빙의를 탈것으로 옮긴다. 말이든 차든 같은 구조이고, 의도를 탈것의 이동으로 바꾸는 규칙만 다르다.
     *          빈 좌석을 찾을 때 씬을 순회하지 않도록 레지스트리(`ComponentRegistry`)에 등록한다.
     */
    REFLECT( Category = "Vehicle", DisplayName = "Vehicle Seat", Tooltip = "Seat on a vehicle: socket, exit spot, rider pose; the driver seat hands the vehicle pawn to the rider's controller" )
    class SW_GAME_API VehicleSeatComponent : public Component
    {
    public:
        /** @brief @p riderPawn 을 @p seat 에 태웁니다. */
        static MountResult mount( PawnComponent& riderPawn, VehicleSeatComponent& seat );
        /**
         * @brief 내립니다. 하차 위치(막혀 있으면 좌석 둘레 여덟 방향 중 빈 곳)로 분리하고, 이동을 켜고, 운전석이면 조종자가 탑승자 폰을 다시 쥐게 합니다.
         * @param bForced 강제 하차(쓰러짐, 말이 떨어뜨림)이면 하차 위치를 찾지 않고 지금 위치에서 분리합니다.
         * @return 앉아 있지 않으면 false 입니다.
         */
        static bool dismount( PawnComponent& riderPawn, bool bForced );
        /** @brief 탑승자 오브젝트가 사라지는 중입니다. 앉았던 좌석을 비우고 탈것의 빙의를 정리합니다(`DismountOnDeathComponent` 가 부릅니다). */
        static void releaseGoneOccupant( GameObjectManager& manager, const GameObjectHandle& rider );
        /** @brief 탑승자가 앉은 좌석입니다. 없으면 nullptr 입니다. */
        static VehicleSeatComponent* findSeatOf( const PawnComponent& riderPawn );
        /** @brief 오브젝트 @p rider 가 앉은 좌석입니다(폰이 없는 개체도 찾는다). 탑승자 쪽 역색인(`OccupantIndex`)으로 찾는다. 없으면 nullptr 입니다. */
        static VehicleSeatComponent* findSeatOf( const GameObjectManager& manager, const GameObjectHandle& rider );
        /** @brief @p riderPawn 이 타는 거리 안에 있는 빈 좌석입니다. 운전석을 먼저 보고, 그다음은 가까운 순입니다. 없으면 nullptr 입니다. */
        static VehicleSeatComponent* findNearestFreeSeat( const PawnComponent& riderPawn );
        /** @brief 탈것 오브젝트 @p pVehicle 의 운전석입니다(비었든 찼든). 운전석은 빙의를 넘기므로 탈것마다 하나다. 탈것 오브젝트의 컴포넌트만 보고 씬을 돌지 않습니다. 없으면 nullptr 입니다. */
        static VehicleSeatComponent* findDriverSeat( const GameObject* pVehicle );

        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( VehicleSeatComponent );

        static constexpr TickGroup kTickGroup = TickGroup::PostPhysics;
        /** @brief 내리기 버튼을 읽는 서브틱입니다(PrePhysics — 폰의 의도를 읽는 다른 규칙과 같은 자리). `_exitButton` 이 있는 좌석만 등록합니다. */
        static constexpr uint32 kExitSubTickID = 1;

        explicit VehicleSeatComponent( GameObject& owner );
        ~VehicleSeatComponent() override = default;

        /** @brief 되살아난 탑승자가 있으면 첫 틱 뒤에 다시 앉힐 것으로 적습니다. */
        void onBeginPlay() override;
        /** @brief 앉은 쪽이 있으면 좌석 가속도를 재고 탑승 가속감을 냅니다. 비어 있으면 잰 값을 비웁니다. */
        void onTick( TickContext& context ) override;
        /** @brief 탈것 폰의 의도에서 내리기 버튼을 읽습니다(`kExitSubTickID`). 빙의가 탈것에 있는 동안 내리는 길입니다. 내리기는 틱 뒤로 미룹니다. */
        void onSubTick( uint32 subTickID, TickContext& context ) override;
        /** @brief 지난 틱의 좌석 자리를 옮깁니다. */
        void onWorldOriginShifted( const float3& delta ) override;
        /** @brief 지난 틱이 잰 탑승 반응(탑승자 기울임 · 카메라 킥 · 소리)을 겁니다. 깃발이 없으면 아무것도 하지 않습니다. 게임 스레드, 틱 밖(`VehicleSeatSystem`). */
        void applyPendingRide( GameObjectManager& manager );

        /** @brief 앉은 탑승자의 오브젝트입니다. 비어 있으면 무효 핸들입니다. */
        const GameObjectHandle& getOccupant() const { return _occupant; }
        bool                    isDriverSeat() const { return _bDriverSeat; }
        void                    setDriverSeat( bool bDriverSeat ) { _bDriverSeat = bDriverSeat; }
        bool                    isFree() const { return _occupant.isValid() == false; }
        /**
         * @brief 이 좌석을 @p rider 에게만 내줍니다. 무효 핸들이면 아무도 못 앉습니다. 부르지 않은 좌석은 누구나 앉습니다.
         * @details 누가 앉을 수 있는지의 규칙은 이 좌석을 가진 오브젝트의 다른 컴포넌트가 정한다(길들인 생물은 주인만).
         */
        void          setReservedRider( const GameObjectHandle& rider ) { _reservedRider = rider; }
        void          setSocketName( const hashed_string& socketName ) { _socketName = socketName; }
        void          setSeatOffset( const float3& offset ) { _seatOffset = offset; }
        const float3& getExitOffset() const { return _exitOffset; }
        void          setExitOffset( const float3& offset ) { _exitOffset = offset; }
        /** @brief 핸들 · 발판의 가운데(탈것 기준)와 두 손 · 두 발의 좌우 간격 절반을 정합니다. 간격 0 은 그 쪽이 없는 좌석입니다. */
        void setLimbPoints( const float3& handPoint, float32 handSpread, const float3& footPoint, float32 footSpread );

    protected:
        void onRegister( GameObjectManager& manager ) override;
        /** @brief 앉은 쪽이 있으면 내려 줍니다. 탈것이 사라질 때 부릅니다. */
        void onUnregister( GameObjectManager& manager ) override;
        /** @brief 시작 뒤에 상태 복원(되감기 · 되돌리기)이 탑승자 칸을 덮어쓰면 색인을 새 칸에 맞춥니다. */
        void onStateApplied( bool bRestored ) override;

    private:
        /** @brief 카메라 킥 · 충격과 소리 파라미터를 겁니다(오디오 · 카메라 디렉터는 게임 스레드에서만 부른다). */
        void applyRideFeedback();
        /** @brief 탑승자나 탈것을 따라가는 화면 카메라에 이 좌석의 시점 규칙(`_cameraView`)을 붙들고, 그 밖의 카메라(빈 좌석이면 모두)에서는 놓습니다. 게임 스레드, 틱 밖. */
        void refreshCameraView( const GameObjectManager& manager );
        /** @brief @p director 가 탑승자나 탈것을 따라가면(대상 · 그룹) true 입니다. 빈 좌석이면 false 입니다. */
        [[nodiscard]] bool isFollowedBy( const CameraDirectorComponent& director ) const;
        /** @brief 이 좌석의 @p riderPawn 을 내립니다(`dismount` 의 몸 — 좌석을 찾지 않는다). 탑승자 오브젝트 · 매니저가 없으면 false 입니다. */
        [[nodiscard]] bool releaseRider( PawnComponent& riderPawn, bool bForced );
        /** @brief 점유 기록(구독 · 탑승자 · 조종자 핸들)을 비웁니다. 내림 · 사라진 탑승자 정리가 함께 쓴다. @p pManager 는 `setOccupant` 와 같다. */
        void clearOccupancy( GameObjectManager* pManager );
        /**
         * @brief 탑승자 칸(`_occupant`)을 바꾸는 유일한 길입니다. 탑승자 쪽 역색인(`OccupantIndex` 의 `Seat`)과 카메라에 붙든 시점 규칙을 함께 고칩니다.
         * @param pManager 등록된 동안의 매니저. nullptr 이면(등록 밖) 색인은 `onUnregister` 가 이미 비웠다.
         */
        void setOccupant( GameObjectManager* pManager, GameObjectHandle rider );
        /** @brief 색인에 적힌 탑승자(`_indexedOccupant`)를 지금 칸(`_occupant`)으로 맞춥니다. 상태 복원이 칸을 직접 덮어쓴 뒤에도 옛 항목을 정확히 뺀다. */
        void syncOccupantIndex( GameObjectManager* pManager );
        /**
         * @brief 되살아난 탑승을 다시 만듭니다 — 빙의 · 이동 멈춤 · 소켓 붙임 · 탑승 자세는 상태에 실리지 않는다. 앉히지 못하면 탈것에 매달린 채 두지 않고 하차 자리에 내려놓습니다.
         * @details 자동 빙의(`ControlSystem::autoPossess`)가 조종자에게 자기 폰을 쥐여 준 뒤에 부른다 — 그래야 탈 때처럼 조종자와 탈것의 앞 조종자(말 AI)를 다시 안다.
         */
        void restoreRider();
        /** @brief 터진 탈것에서 앉은 쪽을 강제로 내립니다. 게임 스레드, 틱 밖. */
        void ejectRider();
        /** @brief 앉은 쪽을 하차 위치에 내립니다. 게임 상태를 정하는 쪽만 합니다. 게임 스레드, 틱 밖. */
        void exitDriver();
        /** @brief 앉은 탑승자의 폰입니다. 비었거나 사라졌거나 폰이 없으면 nullptr 입니다. */
        [[nodiscard]] PawnComponent* findOccupantPawn() const;
        /** @brief 탈것과 탑승자 가운데 한쪽만 셀 · 레이어와 함께 내려갑니다 — 상태를 뜨기 전에 내립니다(`GameObjectEvents::_unloading`). */
        void handleUnloading( const GameObjectUnloadInfo& info );
        /** @brief 탑승자의 소켓 변환에 기울임을 얹고 애니메이터 파라미터를 씁니다. */
        void applyRiderLean( GameObjectManager& manager );
        /** @brief 탑승자 리그의 손 · 발 대상에 핸들 · 발판을 넣습니다(표시 전용). */
        void applyRiderLimbContacts( GameObjectManager& manager );
        /**
         * @brief 좌석 소켓(`_socketName`)을 탈것의 소켓 표 · 뼈에서 풀어 지금 포즈의 자리 · 회전을 탈것 루트 기준으로 줍니다(뼈의 배율은 버린다). 못 풀면 false 이고 그대로입니다.
         * @details 외형(`CharacterAppearanceComponent`)이 없는 탈것(스킨 메시 하나인 말)의 좌석이 쓴다 — 걸음새로 오르내리는 등(안장)을 탑승자가 따라간다.
         */
        [[nodiscard]] bool tryComputePoseSeat( float4x4& outSeatInVehicle ) const;
        /** @brief 탈것이 터진 것인지입니다. 터진 탈것은 앉은 쪽을 내리고 새로 태우지 않습니다. */
        bool                 isVehicleDestroyed() const;
        const hashed_string& getSocketName() const { return _socketName; }
        const float3&        getSeatOffset() const { return _seatOffset; }
        const hashed_string& getRiderPoseParameter() const { return _riderPoseParameter; }
        float32              getEnterDistance() const { return _enterDistance; }
        FUNCTION( TestCallable )
        bool allowsRider( const GameObjectHandle& rider ) const { return _reservedRider.has_value() == false || *_reservedRider == rider; }
        /** @brief 탈것 월드 변환 @p vehicleWorld 에서 앉은 사람의 손 · 발이 닿을 점입니다. */
        FUNCTION( TestCallable )
        TraversalContacts computeLimbContacts( const float4x4& vehicleWorld ) const;

    private:
        PROPERTY( Category = "Seat", DisplayName = "Socket", Tooltip = "Socket the rider binds to: on the vehicle's appearance, or - without one - in its socket set or skeleton, followed every frame (empty: Seat Offset on the vehicle root)" )
        hashed_string _socketName{};
        PROPERTY( Category = "Seat", DisplayName = "Rider Pose", Tooltip = "Animator float parameter set to 1 on the rider while seated (RideHorse, DriveCar)" )
        hashed_string _riderPoseParameter{};
        PROPERTY( Category = "Seat", DisplayName = "Seat Offset", Tooltip = "Where the rider sits in vehicle space when there is no socket, or the socket follows a pose this world does not have (dedicated server)", Units = m, Meta = "Shape=Point, ShapeScale=Transform" )
        float3 _seatOffset{ 0.0f, 1.0f, 0.0f };
        PROPERTY( Category = "Seat", DisplayName = "Exit Offset", Tooltip = "Where the rider stands after exiting, in vehicle space", Units = m, Meta = "Shape=Point, ShapeScale=Transform" )
        float3 _exitOffset{ -1.5f, 0.0f, 0.0f };
        PROPERTY( Category = "Seat", DisplayName = "Enter Distance", Min = 0.0, Tooltip = "How close the rider must be to the vehicle to get on", Units = m, Meta = "Shape=Sphere" )
        float32 _enterDistance{ 3.0f };
        PROPERTY( Category = "Seat", DisplayName = "Exit Button", Tooltip = "Driver seat: intent button of the vehicle pawn that gets the driver off (empty: the vehicle has no exit button)" )
        hashed_string _exitButton{};
        PROPERTY( Category = "Seat", DisplayName = "Hand Grip Point", Tooltip = "Middle of the steering wheel or handlebar in vehicle space (rider hand IK)", Units = m, Meta = "Shape=Point, ShapeScale=Transform" )
        float3 _handGripPoint{ 0.0f, 1.2f, 0.5f };
        PROPERTY( Category = "Seat", DisplayName = "Hand Grip Spread", Min = 0.0, Tooltip = "Half distance between the two hands; 0 = no hand IK", Units = m )
        float32 _handGripSpread{ 0.0f };
        PROPERTY( Category = "Seat", DisplayName = "Foot Rest Point", Tooltip = "Middle of the pedals or footrest in vehicle space (rider foot IK)", Units = m, Meta = "Shape=Point, ShapeScale=Transform" )
        float3 _footRestPoint{ 0.0f, 0.2f, 0.6f };
        PROPERTY( Category = "Seat", DisplayName = "Ride Feel", Tooltip = "How the seat acceleration leans the rider, kicks the camera and drives the ride sounds" )
        RideFeelSettings _rideFeel{};
        PROPERTY( Category = "Seat", DisplayName = "Camera View", Tooltip = "Camera preset shown, or the presets the rider may choose from, while seated here" )
        CameraViewRules _cameraView{};
        PROPERTY( Category = "Seat", DisplayName = "Foot Rest Spread", Min = 0.0, Tooltip = "Half distance between the two feet; 0 = no foot IK", Units = m )
        float32 _footRestSpread{ 0.0f };

        PROPERTY( NoSave )
        float32 _pendingFieldOfViewKick; ///< 틱 뒤 카메라에 걸 시야각 킥(0 이면 없음)
        PROPERTY( NoSave )
        optional<GameObjectHandle> _reservedRider{}; ///< 비어 있으면 누구나. 값은 좌석을 내준 쪽이 다시 세운다(세이브에 없다)
        PROPERTY( NoSave )
        GameObjectHandle _indexSource{}; ///< 색인에 적는 이 좌석의 오브젝트 핸들(`onRegister` 가 받는다 — `onUnregister` 때는 소유자가 이미 끊겼을 수 있다)
        PROPERTY( RuntimeState )
        GameObjectHandle _indexedOccupant{}; ///< 색인에 지금 적혀 있는 탑승자(`_occupant` 는 상태 복원이 직접 덮으므로 따로 든다. 색인은 컴포넌트 밖이라 모듈을 다시 읽어도 남으니 되돌려받는다)
        PROPERTY( RuntimeState )
        GameObjectHandle _occupant{}; ///< 앉은 탑승자의 오브젝트. 저장 · 스냅샷(미니게임에서 돌아오기 · 되감기 · 핫 리로드)에 실리고 되살아난 뒤 다시 앉힌다(`restoreRider`)
        PROPERTY( NoSave )
        TComponentHandle<ControllerComponent> _occupantController; ///< 탈 때 탑승자를 쥐고 있던 조종자. 운전석에서 쓰며 내릴 때 탑승자에게 돌려준다
        PROPERTY( NoSave )
        TComponentHandle<ControllerComponent> _previousVehicleController; ///< 탈 때 탈것에 빙의해 있던 조종자. 주인을 따라오던 말 AI 가 해당하며, 내리면 다시 빙의한다
        Subscription                          _unloadSubscription;        ///< 탈것이 셀 · 레이어와 함께 내려가는 알림(`handleUnloading`)
        Subscription                          _riderUnloadSubscription;   ///< 앉은 탑승자가 내려가는 알림(`handleUnloading`)
        Subscription                          _riderSuspension;           ///< 앉은 동안 탑승자의 걷기를 멈춘다
        PROPERTY( NoSave )
        float4x4 _seatInVehicle; ///< 탈 때 붙인 소켓 변환(탈것 기준). 기울임은 이 위에 얹는다
        PROPERTY( NoSave )
        float3 _lastSeatPosition; ///< 지난 틱의 좌석 월드 위치
        PROPERTY( NoSave )
        float3 _lastSeatVelocity; ///< 지난 틱의 좌석 월드 속도
        PROPERTY( NoSave )
        float3 _lastWakePosition; ///< 연막에 마지막으로 구멍을 낸 자리
        PROPERTY( NoSave )
        float3 _rideAcceleration; ///< 매끄럽게 한 좌석 가속도(탈것 기준)
        PROPERTY( NoSave )
        float2 _riderLean; ///< 지금 탑승자 기울임
        PROPERTY( NoSave )
        float32 _pendingBumpShake; ///< 틱 뒤 카메라에 걸 충격 크기(0 이면 없음)
        PROPERTY( NoSave )
        float32 _pendingFeedbackSpeed; ///< 틱 뒤 소리에 넘길 탈것 속력(m/s)
        PROPERTY( NoSave )
        float32 _pendingFeedbackSlip; ///< 틱 뒤 소리에 넘길 옆 미끄럼 가속(m/s²)
        PROPERTY( NoSave )
        SceneTeleportCursor _teleport; ///< 탈것이 순간이동하면 잰 걸음을 버린다(가속이 아니다)
        PROPERTY( NoSave )
        int32 _rideSampleCount; ///< 잰 걸음 수(0..2). 위치 · 속도가 모두 있어야 가속도를 낸다
        PROPERTY( NoSave )
        uint8 _bFieldOfViewKickArmed : 1; ///< 앞 가속이 문턱 아래로 내려가야 다음 킥을 건다
        PROPERTY( NoSave )
        uint8 _bBumpArmed : 1; ///< 수직 가속이 문턱 아래로 내려가야 다음 충격을 건다
        PROPERTY( NoSave )
        uint8 _bRidePending : 1; ///< 틱이 반응을 쟀고 `VehicleSeatSystem` 이 아직 걸지 않았다
        PROPERTY( NoSave )
        uint8 _bRestorePending : 1; ///< 되살아난 탑승이다 — 조종자가 자기 폰을 쥔 뒤(첫 틱) 다시 앉힌다
        PROPERTY( Category = "Seat", DisplayName = "Driver Seat", Tooltip = "The rider here controls the vehicle" )
        uint8 _bDriverSeat : 1;
        PROPERTY( NoSave )
        uint8                  _bPoseSeat         : 1; ///< 좌석 소켓을 지금 포즈에서 풀었다 — 탑승자가 프레임마다 그 자리를 따라간다
        [[maybe_unused]] uint8 _reservedRideFlags : 2;
    };
} // namespace sw
