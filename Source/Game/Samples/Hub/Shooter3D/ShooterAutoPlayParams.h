/**
 * @file ShooterAutoPlayParams.h
 * @brief 사격장 자동 플레이의 개발 값입니다. 조종자(`ShooterAutoAimControllerComponent`)와 게임 모드가 읽습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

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
} // namespace sw
