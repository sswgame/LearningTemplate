/**
 * @file ShooterPlayerComponent.h
 * @brief 슈터 플레이어(폰)를 구현합니다. 무기 세 종류(연사, 탄창, 재장전, 퍼짐, 반동), 히트스캔, 체력(`HealthStateMachine`), HUD(조준선, 맞음 표시, 체력, 탄약, 무기 이름), 몸(KayKit 캐릭터), 탄도선을 맡으며 입력은 의도만 읽습니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/Math.h"
#include "Core/Math/Radians.h"
#include "Core/Math/Ray.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Character/Hit/MeleeHit.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/DeferredStateRestore.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Physics/Collision/PhysicsCastHit.h"

#include "Game/Framework/Runtime/Base/GameMode/GameComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Character/Combat/Health/HealthStateMachine.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileDef.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileSimulation.h"
#include "Game/Framework/Runtime/Character/Combat/Weapon/WeaponCatalog.h"
#include "Game/Framework/Runtime/Character/Combat/Weapon/WeaponHandling.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceSocketRig.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AbsolutePosition;
    class FirstPersonCameraComponent;
    class GameObjectManager;
    class KillcamShot;
    class PawnComponent;
    class ShooterBodyMovementComponent;
    class ShooterGameModeComponent;
    class ShooterHUDViewModel;
    class ShooterNetPawnComponent;

    /** @brief 날아가는 탄 하나의 랙 보정 지연입니다(서버 — 쏠 때 정해 비행 내내 쓴다). */
    struct ShooterBulletRewind
    {
        uint32  _bulletID{ 0 };
        float64 _ticks{ 0.0 };
    };

    /**
     * @class ShooterPlayerComponent
     * @brief 플레이어 오브젝트의 게임 규칙입니다. 같은 오브젝트에 카메라, `FirstPersonCameraComponent`, `PawnComponent`, `ShooterBodyMovementComponent`,
     *        1인칭 손에 든 총, HUD(클라이언트 전용 `HUDControllerComponent`)가 있습니다.
     * @details 기본 틱 그룹(`DuringPhysics`)에서 돈다. 같은 오브젝트의 1인칭 카메라가 `PrePhysics` 에서 폰의 조종 회전으로 시점을 정한 뒤라, 그 시점으로
     *          걷고 쏘고 `setEyePosition` 으로 눈 위치를 넣는다. 폰의 의도만 읽는다(버튼 Jump, Sprint, Fire, Reload, SwitchWeapon, Weapon1..3, 아날로그
     *          SwitchWeapon). 사람(플레이어 조종자가 입력 맵 `input/shooter_3d/shooter.input.xml` 에서 만든다)이든 자동 플레이 AI(`ShooterAutoAimControllerComponent`)든 같다.
     *          걷기와 점프는 몸 이동(`ShooterBodyMovementComponent`, 적과 같은 코드)이 한다. 막는 상자와 적 위치는 디렉터가 `PrePhysics` 에서 기록한 것을 읽기만 한다.
     *
     *          몸: 플레이가 시작되면 몸 프리팹(`_bodyPrefab`, 스킨드 메시, 애니메이터, 외형, `ShooterViewComponent`)을 스폰한다. 몸이 이 컴포넌트의
     *          상태(발, 요, 속도, 사격, 맞음, 쓰러짐, 무기)를 읽어 스스로 움직이고, 무기는 외형의 MainHand 슬롯 아이템(무기 표의 `item`)이 된다.
     *          시점 카메라의 프리셋이 1인칭(`CameraPresetMode::FirstPerson`)이면 몸의 머리 · 머리 장비 · 몸 무기만 숨기고(`ShooterViewComponent::setFirstPerson`)
     *          손에 든 총과 조준선을 보이며, 아니면 반대로 한다. 눈높이는 몸 소켓
     *          `Eyes` 의 바인드 포즈 높이에 체형의 다리 길이가 몸을 올린 높이(몸 리그 `rest_leg_lift`)를 더한 값이다(없으면 `_eyeHeight`) — 1인칭 카메라가
     *          머리를 따른다(언리얼 트루 1인칭 · 스카이림 종족 키). 애니메이션 머리 흔들림은 섞지 않아 조준 원점이 흔들리지 않는다.
     *
     *          HUD: 게임의 뷰모델(`ShooterHUDViewModel`)을 이 컴포넌트가 들고 틱이 끝난 뒤 값을 넣으며, `IHUDViewModelBinder` 로 같은 오브젝트의 HUD 에 건다(전용 서버는 창구가 없어 걸지 않는다). 조준선(1인칭이고 살아 있을 때),
     *          맞음 표시(맞힌 직후, 1인칭), 체력, 탄약(탄창과 예비), 무기 이름(무기의 장비 아이템 표의 이름이 곧 현지화 키)이 대상이다. 위젯은 문서(`game/ui/shooter_3d/hud.ui.xml`)의
     *          `{bind:필드}` 가 연결한다. 이 컴포넌트는 위젯 이름을 모른다.
     *
     *          탄도선과 총구 섬광: 총구(1인칭이면 손에 든 총과 무기 소켓 `_muzzleSocket`, 아니면 몸 외형의 무기 슬롯 부품의 같은 소켓)에서 맞은 위치까지의 상자와
     *          섬광 구를 디렉터의 풀에서 꺼낸다. 에디터 없이 App 에서도 보인다.
     *          적에게 주는 피해, 효과, 효과음, 손에 든 총 교체는 쌓아 두었다가 틱이 끝난 뒤 한 번에 처리한다(게임 스레드).
     *          히트스캔: 틱 안에서는 막는 상자 · 바닥까지의 거리만 재고(`traceCover`), 적은 틱 뒤에 그 거리 안에서 물리 질의로 래그돌 히트박스를 묻는다
     *          (`resolveShots`, 레이어 `_hitboxLayer`). 피해는 장전한 탄의 피해(`WeaponState::getShot`) × 맞은 바디의 히트 존 배율이다.
     *          근접(버튼 Melee): 눈앞의 짧은 호를 칼날로 쓸어(`MeleeHit::sweep`, 틱 뒤 · 게임 스레드) 히트박스를 맞힌다. 네트 클라이언트는 맞음을 찾아 서버에 주장하고, 서버는 자기 스윕과 주장을 맞춰 정한다(`MeleeSweepHistory`).
     *          탄: 사거리 · 피해 · 궤적(탄도선 색 · 두께)은 장전한 탄(`ProjectileCatalog`, *.projectiles.xml)이고, 탄착 효과(색 · 크기)는 탄과 표면(`Body` · `Cover`)의 맞음 표다.
     *          탄은 무기가 받는 것만 넣는다(`WeaponDef::_accepts`). 적을 맞히면 그 탄의 맞음 동작(`<OnHit>`)을 적의 태그 문맥으로 부른다.
     */
    REFLECT( Category = "Shooter", DisplayName = "Shooter Player", Tooltip = "Movement, weapons, hitscan, health, the body and the tracers of the shooter player" )
    class ShooterPlayerComponent : public GameComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( ShooterPlayerComponent );

        static constexpr int32 kWeaponCount = 3;
        /** @brief 투척물 종류입니다. `_listThrowableID` 의 차례(파편, 섬광, 소이, 연막)와 같다. */
        static constexpr int32 kThrowFrag  = 0;
        static constexpr int32 kThrowFlash = 1;
        static constexpr int32 kThrowFire  = 2;
        static constexpr int32 kThrowSmoke = 3;
        static constexpr int32 kThrowCount = 4;
        /** @brief 맞음 표시의 세기입니다(큰 것이 이긴다). */
        static constexpr int32 kMarkerNone = 0;
        static constexpr int32 kMarkerHit  = 1;
        static constexpr int32 kMarkerHead = 2;
        static constexpr int32 kMarkerKill = 3;
        /** @brief 무기 · 체력 · 근접 · 기록(상태 칸)을 코덱 상태로도 싣는다(`StateIO::reflected`). 받은 플레이어는 시작에서 첫 값을 둔 뒤 그 값을 연다. */
        static constexpr bool kStateBytesRoot = true;
        /// 탄 맞음 반응을 묻는 표면 종류(표면 종류 표의 `ProjectileHit` 줄)다. 적의 몸은 Flesh, 상자 · 바닥은 Default 다. 기동할 때 장전할 수 있는 모든 탄에 두 종류의 줄이 있는지 본다.
        static constexpr const utf8* kSurfaceBody  = "Flesh";
        static constexpr const utf8* kSurfaceCover = "Default";

        /**
         * @brief 의도 @p intent(버튼 차례는 폰 @p pawn 의 스키마)가 고른 무기 슬롯입니다 — 버튼 Weapon1..3 은 그 슬롯, SwitchWeapon 은 같은 이름 아날로그의 부호대로 앞 · 뒤로 한 칸(끝에서 돈다).
         * @return 발동한 것이 없거나 방향이 0 이면 @p currentSlot 그대로입니다. 둘 다 발동하면 SwitchWeapon 이 이긴다.
         */
        [[nodiscard]] static int32 chooseWeaponSlot( const PawnComponent& pawn, const ControlIntent& intent, int32 currentSlot );
        /**
         * @brief 발에서 눈까지의 높이를 고릅니다. 네트가 움직이는 몸은 설정값 하나다 — 서버의 몸에는 보이는 몸이 없어 소켓 높이를 쓰면 발사 자리가 갈린다.
         * @details 혼자 하는 몸은 보이는 몸의 눈 소켓(@p bodyEyeHeight — 조립 전이면 0)에 다리 올림을 더한 값입니다.
         */
        [[nodiscard]] static float32 chooseEyeHeight( float32 settingHeight, float32 bodyEyeHeight, float32 bodyLegLift, bool bNetDriven );
        /**
         * @brief 방금 쓰러뜨린 발을 바로 X선 킬캠으로 보일지 고릅니다(스나이퍼 엘리트). 이 화면의 사람이 혼자 하는 판에서 조준경으로 먼 거리를 맞힌 처치만입니다.
         * @details 가까운 난전의 처치마다 카메라를 뺏지 않고, 자동 플레이 · 네트 판은 멈추지 않는다.
         */
        [[nodiscard]] static bool isKillcamWorthy( bool bLocalSolo, float32 adsBlend, float32 distance, float32 minDistance )
        {
            return bLocalSolo && adsBlend >= 0.5f && distance >= minDistance;
        }
        /**
         * @brief 쏜 뒤 @p timeSinceShot 초에 총이 반동으로 밀려 있는 정도(0 = 제자리, 1 = 가장 크게 밀림)입니다. 쏜 순간 한 발의 반동 @p recoil / @p fullRecoil(1 에서 자른다)만큼 밀리고
         *        @p recoverTime 초 동안 제자리로 돌아옵니다(처음에 빠르고 끝에 느리다).
         * @details 상태 없이 마지막 발사 뒤 시간만 읽는다 — 되살린 판도 같은 값을 낸다. 1인칭 시점 총과 몸의 총 쥔 손이 이 값 하나를 따른다. @p fullRecoil · @p recoverTime 이 0 이하면 밀리지 않는다.
         */
        [[nodiscard]] static float32 computeKickAmount( float32 recoil, float32 fullRecoil, float32 timeSinceShot, float32 recoverTime );

        explicit ShooterPlayerComponent( GameObject& owner );
        ~ShooterPlayerComponent() override;

        void onBeginPlay() override;
        void onEndPlay() override;
        SW_DECLARE_STATE_IO_OR_REVERT();
        /** @brief 받은 상태는 `onBeginPlay` 가 무기를 장전하고 체력을 연 뒤 연다. 연 결과로 시작 자리 · 시작 시점을 새 판에서만 둔다. */
        SW_DEFERRED_STATE_RESTORE( _restore );
        void onTick( TickContext& context ) override;
        void onWorldOriginShifted( const float3& delta ) override;

        /** @brief 적 · 다른 플레이어에게 맞았습니다(틱이 끝난 뒤 게임 스레드에서 부릅니다). 디렉터의 긴장도 신호가 되고, 쓰러지면 쓰러짐 클립이 끝난 뒤 다시 시작합니다(`finishDown`). */
        void takeDamage( float32 amount );
        /** @brief 규칙 설정(체력 · 무기 · 근접 · 몸 · 게임 모드)을 @p source 에서 옮기고 처음 자리를 @p spawnPosition 으로 둡니다 — 서버가 접속에 세운 몸이며 화면 · HUD 가 없습니다. 플레이를 시작하기 전에 부릅니다. */
        void copySetup( const ShooterPlayerComponent& source, const float3& spawnPosition );
        /** @brief 이 사람이 쓰러뜨린 수를 하나 셉니다(서버 · 혼자, 틱이 끝난 뒤 게임 스레드). */
        void recordKill() { ++_killCount; }
        /** @brief 매치의 기록(처치 · 쓰러짐)을 지우고 처음 자리에서 다시 시작합니다(틱 뒤 · 게임 스레드) — 앞사람이 나간 자리를 다음 사람이 이어받지 않게. */
        void resetMatch();
        /** @brief 저장한 경기 기록(처치 · 쓰러짐 · 체력 · 발 자리)을 되돌립니다(서버, 서버 재시작 뒤 다시 들어온 사람). 체력이 0 이면 쓰러진 채로 이어 가서 쓰러짐을 피하지 못합니다. */
        void restoreMatch( uint32 killCount, int32 downCount, float32 health, bool bOut, const AbsolutePosition& feet );
        /** @brief 매치에서 쓰러진 횟수입니다(서버). */
        int32 getDownCount() const { return _downCount; }
        /** @brief 판을 처음부터 다시 엽니다(틱 뒤 · 게임 스레드) — 디렉터가 적을 걷고 감독을 다시 돌리며, 플레이어는 처음 자리에서 다시 시작합니다. */
        void restartRound();
        /**
         * @brief 서버 판정 결과를 받습니다(클라이언트의 넷 폰이 소유자 상태에서 부른다). 맞힌 발 수가 오르면 맞음 표시 · 소리를 내고, HUD 체력은 이 값을 보입니다.
         * @details 클라이언트의 사격은 탄도선 · 탄착만 예측한다 — 맞음을 전달하지 않고 표시도 서버가 인정한 뒤에 낸다(언리얼 Lyra 의 서버 확인 맞음 표시와 같은 자리, 기억에 의존).
         */
        void applyServerReport( uint32 confirmedHitCount, uint32 killCount, float32 health, bool bOut );
        /**
         * @brief 네트 걸음 하나의 발동입니다(서버 · 클라이언트 예측, 틱 뒤 · 게임 스레드) — 이동을 마친 자리에서 무기를 @p step 만큼 진행하고 의도의 발사 · 근접을 바로 판정합니다.
         * @details 이동과 발동이 명령 하나의 한 걸음이다(Valve usercmd — `PlayerRunCommand` 안에서 이동 뒤 `ItemPostFrame`, 언리얼 ServerMove 의 저장된 이동마다 처리). 프레임 틱의 사격은
         *          합친 의도 · 컴포넌트 틱 차례에 달렸다 — 네트가 움직이는 몸은 그 길을 쓰지 않는다.
         * @param commandTick 이 명령의 입력 틱입니다(근접 주장을 맞추는 번호).
         */
        void stepNetCommand( GameObjectManager& manager, const ControlIntent& intent, StepSeconds commandStep, uint32 commandTick );
        /** @brief 난입 예고 소리를 냅니다(틱 뒤에 재생). */
        void announceInvasion();
        /** @brief 이 플레이어의 몸 프리팹을 하나 세웁니다(게임 스레드, 틱 밖) — 자기 몸과 남의 모습이 같은 몸이다. 프리팹에 `ShooterViewComponent` 가 없으면 오류를 남기고 빈 핸들입니다. */
        GameObjectHandle spawnBodyObject( GameObjectManager& manager, const utf8* pName ) const;
        /** @brief `spawnBodyObject` 로 세운 몸을 외형 부품까지 지웁니다. 이미 없으면 아무 일도 없습니다. */
        static void destroyBodyObject( GameObjectManager& manager, GameObjectHandle body );
        /** @brief 지금 근접 창에서 이미 맞힌 오브젝트입니다. 서버가 주장을 인정할 때 스윕과 같은 목록을 써 창 하나에 한 번만 맞게 합니다. */
        vector<GameObjectHandle>& getMeleeHitTargets() { return _listMeleeHitTarget; }
        /** @brief 근접이 닿는 거리입니다(자동 플레이 AI 가 휘두를지 정한다). */
        float32 getMeleeReach() const { return _meleeReach; }
        /** @brief 맞힌 발을 하나 셉니다(근접 스윕 · 인정된 맞음 주장). 맞음 표시 · 소리를 냅니다. */
        void recordMeleeHit();
        /** @brief 탄 보상입니다. 무기마다 탄창 두 개를 채웁니다(틱이 끝난 뒤 게임 스레드에서 부릅니다). */
        void addWaveAmmo();
        /** @brief 수리 보상입니다. 체력을 채웁니다(틱이 끝난 뒤 게임 스레드에서 부릅니다). */
        void restoreHealth( float32 amount );
        /** @brief 치트 `cheat.shooter.god` 입니다. 켜면 피해를 받지 않습니다(`HealthStateMachine::setDamageImmune`, 판을 다시 시작해도 남는다). */
        void setDamageImmune( bool bImmune ) { _healthStateMachine.setDamageImmune( bImmune ); }
        bool isDamageImmune() const { return _healthStateMachine.isDamageImmune(); }
        /**
         * @brief 지금 무기에 탄 @p projectileID 를 장전합니다(치트 `cheat.shooter.projectile`, 시나리오). 빈 id 는 그 무기의 기본 탄입니다.
         * @return 탄 카탈로그에 없거나 무기가 받지 않는 탄이면 오류를 남기고 false 이며 장전은 그대로입니다.
         */
        [[nodiscard]] bool loadProjectile( const hashed_string& projectileID );
        /**
         * @brief 지금 무기에 부착물 @p attachmentID 를 붙입니다(치트 `cheat.shooter.attach`, 시나리오).
         * @return 부착물이 없거나 이 총에 맞지 않으면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] bool attach( const hashed_string& attachmentID );

        FUNCTION( Watch = "Shooter.AdsBlend", Tooltip = "0 hip fire, 1 fully aiming down sights" )
        float32 getAdsBlend() const { return _handling.getAimBlend(); }
        FUNCTION( Watch = "Shooter.Breath", Tooltip = "Breath left for holding the sights steady (0..1)" )
        float32 getBreath() const { return _handling.getBreath(); }
        FUNCTION( Watch = "Shooter.Reloading", Tooltip = "1 while the held weapon is reloading" )
        int32 getReloadingFlag() const { return getCurrentWeapon().isReloading() ? 1 : 0; }
        FUNCTION( Watch = "Shooter.ZeroDistance", Tooltip = "Zeroed distance of the current weapon in meters (0 = no zeroing)" )
        float32 getZeroDistance() const { return getCurrentWeapon().getZeroDistance(); }
        FUNCTION( Watch = "Shooter.BulletsInFlight", Tooltip = "Ballistic bullets and throwables in flight" )
        uint32 getFlyingCount() const { return static_cast<uint32>( _bullets.getProjectiles().size() ); }
        FUNCTION( Watch = "Shooter.ThrowCount", Tooltip = "Throwables left of the selected type" )
        int32 getThrowCount() const { return _arrThrowCount[_throwType]; }
        FUNCTION( Watch = "Shooter.Flashlight", Tooltip = "1 while the flashlight is out instead of the weapon" )
        bool isFlashlightOut() const { return _bFlashlight == SW_TRUE; }
        FUNCTION( Watch = "Shooter.InCover", Tooltip = "1 while the player is snapped to cover" )
        bool isInCover() const { return _bInCover == SW_TRUE; }
        FUNCTION( Watch = "Shooter.ThrownObjects", Tooltip = "Flash and smoke prefabs spawned this round" )
        int32 getThrownObjectCount() const { return static_cast<int32>( _listThrownObject.size() ); }
        FUNCTION( Watch = "Shooter.Lean", Tooltip = "Lean of the first shooter player (-1 left, 1 right)" )
        float32 getLeanBlend() const { return _handling.getLeanBlend(); }
        FUNCTION( Watch = "Shooter.HeartRate", Tooltip = "Heart rate of the first shooter player (beats per minute)" )
        float32 getHeartRate() const { return _handling.getHeartRate(); }

        // ---- 디렉터, 몸, 조종자가 읽는 것(이 컴포넌트가 쓰지 않는 그룹) ----
        /** @brief 눈 자리입니다(씬 자리 — 카메라와 물리 질의가 그대로 쓴다). */
        float3 getEyePosition() const;
        /** @brief 발 위치입니다(절대 — 몸 이동의 위치이며, 없으면 처음 위치). */
        AbsolutePosition getFeetPosition() const;
        /** @brief 그릴 발 자리입니다 — 시뮬레이션 자리에 예측 보정을 녹이는 오프셋을 더한 것(몸 · 카메라). 판정(사격 · 감독)은 `getFeetPosition` 입니다. */
        AbsolutePosition getDisplayFeetPosition() const;
        float32          getHealth() const { return _healthStateMachine.getHealth(); }
        float32          getMaxHealth() const { return _maxHealth; }
        FUNCTION( Watch = "Shooter.PlayerAlive", Tooltip = "1 while the first shooter player is alive" )
        bool               isAlive() const { return _healthStateMachine.isAlive(); }
        const WeaponState& getCurrentWeapon() const { return _arrWeapon[_weaponIndex]; }
        FUNCTION( Watch = "Shooter.ReserveAmmo", Tooltip = "Reserve ammo of the first shooter player's weapon" )
        int32 getReserveAmmo() const { return getCurrentWeapon().getReserveAmmo(); }
        /** @brief 지금 무기에 장전한 탄의 한 알 피해입니다(무기 · 탄 · 수정자 조합의 결과). */
        FUNCTION( Watch = "Shooter.ShotDamage", Tooltip = "Damage of one pellet of the projectile loaded in the first shooter player's weapon" )
        float32 getShotDamage() const { return getCurrentWeapon().getShot()._damage; }
        /** @brief 무기 슬롯 @p weaponIndex(0 소총, 1 산탄총, 2 권총)의 무기입니다. */
        const WeaponState& getWeapon( int32 weaponIndex ) const { return _arrWeapon[weaponIndex]; }
        int32              getWeaponIndex() const { return _weaponIndex; }
        /** @brief 무기의 외형 아이템(외형의 MainHand 슬롯)입니다. 무기 표의 `item` 이며, 범위 밖 슬롯이면 빈 이름입니다. */
        hashed_string getWeaponItem( int32 weaponIndex ) const;
        /** @brief 이 몸의 폰을 가진 조종자 종류입니다. 폰이 없으면 값이 없습니다. */
        FUNCTION( Watch = "Shooter.PlayerControllerType", Tooltip = "PawnControllerType name of who possesses the first shooter player" )
        optional<PawnControllerType> findControllerType() const;
        /** @brief 지금 보는 요(라디안, +Z 에서 +X 쪽)입니다. */
        float32 getLookYaw() const { return _lookYaw; }
        /** @brief 지난 틱의 수평 속도(월드, m/s)입니다. */
        float3 getMoveVelocity() const;
        FUNCTION( Watch = "Shooter.OnGround", Tooltip = "1 while the first shooter player stands on the ground" )
        bool isOnGround() const;
        /** @brief 지금 무기가 다음 발을 쏠 수 있으면 true 입니다 — 연사 쿨다운 · 재장전이 끝났고 탄창에 탄이 있다. */
        FUNCTION( Watch = "Shooter.FireReady", Tooltip = "1 while the first shooter player's weapon can fire its next shot (cooldown and reload over, ammo in the magazine)" )
        bool isFireReady() const { return getCurrentWeapon().isCoolingDown() == false && getCurrentWeapon().isReloading() == false && getCurrentWeapon().getMagazineAmmo() > 0; }
        /** @brief 마지막으로 쏜 뒤 지난 시간(s)입니다. */
        float32 getTimeSinceShot() const { return _timeSinceShot; }
        /** @brief 지금 든 총이 반동으로 밀려 있는 정도(0 ~ 1, `computeKickAmount`)입니다. 1인칭 시점 총과 몸의 총 쥔 손이 이만큼 밀립니다. */
        FUNCTION( Watch = "Shooter.GunKick", Tooltip = "How far recoil has kicked the first shooter player's gun back (0 at rest, 1 = the fullest kick); the view gun and the body's gun hand follow it" )
        float32 computeGunKick() const { return computeWeaponKick( _weaponIndex, _timeSinceShot ); }
        /**
         * @brief 무기 슬롯 @p weaponIndex 의 총이 쏜 뒤 @p timeSinceShot 초에 밀려 있는 정도(0 ~ 1)입니다 — 자기 몸(`computeGunKick`)과 남의 몸(복제받은 슬롯 · 발사 뒤 시간)이 이 식 하나를 씁니다.
         */
        float32 computeWeaponKick( int32 weaponIndex, float32 timeSinceShot ) const;
        /** @brief 맞을 때마다 하나씩 오르는 수입니다(몸이 움찔 클립을 트는 신호). */
        uint32 getHitReactionCount() const { return _hitReactionCount; }
        /** @brief 시점 카메라가 1인칭 프리셋이면 true 입니다. */
        bool isFirstPerson() const { return _bFirstPerson == SW_TRUE; }
        /** @brief 지금 무기의 탄(탄창과 예비)이 탄창 네 개에 비해 얼마나 모자란지 반환합니다. 0(넉넉)부터 1(없음)까지이며 디렉터의 "탄 부족" 신호입니다. */
        float32 computeAmmoShortage() const;
        uint32  getShotCount() const { return _shotCount; }
        /** @brief 스폰해 둔 몸 오브젝트입니다. 없으면 nullptr 입니다. */
        const GameObject* findBodyObject() const;
        /** @brief 위와 같되 쓰기 가능한 몸입니다 — 틱 밖 · 틱 뒤(`flushPending`)에서만 부른다(쓰기 가능한 매니저를 꺼낸다). */
        GameObject* findMutableBodyObject();
        uint32      getHitCount() const { return _hitCount; }
        /** @brief 쏜 발 가운데 적을 맞힌 몫(0..1)입니다. 근접 적중은 빼고, 쏜 적이 없으면 0 입니다. */
        float64 computeShotAccuracy() const;
        /** @brief 매치 서버가 알려 준 체력입니다(아직 받지 않았으면 -1). */
        FUNCTION( Watch = "Shooter.ServerHealth", Tooltip = "Health the match server last reported to the first shooter player (-1 before the first report)" )
        float32 getServerHealth() const { return _bServerHealth == SW_TRUE ? _serverHealth : -1.0f; }
        /** @brief 매치 서버가 이 사람을 쓰러뜨려 다시 태어나기를 기다리면 true 입니다(클라이언트). 걷지도 쏘지도 않는다. */
        bool isServerDown() const { return _bServerHealth == SW_TRUE && _serverHealth <= 0.0f; }
        /** @brief 이 사람의 처치 수입니다(서버 · 혼자). */
        uint32 getKillCount() const { return _killCount; }
        /** @brief 매치에서 정해진 횟수만큼 쓰러져 이 사람의 판이 끝났으면 true 입니다(서버). */
        bool isOut() const { return _bOut == SW_TRUE; }

    private:
        /** @brief 세운 모습을 모두 지웁니다(플레이 끝 · 다시 세울 때). 모습은 파생이라 상태를 실을 때 걷지 않는다(`SpawnLifetime::Derived`). */
        void despawnViews();
        /** @brief 이번 발의 탄도선 하나입니다. 틱이 끝난 뒤 디렉터의 풀에서 꺼냅니다. */
        struct TracerRequest
        {
            float4  _color{};
            float3  _from{};
            float3  _to{};
            float32 _width{ 0.0f };
        };

        /**
         * @brief 이번 틱에 쏜 광선 하나입니다. 틱 안에서는 막는 상자 · 바닥까지의 거리만 재고, 적 판정(물리 질의)은 틱이 끝난 뒤 게임 스레드에서 합니다.
         * @details 물리 씬은 한 스레드에서만 다룬다(`CharacterHitResult`). 같은 방아쇠의 광선(산탄)은 같은 `_volley` 라 소리 · 맞음 수를 한 번만 낸다.
         */
        struct PendingShot
        {
            Ray             _ray{};
            float3          _muzzle{};              ///< 탄도선 시작점(`_bHasMuzzle` 일 때만 뜻이 있다)
            hashed_string   _projectileID{};        ///< 장전한 탄(맞음 표 · 맞음 동작을 찾는다)
            float4          _tracerColor{};         ///< 탄의 궤적 색
            float32         _tracerWidth{ 0.0f };   ///< 탄의 궤적 두께
            float32         _coverDistance{ 0.0f }; ///< 막는 상자 · 바닥 · 사거리 중 가까운 것(m)
            float3          _coverNormal{};         ///< 막은 상자 면 · 바닥의 밖 법선(사거리 끝이면 0 — 닿은 면이 없다)
            uint64          _coverBlockerID{ 0 };   ///< 막은 상자를 낸 오브젝트(상자에 막혔을 때만, 아니면 0)
            float32         _range{ 0.0f };         ///< 탄 사거리(m) — 이보다 짧으면 무언가에 닿았다
            int32           _weaponIndex{ 0 };      ///< 쏜 무기 — 거리에 따른 피해(감쇠 · 유효 구간)를 그 장전에 묻는다
            int32           _pierceCount{ 0 };      ///< 탄이 더 꿰뚫는 적 수(`ResolvedShot::_pierceCount`)
            uint32          _volley{ 0 };
            ControlViewTick _viewTick{ ControlViewTick::makePresent() }; ///< 쏜 사람이 보던 시각(서버가 이 시각으로 되감는다)
            bool            _bHasMuzzle{ false };                        ///< 총구를 찾았다. 아니면 판정만 하고 탄도선을 내지 않는다(대신 쓸 자리는 없다)
        };

        /** @brief 근접 창의 칼날 한 번입니다 — 걸음(네트) · 프레임(혼자)마다 하나다. */
        struct PendingSwing
        {
            ControlViewTick _viewTick{ ControlViewTick::makePresent() };
            float3          _eye{};
            float32         _yaw{ 0.0f };
            float32         _pitch{ 0.0f };
            float32         _fraction{ 0.0f };
            uint32          _step{ 0 }; ///< 휘두른 입력 틱(네트가 아니면 0)
        };

        /** @brief 낼 탄착 효과 하나입니다. 틱이 끝난 뒤 디렉터의 풀에서 꺼냅니다. */
        struct EffectRequest
        {
            float4   _color{};
            float3   _position{};
            float32  _size{ 0.1f };
            Duration _lifetime{ Duration::fromMilliseconds( 100 ) };
        };

    private:
        /**
         * @brief 무기 슬롯 셋을 씬 데이터(`_listWeaponID`)대로 채웁니다. 1인칭 총은 몸의 MainHand 부품(그 무기 아이템의 외형)을 따라 그린다(`syncViewWeapon`).
         * @details 목록 길이가 슬롯 수와 다르거나 id 가 무기 카탈로그에 없거나 그 무기에 `item` 이 없으면 오류를 남기고 false 다. 다른 무기로 대체하지 않는다.
         */
        [[nodiscard]] bool equipWeapons();
        /** @brief 의도의 무기 버튼(`chooseWeaponSlot`)과 Reload 를 무기에 반영합니다. */
        void applyWeaponIntent( const PawnComponent& pawn, const ControlIntent& intent );
        /** @brief 의도 하나의 발사 · 근접을 광선 · 칼날로 쌓습니다(`resolveShots` · `resolveMelee` 가 판정한다). 혼자 하는 프레임과 네트 걸음이 같은 이 함수를 쓴다. */
        void runIntent( const ShooterGameModeComponent& gameMode, FirstPersonCameraComponent& camera, const PawnComponent& pawn, const ControlIntent& intent, float32 step, uint32 commandTick );
        /** @brief 무기의 연사 · 재장전 시간을 흘립니다. */
        void advanceWeapons( GameSeconds frameTime );
        /** @brief 발에서 눈까지의 높이입니다(`chooseEyeHeight`). */
        float32 computeEyeHeight() const;
        /** @brief 발사 · 근접의 눈 자리입니다(씬) — 예측 보정 오프셋이 없는 시뮬레이션 자리다. */
        float3 computeAimOrigin() const;
        /** @brief 절대 발 자리 @p feet 위의 눈 자리입니다(씬). */
        float3 computeEyeAbove( const AbsolutePosition& feet ) const;
        /** @brief 걸음 뒤의 눈 자리와 총의 반동 정도 · 몸의 팔 길이 비를 @p camera 에 넣어 카메라와 시점 총을 다시 둡니다. */
        void placeViewCamera( FirstPersonCameraComponent& camera ) const;
        /** @brief 같은 오브젝트의 몸 이동입니다. 없으면 nullptr 입니다. */
        ShooterBodyMovementComponent* findMovement() const;
        /** @brief 방아쇠를 당깁니다. 눈에서 @p aimDirection 으로 쏘고, 반동은 @p camera 에 준다. */
        void fireWeapon( const ShooterGameModeComponent& gameMode, FirstPersonCameraComponent& camera, const float3& aimDirection, ControlViewTick viewTick, bool bJustPressed );
        /** @brief 정조준 · 숨 참기 · 영점 · 손전등 · 투척 · 엄폐 버튼을 이 걸음의 조작에 반영합니다. */
        void applyHandlingIntent( const ShooterGameModeComponent& gameMode, const PawnComponent& pawn, const ControlIntent& intent, float32 step );
        /** @brief 시선에 흔들림과 영점 올림을 더한 발사 방향입니다. */
        float3 computeAimDirection( float32 yaw, float32 pitch ) const;
        /** @brief 고른 투척물을 @p direction 으로 던집니다. 남은 것이 없으면 아무것도 하지 않습니다. */
        void throwItem( const float3& direction );
        /** @brief 엄폐 중이면 풀고, 아니면 가까운 상자 옆면에 붙습니다. */
        void toggleCover( const ShooterGameModeComponent& gameMode );
        /** @brief 엄폐한 면에서 멀어졌으면 엄폐를 풉니다. */
        void updateCover( const ShooterGameModeComponent& gameMode );
        /** @brief 쏜 지 @p sinceShot 지난 탄이 받는 바람(가속)입니다. 돌풍은 그 시각을 따른다. */
        float3 computeBulletWind( GameObjectManager& manager, Duration sinceShot ) const;
        /** @brief 숨을 참은 걸음이면 탄이 닿을 자리에 표시를 냅니다(게임 스레드 — 물리 질의). */
        void showPredictedImpact( GameObjectManager& manager );
        /** @brief 날아가는 탄 · 투척물을 @p seconds 만큼 진행하고 맞음 · 터짐을 처리합니다(게임 스레드). */
        void stepBullets( GameObjectManager& manager, float32 seconds );
        /** @brief 투척물 @p type 이 @p position 에서 끝났습니다. */
        void burst( GameObjectManager& manager, int32 type, const float3& position );
        /** @brief @p center 에서 @p radius 안의 적에게 거리에 따라 주는 피해입니다. 산 적을 맞혔으면 true 입니다. */
        bool hurtEnemies( GameObjectManager& manager, const float3& center, float32 radius, float32 damage );
        /** @brief 탄 · 폭발이 오브젝트 @p objectID 를 @p damage 만큼 때립니다. 피해를 받는 소품(폭발 드럼통 · 가스통)만 반응하고, 그 폭발의 처치는 이 플레이어 것입니다. */
        void strikeProp( GameObjectManager& manager, uint64 objectID, float32 damage ) const;
        /** @brief 불 지대의 적에게 피해를 줍니다. */
        void burnFireZone( GameObjectManager& manager );
        /** @brief 투척물 @p type 의 탄 정의입니다. 종류가 범위 밖이거나, 목록이 네 종류가 아니거나, 카탈로그에 없으면 nullptr 입니다. */
        const ProjectileDef* findThrowableDef( int32 type ) const;
        /** @brief 투척물을 판 시작 수량으로 채웁니다(투척물 목록이 비면 0). */
        void refillThrows();
        /** @brief 세운 투척물 프리팹을 모두 걷습니다. */
        void destroyThrownObjects();
        /** @brief @p from ~ @p to 로 날아간 @p weapon 의 탄이 스친 산 적을 제압합니다. */
        void suppressEnemies( GameObjectManager& manager, const float3& from, const float3& to, const WeaponDef& weapon );
        /** @brief 투척물 프리팹(섬광탄 · 연막)을 @p position 에 세웁니다. 판이 다시 시작하면 걷습니다. */
        void spawnThrown( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const float3& position );
        /** @brief 손전등 광원을 켜고 끕니다. */
        void applyFlashlight();
        /** @brief 든 총들의 무기 정의 · 탄 · 부착물을 지금 카탈로그에서 id 로 다시 찾아 묶습니다(상태를 읽은 뒤, 카탈로그가 다시 읽힌 뒤). */
        void rebindAttachments();
        /** @brief 무기 · 탄 카탈로그가 다시 읽혔으면 든 총들을 새 판에 묶습니다(틱이 끝난 뒤 게임 스레드에서). 총은 정의의 사본을 들어 스스로 따라가지 않습니다. */
        void rebindReloadedCatalogs();
        /** @brief 맞음 표시의 세기를 올립니다. */
        void raiseMarker( int32 type );
        /**
         * @brief 쌓인 광선을 적의 히트박스(래그돌 바디, 레이어 `_hitboxLayer`)에 물리 질의로 쏘고, 맞은 적에 맞음을 보내며 탄도선 · 탄착 · 소리를 쌓습니다(게임 스레드).
         * @details 질의 거리는 막는 상자까지라 엄폐물 뒤의 적은 맞지 않는다. 피해 배율은 맞은 바디의 히트 존(머리 ×2 등)이 정한다(`CharacterHitResult::makeHitInfo`).
         */
        void resolveShots( GameObjectManager& manager );
        /** @brief 판정이 끝난 발 @p record 를 킬캠에 남기고, 볼 만한 처치면 바로 재생합니다(`isKillcamWorthy`, 게임 스레드). */
        void recordKillcamShot( GameObjectManager& manager, const KillcamShot& record );
        /** @brief 다른 플레이어 @p inoutVictim 을 때립니다(서버, 틱 뒤 · 게임 스레드). 쓰러뜨렸으면 처치로 셉니다. 산 사람을 때렸으면 true 입니다. */
        bool strikePlayer( const ShooterNetPawnComponent& netPawn, ShooterPlayerComponent& inoutVictim, float32 damage );
        /** @brief 근접 창의 이번 프레임 칼날을 쓸어 맞힙니다(틱 뒤 · 게임 스레드). 클라이언트는 맞음을 서버에 주장합니다. */
        void resolveMelee( GameObjectManager& manager );
        /** @brief 적을 맞힌 표시와 소리를 냅니다(사격 · 근접 · 서버가 인정한 맞음). */
        void showEnemyHit();
        /** @brief 내가 맞은 표시를 냅니다 — 몸의 움찔(`getHitReactionCount`)과 렌즈의 피. 피해를 정한 쪽(`takeDamage`)과 서버의 체력을 받은 클라이언트(`applyServerReport`)가 부른다. */
        void showHurt();
        /**
         * @brief 총구의 월드 위치를 찾습니다. 1인칭이면 손에 든 총(무기 외형 소켓 에셋의 `_muzzleSocket`), 아니면 몸 외형의 무기 슬롯 부품의 같은 소켓입니다.
         * @return 소켓 · 외형 데이터가 없으면 무엇이 빠졌는지 오류를 남기고 false 입니다 — 다른 자리로 대신하지 않는다(탄도선 · 섬광을 내지 않는다).
         */
        [[nodiscard]] bool tryGetMuzzlePosition( float3& outMuzzle );
        /**
         * @brief 몸(남의 오브젝트)에서 읽는 값(눈높이 · 다리 올림 · 팔 길이 비 · 3인칭 총구)을 사본으로 받습니다. 틱 뒤(게임 스레드)에 매 프레임 부른다.
         * @details 몸의 리그 · 포즈 · 외형은 같은 틱 그룹에서 몸의 틱이 쓰므로 플레이어 틱(워커)에서 읽지 않는다 — 틱은 지난 프레임의 사본을 쓴다.
         */
        void refreshBodySnapshot();
        void switchWeapon( int32 weaponIndex );
        /** @brief 시점 카메라(대상이 이 오브젝트인 게임 카메라 디렉터)의 프리셋이 1인칭인지 확인합니다. */
        bool isViewCameraFirstPerson() const;
        /** @brief 같은 오브젝트의 HUD 뷰모델에 조준선과 맞음 표시의 가시성, 체력, 탄약, 무기 이름을 넣습니다(틱이 끝난 뒤 게임 스레드에서). HUD 가 없으면 아무것도 하지 않습니다. */
        void updateHUD();
        /**
         * @brief 든 총의 방아쇠 효과(무기 표의 `<TriggerEffect>`)를 이 몸을 쥔 사람의 패드에 걸고, 걸 까닭이 없으면 풉니다(틱이 끝난 뒤 게임 스레드에서).
         * @details 사람이 쥔 이 화면의 산 몸이 총을 들고 있을 때만 건다 — 자동 플레이 AI · 서버가 세운 몸 · 쓰러진 몸 · 손전등이나 시체를 든 손에는 걸지 않는다. 총을 바꾸거나 무기 표가 다시 읽혀 효과가 달라지면 새 효과로 바꾼다.
         */
        void syncTriggerEffects();
        void resetRound();
        /** @brief 쓰러짐 클립이 끝났습니다(틱 뒤 · 게임 스레드) — 혼자면 판을 끝내거나 다시 열고, 서버면 다시 태어나게 하거나 매치의 판을 끝냅니다. */
        void finishDown( GameObjectManager& manager, ShooterGameModeComponent* pGameMode );
        /** @brief 이 씬의 네트 세션입니다(씬의 플레이어 오브젝트에 있다 — 서버가 세운 몸도 같은 것을 쓴다). 없으면 nullptr 입니다. */
        ShooterNetPawnComponent* findNetPawn( GameObjectManager& manager ) const;
        /** @brief 조준 보조(`AimAssistComponent`)를 사람이 쥔 폰의 이번 의도에 적용합니다. 적의 자리를 읽고 조종 회전을 더하므로 틱 뒤(게임 스레드)에 부릅니다. */
        void applyAimAssist();
        /** @brief 두 손이 시체를 옮기거나 쌍안경을 든 중이면 true 입니다(쏘기 · 근접 · 투척 금지). */
        bool isHandsFull( const PawnComponent& pawn, const ControlIntent& intent ) const;
        void scheduleFlush();
        void flushPending();
        /** @brief 몸을 스폰합니다(게임 스레드, 틱 밖). */
        void spawnBody();
        /** @brief 1인칭인지 아닌지에 따라 손에 든 총과 몸의 가시성을 맞춥니다(게임 스레드). 조준선은 `updateHUD` 가 맞춥니다. */
        void applyViewMode();
        /** @brief 1인칭 총의 메시 · 머티리얼을 몸의 MainHand 부품에서 가져옵니다. 몸이 아직 조립하지 않았으면 다음 틱에 다시 본다. */
        void syncViewWeapon();

    private:
        PROPERTY( Category = "Player", DisplayName = "Spawn Position", Tooltip = "Feet position at the start and after being overrun", Units = m )
        float3 _spawnPosition{ 0.0f, 0.0f, -16.0f };
        PROPERTY( Category = "Player", DisplayName = "Body Prefab", Tooltip = "Visible body (skeletal mesh, animator, appearance, ShooterViewComponent)" )
        AssetRef<PrefabAsset> _bodyPrefab;
        PROPERTY( Category = "Player", DisplayName = "Weapon IDs", Tooltip = "Weapon catalog id of each slot (keys Weapon1..Weapon3) - every id must be in *.weapons.xml" )
        vector<CatalogKey<WeaponDef>> _listWeaponID{};
        PROPERTY( Category = "View", DisplayName = "Eye Height", Tooltip = "Used until the body's eye socket is known", Min = 0.0, Units = m )
        float32 _eyeHeight{ 1.6f };
        PROPERTY( DefaultName, Category = "View", DisplayName = "Eye Socket", Tooltip = "Body socket whose bind pose height is the eye height" )
        hashed_string _eyeSocket{ "Eyes" };
        PROPERTY( DefaultName, Category = "Weapons", DisplayName = "Muzzle Socket", Tooltip = "Socket of every weapon's socket set where tracers and the muzzle flash start" )
        hashed_string _muzzleSocket{ "Muzzle" };
        PROPERTY( Category = "Health", DisplayName = "Max Health", Min = 1.0 )
        float32 _maxHealth{ 100.0f };
        PROPERTY( Category = "Health", DisplayName = "Regen Delay", Tooltip = "Seconds without a hit before health refills", Min = 0.0, Units = s )
        Duration _regenDelay{ Duration::fromSeconds( 4 ) };
        PROPERTY( Category = "Health", DisplayName = "Regen Per Second", Min = 0.0 )
        float32 _regenPerSecond{ 6.0f };
        PROPERTY( Category = "Health", DisplayName = "Down Time", Tooltip = "Seconds the death clip plays before the round starts over", Min = 0.0, Units = s )
        Duration _down{ Duration::fromMilliseconds( 2500 ) };
        PROPERTY( DefaultName, Category = "Weapons", DisplayName = "Hitbox Layer", Tooltip = "Physics layer of the enemy hitboxes the shots query (the ragdoll bodies)" )
        hashed_string _hitboxLayer{ "Ragdoll" };
        PROPERTY( Category = "Weapons", DisplayName = "Shot Impulse", Tooltip = "Impulse a bullet gives the body it hits (hit reaction, ragdoll push)", Min = 0.0, Units = "N*s" )
        float32 _shotImpulse{ 30.0f };
        PROPERTY( Category = "Weapons", DisplayName = "Full Kick Recoil", Tooltip = "Recoil of one shot that kicks the gun and the hands back the whole way; weaker shots kick in proportion", Min = 0.0 )
        Radians _fullKickRecoil{ Radians::fromDegrees( 2.0f ) };
        PROPERTY( Category = "Weapons", DisplayName = "Kick Recover", Tooltip = "Seconds the gun and the hands take to settle after a shot kicks them back", Min = 0.0, Units = s )
        Duration _kickRecover{ Duration::fromMilliseconds( 120 ) };
        PROPERTY( Category = "Melee", DisplayName = "Melee Damage", Tooltip = "Base damage of a melee hit (the hit zone multiplies it)", Min = 0.0 )
        float32 _meleeDamage{ 25.0f };
        PROPERTY( Category = "Melee", DisplayName = "Melee Impulse", Tooltip = "Impulse a melee hit gives the body it hits", Min = 0.0, Units = "N*s" )
        float32 _meleeImpulse{ 40.0f };
        PROPERTY( Category = "Melee", DisplayName = "Melee Reach", Tooltip = "Blade length from the eye", Min = 0.0, Units = m )
        float32 _meleeReach{ 2.2f };
        PROPERTY( Category = "Melee", DisplayName = "Melee Radius", Tooltip = "Blade thickness", Min = 0.0, Units = m )
        float32 _meleeRadius{ 0.15f };
        PROPERTY( Category = "Melee", DisplayName = "Melee Arc", Tooltip = "Yaw the blade sweeps across the look direction", Min = 0.0 )
        Radians _meleeArc{ Radians::fromRadians( 1.4f ) };
        PROPERTY( Category = "Melee", DisplayName = "Melee Duration", Tooltip = "Seconds of one swing", Min = 0.001, Units = s )
        Duration _meleeDuration{ Duration::fromMilliseconds( 250 ) };
        PROPERTY( Category = "Effects", DisplayName = "Hit Effect Lifetime", Tooltip = "Seconds a hit or muzzle flash sphere stays", Min = 0.0, Units = s )
        Duration _hitEffectLifetime{ Duration::fromMilliseconds( 120 ) };
        PROPERTY( Category = "Effects", DisplayName = "Body Decal Reach", Tooltip = "How far behind (then below) a body hit the decal of the body's surface type is splashed onto a static surface", Min = 0.0, Units = m )
        float32 _bodyDecalReach{ 2.5f };
        PROPERTY( Category = "Effects", DisplayName = "Tracer Lifetime", Tooltip = "Seconds a tracer stays", Min = 0.0, Units = s )
        Duration _tracerLifetime{ Duration::fromMilliseconds( 70 ) };
        PROPERTY( ColorHDR, Category = "Effects", DisplayName = "Muzzle Flash Color", Tooltip = "Muzzle flash colour, HDR linear (above 1 glows)" )
        float4 _muzzleFlashColor{ 4.0f, 2.8f, 0.8f, 1.0f };
        PROPERTY( Required, Category = "Sound", DisplayName = "Land Sound" )
        hashed_string _landSound{};
        PROPERTY( Category = "Sound", DisplayName = "Invasion Sound", Tooltip = "Warning cue when an enemy sniper is coming (empty = silent)" )
        hashed_string _invasionSound{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Hit Enemy Sound" )
        hashed_string _hitEnemySound{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Hit Cover Sound" )
        hashed_string _hitCoverSound{};

        PROPERTY( Category = "Throwables", DisplayName = "Throwable IDs", Tooltip = "Projectile catalog ids in the order frag, flash, incendiary, smoke (empty = no throwables)" )
        vector<CatalogKey<ProjectileDef>> _listThrowableID{};
        PROPERTY( Category = "Throwables", DisplayName = "Throws Per Type", Tooltip = "Throwables of each type at the start of a round", Min = 0 )
        int32 _throwsPerType{ 2 };
        PROPERTY( Category = "Throwables", DisplayName = "Fire Duration", Tooltip = "Seconds an incendiary burns", Min = 0.0, Units = s )
        Duration _fireDuration{ Duration::fromSeconds( 6 ) };
        PROPERTY( Category = "Throwables", DisplayName = "Smoke Duration", Tooltip = "Seconds a smoke screen stays", Min = 0.0, Units = s )
        Duration _smokeDuration{ Duration::fromSeconds( 8 ) };
        PROPERTY( Category = "Throwables", DisplayName = "Flash Prefab", Tooltip = "Spawned where a flash grenade bursts (FlashbangComponent)" )
        AssetRef<PrefabAsset> _flashPrefab;
        PROPERTY( Category = "Throwables", DisplayName = "Smoke Prefab", Tooltip = "Spawned where a smoke grenade bursts (SmokeCloudComponent)" )
        AssetRef<PrefabAsset> _smokePrefab;
        // shortcut: 던져 세운 것은 상태에 싣지 않는다 — 판 중간에 되살리면 연막이 사라진다. 저장이 필요해지면 `SpawnLifetime::Persistent` 로 세운다.
        PROPERTY( Transient )
        vector<GameObjectHandle> _listThrownObject;
        PROPERTY( RuntimeState, Watch = "Shooter.ShotNoise", Category = "Ballistics", DisplayName = "Shot Noise", Units = m, Tooltip = "Hearing radius of the last shot" )
        float32 _shotNoiseRadius{ 0.0f }; ///< 마지막 총성의 청각 반경
        PROPERTY( Transient, ReadOnly, Watch = "Shooter.ShotRecoil", Tooltip = "Upward camera kick of the last shot (radians)" )
        float32 _lastShotRecoil{ 0.0f };
        PROPERTY( Transient, ReadOnly, Watch = "Shooter.ImpactCount", Tooltip = "Shots that struck a surface or body and raised an impact reaction" )
        uint32 _impactCount{ 0 };
        PROPERTY( RuntimeState, Watch = "Shooter.AimDistance", Category = "Ballistics", DisplayName = "Aim Distance", Units = m, Tooltip = "Range finder distance to the aimed point, 0 when not aiming" )
        float32 _aimDistance{ 0.0f }; ///< 정조준한 곳까지의 거리(거리 측정기). 조준하지 않거나 닿는 것이 없으면 0
        PROPERTY( Transient, ReadOnly, Watch = "Shooter.PredictedImpact", Tooltip = "Distance to where a flying bullet would land while holding breath, 0 when not shown" )
        float32 _predictedImpactDistance{ 0.0f };
        PROPERTY( Transient )
        float3 _predictAimDirection{}; ///< 이번 걸음에 숨을 참고 겨눈 쪽(0 = 표시 없음)
        PROPERTY( Category = "Ballistics", DisplayName = "Impact Marker Color", Tooltip = "Color of the predicted impact point shown while holding breath" )
        float4 _predictMarkerColor{ 1.0f, 0.1f, 0.05f, 1.0f };

        PROPERTY( Category = "Ballistics", DisplayName = "Wind Influence", Tooltip = "Acceleration of a flying bullet per m/s of scene wind", Min = 0.0 )
        float32 _windInfluence{ 0.4f };
        PROPERTY( Category = "Ballistics", DisplayName = "Killcam Distance", Tooltip = "An aimed kill at least this far replays at once with the X-ray killcam", Min = 0.0, Units = m )
        float32 _killcamDistance{ 12.0f };
        PROPERTY( Category = "Cover", DisplayName = "Cover Reach", Tooltip = "Distance from a box face that still snaps to it", Min = 0.0, Units = m )
        float32 _coverReach{ 1.2f };

        // 게임 상태는 다음 틱의 결과를 바꾸므로 스냅숏 · 리플레이 키 · 상태 해시에 싣는다. 받은 플레이어는 onBeginPlay 가 첫 값을 둔 뒤 코덱 상태를 열어 덮는다.
        // 싣지 않는 칸은 다시 내는 것이다: 틱 안에서 쌓고 틱 뒤에 비우는 대기열, 몸 · 소켓 · HUD 같은 모습, 네트 서버가 다시 보내는 값.
        PROPERTY( RuntimeState )
        WeaponState _arrWeapon[kWeaponCount]{};
        PROPERTY( RuntimeState )
        HealthStateMachine _healthStateMachine{};
        PROPERTY( RuntimeState )
        WeaponHandling _handling{};
        PROPERTY( CustomState )
        ProjectileSimulation _bullets; ///< 낙차 · 바람을 타는 탄과 투척물. 상태 바이트는 `serializeState` 가 함께 싣는다
        PROPERTY( Transient )
        vector<ShooterBulletRewind> _listBulletRewind; ///< 서버의 날아가는 탄만. 상태를 읽은 뒤의 탄은 지금의 몸을 본다
        PROPERTY( Transient )
        Duration _bulletElapsed{}; ///< 아직 진행하지 않은 탄의 시간(틱 뒤에 쓴다)
        PROPERTY( RuntimeState, Min = 0 )
        int32 _throwType{ 0 };
        PROPERTY( RuntimeState )
        int32 _arrThrowCount[kThrowCount]{};
        PROPERTY( RuntimeState )
        float3 _firePosition{}; ///< 불 지대 가운데(씬)
        PROPERTY( RuntimeState )
        Countdown _fireZone{};
        PROPERTY( RuntimeState )
        Countdown _fireTick{};
        PROPERTY( RuntimeState, Watch = "Shooter.HitMarkerType", Tooltip = "0 none, 1 hit, 2 headshot, 3 kill" )
        int32 _markerType{ 0 };
        PROPERTY( Transient )
        AppearanceSocketSetCache _weaponSockets; ///< 1인칭 총구. 무기 외형의 소켓 에셋.
        PROPERTY( Transient )
        vector<PendingShot> _listPendingShot;
        PROPERTY( Transient )
        vector<PendingSwing> _listPendingSwing;
        PROPERTY( RuntimeState )
        vector<float3> _listMeleePrevious{}; ///< 지난 프레임의 칼날(근접 창의 첫 프레임은 비었다)
        PROPERTY( Transient )
        vector<float3> _listMeleeCurrent; ///< 이번 프레임의 칼날
        PROPERTY( Transient )
        MeleeSweepScratch _meleeScratch; ///< 근접 스윕의 물리 질의 · 맞음 그릇 — 프레임마다 할당하지 않는다
        PROPERTY( Transient )
        vector<PhysicsCastHit3D> _listDecalCastScratch; ///< 몸에 맞은 탄의 데칼 면 찾기(`HitDecalComponent::findSurface`)의 질의 그릇
        // 맞힌 적은 복원 뒤 감독이 새로 세우는 파생 오브젝트라 핸들이 이어지지 않는다(shortcut: 근접 창 0.25 초 안에서 되살리면 같은 적을 한 번 더 맞힐 수 있다, 적 상태를 싣게 되면 함께 싣는다).
        PROPERTY( Transient )
        vector<GameObjectHandle> _listMeleeHitTarget; ///< 이번 근접 창에서 이미 맞힌 오브젝트
        PROPERTY( Transient )
        vector<EffectRequest> _listPendingEffect;
        PROPERTY( Transient )
        vector<TracerRequest> _listPendingTracer;
        PROPERTY( Transient )
        GameSoundQueue _soundQueue; ///< 낼 소리(틱이 끝난 뒤 처리한다. 오디오는 게임 스레드에서 다룬다).
        PROPERTY( Transient )
        GameObjectHandle _body;
        PROPERTY( CustomState )
        DeferredStateRestore _restore; ///< 시작 전에 받은 상태
        PROPERTY( RuntimeState )
        Countdown _hitMarkerTimer{};
        PROPERTY( RuntimeState, Min = 0 )
        float32 _timeSinceShot{ 10.0f };
        PROPERTY( RuntimeState, Min = 0 )
        float32 _downTimer{ 0.0f }; ///< 쓰러진 뒤 지난 시간(쓰러졌을 때만).
        // 눈높이는 되살린 직후 몸이 다시 서기 전에도 같아야 해서 상태로 싣는다(빠지면 첫 틱의 눈이 설정 값으로 내려앉는다).
        PROPERTY( RuntimeState )
        float32 _bodyEyeHeight{ 0.0f }; ///< 몸 소켓 Eyes 의 높이(0은 아직 모른다는 뜻).
        PROPERTY( RuntimeState )
        float32 _bodyLegLift{ 0.0f }; ///< 체형의 다리 길이가 몸을 올린 높이(몸 리그 `rest_leg_lift`) — 눈높이가 몸을 따른다
        PROPERTY( RuntimeState )
        float32 _bodyArmRatio{ 1.0f }; ///< 체형의 팔 길이 비(`ShooterViewComponent::findArmLengthRatio`) — 짧으면 시점 총을 그만큼 당긴다(눈높이처럼 되살린 첫 틱부터)
        PROPERTY( Transient )
        float3 _bodyMuzzle; ///< 몸 외형의 총구 소켓 월드 위치(지난 틱 뒤 사본, `_bBodyMuzzleFound` 일 때만 뜻이 있다)
        PROPERTY( RuntimeState )
        float32 _lookYaw{ 0.0f }; ///< 몸이 다음 틱까지 읽는 요
        PROPERTY( Transient )
        float32 _aimAssistStep{ 0.0f }; ///< 틱 뒤 조준 보조가 쓰는 이번 틱의 게임 시간
        // 감시 값만 읽는 칸이라 getter 없이 올린다. 저장하지 않는다(다음 탄도선이 다시 쓴다). 쏜 적이 없으면 0 이다.
        PROPERTY( Transient, ReadOnly, Watch = "Shooter.TracerWidth", Tooltip = "Width of the last tracer the first shooter player drew (the projectile's trail)" )
        float32 _lastTracerWidth{ 0.0f };
        // 1인칭이면 시점 총의 총구라 총 앞이다.
        PROPERTY( Transient, ReadOnly, Watch = "Shooter.TracerStartAhead", Units = m,
                  Tooltip = "How far ahead of the eye along the aim the last tracer started (m; in first person the muzzle of the view gun, in front of the gun)" )
        float32 _lastTracerStartAhead{ 0.0f };
        PROPERTY( Transient )
        float32 _serverHealth; ///< 서버가 알려 준 체력(`_bServerHealth` 일 때 HUD 가 이 값을 보인다)
        PROPERTY( Transient )
        unique_ptr<ShooterHUDViewModel> _hudViewModel; ///< HUD 가 보는 값(이 컴포넌트가 소유하고 HUD 는 빌려 쓴다). 처음 `updateHUD` 에 만든다
        // 방아쇠 효과는 패드에 남는 값이라 구독으로 든다 — 플레이가 끝나거나 이 컴포넌트가 사라지면 꺼진다. 싣지 않는다(틱 뒤마다 `syncTriggerEffects` 가 다시 맞춘다).
        PROPERTY( Transient )
        Subscription _triggerEffects; ///< 든 총의 적응형 방아쇠 효과(`InputSubsystem::claimTriggerEffects`)
        PROPERTY( Transient )
        optional<uint32> _triggerEffectUser; ///< 방아쇠 효과를 건 로컬 사용자. 비었으면 건 것이 없다
        PROPERTY( Transient )
        GamepadTriggerEffect _leftTriggerEffect; ///< 건 왼쪽 효과(`_triggerEffectUser` 가 있을 때만 뜻이 있다, 아래도)
        PROPERTY( Transient )
        GamepadTriggerEffect _rightTriggerEffect; ///< 건 오른쪽 효과
        // 게임 범위의 카탈로그 칸은 다시 읽히면 새 객체로 바뀌고 밀려난 판도 범위가 계속 쥔다(`ScopedGameFeature::registerCatalog`) — 주소가 다르면 새 판이다.
        PROPERTY( Transient )
        const WeaponCatalog* _pBoundWeapons{ nullptr }; ///< 든 총들의 정의를 가져온 무기 표
        PROPERTY( Transient )
        const ProjectileCatalog* _pBoundProjectiles{ nullptr }; ///< 든 총들의 탄을 가져온 탄 표
        PROPERTY( RuntimeState, Min = 0 )
        float32 _meleeElapsed{ 0.0f }; ///< 근접 창이 시작하고 지난 시간
        PROPERTY( RuntimeState, Min = 0, Watch = "Shooter.WeaponIndex", Tooltip = "Weapon slot of the first shooter player (0 rifle, 1 shotgun, 2 pistol)" )
        int32 _weaponIndex{ 0 };
        PROPERTY( RuntimeState, Watch = "Shooter.ShotCount", Tooltip = "Shots the first shooter player fired" )
        uint32 _shotCount{ 0 }; ///< 반동 방향과 한 방아쇠의 광선 묶음 번호도 이 수다
        PROPERTY( RuntimeState, Watch = "Shooter.EnemyHitCount", Tooltip = "Hits of the first shooter player on an enemy (shots and melee)" )
        uint32 _hitCount{ 0 };
        PROPERTY( RuntimeState )
        uint32 _meleeHitCount{ 0 }; ///< `_hitCount` 가운데 근접 몫. 명중률은 총 발사만 센다
        PROPERTY( RuntimeState )
        uint32 _hitReactionCount{ 0 };
        PROPERTY( RuntimeState )
        uint32 _killCount{ 0 }; ///< 이 사람의 처치 수
        PROPERTY( RuntimeState, Min = 0 )
        int32 _downCount{ 0 }; ///< 매치에서 쓰러진 횟수(서버)
        // 감시 값만 읽는 칸이라 getter 없이 올린다. `_bServerHealth` 일 때만 뜻이 있다(접속한 매치의 결과, 접속하지 않았으면 0).
        PROPERTY( Transient, ReadOnly, Watch = "Shooter.ServerKillCount", Tooltip = "Kills the match server last reported to the first shooter player (0 without a server)" )
        uint32 _serverKillCount{ 0 };
        PROPERTY( Transient )
        uint8 _bWeaponModelDirty : 1; ///< 틱이 끝난 뒤 몸의 무기(MainHand 칸)를 바꾼다.
        PROPERTY( Transient )
        uint8 _bViewWeaponSynced : 1; ///< 1인칭 총이 몸의 MainHand 부품을 따랐다. 아니면 틱이 끝날 때마다 다시 본다(몸 조립은 틱 뒤에 미뤄진다)
        PROPERTY( Transient )
        uint8 _bFlushScheduled : 1;
        PROPERTY( Transient )
        uint8 _bRoundJustRestarted : 1; ///< 쓰러져 다시 시작한 프레임. 같은 틱이 끝난 뒤에 남은 공격은 무시한다(다음 틱 첫머리가 지운다).
        // 되살린 직후 몸을 세울 때부터 기록과 같은 시점(1인칭 여부)이어야 해서 싣는다. 틱마다 시점 카메라에서 다시 묻는다.
        PROPERTY( RuntimeState )
        uint8 _bFirstPerson : 1;
        PROPERTY( Transient )
        uint8 _bViewModeDirty : 1; ///< 틱이 끝난 뒤 1인칭 여부에 따른 가시성을 맞춘다.
        PROPERTY( Transient )
        uint8 _bBodyRequested : 1; ///< 틱이 끝난 뒤 몸을 스폰한다.
        PROPERTY( Transient )
        uint8 _bServerHealth : 1; ///< 네트 클라이언트 — 체력은 서버의 값이다
        PROPERTY( RuntimeState )
        uint8 _bMeleeActive : 1; ///< 근접 창이 열려 있다
        PROPERTY( Transient )
        uint8 _bBodyMuzzleFound : 1; ///< 지난 틱 뒤에 몸 외형의 총구 소켓을 찾았다(`refreshBodySnapshot`)
        PROPERTY( Transient )
        uint8 _bServerOut : 1; ///< 네트 클라이언트 — 매치 서버가 이 사람의 판을 끝냈다
        PROPERTY( RuntimeState )
        uint8 _bOut : 1; ///< 서버 — 매치에서 정해진 횟수만큼 쓰러졌다
        PROPERTY( Transient )
        uint8 _bRemoteBody : 1; ///< 서버가 접속에 세운 몸이다 — 이 화면의 플레이어가 아니다(1인칭 · HUD · 총구 연출이 없다)
        PROPERTY( RuntimeState )
        uint8 _bFlashlight : 1; ///< 총 대신 손전등을 들었다(둠 3 — 쏘거나 비추거나 하나)
        PROPERTY( RuntimeState )
        uint8 _bInCover : 1; ///< 상자 옆면에 붙었다
        PROPERTY( RuntimeState )
        uint8 _bNoiseHeld : 1; ///< 지난 틱에 총성을 냈다 — 다음 틱에 거둔다
        PROPERTY( RuntimeState )
        uint8 _bKillcamTriggered : 1; ///< 처치가 저절로 켠 킬캠이 있다 — 맞으면 거둔다
    };
} // namespace sw
