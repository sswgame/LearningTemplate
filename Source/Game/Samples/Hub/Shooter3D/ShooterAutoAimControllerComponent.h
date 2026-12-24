/**
 * @file ShooterAutoAimControllerComponent.h
 * @brief 사격장 의 자동 플레이 — 플레이어 폰에 빙의하는 AI 조종자의 감각입니다. 판단(돌기 · 겨누기 · 쏘기 · 무기 고르기)은 행동 트리 데이터(`ai/shooter_3d/auto_aim.bt.xml`)입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Radians.h"

#include "Game/Framework/Runtime/Character/Control/Controller/AIControllerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    template <typename T>
    class GlobalValue;

    /**
     * @struct ShooterAutoPlayParams
     * @brief 자동 플레이 조종자 · 게임 모드에 걸리는 게임 범위의 개발 값입니다. 게임 기능 `사격장` 가 게임 범위에 겁니다(`ShooterGameFeature.cpp`). 게임 스레드에서 씁니다.
     * @details 조종자마다 밀어 넣지 않고 조종자가 읽는다 — 한 프로세스 재생(넷 시뮬)의 서버 · 클라이언트 월드는 활성 씬과 다른 매니저라, 활성 씬의 조종자만 켜면
     *          그 월드의 자동 플레이는 근접을 누르지 않았다(hub.shooter3d_netauthority). 게임 범위는 월드와 상관없이 하나다.
     */
    struct ShooterAutoPlayParams
    {
        /**
         * @brief 쏘지 않고 다가온 적을 근접으로만 칠 스위치입니다(블랙보드 `MeleeOnly` · `Melee`). 개발 부분이 생길 때 걸고(`Dev/ShooterDevSubsystem.cpp`, `-gv_shooterAutoMelee`) 질 때 푼다.
         *        쏘면서 근접도 치면 적이 닿는 거리까지 살아 오는지가 교전 결과에 달려 근접을 보는 시나리오가 판마다 갈렸다.
         * @details 값이 아니라 스위치를 가리킨다 — 개발 부분의 갱신은 게임 플레이 중에만 돌아(에디터의 넷 시뮬은 아니다) 매 프레임 옮기면 그 월드에는 닿지 않았다.
         */
        const GlobalValue<int32>* _pForceMelee{ nullptr };

        const GlobalValue<int32>* _pEnemiesOff{ nullptr }; ///< 감독이 적을 내지 않을 스위치입니다(`-gv_shooterNoEnemies` — 두 사람 대전 시나리오). 판이 시작할 때 본다

        /**
         * @brief 산탄총을 고르지 않고 소총만 쓸 스위치입니다(블랙보드 `CloseRangeDistance` 0, `-gv_shooterAutoRifle`). 날아가는 탄 시나리오가 씁니다.
         * @details 자동 플레이는 교전 거리 안에서 산탄총만 쏘아, 소총에 장전한 탄이 거의 나가지 않았다.
         */
        const GlobalValue<int32>* _pForceRifle{ nullptr };

        bool isEnemiesOff() const;
        bool isMeleeForced() const;
        bool isRifleForced() const;
    };

    /**
     * @class ShooterAutoAimControllerComponent
     * @brief 자동 플레이가 켜지면 디렉터가 `prefabs/autoplay_ai.prefab.xml` 로 세워 플레이어 폰에 빙의시킵니다(`gv_hubAutoPlay` · 에디터 툴바 스위치 하나 — 끄면 플레이어 조종자가 다시 쥔다).
     * @details 몸(`ShooterPlayerComponent`)에는 자동 플레이 분기가 없습니다 — 트리가 사람과 같은 의도(이동 · 조종 회전 · `Fire` · `Melee` · `Weapon1` · `Weapon2`)를 냅니다.
     *          감각은 블랙보드에 사실과 문턱을 적습니다: `CirclePoint`(아레나 가운데를 도는 나선(접선 + 안쪽)의 앞 점, 판이 아니거나 플레이어가 쓰러졌으면 지운다) · `HasEnemy` ·
     *          `AimPoint`(보이는 적 가운데 가장 가까운 가슴, 보이는 적이 없으면 가장 가까운 가슴) · `TargetVisible` · `TargetDistance` · `AimError`(조준 요 오차의 크기) ·
     *          `WeaponIndex` · `RifleAmmo` · `ShotgunAmmo` 와 칸의 `AimTolerance` · `EngageDistance` · `CloseRangeDistance` · `MeleeReach` · `Melee` · `MeleeOnly`(근접 강제, 쏘지 않는다).
     *          조종 회전은 `_turnRate` 로 돈다. 표적이 바뀌어도 시점이 튀지 않게. 적 목록 · 상자는 디렉터가 앞 프레임에 적은 것을 읽습니다(조종 단계 — 틱 전, 게임 스레드).
     *          언리얼 `AAIController` + BT 서비스(감각) + 트리(판단)와 같은 나눔이다 — 스켈레톤 적(`ShooterEnemyAIControllerComponent`)과 같은 모양.
     */
    REFLECT( Category = "Shooter", DisplayName = "Shooter Auto Aim Controller", Tooltip = "AI controller that aims, shoots, picks weapons and circles the arena with the player pawn when auto play is on" )
    class ShooterAutoAimControllerComponent : public AIControllerComponent
    {
    public:
        REFLECT_BODY();

        static constexpr float32 kDefaultChestHeight = 0.55f; ///< `_chestHeight` 의 기본값. 치트 `cheat.shooter.aim enemy` 도 이 높이를 겨눈다

        explicit ShooterAutoAimControllerComponent( GameObject& owner );
        ~ShooterAutoAimControllerComponent() override = default;

    protected:
        void updateBlackboard( const ControlFrameContext& context, const PawnComponent& pawn ) override;

    private:
        PROPERTY( Category = "Auto Play", DisplayName = "Engage Distance", Tooltip = "Shoots at enemies inside this distance", Min = 0.0, Units = m )
        float32 _engageDistance{ 7.0f };
        PROPERTY( Category = "Auto Play", DisplayName = "Close Range Distance", Tooltip = "Inside this distance the shotgun, outside it the rifle", Min = 0.0, Units = m )
        float32 _closeRangeDistance{ 8.0f };
        PROPERTY( Category = "Auto Play", DisplayName = "Aim Tolerance", Tooltip = "Fires when the aim is off by less than this (blackboard AimTolerance, radians)", Min = 0.0 )
        Radians _aimTolerance{ Radians::fromDegrees( 3.0f ) };
        PROPERTY( Category = "Auto Play", DisplayName = "Chest Height", Tooltip = "Fraction of the enemy's height aimed at", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _chestHeight{ kDefaultChestHeight };
        PROPERTY( Category = "Auto Play", DisplayName = "Circle Tangent", Tooltip = "Sideways part of the circling move, multiplied by the position", Min = 0.0 )
        float32 _circleTangent{ 0.08f };
        PROPERTY( Category = "Auto Play", DisplayName = "Circle Inward", Tooltip = "Part of the circling move that pulls toward the centre, multiplied by the position", Min = 0.0 )
        float32 _circleInward{ 0.04f };
        PROPERTY( Category = "Auto Play", DisplayName = "Melee", Tooltip = "Also presses Melee when a visible enemy is inside the player's melee reach" )
        uint8 _bMelee : 1;
    };
} // namespace sw
